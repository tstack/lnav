
include $(top_srcdir)/aminclude_static.am

CXXFLAGS =

SUBDIRS = \
    fmtlib \
    third-party/base64/lib \
    third-party/date/src \
    third-party/notcurses/src/lib \
    third-party/scnlib/src \
    pcrepp \
    base \
    tailer \
    pugixml \
    yajl \
    yajlpp \
    formats/logfmt \
    .

bin_PROGRAMS = lnav

noinst_PROGRAMS = lnav-test

noinst_LIBRARIES = libdiag.a libdatascanner.a

PTIME_V = $(PTIME_V_@AM_V@)
PTIME_V_ = $(PTIME_V_@AM_DEFAULT_V@)
PTIME_V_0 = @echo "  TIMEFMT " $@;

BIN2C_V = $(BIN2C_V_@AM_V@)
BIN2C_V_ = $(BIN2C_V_@AM_DEFAULT_V@)
BIN2C_V_0 = @echo "  BIN2C   " $@;

RE2C_V = $(RE2C_V_@AM_V@)
RE2C_V_ = $(RE2C_V_@AM_DEFAULT_V@)
RE2C_V_0 = @echo "  RE2C   " $@;

BIN2C_PATH = ../tools/bin2c$(BUILD_EXEEXT)

include formats/formats.am

default-formats.cc: $(BIN2C_PATH) $(FORMAT_FILES)
	$(BIN2C_V)$(BIN2C_PATH) -n lnav_format_json default-formats $(FORMAT_FILES)

include keymaps/keymaps.am
include prql/prql.am
include terminfos/terminfos.am
include themes/themes.am

CONFIG_FILES = \
    $(srcdir)/root-config.json \
    $(KEYMAP_FILES) \
    $(THEME_FILES) \
    $()

default-config.cc: $(BIN2C_PATH) $(CONFIG_FILES)
	$(BIN2C_V)$(BIN2C_PATH) -n lnav_config_json default-config $(CONFIG_FILES)

prql-modules.cc: $(BIN2C_PATH) $(PRQL_FILES)
	$(BIN2C_V)$(BIN2C_PATH) -n lnav_prql_modules prql-modules $(PRQL_FILES)

terminfo-files.cc: $(BIN2C_PATH) $(TERMINFO_FILES)
	$(BIN2C_V)$(BIN2C_PATH) -n lnav_terminfo_files terminfo-files $(TERMINFO_FILES)

include scripts/scripts.am

include static-files/static-files.am

builtin-scripts.cc: $(BIN2C_PATH) $(BUILTIN_LNAVSCRIPTS)
	$(BIN2C_V)$(BIN2C_PATH) -n lnav_scripts builtin-scripts $(BUILTIN_LNAVSCRIPTS)

builtin-sh-scripts.cc: $(BIN2C_PATH) $(BUILTIN_SHSCRIPTS)
	$(BIN2C_V)$(BIN2C_PATH) -n lnav_sh_scripts builtin-sh-scripts $(BUILTIN_SHSCRIPTS)

static-files.cc: $(BIN2C_PATH) $(STATIC_FILES)
	$(BIN2C_V)$(BIN2C_PATH) -n lnav_static_files -p $(srcdir)/static-files/ static-files $(STATIC_FILES)

%-sh.cc: $(srcdir)/%.sh $(BIN2C_PATH)
	$(BIN2C_V)$(BIN2C_PATH) $(*)-sh $<

%-txt.cc: $(srcdir)/%.txt $(BIN2C_PATH)
	$(BIN2C_V)$(BIN2C_PATH) $(*)-txt $<

%-md.cc: %.md $(BIN2C_PATH)
	$(BIN2C_V)$(BIN2C_PATH) $(*)-md $<

%-sql.cc: $(srcdir)/%.sql $(BIN2C_PATH)
	$(BIN2C_V)$(BIN2C_PATH) $(*)-sql $<

%-prql.cc: $(srcdir)/%.prql $(BIN2C_PATH)
	$(BIN2C_V)$(BIN2C_PATH) $(*)-prql $<

%-lnav.cc: $(srcdir)/%.lnav $(BIN2C_PATH)
	$(BIN2C_V)$(BIN2C_PATH) $(*)-lnav $<

