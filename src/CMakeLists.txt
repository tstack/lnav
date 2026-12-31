include(CheckTypeSize)
include(CheckIncludeFile)
include(CheckLibraryExists)
include(CheckFunctionExists)

add_compile_definitions(_GNU_SOURCE)

check_type_size(off_t SIZEOF_OFF_T)

check_include_file("pty.h" HAVE_PTY_H)
check_include_file("util.h" HAVE_UTIL_H)
check_include_file("execinfo.h" HAVE_EXECINFO_H)
check_include_file("libproc.h" HAVE_LIBPROC_H)
check_function_exists(mincore HAVE_MINCORE)

set(PACKAGE "${CMAKE_PROJECT_NAME}")
set(PACKAGE_URL "${CMAKE_PROJECT_HOMEPAGE_URL}")
set(VCS_PACKAGE_STRING "${CMAKE_PROJECT_NAME} ${CMAKE_PROJECT_VERSION}")
set(PACKAGE_VERSION "${CMAKE_PROJECT_VERSION}")

configure_file(config.cmake.h.in config.h)
configure_file(help.md.in help.md)

add_subdirectory(base)
add_subdirectory(pcrepp)
add_subdirectory(remote)
add_subdirectory(tailer)
add_subdirectory(formats/logfmt)
add_subdirectory(yajl)
add_subdirectory(yajlpp)

add_executable(bin2c bin2c.hh ../tools/bin2c.c)
target_include_directories(bin2c PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(bin2c ZLIB::ZLIB)

add_executable(ptimec ptimec.hh ptimec.cc)


# The formats are listed once, in time_formats.am, which the autotools build
# includes directly, so that both builds generate the same parsers in the same
# order.
set(TIME_FORMATS_FILE ${CMAKE_CURRENT_SOURCE_DIR}/time_formats.am)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        ${TIME_FORMATS_FILE})
# Read as a whole since every line ends in a backslash, which would escape the
# separators of a list of lines.
file(READ ${TIME_FORMATS_FILE} TIME_FORMATS_CONTENT)
string(REGEX MATCHALL "\"[^\"]*\"" TIME_FORMATS_QUOTED "${TIME_FORMATS_CONTENT}")
set(TIME_FORMATS "")
foreach (TIME_FORMAT IN LISTS TIME_FORMATS_QUOTED)
    string(REGEX REPLACE "^\"(.*)\"$" "\\1" TIME_FORMAT "${TIME_FORMAT}")
    list(APPEND TIME_FORMATS "${TIME_FORMAT}")
endforeach ()

set(GEN_SRCS "")

add_custom_command(
        OUTPUT time_fmts.cc
        DEPENDS ptimec ${TIME_FORMATS_FILE}
        COMMAND ptimec ${TIME_FORMATS} > time_fmts.cc)

add_library(lnavdt STATIC config.h.in ptimec.hh ptimec_spec.hh ptimec_rt.cc time_fmts.cc)
target_include_directories(lnavdt PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_BINARY_DIR}
        third-party/date/include)

function(bin2c)
    cmake_parse_arguments(BIN2C_ "" "VARNAME" "" ${ARGN})

    list(TRANSFORM BIN2C_UNPARSED_ARGUMENTS "\\." "-")
    add_custom_command(
            OUTPUT "${DST_FILE}.h" "${DST_FILE}.cc"
            COMMAND bin2c "${DST_FILE}" "${CMAKE_CURRENT_SOURCE_DIR}/${FILE_TO_LINK}"
            DEPENDS bin2c "${FILE_TO_LINK}")
endfunction(bin2c)

foreach (FILE_TO_LINK animals.json ansi-palette.json css-color-names.json diseases.json emojis.json xml-entities.json xterm-palette.json init.sql words.json)
    string(REPLACE "." "-" DST_FILE "${FILE_TO_LINK}")
    add_custom_command(
            OUTPUT "${DST_FILE}.h" "${DST_FILE}.cc"
            COMMAND bin2c "${DST_FILE}" "${CMAKE_CURRENT_SOURCE_DIR}/${FILE_TO_LINK}"
            DEPENDS bin2c "${FILE_TO_LINK}")
    list(APPEND GEN_SRCS "${CMAKE_CURRENT_BINARY_DIR}/${DST_FILE}.h"
            "${CMAKE_CURRENT_BINARY_DIR}/${DST_FILE}.cc")
