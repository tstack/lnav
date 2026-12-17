/**
 * Copyright (c) 2022, Timothy Stack
 *
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 * * Redistributions of source code must retain the above copyright notice, this
 * list of conditions and the following disclaimer.
 * * Redistributions in binary form must reproduce the above copyright notice,
 * this list of conditions and the following disclaimer in the documentation
 * and/or other materials provided with the distribution.
 * * Neither the name of Timothy Stack nor the names of its contributors
 * may be used to endorse or promote products derived from this software
 * without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE REGENTS AND CONTRIBUTORS ''AS IS'' AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
 * WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE REGENTS OR CONTRIBUTORS BE LIABLE FOR ANY
 * DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
 * (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
 * LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
 * ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
 * SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include <optional>
#include <unordered_map>

#include "lnav.indexing.hh"

#include "all_logs_vtab.hh"
#include "base/progress.hh"
#include "bound_tags.hh"
#include "ext.access.hh"
#include "lnav.events.hh"
#include "lnav.exec-phase.hh"
#include "lnav.hh"
#include "log_stmt_stats.hh"
#include "service_tags.hh"
#include "session_data.hh"
#include "sql_util.hh"
#include "statement_filter.hh"
#include "yajlpp/yajlpp_def.hh"

using namespace std::chrono_literals;
using namespace lnav::roles::literals;

lnav::progress_result_t
indexing_scan_progress(index_pass_t pass,
                       file_off_t off,
                       file_ssize_t total,
                       const std::vector<index_progress_report>& in_flight)
{
    if (lnav_data.ld_window == nullptr) {
        return lnav::progress_result_t::ok;
    }
    // The closing tick, which clears the loading indicator, is the one with
    // nothing left in flight.  Tested ahead of the interrupt checks so that an
    // interrupted pass still gets the indicator cleared.  The total alone will
    // not do: a file that cannot say how big it is reports zero for the whole
    // time it is being indexed -- a bzip2 file before its first line, a pipe,
    // the branches of rebuild_index() that store 0/0 -- and a pass made up of
    // those would then never look at the interrupt.
    const auto finished = (total == 0 && in_flight.empty());

    auto& fss = lnav_data.ld_files_source;
    const auto was_in_flight = fss.is_index_pass_in_flight();

    // Published before anything below draws, and before the interrupt is
    // acted on.  For the length of a pass these entries are the only place
    // the file list may get these files' numbers from -- the workers own the
    // logfiles themselves -- and once an interrupt is signalled every later
    // tick returns early, so leaving this until after would freeze the list
    // on its last pre-interrupt reading for the rest of the pass.
    fss.fss_index_progress = in_flight;

    if (!finished
        && (lnav_data.ld_sigint_count.load() > 0 || !lnav_data.ld_looping))
    {
        return lnav::progress_result_t::interrupt;
    }

    // foreground_progress::update() require()s that the offset not run past the total, and
    // an aggregate can do exactly that: a file that grows after the fstat
    // that seeded its denominator indexes right past it.  The sources clamp
    // their sums for the same reason; this is the entry point that would
    // abort the process, so it does not trust its callers either.
    if (off > total) {
        off = total;
    }

    update_file_loading(off, total, pass);
    lnav_data.ld_status[LNS_BOTTOM].set_needs_update();
    if (lnav_data.ld_mode == ln_mode_t::FILES) {
        static auto& exec_phase = injector::get<lnav::exec_phase&>();

        // Point at the first file in the list that is still being indexed,
        // the way do_observer_update() points at the one file a serial scan
        // is working on.  As each finishes the selection walks down the list.
        // Only while spinning up, on the same reasoning as there: once the
        // session is going, the selection belongs to the user.
        if (exec_phase.spinning_up()) {
            const auto& fc = lnav_data.ld_active_files;
            size_t index = 0;

            for (const auto& curr_file : fc.fc_files) {
                if (fss.find_index_progress(curr_file->get_serial()) != nullptr)
                {
                    const auto row = fc.fc_other_files.size() + index;

                    lnav_data.ld_files_view.set_selection(vis_line_t(row));
                    // Second from the top rather than wherever the scroll
                    // happens to leave it, which is the bottom: the files
                    // behind this one are the ones with progress left to
                    // watch, so they are what the rest of the view should be
                    // showing.
                    lnav_data.ld_files_view.set_top(
                        vis_line_t(row > 0 ? row - 1 : 0));
                    break;
                }
                index += 1;
            }
        }

        // The per-file sparklines come from each file's indexed size, which
        // the workers are advancing the whole time.  listview_curses only
        // redraws while vc_needs_update is set, and the serial path sets it
        // by way of the reload_data() in do_observer_update() -- without the
        // equivalent here the file list sits frozen for the whole pass.
        lnav_data.ld_files_view.reload_data();
        lnav_data.ld_file_details_view.set_needs_update();
    }
    if (finished && was_in_flight && fss.fss_details_stale) {
        // The workers have joined by the time the closing tick is sent, so
        // the details pane can finally be built from the file the selection
        // landed on.  text_selection_changed() skipped every move the pass
        // made, since that pane reads the format match messages and the
        // invalid-line info of a file a worker was still writing.
        fss.text_selection_changed(lnav_data.ld_files_view);
        lnav_data.ld_file_details_view.reload_data();
    }
    return lnav_data.ld_status_refresher(lnav::func::op_type::blocking);
}

void
update_file_loading(file_off_t off, file_ssize_t total, index_pass_t pass)
{
    auto& fp = lnav::foreground_progress::instance();

    if (off == total && !fp.is_working()) {
        return;
    }
    fp.update(lnav::foreground_progress::FILES_ID,
              pass == index_pass_t::filtering ? "Filtering" : "Loading",
              off,
              total);
}

lnav::progress_result_t
do_observer_update(const logfile* lf)
{
    static auto& exec_phase = injector::get<lnav::exec_phase&>();

    if (lf != nullptr && lnav_data.ld_mode == ln_mode_t::FILES
        && exec_phase.spinning_up())
    {
        const auto& fc = lnav_data.ld_active_files;
        size_t index = 0;

        for (const auto& curr_file : fc.fc_files) {
            if (curr_file.get() != lf) {
                index++;
                continue;
            }
            const auto row = fc.fc_other_files.size() + index;

            lnav_data.ld_files_view.set_selection(vis_line_t(row));
            // Keep the files behind this one on screen, as the parallel
            // path does.
            lnav_data.ld_files_view.set_top(vis_line_t(row > 0 ? row - 1 : 0));
            lnav_data.ld_files_view.reload_data();
            lnav_data.ld_files_view.do_update();
            break;
        }
    }
    return lnav_data.ld_status_refresher(lnav::func::op_type::interactive);
}

void
rebuild_hist()
{
    auto& lss = lnav_data.ld_log_source;

    lss.reload_index_delegate();
}

class textfile_callback : public textfile_sub_source::scan_callback {
public:
    void closed_files(
        const std::vector<std::shared_ptr<logfile>>& files) override
    {
        for (const auto& lf : files) {
            log_info("closed text files: %s", lf->get_filename().c_str());
        }
        lnav_data.ld_active_files.close_files(files);
    }

    void promote_file(const std::shared_ptr<logfile>& lf) override
    {
        auto* vtab_manager = injector::get<log_vtab_manager*>();
        auto& ftf = lnav_data.ld_files_to_front;

        ftf.remove_if([&lf](const auto& elem) {
            return elem == lf->get_filename()
                || elem == lf->get_open_options().loo_filename;
        });
        if (lnav_data.ld_log_source.insert_file(lf)) {
            this->promotion_count += 1;
            log_info("promoting text file to log file: %s (%s)",
                     lf->get_filename().c_str(),
                     lf->get_content_id().c_str());
            auto format = lf->get_format();
            if (format->lf_is_self_describing) {
                auto vt = format->get_vtab_impl();

                if (vt != nullptr) {
                    vtab_manager->register_vtab(vt);
                }
            }
            if (lf->get_open_options().loo_source == logfile_name_source::USER)
            {
                lf->set_include_in_session(true);
            }

            auto iter = session_data.sd_file_states.find(lf->get_filename());
            if (iter != session_data.sd_file_states.end()) {
                log_info("  found visibility state for log file: %d",
                         iter->second.fs_is_visible);

                lnav_data.ld_log_source.find_data(lf) | [&iter](auto ld) {
                    ld->set_visibility(iter->second.fs_is_visible);
                };
            }

            lnav::events::publish(lnav_data.ld_db.in(),
                                  lnav::events::file::format_detected{
                                      lf->get_filename(),
                                      lf->get_format_name().to_string(),
                                  });
        } else {
            this->closed_files({lf});
        }
    }

    lnav::progress_result_t scan_progress(
        file_off_t off,
        file_ssize_t total,
        const std::vector<index_progress_report>& in_flight) override
    {
        return indexing_scan_progress(
            index_pass_t::indexing, off, total, in_flight);
    }

    void scanned_file(const std::shared_ptr<logfile>& lf) override
    {
        const auto& ftf = lnav_data.ld_files_to_front;

        if (!ftf.empty()
            && (ftf.front() == lf->get_filename()
                || ftf.front() == lf->get_open_options().loo_filename))
        {
            this->front_file = lf;

            lnav_data.ld_files_to_front.pop_front();
        }
    }

    void renamed_file(const std::shared_ptr<logfile>& lf) override
    {
        lnav_data.ld_active_files.regenerate_unique_file_names();
    }

    std::shared_ptr<logfile> front_file;
    uint32_t promotion_count{0};
};

static bool
remove_duplicates()
{
    static constexpr size_t MINIMUM_DUPLICATE_SIZE = 100;

    std::unordered_map<std::string, std::vector<std::shared_ptr<logfile>>>
        id_to_files;
    bool retval = false;

    for (const auto& lf : lnav_data.ld_active_files.fc_files) {
        if (lf->get_format_ptr() == nullptr) {
            continue;
        }
        id_to_files[lf->get_content_id()].push_back(lf);
    }

    for (auto& [name, poss_dupes] : id_to_files) {
        if (poss_dupes.size() == 1) {
            continue;
        }

        std::sort(poss_dupes.begin(),
                  poss_dupes.end(),
                  [](const auto& left, const auto& right) {
                      const auto& lst = left->get_stat();
                      const auto& rst = right->get_stat();
                      return lst.st_size < rst.st_size
                          || (lst.st_size == rst.st_size
                              && rst.st_mtime < lst.st_mtime);
                  });

        const auto& dupe_name = poss_dupes.back()->get_unique_path();
        auto main_lf = poss_dupes.back();
        poss_dupes.pop_back();

        if (main_lf->size() < MINIMUM_DUPLICATE_SIZE) {
            continue;
        }

        std::vector<std::shared_ptr<logfile>> to_remove;
        for (const auto& poss_dupe_lf : poss_dupes) {
            if (poss_dupe_lf->size() < MINIMUM_DUPLICATE_SIZE) {
                // not worth hiding
                continue;
            }

            if (main_lf->get_format_ptr()->get_name()
                != poss_dupe_lf->get_format_ptr()->get_name())
            {
                // not a duplicate
                continue;
            }

            auto found_mismatch = false;
            for (size_t lpc = 0; lpc < MINIMUM_DUPLICATE_SIZE; lpc++) {
                auto main_iter = main_lf->begin() + lpc;
                auto poss_dupe_iter = poss_dupe_lf->begin() + lpc;

                if (main_iter->get_time<std::chrono::microseconds>()
                        != poss_dupe_iter->get_time<std::chrono::microseconds>()
                    || main_iter->get_msg_level()
                        != poss_dupe_iter->get_msg_level()
                    || main_iter->get_offset() != poss_dupe_iter->get_offset())
                {
                    // not a duplicate
                    found_mismatch = true;
                    break;
                }
            }

            if (!found_mismatch) {
                to_remove.push_back(poss_dupe_lf);
            }
        }

        if (to_remove.empty()) {
            continue;
        }
        log_info("Keeping duplicated file: %s; size=%lld; mtime=%ld; path=%s",
                 main_lf->get_content_id().c_str(),
                 main_lf->get_stat().st_size,
                 main_lf->get_stat().st_mtime,
                 main_lf->get_filename_as_string().c_str());
        std::for_each(to_remove.begin(),
                      to_remove.end(),
                      [&dupe_name, &retval](auto& lf) {
                          if (lf->mark_as_duplicate(dupe_name)) {
                              log_info(
                                  "  Hiding copy: size=%lld; mtime=%ld; "
                                  "path=%s",
                                  lf->get_stat().st_size,
                                  lf->get_stat().st_mtime,
                                  lf->get_filename_as_string().c_str());
                              lnav_data.ld_log_source.find_data(lf) |
                                  [](auto ld) { ld->set_visibility(false); };
                              retval = true;
                          }
                      });
    }
    return retval;
}

rebuild_indexes_result_t
rebuild_indexes(std::optional<ui_clock::time_point> deadline)
{
    static auto op = lnav_operation{"rebuild_indexes"};
    static auto& exec_phase = injector::get<lnav::exec_phase&>();
    thread_local size_t rdepth;

    if (rdepth > 0) {
        log_warning("skipping nested rebuild");
        return {0, false, true};
    }

    auto recurse_guard = lnav::recursion_preventer{&rdepth};
    auto op_guard = lnav_opid_guard::internal(op);

    auto& lss = lnav_data.ld_log_source;
    auto& log_view = lnav_data.ld_views[LNV_LOG];
    auto& text_view = lnav_data.ld_views[LNV_TEXT];
    bool scroll_downs[LNV__MAX]{};
    std::optional<text_time_translator::row_info> scroll_down_sels[LNV__MAX];
    rebuild_indexes_result_t retval;
    // Retain format changes from passes that did not settle.
    static bool pending_format_summary{true};
    static int summarized_files_generation{0};
    bool is_headless = lnav_data.ld_flags.is_set<lnav_flags::headless>();

    if (exec_phase.spinning_up()) {
        log_info("BEGIN rebuilding indexes of %zd files",
                 lnav_data.ld_active_files.fc_files.size());
    }

    for (auto lpc : {LNV_LOG, LNV_TEXT}) {
        auto& view = lnav_data.ld_views[lpc];
        auto* ttt = dynamic_cast<text_time_translator*>(view.get_sub_source());
        if (ttt == nullptr) {
            continue;
        }
        auto sel_opt = view.get_selection();

        if (sel_opt.has_value()) {
            scroll_down_sels[lpc] = ttt->time_for_row(sel_opt.value());
        }
        if (view.is_selectable() && sel_opt.has_value()) {
            auto inner_height = view.get_inner_height();

            if (inner_height > 0_vl) {
                scroll_downs[lpc]
                    = (sel_opt == inner_height - 1_vl) && !is_headless;
            } else {
                scroll_downs[lpc] = !is_headless;
            }
        } else {
            scroll_downs[lpc] = (view.get_top() >= view.get_top_for_last_row())
                && !is_headless;
        }
    }

    // log_trace("rescanning text files");
    {
        auto* tss = &lnav_data.ld_text_source;
        textfile_callback cb;

        auto rescan_res = tss->rescan_files(cb, deadline);
        pending_format_summary = pending_format_summary
            || rescan_res.rr_formats_changed;
        if (rescan_res.rr_new_data) {
            text_view.reload_data();
            retval.rir_changes += rescan_res.rr_new_data;
        }
        if (!rescan_res.rr_scan_completed) {
            retval.rir_completed = false;
        }

        if (cb.front_file != nullptr) {
            ensure_view(&text_view);

            if (tss->current_file() != cb.front_file) {
                tss->to_front(cb.front_file);
            }
        }
        if (cb.promotion_count > 0) {
            lnav_data.ld_view_stack.set_needs_update();
        }
        if (cb.promotion_count > 0 && deadline) {
            // If there's a new log file, extend the deadline so it can be
            // indexed quickly.
            log_debug("extending indexing deadline for %u new log file(s)",
                      cb.promotion_count);
            deadline = deadline.value() + 250ms;
        }
    }

    // log_trace("closing files");
    std::vector<std::shared_ptr<logfile>> closed_files;
    for (auto& lf : lnav_data.ld_active_files.fc_files) {
        const char* reason = nullptr;
        if (!lf->in_range()) {
            auto fn = lf->get_filename();
            const auto tr = lf->get_content_time_range();
            const auto& open_opts = lf->get_open_options();
            auto um = lnav::console::user_message::info(
                attr_line_t("file contents are out-of-range of time cutoffs ")
                    .append_quoted(lnav::roles::file(fn)));
            um.with_note(
                attr_line_t("File time range is ")
                    .append_quoted(lnav::to_rfc3339_string(tr.tr_begin))
                    .append(" to ")
                    .append_quoted(lnav::to_rfc3339_string(tr.tr_end)));
            if (open_opts.loo_time_range.has_lower_bound()) {
                um.with_note(attr_line_t("Minimum time cutoff is ")
                                 .append_quoted(lnav::to_rfc3339_string(
                                     open_opts.loo_time_range.tr_begin)));
            }
            if (open_opts.loo_time_range.has_upper_bound()) {
                um.with_note(attr_line_t("Maximum time cutoff is ")
                                 .append_quoted(lnav::to_rfc3339_string(
                                     open_opts.loo_time_range.tr_end)));
            }
            auto stub_map
                = lnav_data.ld_active_files.fc_name_to_stubs->writeAccess();
            stub_map->emplace(lf->get_stub_key(),
                              file_stub_info{
                                  lf->get_filename_as_string(),
                                  lf->get_origin_mtime(),
                                  std::nullopt,
                                  um,
                              });
            reason = "out-of-range";
        } else if (!lf->exists()) {
            reason = "deleted";
        } else if (lf->is_closed()) {
            reason = "closed";
        }
        if (reason != nullptr) {
            log_info(
                "%s file: %s (%s)",
                reason,
                lf->get_filename().c_str(),
                lf->get_actual_path().value_or(lf->get_filename()).c_str());
            lnav_data.ld_text_source.remove(lf);
            lnav_data.ld_log_source.remove_file(lf);
            closed_files.emplace_back(lf);
            retval.rir_rescan_needed = true;
        }
    }
    if (!closed_files.empty()) {
        lnav_data.ld_active_files.close_files(closed_files);
    }

    // After a source scan, find the hidden statements again: edits move them,
    // and change the schema of their messages.
    {
        auto check_res = lnav::statement_filters::check(lss.get_filters());
        if (!check_res.cr_changed.empty()) {
            log_info("%zu hidden statements changed after a source scan",
                     check_res.cr_changed.size());
            // Their answers changed for lines already filtered.
            for (const auto index : check_res.cr_changed) {
                lss.invalidate_filter(index);
            }
            // Have all_logs look at log2src's status again, so it doesn't take
            // a schema from the statement map that's from before the scan.
            if (all_logs_vtab::alv_scan_started != nullptr) {
                all_logs_vtab::alv_scan_started();
            }
            lss.text_filters_changed();
            lnav_data.ld_filter_view.reload_data();
        }
        for (const auto& um : check_res.cr_messages) {
            if (is_headless) {
                lnav::console::print(stderr, um);
            } else {
                show_user_message(um.to_attr_line());
            }
        }
    }

    for (auto& view : lnav_data.ld_views) {
        auto* tss = view.get_sub_source();
        if (tss != nullptr && tss->apply_pending_mark_refilter()) {
            retval.rir_changes += 1;
        }
    }

    // log_trace("rebuilding logs indexes");
    auto result = lss.rebuild_index(deadline);
    pending_format_summary = pending_format_summary
        || result.rr_format_changes > 0;
    if (!result.rr_merge_complete
        || result.rr_change != logfile_sub_source::rebuild_change::none)
    {
        size_t new_count = lss.text_line_count();
        const auto force = result.rr_change
            == logfile_sub_source::rebuild_change::full_rebuild;

        if (force && scroll_downs[LNV_LOG]
            && log_view.get_top() > vis_line_t(new_count))
        {
            log_debug("no log scroll down");
            scroll_downs[LNV_LOG] = false;
        }

        if (retval.rir_completed && !retval.rir_rescan_needed) {
            auto reload = remove_duplicates();

            if (reload) {
                log_trace(
                    "file visibility changed, calling text_filters_changed");
                lss.text_filters_changed();
            }
        }

        retval.rir_changes += 1;
    }

    if (retval.rir_changes > 0) {
        log_trace("updating top/selections");
        if (exec_phase.interactive()) {
            // XXX find a better place for this
            if (!lnav_data.ld_views[LNV_LOG].get_selection()) {
                lnav_data.ld_views[LNV_LOG].set_selection_to_last_row();
            }
        }
        for (auto lpc : {LNV_LOG, LNV_TEXT}) {
            auto& scroll_view = lnav_data.ld_views[lpc];
            auto* ttt = dynamic_cast<text_time_translator*>(
                scroll_view.get_sub_source());
            if (ttt == nullptr) {
                continue;
            }
            auto sel_opt = scroll_view.get_selection();
            std::optional<text_time_translator::row_info> curr_row_info;

            if (sel_opt.has_value()) {
                curr_row_info = ttt->time_for_row(sel_opt.value());
            }

            if (scroll_downs[lpc] && scroll_down_sels[lpc] == curr_row_info) {
                if (scroll_view.is_selectable() && sel_opt.has_value()) {
                    scroll_view.set_selection_to_last_row();
                } else if (scroll_view.get_top_for_last_row()
                           > scroll_view.get_top())
                {
                    scroll_view.set_top_for_last_row();
                }
            }
            log_debug("  scroll down[%d] = %d (sel=%d) (height=%d)",
                      lpc,
                      scroll_downs[lpc],
                      (int) scroll_view.get_selection().value_or(-1_vl),
                      (int) scroll_view.get_inner_height());
        }
    }

    lnav_data.ld_view_stack.top() | [&closed_files, &retval](auto tc) {
        if (!closed_files.empty() && tc == &lnav_data.ld_views[LNV_TIMELINE]) {
            auto* timeline_source
                = lnav_data.ld_views[LNV_TIMELINE].get_sub_source();
            if (timeline_source != nullptr) {
                timeline_source->text_filters_changed();
            }
        }

        auto* tss = tc->get_sub_source();
        if (update_filtered_status(tss)) {
            lnav_data.ld_status[LNS_FILTER].set_needs_update();
        }
        if (retval.rir_changes > 0) {
            lnav_data.ld_scroll_broadcaster(tc);
        }
    };

    if (retval.rir_changes > 0 && !is_headless) {
        lnav_data.ld_files_view.reload_data();
    }
    // log_trace("done");

    if (exec_phase.spinning_up()) {
        log_info("END rebuilding indexes");
    }

    if (exec_phase.scan_completed() && retval.rir_completed
        && !retval.rir_rescan_needed && result.rr_merge_complete)
    {
        const auto files_generation
            = lnav_data.ld_log_source.lss_file_generation;
        if (pending_format_summary
            || summarized_files_generation != files_generation)
        {
            lnav::ext::log_format_counts formats;
            for (const auto& lf : lnav_data.ld_active_files.fc_files) {
                if (const auto* format = lf->get_format_ptr()) {
                    formats[format->get_name()] += 1;
                }
            }
            lnav::ext::update_log_formats(std::move(formats));
            summarized_files_generation = files_generation;
            pending_format_summary = false;
        } else {
            lnav::ext::retry_registration_write();
        }
    }

    return retval;
}

void
rebuild_indexes_repeatedly()
{
    thread_local size_t rdepth;

    if (rdepth > 0) {
        log_warning("skipping nested rebuild");
        return;
    }

    auto recurse_guard = lnav::recursion_preventer{&rdepth};
    for (size_t attempt = 0; attempt < 50; attempt++) {
        auto rebuild_res = rebuild_indexes();
        if (!rebuild_res.rir_completed) {
            log_info("rebuilding indexes did not finish, retrying...");
            continue;
        }
        if (rebuild_res.rir_rescan_needed) {
            log_info("rebuilding indexes needs a rescan...");
            rescan_files(false);
            continue;
        }
        if (rebuild_res.rir_changes == 0) {
            break;
        }
        log_info("continuing to rebuild indexes...");
    }

    if (lnav_data.ld_flags.is_set<lnav_flags::headless>()
        && lnav::stmt_stats::map_levels_headless())
    {
        // Refilters the log view for the new levels.
        rebuild_indexes();
    }

    // A watch that matched during the scan handed the line to the main loop
    // to publish, and headless runs never reach looper(), which is where that
    // queue is normally drained.  This is the equivalent for them.
    auto& mlooper = injector::get<main_looper&, services::main_t>();
    mlooper.process_for(0s);
}

bool
update_active_files(file_collection& new_files)
{
    const auto was_below_open_file_limit
        = lnav_data.ld_active_files.is_below_open_file_limit();

    for (const auto& lf : new_files.fc_files) {
        lnav_data.ld_text_source.push_back(lf);
    }
    for (const auto& other_pair : new_files.fc_other_files) {
        switch (other_pair.second.ofd_format) {
            case file_format_t::SQLITE_DB:
                attach_sqlite_db(lnav_data.ld_db.in(), other_pair.first);
                break;
            default:
                break;
        }
    }
    lnav_data.ld_active_files.merge(new_files);
    lnav_data.ld_child_pollers.insert(
        lnav_data.ld_child_pollers.begin(),
        std::make_move_iterator(
            lnav_data.ld_active_files.fc_child_pollers.begin()),
        std::make_move_iterator(
            lnav_data.ld_active_files.fc_child_pollers.end()));
    lnav_data.ld_active_files.fc_child_pollers.clear();

    lnav::events::publish(
        lnav_data.ld_db.in(), new_files.fc_files, [](const auto& lf) {
            return lnav::events::file::open{
                lf->get_filename(),
            };
        });

    if (was_below_open_file_limit
        && !lnav_data.ld_active_files.is_below_open_file_limit()
        && !lnav_data.ld_exec_context.ec_msg_callback_stack.empty())
    {
        auto um
            = lnav::console::user_message::error("Unable to open more files")
                  .with_reason(
                      attr_line_t("The file-descriptor limit of ")
                          .append(lnav::roles::number(fmt::to_string(
                              file_collection::get_limits().l_fds)))
                          .append(" is too low to support opening more files"))
                  .with_help(
                      attr_line_t("Use ")
                          .append("ulimit -n"_quoted_code)
                          .append(" to increase the limit before running lnav"))
                  .move();

        lnav_data.ld_exec_context.ec_msg_callback_stack.back()(um);
    }

    return true;
}

void
rescan_files(bool req)
{
    auto& mlooper = injector::get<main_looper&, services::main_t>();
    bool done = false;
    auto delay = 0ms;

    do {
        auto fc = lnav_data.ld_active_files.rescan_files(req);
        bool all_synced = true;

        update_active_files(fc);
        mlooper.process_for(delay);
        for (const auto& pair : lnav_data.ld_active_files.fc_other_files) {
            if (pair.second.ofd_format != file_format_t::REMOTE) {
                continue;
            }

            if (lnav_data.ld_active_files.fc_name_to_stubs->readAccess()->count(
                    pair.first))
            {
                continue;
            }

            if (lnav_data.ld_active_files.fc_synced_files.count(pair.first)
                == 0)
            {
                all_synced = false;
            }
        }
        delay = all_synced ? 0ms : 30ms;
        auto headless = lnav_data.ld_flags.is_set<lnav_flags::headless>();
        // A paused "**" walk is only waited on in headless mode, the main
        // loop continues it in the background otherwise.
        done = !(fc.found_anything() || (fc.fc_rescan_pending && headless))
            && all_synced;
        if (!done && !headless) {
            lnav_data.ld_files_view.set_needs_update();
            lnav_data.ld_files_view.do_update();
            if (lnav_data.ld_status_refresher(lnav::func::op_type::interactive)
                == lnav::progress_result_t::interrupt)
            {
                done = true;
            }
        }
    } while (!done && lnav_data.ld_looping);
}