%-json.cc: $(srcdir)/%.json $(BIN2C_PATH)
	$(BIN2C_V)$(BIN2C_PATH) $(*)-json $<

%.o: $(srcdir)/%.rc
	$(WINDRES) $< -O COFF -o $@

include time_formats.am

time_fmts.cc: ptimec$(BUILD_EXEEXT) time_formats.am
	$(PTIME_V)./ptimec$(BUILD_EXEEXT) $(TIME_FORMATS) > $@

if HAVE_RE2C
%.cc: %.re
	$(RE2C_V)$(RE2C_CMD) --bit-vectors -W -8 $(if $(filter stack_trace_re,$*),-Wno-nondeterministic-tags) -c -o $@ $<
	$(REC2_V)test $@ -ef $(srcdir)/$*.cc || cp $@ $(srcdir)/$*.cc
endif

LNAV_BUILT_FILES = \
    animals-json.cc \
    ansi-palette-json.cc \
    builtin-scripts.cc \
    builtin-sh-scripts.cc \
    static-files.cc \
    css-color-names-json.cc \
    default-config.cc \
    default-formats.cc \
    diseases-json.cc \
    emojis-json.cc \
    words-json.cc \
    help-md.cc \
    init-sql.cc \
    prql-modules.cc \
    terminfo-files.cc \
    time_fmts.cc \
    xml-entities-json.cc \
    xterm-palette-json.cc

BUILT_SOURCES = $(LNAV_BUILT_FILES)

AM_LIBS = $(CODE_COVERAGE_LIBS)
AM_CFLAGS = $(CODE_COVERAGE_CFLAGS)
AM_CXXFLAGS = $(CODE_COVERAGE_CXXFLAGS) $(USER_CXXFLAGS)

if HAVE_CARGO
RUST_DEPS_CPPFLAGS = -DHAVE_RUST_DEPS=1
PRQLC_DIR = third-party/lnav-rs-ext/target
RUST_DEPS_LIBS = $(PRQLC_DIR)/release/liblnav_rs_ext.a
RUST_DEPS_TRIGGER = $(PRQLC_DIR)/release/liblnav_rs_ext.a.dep
# Override on the make command line with an absolute path to share cargo's
# build cache between build trees (e.g. the regular build and distcheck).
RUST_TARGET_DIR = $(PRQLC_DIR)

if HAVE_CXXBRIDGE
$(srcdir)/third-party/lnav-rs-ext/lnav_rs_ext.cxx.hh: $(srcdir)/third-party/lnav-rs-ext/src/lib.rs
	(cd $(srcdir)/third-party/lnav-rs-ext/ && $(CXXBRIDGE) --header src/lib.rs) > $@

$(srcdir)/third-party/lnav-rs-ext/lnav_rs_ext.cxx.cc: $(srcdir)/third-party/lnav-rs-ext/src/lib.rs
	(cd $(srcdir)/third-party/lnav-rs-ext/ && $(CXXBRIDGE) src/lib.rs) > $@
endif

$(RUST_DEPS_LIBS): $(srcdir)/third-party/lnav-rs-ext/src/lib.rs \
  $(srcdir)/third-party/lnav-rs-ext/src/arena.rs \
  $(srcdir)/third-party/lnav-rs-ext/src/ext_access.rs $(srcdir)/third-party/lnav-rs-ext/Cargo.lock \
  $(srcdir)/third-party/lnav-rs-ext/src/ext_access.rs $(srcdir)/third-party/lnav-rs-ext/Cargo.toml
	mkdir -p $(PRQLC_DIR)
	env CARGO_TARGET_DIR=$(RUST_TARGET_DIR) $(CARGO_CMD) build --manifest-path \
	    $(srcdir)/third-party/lnav-rs-ext/Cargo.toml --package lnav-rs-ext --release
	if test "$(RUST_TARGET_DIR)" != "$(PRQLC_DIR)"; then \
	    mkdir -p $(PRQLC_DIR)/release; \
	    cp $(RUST_TARGET_DIR)/release/liblnav_rs_ext.a $(RUST_DEPS_LIBS); \
	fi
	touch $(RUST_DEPS_LIBS)