endforeach (FILE_TO_LINK)

foreach (FILE_TO_LINK help.md)
    string(REPLACE "." "-" DST_FILE "${FILE_TO_LINK}")
    add_custom_command(
            OUTPUT "${DST_FILE}.h" "${DST_FILE}.cc"
            COMMAND bin2c "${DST_FILE}" "${FILE_TO_LINK}"
            DEPENDS bin2c "${FILE_TO_LINK}")
    list(APPEND GEN_SRCS "${CMAKE_CURRENT_BINARY_DIR}/${DST_FILE}.h"
            "${CMAKE_CURRENT_BINARY_DIR}/${DST_FILE}.cc")
endforeach (FILE_TO_LINK)

set(FORMAT_FILES
        formats/access_log.json
        formats/alb_log.json
        formats/asterisk_log.json
        formats/block_log.json
        formats/bunyan_log.json
        formats/caddy_log.json
        formats/candlepin_log.json
        formats/choose_repo_log.json
        formats/clickhouse_log.json
        formats/cloudflare_log.json
        formats/cloudvm_ram_log.json
        formats/cups_log.json
        formats/dmesg_log.json
        formats/dpkg_log.json
        formats/ecs_log.json
        formats/elb_log.json
        formats/engine_log.json
        formats/env_logger_log.json
        formats/error_log.json
        formats/esx_syslog_log.json
        formats/fsck_log.json
        formats/github_events_log.json
        formats/glog_log.json
        formats/haproxy_log.json
        formats/idea_log.json
        formats/istio_proxy_log.json
        formats/java_log.json
        formats/journald_json_log.json
        formats/katello_log.json
        formats/laravel_log.json
        formats/lnav_debug_log.json
        formats/logcat_log.json
        formats/macosuni_log.json
        formats/mongodb_json_log.json
        formats/mysql_error_log.json
        formats/mysql_gen_log.json
        formats/mysql_slow_log.json
        formats/nextcloud_log.json
        formats/nextflow_log.json
        formats/openam_log.json
        formats/openamdb_log.json
        formats/openstack_log.json
        formats/otel_collector_log.json
        formats/otlp_python_log.json
        formats/page_log.json
        formats/pcap_log.json
        formats/pino_log.json
        formats/postgres_json_log.json
        formats/postgres_log.json
        formats/procstate_log.json
        formats/proxifier_log.json
        formats/python_log.json
        formats/rails_log.json
        formats/redis_log.json
        formats/robot_fwk_log.json
        formats/rust_tracing_log.json
        formats/rust_tracing_text_log.json
        formats/simple_rs_log.json
        formats/snaplogic_log.json
        formats/spdlog_log.json
        formats/sssd_log.json
        formats/strace_log.json
        formats/syslog_log.json
        formats/s3_log.json
        formats/tcf_log.json
        formats/tcsh_history.json
        formats/unifi_log.json
        formats/uwsgi_log.json
        formats/vdsm_log.json
        formats/vmk_log.json
        formats/vmw_log.json
        formats/vmw_vc_svc_log.json
        formats/vmw_py_log.json
        formats/vpostgres_log.json
        formats/web_robot_log.json
        formats/windows_event_log.json
        formats/xmlrpc_log.json
        formats/xorg_log.json
        formats/zap_console_log.json
        formats/zellij_log.json
        formats/zookeeper_log.json
)

set(FORMAT_FILE_PATHS ${FORMAT_FILES})