RUST_CPP = \
    third-party/lnav-rs-ext/lnav_rs_ext.cxx.cc

else
RUST_DEPS =
RUST_DEPS_CPPFLAGS =
RUST_DEPS_LIBS =
RUST_CPP =
endif

AM_LDFLAGS = \
	$(STATIC_LDFLAGS) \
	$(LIBARCHIVE_LDFLAGS) \
	$(SQLITE3_LDFLAGS) \
	$(PCRE_LDFLAGS)

AM_CPPFLAGS = \
	-DSYSCONFDIR='"$(sysconfdir)"' \
	-DSQLITE_OMIT_LOAD_EXTENSION \
	-I$(srcdir)/fmtlib \
	-I$(srcdir)/third-party \
	-I$(srcdir)/third-party/base64/include \
	-I$(srcdir)/third-party/cpp-HyperLogLog/include \
	-I$(srcdir)/third-party/date/include \
	-I$(srcdir)/third-party/digestible/include \
	-I$(srcdir)/third-party/parallel_hashmap \
	-I$(srcdir)/third-party/notcurses/include \
	-I$(srcdir)/third-party/lnav-rs-ext \
	-I$(srcdir)/third-party/rapidyaml \
	-I$(srcdir)/third-party/hat-trie/include \
	-I$(srcdir)/third-party/type_safe/include \
	-I$(srcdir)/third-party/debug_assert \
	-I$(top_srcdir)/src/third-party/scnlib/include \
	-I$(top_srcdir)/src/third-party/scnlib/src/deps \
	-Wall \
	$(CODE_COVERAGE_CPPFLAGS) \
	$(LIBARCHIVE_CFLAGS) \
	$(SQLITE3_CFLAGS) \
	$(PCRE_CFLAGS) \
	$(LIBCURL_CPPFLAGS) \
	$(RUST_DEPS_CPPFLAGS)

LDADD = \
	libdiag.a \
	libdatascanner.a \
	base/libbase.a \
	formats/logfmt/liblogfmt.a \
	fmtlib/libcppfmt.a \
	third-party/date/src/libdatepp.a \
	third-party/scnlib/src/libscnlib.a \
	pcrepp/libpcrepp.a \
	pugixml/libpugixml.a \
	tailer/libtailerservice.a \
	tailer/libtailercommon.a \
	tailer/libtailerpp.a \
	yajl/libyajl.a \
	yajlpp/libyajlpp.a \
	third-party/base64/lib/libbase64.a \
	third-party/notcurses/src/lib/liblnavnotcurses.a \
    $(RUST_DEPS_LIBS) \
	$(SQLITE3_LIBS) \
	$(LIBARCHIVE_LIBS) \
	$(LIBCURL) \
	-lunistring

# emojis.json is from https://gist.github.com/oliveratgithub/0bf11a9aff0d6da7b46f1490f86a71eb/
# xml-entities.json is from https://html.spec.whatwg.org/entities.json
# css-color-names.json is from https://github.com/bahamas10/css-color-names/blob/master/css-color-names.json

dist_noinst_DATA = \
	animals.json \
	ansi-palette.json \
	css-color-names.json \
	diseases.json \
	emojis.json \
	$(BUILTIN_LNAVSCRIPTS) \
	$(BUILTIN_SHSCRIPTS) \
	$(CONFIG_FILES) \
	$(FORMAT_FILES) \
	$(PRQL_FILES) \
	$(STATIC_FILES) \
	$(TERMINFO_FILES) \
	words.json \
	xml-entities.json \
	xterm-palette.json

noinst_HEADERS = \
    third-party/md4c/entity.h \
    third-party/md4c/md4c.h \
    third-party/md4c/md4c-html.h \
    third-party/lnav-rs-ext/lnav_ffi.hh \
    third-party/lnav-rs-ext/lnav_rs_ext.h \
    third-party/lnav-rs-ext/lnav_rs_ext.hpp \
    third-party/lnav-rs-ext/lnav_rs_ext.cxx.hh \
    third-party/lnav-rs-ext/rust/cxx.h \
    third-party/rapidyaml/ryml_all.hpp \
	all_ids_vtabs.hh \
	log_stmt_stats.hh \
	all_logs_vtab.hh \
	apps.cfg.hh \
	apps.hh \
	archive_manager.hh \
	attr_line.html.hh \
	attr_line.ansi.hh \
	attr_line.render.hh \
	archive_manager.cfg.hh \
	big_array.hh \
	bin2c.hh \
	bookmarks.hh \
	bookmarks.json.hh \
	bottom_status_source.hh \
	bound_tags.hh \
	breadcrumb.hh \
	breadcrumb_curses.hh \
	byte_array.hh \
	cmd.parser.hh \
	column_namer.hh \
	command_executor.hh \
	compact_status_source.hh \
	crashd.client.hh \
	curl_looper.hh \
	data_scanner.hh \
	data_scanner_re.re \
	data_parser.hh \
	db_status_source.hh \
	db_sub_source.hh \
	db_sub_source.cfg.hh \
	doc_status_source.hh \
	document.sections.hh \
	dump_internals.hh \
	elem_to_json.hh \
	environ_vtab.hh \
	ext.access.hh \
	ext.longpoll.hh \
	external_editor.hh \
	external_editor.cfg.hh \
	external_opener.hh \
	external_opener.cfg.hh \
	field_overlay_source.hh \
	file_collection.hh \
	file_converter_manager.hh \
	file_format.hh \
	file_options.hh \
	file_vtab.cfg.hh \
	files_sub_source.hh \
	filter_observer.hh \
	filter_status_source.hh \
	filter_sub_source.hh \
	format.scripts.hh \
	fstat_vtab.hh \
	grep_highlighter.hh \
	grep_proc.hh \
	hasher.hh \
	help.md \
	help_text.hh \
	help_text_formatter.hh \
	highlighter.hh \
	hist_source.hh \
	hist_source_T.hh \
	hotkeys.hh \
	init.sql \
	input_dispatcher.hh \
	line_buffer.hh \
	listview_curses.hh \
	lnav.hh \
	lnav.events.hh \
	lnav.exec-phase.hh \
	lnav.indexing.hh \
	file_split.hh \
	lnav.management_cli.hh \
    lnav.prompt.hh \
    lnav.script.parser.hh \
	cmds.hh \
	lnav_config.hh \
	lnav_config_fwd.hh \
	lnav_util.hh \
	log.annotate.hh \
	log.annotate.cfg.hh \
	log.watch.hh \
	log_accel.hh \
	log_actions.hh \
    log_data_helper.hh \
    log_data_table.hh \
	log_format.hh \
	log_format_ext.hh \
	log_format_fwd.hh \
	log_format_loader.hh \
	log_gutter_source.hh \
	log_level.hh \
	log_level_re.re \
	log_search_table.hh \
	log_search_table_fwd.hh \
	log_stmt_vtab.hh \
	stack_trace.hh \
	stack_trace_re.re \
	statement_filter.hh \
	logfile.hh \
	logfile.cfg.hh \
	logfile_fwd.hh \
	logfile_sub_source.hh \
	logfile_sub_source.cfg.hh \
	logline_window.hh \
	mapbox/recursive_wrapper.hpp \
	mapbox/variant.hpp \
	mapbox/variant_io.hpp \
	mapbox/variant_visitor.hpp \
	md2attr_line.hh \
	metric_cache.hh \
	metric_names.hh \
	md4cpp.hh \
	msg.text.hh \
	piper.header.hh \
	piper.looper.hh \
	piper.looper.cfg.hh \
	piper.match.hh \
	plain_text_source.hh \
	pollable.hh \
	pretty_printer.hh \
	preview_status_source.hh \
	progress_source.hh \
	ptimec.hh \
	ptimec_spec.hh \
	readline_callbacks.hh \
	lnav.commands.hh \
	readline_highlighters.hh \
	readline_possibilities.hh \
	regex101.client.hh \
	regex101.import.hh \
	regexp_vtab.hh \
	ring_span.hh \
	safe/accessmode.h \
	safe/defaulttypes.h \
	safe/mutableref.h \
	safe/safe.h \
	service_tags.hh \
	session.export.hh \
	session_data.hh \
	shared_buffer.hh \
	shlex.hh \
	spectro_impls.hh \
	spectro_source.hh \
	sqlitepp.hh \
	sqlitepp.client.hh \
	sql.formatter.hh \
	sql_execute.hh \
	sql_help.hh \
	sql_util.hh \
	sqlite-extension-func.hh \
	src_ref.hh \
	static_file_vtab.hh \
	styling.hh \
	statusview_curses.hh \
	strong_int.hh \
	sysclip.hh \
	sysclip.cfg.hh \
	termios_guard.hh \
	term_extra.hh \
	text_anonymizer.hh \
	text_format.hh \
	text_overlay_menu.hh \
	textinput_curses.hh \
	textinput.history.hh \
	textfile_highlighters.hh \
	textfile_sub_source.hh \
	textfile_sub_source.cfg.hh \
	textview_curses.hh \
	textview_curses_fwd.hh \
	time_T.hh \
	timeline_source.hh \
	timeline_status_source.hh \
	timer.hh \
	top_status_source.hh \
	top_status_source.cfg.hh \
	unique_path.hh \
	url_handler.cfg.hh \
	url_loader.hh \
	view_curses.hh \
	view_helpers.hh \
	view_helpers.crumbs.hh \
	view_helpers.examples.hh \
	view_helpers.hist.hh \
	views_vtab.hh \
	vis_line.hh \
	vtab_module.hh \
	vtab_module_json.hh \
	log_vtab_impl.hh \
	log_format_impls.cc \
	xml_util.hh \
	xpath_vtab.hh \
	xterm_mouse.hh \
	spookyhash/SpookyV2.h \
    ww898/cp_utf8.hpp