list(TRANSFORM FORMAT_FILE_PATHS PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")

add_custom_command(
        OUTPUT default-formats.h default-formats.cc
        COMMAND bin2c -n lnav_format_json default-formats ${FORMAT_FILE_PATHS}
        DEPENDS bin2c ${FORMAT_FILES})
list(APPEND GEN_SRCS default-formats.h default-formats.cc)

set(PRQL_FILES
        prql/stats.prql
        prql/utils.prql)

set(PRQL_FILE_PATHS ${PRQL_FILES})

list(TRANSFORM PRQL_FILE_PATHS PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")

add_custom_command(
        OUTPUT prql-modules.h prql-modules.cc
        COMMAND bin2c -n lnav_prql_modules prql-modules ${PRQL_FILE_PATHS}
        DEPENDS bin2c ${PRQL_FILES})
list(APPEND GEN_SRCS prql-modules.h prql-modules.cc)

set(CONFIG_FILES
        root-config.json
        keymaps/de-keymap.json
        keymaps/default-keymap.json
        keymaps/fr-keymap.json
        keymaps/sv-keymap.json
        keymaps/uk-keymap.json
        keymaps/us-keymap.json
        themes/default-theme.json
        themes/dracula.json
        themes/eldar.json
        themes/grayscale.json
        themes/modus-operandi.json
        themes/monocai.json
        themes/night-owl.json
        themes/solarized-dark.json
        themes/solarized-light.json)

set(CONFIG_FILE_PATHS ${CONFIG_FILES})

list(TRANSFORM CONFIG_FILE_PATHS PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")

add_custom_command(
        OUTPUT default-config.h default-config.cc
        COMMAND bin2c -n lnav_config_json default-config ${CONFIG_FILE_PATHS}
        DEPENDS bin2c ${CONFIG_FILES})
list(APPEND GEN_SRCS default-config.h default-config.cc)

set(TERMINFO_FILES
        terminfos/ansi
        terminfos/cygwin
        terminfos/Eterm
        terminfos/Eterm-256color
        terminfos/screen
        terminfos/screen-16color
        terminfos/screen-256color
        terminfos/tmux
        terminfos/tmux-256color
        terminfos/xterm
        terminfos/xterm-256color
)

set(TERMINFO_FILE_PATHS ${TERMINFO_FILES})

list(TRANSFORM TERMINFO_FILE_PATHS PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")

add_custom_command(
        OUTPUT terminfo-files.h terminfo-files.cc
        COMMAND bin2c -n lnav_terminfo_files terminfo-files ${TERMINFO_FILE_PATHS}
        DEPENDS bin2c ${TERMINFO_FILES})
list(APPEND GEN_SRCS terminfo-files.h terminfo-files.cc)

set(STATIC_FILES
        static-files/apps/lnav/api-test/index.md
        static-files/apps/lnav/api-test/lnav-api-test.js
        static-files/index.md
        static-files/assets/css/main.css
        static-files/assets/js/lnav-client.js
        static-files/assets/js/lnav-markdown-magic.js
        static-files/assets/js/prism-lnav.js
)

set(STATIC_FILES_PATHS ${STATIC_FILES})

list(TRANSFORM STATIC_FILES_PATHS PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")

add_custom_command(
        OUTPUT static-files.h static-files.cc
        COMMAND bin2c -n lnav_static_files -p ${CMAKE_CURRENT_SOURCE_DIR}/static-files/ static-files ${STATIC_FILES_PATHS}
        DEPENDS bin2c ${STATIC_FILES})
list(APPEND GEN_SRCS static-files.h static-files.cc)

set(BUILTIN_LNAV_SCRIPTS
        scripts/dhclient-summary.lnav
        scripts/docker-url-handler.lnav
        scripts/find-msg.lnav
        scripts/find-chained-msg.lnav
        scripts/journald-url-handler.lnav
        scripts/k8s-url-handler.lnav
        scripts/lnav-breakpoint-handler.lnav
        scripts/lnav-copy-text.lnav
        scripts/lnav-link-callback.lnav
        scripts/lnav-moveto-breakpoint.lnav
        scripts/lnav-moveto-opid.lnav
        scripts/lnav-open-source.lnav
        scripts/lnav-pop-view.lnav
        scripts/lnav-src-loc-handler.lnav
        scripts/lnav-stack-frame-handler.lnav
        scripts/lnav-write-external-access-info-to.lnav
        scripts/partition-by-boot.lnav
        scripts/pg-annotate-errors.lnav
        scripts/piper-url-handler.lnav
        scripts/rename-stdin.lnav
        scripts/report-access-log.lnav
        scripts/search-for.lnav
        scripts/strace-url-handler.lnav
        scripts/zk-set-ops.lnav
)

set(BUILTIN_LNAV_SCRIPT_PATHS ${BUILTIN_LNAV_SCRIPTS})

list(TRANSFORM BUILTIN_LNAV_SCRIPT_PATHS PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")

add_custom_command(
        OUTPUT builtin-scripts.h builtin-scripts.cc
        COMMAND bin2c -n lnav_scripts builtin-scripts ${BUILTIN_LNAV_SCRIPT_PATHS}
        DEPENDS bin2c ${BUILTIN_LNAV_SCRIPTS})
list(APPEND GEN_SRCS builtin-scripts.h builtin-scripts.cc)

set(BUILTIN_SH_SCRIPTS
        scripts/dump-pid.sh
        scripts/otel_collector_log-converter.sh
        scripts/pcap_log-converter.sh
        scripts/zookeeper.sql
)

set(BUILTIN_SH_SCRIPT_PATHS ${BUILTIN_SH_SCRIPTS})

list(TRANSFORM BUILTIN_SH_SCRIPT_PATHS PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")

add_custom_command(
        OUTPUT builtin-sh-scripts.h builtin-sh-scripts.cc
        COMMAND bin2c -n lnav_sh_scripts builtin-sh-scripts ${BUILTIN_SH_SCRIPT_PATHS}
        DEPENDS bin2c ${BUILTIN_SH_SCRIPTS})
list(APPEND GEN_SRCS builtin-sh-scripts.h builtin-sh-scripts.cc)

add_library(
        cppfmt STATIC
        fmtlib/format.cc
        fmtlib/os.cc
        fmtlib/fmt/args.h
        fmtlib/fmt/base.h
        fmtlib/fmt/chrono.h
        fmtlib/fmt/color.h
        fmtlib/fmt/compile.h
        fmtlib/fmt/core.h
        fmtlib/fmt/format-inl.h
        fmtlib/fmt/format.h
        fmtlib/fmt/os.h
        fmtlib/fmt/ostream.h
        fmtlib/fmt/printf.h
        fmtlib/fmt/ranges.h
        fmtlib/fmt/std.h
        fmtlib/fmt/xchar.h
)
target_include_directories(cppfmt PUBLIC fmtlib)

add_library(
        datepp STATIC
        third-party/date/src/tz.cpp
)
target_include_directories(datepp PUBLIC third-party/date/include)
if (NOT WIN32)
    # Use the system's zone info, like the configure script does.  Otherwise,
    # the library downloads its own copy to ~/Downloads when lnav starts.
    target_compile_definitions(datepp PUBLIC USE_OS_TZDB=1)
endif ()
target_link_libraries(datepp ${lnav_LIBS})

add_library(
        cppscnlib STATIC
        third-party/scnlib/src/scn/impl.cpp
        third-party/scnlib/src/scn/impl.h

        third-party/scnlib/include/scn/fwd.h
        third-party/scnlib/include/scn/ranges.h
        third-party/scnlib/include/scn/xchar.h
        third-party/scnlib/include/scn/chrono.h
        third-party/scnlib/include/scn/regex.h
        third-party/scnlib/include/scn/istream.h
        third-party/scnlib/include/scn/scan.h
)
target_include_directories(
        cppscnlib PRIVATE
        third-party/scnlib/src
        third-party/scnlib/src/deps/fast_float/single_include)
target_include_directories(
        cppscnlib PUBLIC
        third-party/scnlib/include
        third-party/scnlib/src/deps
)

add_library(
        base64 STATIC
        third-party/base64/lib/lib.c
        third-party/base64/lib/arch/generic/codec.c
        third-party/base64/lib/tables/tables.c
)
target_include_directories(base64 PRIVATE third-party/base64/lib)
target_include_directories(base64 PUBLIC third-party/base64/include)

add_library(
        lnavnotcurses STATIC
        third-party/notcurses/src/compat/compat.c
        third-party/notcurses/src/lib/automaton.c
        third-party/notcurses/src/lib/blit.c
        third-party/notcurses/src/lib/capabilities.c
        third-party/notcurses/src/lib/debug.c
        third-party/notcurses/src/lib/direct.c
        third-party/notcurses/src/lib/fade.c
        third-party/notcurses/src/lib/fd.c
        third-party/notcurses/src/lib/fill.c
        third-party/notcurses/src/lib/gpm.c
        third-party/notcurses/src/lib/in.c
        third-party/notcurses/src/lib/kitty.c
        third-party/notcurses/src/lib/layout.c
        third-party/notcurses/src/lib/linux.c
        third-party/notcurses/src/lib/menu.c
        third-party/notcurses/src/lib/metric.c
        third-party/notcurses/src/lib/mice.c
        third-party/notcurses/src/lib/notcurses.c
        third-party/notcurses/src/lib/plot.c
        third-party/notcurses/src/lib/progbar.c
        third-party/notcurses/src/lib/reader.c
        third-party/notcurses/src/lib/reel.c
        third-party/notcurses/src/lib/render.c
        third-party/notcurses/src/lib/selector.c
        third-party/notcurses/src/lib/sixel.c
        third-party/notcurses/src/lib/sprite.c
        third-party/notcurses/src/lib/stats.c
        third-party/notcurses/src/lib/tabbed.c
        third-party/notcurses/src/lib/termdesc.c
        third-party/notcurses/src/lib/terminfo.c
        third-party/notcurses/src/lib/tree.c
        third-party/notcurses/src/lib/unixsig.c
        third-party/notcurses/src/lib/util.c
        third-party/notcurses/src/lib/visual.c
        third-party/notcurses/src/lib/windows.c
)
target_include_directories(lnavnotcurses PRIVATE
        third-party/notcurses/src/lib
        third-party/notcurses/src/
        ${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/include
)
target_include_directories(lnavnotcurses PUBLIC third-party/notcurses/include)

add_library(
        spookyhash STATIC
        spookyhash/SpookyV2.cpp
)

add_library(lnavfileio STATIC
        grep_proc.hh
        line_buffer.hh
        log_level.hh
        piper.header.hh
        pollable.hh
        shared_buffer.hh

        grep_proc.cc
        hasher.cc
        line_buffer.cc
        log_level.cc
        log_level_re.cc
        piper.header.cc
        pollable.cc
        shared_buffer.cc
)
target_include_directories(lnavfileio PRIVATE . ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(lnavfileio cppfmt spookyhash pcrepp base BZip2::BZip2 ZLIB::ZLIB yajlpp)

add_library(
        diag STATIC
        ${GEN_SRCS}
        config.h.in
        all_logs_vtab.cc
        apps.cc
        archive_manager.cc
        attr_line.html.cc
        attr_line.ansi.cc
        attr_line.render.cc
        document.sections.cc
        bin2c.hh
        bin2c_rt.cc
        bookmarks.cc
        bottom_status_source.cc
        breadcrumb.cc
        breadcrumb_curses.cc
        cmd.parser.cc
        cmds.bookmarks.cc
        cmds.breakpoints.cc
        cmds.display.cc
        cmds.filtering.cc
        cmds.io.cc
        cmds.metadata.cc
        cmds.scripting.cc
        cmds.search.cc
        collation-functions.cc
        column_namer.cc
        command_executor.cc
        compact_status_source.cc
        crashd.client.cc
        curl_looper.cc
        db_status_source.cc
        db_sub_source.cc
        dump_internals.cc
        elem_to_json.cc
        environ_vtab.cc
        ext.access.cc
        ext.longpoll.cc
        extension-functions.cc
        external_editor.cc
        external_opener.cc
        field_overlay_source.cc
        file_collection.cc
        file_converter_manager.cc
        file_format.cc
        file_options.cc
        files_sub_source.cc
        filter_observer.cc
        filter_status_source.cc
        filter_sub_source.cc
        fs-extension-functions.cc
        fstat_vtab.cc
        help_text.cc
        help_text_formatter.cc
        highlighter.cc
        hist_source.cc
        hotkeys.cc
        input_dispatcher.cc
        json-extension-functions.cc
        listview_curses.cc
        lnav.events.cc
        lnav.exec-phase.cc
        lnav.indexing.cc
        file_split.cc
        lnav.management_cli.cc
        lnav.prompt.cc
        lnav.script.parser.cc
        cmds.std.cc
        lnav_config.cc
        lnav_util.cc
        log.annotate.cc
        log.watch.cc
        log_accel.cc
        log_actions.cc
        log_data_helper.cc
        log_data_table.cc
        log_format.cc
        log_format_loader.cc
        log_search_table.cc
        log_stmt_vtab.cc
        statement_filter.cc
        logfile.cc
        logfile_sub_source.cc
        stack_trace_re.cc
        logline_window.cc
        md2attr_line.cc
        metric_cache.cc
        metric_names.cc
        md4cpp.cc
        msg.text.cc
        network-extension-functions.cc
        data_scanner.cc
        data_scanner_re.cc
        data_parser.cc
        file_converter_manager.cc
        piper.looper.cc
        piper.match.cc
        plain_text_source.cc
        pretty_printer.cc
        preview_status_source.cc
        progress_source.cc
        pugixml/pugixml.cpp
        readline_callbacks.cc
        readline_highlighters.cc
        readline_possibilities.cc
        regexp_vtab.cc
        regex101.client.cc
        regex101.import.cc
        session.export.cc
        session_data.cc
        sequence_matcher.cc
        shlex.cc
        sqlite-extension-func.cc
        src_ref.cc
        static_file_vtab.cc
        statusview_curses.cc
        string-extension-functions.cc
        sysclip.cc
        spectro_impls.cc
        spectro_source.cc
        sql.formatter.cc
        sql_commands.cc
        sql_util.cc
        sqlitepp.cc
        state-extension-functions.cc
        styling.cc
        term_extra.cc
        text_anonymizer.cc
        text_format.cc
        text_overlay_menu.cc
        textinput_curses.cc
        textinput.history.cc
        textfile_highlighters.cc
        textfile_sub_source.cc
        textview_curses.cc
        timeline_source.cc
        top_status_source.cc
        time-extension-functions.cc
        timer.cc
        unique_path.cc
        unique_path.hh
        view_curses.cc
        view_helpers.cc
        views_vtab.cc
        vtab_module.cc
        log_vtab_impl.cc
        xml_util.cc
        xpath_vtab.cc
        xterm_mouse.cc
        yaml-extension-functions.cc
        third-party/md4c/entity.c
        third-party/md4c/md4c.c
        third-party/md4c/md4c-html.c
        third-party/sqlite/ext/series.c
        third-party/sqlite/ext/dbdump.c

        all_ids_vtabs.hh
        all_logs_vtab.hh
        apps.cfg.hh
        apps.hh
        archive_manager.hh
        attr_line.html.hh
        attr_line.ansi.hh
        attr_line.render.hh
        archive_manager.cfg.hh
        document.sections.hh
        big_array.hh
        bookmarks.hh
        bookmarks.json.hh
        bottom_status_source.hh
        bound_tags.hh
        breadcrumb.hh
        breadcrumb_curses.hh
        byte_array.hh
        cmd.parser.cc
        command_executor.hh
        column_namer.hh
        compact_status_source.hh
        crashd.client.hh
        curl_looper.hh
        db_status_source.hh
        db_sub_source.cfg.hh
        doc_status_source.hh
        dump_internals.hh
        elem_to_json.hh
        ext.access.hh
        ext.longpoll.hh
        external_editor.hh
        external_editor.cfg.hh
        external_opener.hh
        external_opener.cfg.hh
        field_overlay_source.hh
        file_collection.hh
        file_converter_manager.hh
        file_format.hh
        file_options.hh
        files_sub_source.hh
        filter_observer.hh
        filter_status_source.hh
        filter_sub_source.hh
        format.scripts.hh
        fstat_vtab.hh
        grep_highlighter.hh
        hasher.hh
        help_text.hh
        help_text_formatter.hh
        highlighter.hh
        hotkeys.hh
        input_dispatcher.hh
        lnav.events.hh
        lnav.exec-phase.hh
        lnav.indexing.hh
        file_split.hh
        lnav.management_cli.hh
        lnav.prompt.hh
        lnav.script.parser.hh
        lnav_config.hh
        lnav_config_fwd.hh
        lnav_util.hh
        log.annotate.hh
        log.annotate.cfg.hh
        log.watch.hh
        log_actions.hh
        log_data_helper.hh
        log_data_table.hh
        log_format.hh
        log_format_ext.hh
        log_format_fwd.hh
        log_format_impls.cc
        log_gutter_source.hh
        log_search_table.hh
        log_search_table_fwd.hh
        log_stmt_vtab.hh
        statement_filter.hh
        logfile_sub_source.cfg.hh
        logfile.hh
        logfile_fwd.hh
        logline_window.hh
        md2attr_line.hh
        metric_cache.hh
        metric_names.hh
        md4cpp.hh
        msg.text.hh
        file_converter_manager.hh
        piper.looper.cfg.hh
        piper.looper.hh
        piper.match.hh
        plain_text_source.hh
        pretty_printer.hh
        preview_status_source.hh
        progress_source.hh
        pugixml/pugiconfig.hpp
        pugixml/pugixml.hpp
        readline_callbacks.hh
        lnav.commands.hh
        readline_possibilities.hh
        regex101.client.hh
        regex101.import.hh
        regexp_vtab.hh
        styling.hh
        ring_span.hh
        safe/accessmode.h
        safe/defaulttypes.h
        safe/mutableref.h
        safe/safe.h
        session.export.hh
        sequence_sink.hh
        shlex.hh
        spectro_impls.hh
        spectro_source.hh
        sqlitepp.hh
        sql.formatter.hh
        sql_execute.hh
        sql_help.hh
        sql_util.hh
        src_ref.hh
        static_file_vtab.hh
        strong_int.hh
        sysclip.hh
        sysclip.cfg.hh
        term_extra.hh
        termios_guard.hh
        text_anonymizer.hh
        text_format.hh
        text_overlay_menu.hh
        textinput_curses.hh
        textinput.history.hh
        textfile_highlighters.hh
        textfile_sub_source.hh
        textfile_sub_source.cfg.hh
        textview_curses.hh
        textview_curses_fwd.hh
        time_T.hh
        timeline_source.hh
        timeline_status_source.hh
        timer.hh
        top_status_source.hh
        url_handler.cfg.hh
        url_loader.hh
        view_helpers.hh
        view_helpers.crumbs.hh
        view_helpers.examples.hh
        view_helpers.hist.hh
        views_vtab.hh
        vis_line.hh
        vtab_module.hh
        vtab_module_json.hh
        xml_util.hh
        xpath_vtab.hh
        mapbox/recursive_wrapper.hpp
        mapbox/variant.hpp
        mapbox/variant_io.hpp
        mapbox/variant_visitor.hpp
        ww898/cp_utf8.hpp

        third-party/ArenaAlloc/arenaalloc.h
        third-party/ArenaAlloc/arenaallocimpl.h

        third-party/CLI/StringTools.hpp
        third-party/CLI/App.hpp
        third-party/CLI/Macros.hpp
        third-party/CLI/Option.hpp
        third-party/CLI/Config.hpp
        third-party/CLI/CLI.hpp
        third-party/CLI/Formatter.hpp
        third-party/CLI/Error.hpp
        third-party/CLI/Version.hpp
        third-party/CLI/Timer.hpp
        third-party/CLI/FormatterFwd.hpp
        third-party/CLI/Validators.hpp
        third-party/CLI/Split.hpp
        third-party/CLI/TypeTools.hpp
        third-party/CLI/ConfigFwd.hpp

        third-party/date/include/date/tz_private.h
        third-party/date/include/date/ios.h
        third-party/date/include/date/ptz.h
        third-party/date/include/date/solar_hijri.h
        third-party/date/include/date/date.h
        third-party/date/include/date/julian.h
        third-party/date/include/date/chrono_io.h
        third-party/date/include/date/iso_week.h
        third-party/date/include/date/tz.h
        third-party/date/include/date/islamic.h

        third-party/cpp-HyperLogLog/include/hyperloglog.hpp

        third-party/digestible/include/digestible/digestible.h

        third-party/glob-cpp/glob.h

        third-party/intervaltree/IntervalTree.h

        third-party/md4c/entity.h
        third-party/md4c/md4c.h
        third-party/md4c/md4c-html.h

        third-party/robin_hood/robin_hood.h

        third-party/lnav-rs-ext/lnav_rs_ext.cxx.hh
        third-party/lnav-rs-ext/lnav_rs_ext.cxx.cc

        third-party/tlx/die/core.hpp
        third-party/tlx/container/btree.hpp
        third-party/tlx/container/btree_map.hpp
        third-party/tlx/container/btree_multimap.hpp
        third-party/tlx/container/btree_multiset.hpp
        third-party/tlx/container/btree_set.hpp

        third-party/hat-trie/include/tsl/htrie_set.h
        third-party/hat-trie/include/tsl/htrie_hash.h
        third-party/hat-trie/include/tsl/htrie_map.h
        third-party/hat-trie/include/tsl/array-hash/array_map.h
        third-party/hat-trie/include/tsl/array-hash/array_hash.h
        third-party/hat-trie/include/tsl/array-hash/array_growth_policy.h
        third-party/hat-trie/include/tsl/array-hash/array_set.h
)

set(lnav_SRCS lnav.cc file_vtab.cc all_ids_vtabs.cc breakpoint_vtab.cc help_vtab.cc log_stmt_stats.cc metrics_vtab.cc)

target_include_directories(diag PUBLIC . fmtlib ${CMAKE_CURRENT_BINARY_DIR}
        third-party
        third-party/base64/include
        third-party/cpp-HyperLogLog/include
        third-party/date/include
        third-party/digestible/include
        third-party/lnav-rs-ext
        third-party/rapidyaml
        third-party/hat-trie/include
        ${CURSES_INCLUDE_DIRS}
)
target_compile_options(diag PRIVATE ${CURSES_CFLAGS})

file(GLOB LNAV_RS_EXT_SOURCES CONFIGURE_DEPENDS
        ${CMAKE_CURRENT_SOURCE_DIR}/third-party/lnav-rs-ext/src/*.rs)
add_custom_command(
        OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/target/release/liblnav_rs_ext.a
        COMMAND env CARGO_TARGET_DIR=target cargo build --manifest-path ${CMAKE_CURRENT_SOURCE_DIR}/third-party/lnav-rs-ext/Cargo.toml --package lnav-rs-ext --release
        DEPENDS
                third-party/lnav-rs-ext/Cargo.toml
                third-party/lnav-rs-ext/Cargo.lock
                ${LNAV_RS_EXT_SOURCES}
)
add_custom_target(
        lnav_rs_ext
        DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/target/release/liblnav_rs_ext.a
)
add_dependencies(diag lnav_rs_ext)

target_link_libraries(
        diag
        base
        datepp
        lnavdt
        lnavfileio
        lnavnotcurses
        pcrepp
        tailerservice
        tailerpp
        tailercommon
        logfmt
        yajlpp
        cppfmt
        base64
        spookyhash
        ${lnav_LIBS}
        ${CMAKE_CURRENT_BINARY_DIR}/target/release/liblnav_rs_ext.a
)
target_compile_definitions(diag PRIVATE SQLITE_OMIT_LOAD_EXTENSION)

check_library_exists(util openpty "" HAVE_LIBUTIL)

if (HAVE_LIBUTIL)
    target_link_libraries(diag util)
endif ()

add_executable(lnav ${lnav_SRCS})
target_link_libraries(lnav diag)

install(TARGETS lnav DESTINATION bin)