nodist_libdiag_a_SOURCES = \
	$(LNAV_BUILT_FILES)

THIRD_PARTY_SRCS = \
    third-party/ArenaAlloc/arenaalloc.h \
    third-party/ArenaAlloc/arenaallocimpl.h \
    third-party/ArenaAlloc/recyclealloc.h \
    third-party/backward-cpp/backward.hpp \
    third-party/CLI/StringTools.hpp \
    third-party/CLI/App.hpp \
    third-party/CLI/Macros.hpp \
    third-party/CLI/Option.hpp \
    third-party/CLI/Config.hpp \
    third-party/CLI/CLI.hpp \
    third-party/CLI/Formatter.hpp \
    third-party/CLI/Error.hpp \
    third-party/CLI/Version.hpp \
    third-party/CLI/Timer.hpp \
    third-party/CLI/FormatterFwd.hpp \
    third-party/CLI/Validators.hpp \
    third-party/CLI/Split.hpp \
    third-party/CLI/TypeTools.hpp \
    third-party/CLI/ConfigFwd.hpp \
    third-party/cpp-HyperLogLog/include/hyperloglog.hpp \
    third-party/digestible/include/digestible/digestible.h \
    third-party/doctest-root/doctest/doctest.h \
    third-party/glob-cpp/glob.h \
    third-party/glob-cpp/token.def \
    third-party/intervaltree/IntervalTree.h \
    third-party/md4c/entity.c \
    third-party/md4c/md4c.c \
    third-party/md4c/md4c-html.c \
    third-party/parallel_hashmap/meminfo.h \
    third-party/parallel_hashmap/phmap.h \
    third-party/parallel_hashmap/phmap_base.h \
    third-party/parallel_hashmap/phmap_bits.h \
    third-party/parallel_hashmap/phmap_config.h \
    third-party/parallel_hashmap/phmap_dump.h \
    third-party/parallel_hashmap/phmap_fwd_decl.h \
    third-party/parallel_hashmap/phmap_utils.h \
    third-party/robin_hood/robin_hood.h \
	third-party/sqlite/ext/dbdump.c \
	third-party/sqlite/ext/series.c \
    third-party/tlx/die/core.hpp \
    third-party/tlx/container/btree.hpp \
    third-party/tlx/container/btree_map.hpp \
    third-party/tlx/container/btree_multimap.hpp \
    third-party/tlx/container/btree_multiset.hpp \
    third-party/tlx/container/btree_set.hpp

libdatascanner_a_SOURCES = \
	data_scanner.cc \
	data_scanner_re.cc

libdiag_a_SOURCES = \
	$(THIRD_PARTY_SRCS) \
	$(RUST_CPP) \
	all_logs_vtab.cc \
	archive_manager.cc \
	attr_line.html.cc \
	attr_line.ansi.cc \
	attr_line.render.cc \
	apps.cc \
	bin2c_rt.cc \
	bookmarks.cc \
	bottom_status_source.cc \
	breadcrumb.cc \
	breadcrumb_curses.cc \
	cmd.parser.cc \
	cmds.bookmarks.cc \
	cmds.breakpoints.cc \
	cmds.display.cc \
	cmds.filtering.cc \
	cmds.io.cc \
	cmds.metadata.cc \
	cmds.scripting.cc \
	cmds.search.cc \
	collation-functions.cc \
	column_namer.cc \
	command_executor.cc \
	compact_status_source.cc \
	crashd.client.cc \
	curl_looper.cc \
	db_status_source.cc \
	db_sub_source.cc \
	document.sections.cc \
	dump_internals.cc \
	file_split.cc \
	elem_to_json.cc \
	environ_vtab.cc \
	ext.access.cc \
	ext.longpoll.cc \
	extension-functions.cc \
	external_editor.cc \
	external_opener.cc \
	field_overlay_source.cc \
	file_collection.cc \
	file_converter_manager.cc \
	file_format.cc \
	file_options.cc \
	files_sub_source.cc \
	filter_observer.cc \
	filter_status_source.cc \
	filter_sub_source.cc \
	fstat_vtab.cc \
    fs-extension-functions.cc \
	grep_proc.cc \
	hasher.cc \
	help_text.cc \
	help_text_formatter.cc \
	highlighter.cc \
	hist_source.cc \
	hotkeys.cc \
	input_dispatcher.cc \
	json-extension-functions.cc \
	line_buffer.cc \
	listview_curses.cc \
	lnav.exec-phase.cc \
	lnav.prompt.cc \
	lnav.script.parser.cc \
	cmds.std.cc \
	lnav_config.cc \
	lnav_util.cc \
	log.annotate.cc \
	log.watch.cc \
	log_accel.cc \
	log_actions.cc \
	log_data_helper.cc \
	log_data_table.cc \
	log_format.cc \
	log_format_loader.cc \
	log_level.cc \
	log_level_re.cc \
	log_search_table.cc \
	log_stmt_vtab.cc \
	stack_trace_re.cc \
	statement_filter.cc \
	logfile.cc \
	logfile_sub_source.cc \
	logline_window.cc \
	md2attr_line.cc \
	metric_cache.cc \
	metric_names.cc \
	md4cpp.cc \
	msg.text.cc \
	network-extension-functions.cc \
	data_parser.cc \
	piper.header.cc \
	piper.looper.cc \
	piper.match.cc \
	plain_text_source.cc \
	pollable.cc \
	pretty_printer.cc \
	preview_status_source.cc \
	progress_source.cc \
	ptimec_rt.cc \
	readline_callbacks.cc \
	readline_highlighters.cc \
	readline_possibilities.cc \
	regex101.client.cc \
	regex101.import.cc \
	regexp_vtab.cc \
	session.export.cc \
	session_data.cc \
	shared_buffer.cc \
	shlex.cc \
	spectro_impls.cc \
	spectro_source.cc \
	sqlitepp.cc \
	sqlite-extension-func.cc \
	static_file_vtab.cc \
	statusview_curses.cc \
	string-extension-functions.cc \
	styling.cc \
	term_extra.cc \
	text_anonymizer.cc \
	text_format.cc \
	text_overlay_menu.cc \
	textfile_sub_source.cc \
	timer.cc \
	sql.formatter.cc \
	sql_commands.cc \
	sql_util.cc \
	src_ref.cc \
	state-extension-functions.cc \
	sysclip.cc \
	textinput_curses.cc \
	textinput.history.cc \
	textfile_highlighters.cc \
	textview_curses.cc \
	time-extension-functions.cc \
	timeline_source.cc \
	top_status_source.cc \
	unique_path.cc \
	view_curses.cc \
	view_helpers.cc \
	views_vtab.cc \
	vtab_module.cc \
	log_vtab_impl.cc \
	xml_util.cc \
	xpath_vtab.cc \
	xterm_mouse.cc \
	yaml-extension-functions.cc \
	spookyhash/SpookyV2.cpp

PLUGIN_SRCS = \
	all_ids_vtabs.cc \
	breakpoint_vtab.cc \
	file_vtab.cc \
	help_vtab.cc \
	log_stmt_stats.cc \
	metrics_vtab.cc

if HAVE_WINDRES
WIN_OBJS = lnavres.$(OBJEXT)
else
WIN_OBJS =
endif

lnav_SOURCES = \
    lnav.cc \
    lnav.events.cc \
    lnav.indexing.cc \
    lnav.management_cli.cc \
    $(PLUGIN_SRCS)

lnav_LDADD = $(WIN_OBJS) $(LDADD)

lnav_test_SOURCES = \
    lnav.cc \
    lnav.events.cc \
    lnav.indexing.cc \
    lnav.management_cli.cc \
    test_override.c \
    $(PLUGIN_SRCS)

if CROSS_COMPILING
ptimec$(BUILD_EXEEXT): ptimec.cc
	$(AM_V_CXX) $(CXX_FOR_BUILD) $(CPPFLAGS_FOR_BUILD) $(LDFLAGS_FOR_BUILD) -g3 -o $@ $? -fPIE
else
ptimec$(BUILD_EXEEXT): ptimec.cc
	$(AM_V_CXX) $(CXX) $(CPPFLAGS) $(LDFLAGS) -g3 -o $@ $? -fPIE
endif

if HAVE_RE2C
RE2C_FILES = data_scanner_re.cc log_level_re.cc stack_trace_re.cc
endif

EXTRA_DIST = \
    lnav.ico \
    lnavres.rc \
    third-party/lnav-rs-ext/Cargo.lock \
    third-party/lnav-rs-ext/Cargo.toml \
    third-party/lnav-rs-ext/cbindgen.toml \
    third-party/lnav-rs-ext/src/lib.rs \
    third-party/lnav-rs-ext/src/arena.rs \
    third-party/lnav-rs-ext/src/ext_access.rs \
    third-party/type_safe \
    third-party/debug_assert \
	ptimec.cc

CLEANFILES = \
	ptimec$(BUILD_EXEEXT)

DISTCLEANFILES = \
    $(LNAV_BUILT_FILES) \
    animals-json.h \
    ansi-palette-json.h \
    builtin-scripts.h \
    builtin-sh-scripts.h \
    static-files.h \
    css-color-names-json.h \
    default-config.h \
    default-formats.h \
    diseases-json.h \
    emojis-json.h \
    words-json.h \
    help-md.h \
    init-sql.h \
    prql-modules.h \
    terminfo-files.h \
    time_fmts.h \
    xml-entities-json.h \
    xterm-palette-json.h \
	$(RE2C_FILES)

if HAVE_CARGO
clean-local:
	env CARGO_TARGET_DIR=third-party/lnav-rs-ext/target $(CARGO_CMD) clean --manifest-path \
    	    $(srcdir)/third-party/lnav-rs-ext/Cargo.toml
endif

distclean-local:
	$(RM_V)rm -rf *.dSYM

uncrusty:
	(cd $(srcdir) && uncrustify -c ../lnav.cfg --replace $(SOURCES) \
		$(HEADERS))

if !CROSS_COMPILING
all-local: $(LNAV_BUILT_FILES) lnav $(RUST_DEPS)
	if test -w $(srcdir)/internals; then \
		env DUMP_INTERNALS_DIR=$(srcdir)/internals DUMP_CRASH=1 ./lnav Makefile; \
		mv $(srcdir)/internals/*.schema.json $(top_srcdir)/docs/schemas; \
	fi
else
all-local: $(LNAV_BUILT_FILES) $(RUST_DEPS)
endif

check-local:
if HAVE_CHECK_JSONSCHEMA
	$(CHECK_JSONSCHEMA) --schemafile $(top_srcdir)/docs/schemas/format-v1.schema.json $(FORMAT_FILES)
	$(CHECK_JSONSCHEMA) --schemafile $(top_srcdir)/docs/schemas/config-v1.schema.json $(CONFIG_FILES)
endif
