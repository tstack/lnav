#! /bin/bash

export YES_COLOR=1

export TZ=UTC

touch -t 200711030923 ${srcdir}/logfile_glog.0
run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = 'test1' where log_line in (1, 3, 6)" \
    ${test_dir}/logfile_glog.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = 'test1' where log_line in (1, 3, 6)" \
    -c ":hide-fields log_opid" \
    ${test_dir}/logfile_glog.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = 'test1' where log_line in (1, 3, 6)" \
    -c ':switch-to-view timeline' \
    ${test_dir}/logfile_glog.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = '1234' where log_line in (1, 3, 6)" \
    -c ";UPDATE all_opids SET description = 'test-1' WHERE opid = '1234'" \
    -c ";UPDATE all_logs set log_opid = '5678' where log_line = 2" \
    -c ";UPDATE all_opids SET description = 'test-2' WHERE opid = '5678'" \
    -c ':switch-to-view timeline' \
    ${test_dir}/logfile_glog.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = '1234' where log_line in (1, 3, 6)" \
    -c ";UPDATE all_opids SET description = 'test-1' WHERE opid = '1234'" \
    -c ";UPDATE all_logs set log_opid = '5678' where log_line = 2" \
    -c ";UPDATE all_opids SET description = 'test-2' WHERE opid = '5678'" \
    -c ";SELECT * FROM all_opids" \
    ${test_dir}/logfile_glog.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = '1234' WHERE log_line in (1, 3, 6)" \
    -c ";UPDATE all_logs set log_opid = NULL WHERE log_line = 2" \
    -c ";SELECT log_line,log_opid FROM all_logs" \
    ${test_dir}/logfile_glog.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = '1234' WHERE log_line in (1, 3, 6)" \
    -c ";UPDATE all_logs set log_opid = NULL WHERE log_line = 2" \
    -c ":switch-to-view timeline" \
    ${test_dir}/logfile_glog.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = '1234' WHERE log_line in (1, 3, 6)" \
    -c ";UPDATE all_logs set log_opid = NULL" \
    -c ":switch-to-view timeline" \
    ${test_dir}/logfile_glog.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    ${test_dir}/logfile_generic.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    ${test_dir}/logfile_bro_http.log.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':filter-in CdysLK1XpcrXOpVDuh' \
    ${test_dir}/logfile_bro_http.log.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':filter-out CdysLK1XpcrXOpVDuh' \
    ${test_dir}/logfile_bro_http.log.0

# marked rows are shown even when a filter-in does not match them
run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ";UPDATE lnav_views SET selection = 0 WHERE name = 'timeline'" \
    -c ':mark' \
    -c ':filter-in CdysLK1XpcrXOpVDuh' \
    -c ";UPDATE lnav_views SET top = 0 WHERE name = 'timeline'" \
    ${test_dir}/logfile_bro_http.log.0

# marked rows are shown even when a filter-out matches them
run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ";UPDATE lnav_views SET selection = 0 WHERE name = 'timeline'" \
    -c ':mark' \
    -c ':filter-out CwFs1P2UcUdlSxD2La' \
    -c ";UPDATE lnav_views SET top = 0 WHERE name = 'timeline'" \
    ${test_dir}/logfile_bro_http.log.0

# unmarking a row that a filter matches hides it
run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ";UPDATE lnav_views SET selection = 0 WHERE name = 'timeline'" \
    -c ':mark' \
    -c ':filter-in CdysLK1XpcrXOpVDuh' \
    -c ";UPDATE lnav_views SET selection = 0 WHERE name = 'timeline'" \
    -c ':mark' \
    -c ";UPDATE lnav_views SET top = 0 WHERE name = 'timeline'" \
    ${test_dir}/logfile_bro_http.log.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':hide-file *' \
    ${test_dir}/logfile_bro_http.log.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':close *' \
    ${test_dir}/logfile_bro_http.log.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':hide-lines-before 2011-11-03 00:19:37' \
    ${test_dir}/logfile_bro_http.log.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':hide-lines-after 2011-11-03 00:20:30' \
    ${test_dir}/logfile_bro_http.log.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    ${test_dir}/logfile_strace_log.1

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    ${test_dir}/logfile_caddy_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line, log_opid FROM all_logs" \
    ${test_dir}/logfile_caddy_log.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    ${test_dir}/logfile_caddy_log.1

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line, log_opid FROM all_logs" \
    ${test_dir}/logfile_caddy_log.1

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line, log_opid FROM all_logs" \
    ${test_dir}/logfile_rust_tracing.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line, log_thread_id FROM all_logs" \
    ${test_dir}/logfile_rust_tracing.0

run_cap_test ${lnav_test} -n \
    -c ":switch-to-view timeline" \
    ${test_dir}/logfile_rust_tracing.0

run_cap_test ${lnav_test} -n \
    -c ":switch-to-view timeline" \
    -c ":next-mark file" \
    ${test_dir}/logfile_access_log.0 \
    ${test_dir}/logfile_access_log.1

run_cap_test ${lnav_test} -n \
    -c ":goto 2" \
    -c ":partition-name middle" \
    -c ":goto 5" \
    -c ":partition-name end" \
    -c ':switch-to-view timeline' \
    -c ":goto 0" \
    ${test_dir}/logfile_glog.0

# consecutive partitions with the same name should be coalesced into a
# single timeline row, while a different intervening partition keeps
# the runs separate
run_cap_test ${lnav_test} -n \
    -c ":goto 1" \
    -c ":partition-name stage" \
    -c ":goto 2" \
    -c ":partition-name stage" \
    -c ":goto 3" \
    -c ":partition-name phase" \
    -c ":goto 5" \
    -c ":partition-name stage" \
    -c ':switch-to-view timeline' \
    -c ":goto 0" \
    ${test_dir}/logfile_glog.0

# hide opid rows in the timeline
run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = 'test1' where log_line in (1, 3, 6)" \
    -c ':switch-to-view timeline' \
    -c ':hide-in-timeline opid' \
    ${test_dir}/logfile_glog.0

# hide multiple row types
run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = 'test1' where log_line in (1, 3, 6)" \
    -c ':switch-to-view timeline' \
    -c ':hide-in-timeline logfile opid' \
    ${test_dir}/logfile_glog.0

# hide and then show
run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = 'test1' where log_line in (1, 3, 6)" \
    -c ':switch-to-view timeline' \
    -c ':hide-in-timeline opid' \
    -c ':show-in-timeline opid' \
    ${test_dir}/logfile_glog.0

# error: unknown row type
run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':hide-in-timeline badtype' \
    ${test_dir}/logfile_glog.0

# error: no arguments
run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':hide-in-timeline' \
    ${test_dir}/logfile_glog.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    ${test_dir}/logfile_mongodb.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    ${test_dir}/logfile_cloudflare.1

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    ${test_dir}/logfile_uwsgi.0

# timeline-metric: shorthand adds a sparkline row from all_metrics
run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = 'test1' where log_line in (1, 3, 6)" \
    -c ':switch-to-view timeline' \
    -c ':timeline-metric cpu_pct' \
    ${test_dir}/logfile_glog.0 ${test_dir}/logfile_glog_metrics.csv

# timeline-metric: two simultaneous metrics
run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = 'test1' where log_line in (1, 3, 6)" \
    -c ':switch-to-view timeline' \
    -c ':timeline-metric cpu_pct' \
    -c ':timeline-metric mem_mb' \
    ${test_dir}/logfile_glog.0 ${test_dir}/logfile_glog_metrics.csv

# clear-timeline-metric removes one of the sparklines
run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = 'test1' where log_line in (1, 3, 6)" \
    -c ':switch-to-view timeline' \
    -c ':timeline-metric cpu_pct' \
    -c ':timeline-metric mem_mb' \
    -c ':clear-timeline-metric cpu_pct' \
    ${test_dir}/logfile_glog.0 ${test_dir}/logfile_glog_metrics.csv

# timeline-metric: bare metric name aggregates samples across every
# loaded metrics file that ships a matching column (day-split CSV
# case); qualified "stem.metric" picks just one file's column.
# cpu_pct lives in both fixtures (with interleaved timestamps);
# disk_iops only lives in metrics2.
run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = 'test1' where log_line in (1, 3, 6)" \
    -c ':switch-to-view timeline' \
    -c ':timeline-metric cpu_pct' \
    -c ':timeline-metric disk_iops' \
    ${test_dir}/logfile_glog.0 \
    ${test_dir}/logfile_glog_metrics.csv \
    ${test_dir}/logfile_glog_metrics2.csv

# timeline-metric: qualified form scopes to one source
run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = 'test1' where log_line in (1, 3, 6)" \
    -c ':switch-to-view timeline' \
    -c ':timeline-metric logfile_glog_metrics.cpu_pct' \
    -c ':timeline-metric logfile_glog_metrics2.cpu_pct' \
    ${test_dir}/logfile_glog.0 \
    ${test_dir}/logfile_glog_metrics.csv \
    ${test_dir}/logfile_glog_metrics2.csv

# timeline-metric-sql: user SQL is wrapped as a subquery
run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = 'test1' where log_line in (1, 3, 6)" \
    -c ':switch-to-view timeline' \
    -c ':timeline-metric-sql cpu_label SELECT log_time, value FROM all_metrics WHERE metric = "cpu_pct"' \
    ${test_dir}/logfile_glog.0 ${test_dir}/logfile_glog_metrics.csv

# timeline-metric-sql: humanized text values ("500MB", "20ms") get
# parsed via humanize::try_from so the sparkline scales against the
# real base-unit range and the status-bar value picks up the unit.
run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = 'test1' where log_line in (1, 3, 6)" \
    -c ':switch-to-view timeline' \
    -c ':timeline-metric-sql mem_label SELECT log_time, raw_value AS value FROM all_metrics WHERE metric = "mem"' \
    -c ':timeline-metric-sql lat_label SELECT log_time, raw_value AS value FROM all_metrics WHERE metric = "latency"' \
    ${test_dir}/logfile_glog.0 ${test_dir}/logfile_glog_metrics_units.csv

# error: clear-timeline-metric on an unknown label
run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':clear-timeline-metric nope' \
    ${test_dir}/logfile_glog.0

# error: timeline-metric-sql with a syntactically-invalid query
run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':timeline-metric-sql oops SELECT bogus FROM nowhere' \
    ${test_dir}/logfile_glog.0

# error: timeline-metric-sql missing the log_time column
run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':timeline-metric-sql oops SELECT 1 AS value FROM all_logs' \
    ${test_dir}/logfile_glog.0

# error: timeline-metric-sql missing the value column
run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':timeline-metric-sql oops SELECT log_time FROM all_logs' \
    ${test_dir}/logfile_glog.0

# error: timeline-metric-sql missing both required columns
run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':timeline-metric-sql oops SELECT 1, 2 FROM all_logs' \
    ${test_dir}/logfile_glog.0

# error: timeline-metric-sql with a whitespace-containing label
run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c $':timeline-metric-sql "bad\tlabel" SELECT log_time, 1 AS value FROM all_logs' \
    ${test_dir}/logfile_glog.0

# timeline-metric: an unknown metric name renders an inline error on
# the sparkline row instead of failing the command — the data may
# just not have been loaded yet.
run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = 'test1' where log_line in (1, 3, 6)" \
    -c ':switch-to-view timeline' \
    -c ':timeline-metric nonexistent_metric' \
    ${test_dir}/logfile_glog.0 ${test_dir}/logfile_glog_metrics.csv

# timeline-metric-sql: a query that validates at command time but
# fails at collection time (here via raise_error) shows the sqlite
# error inline on the sparkline row.
run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs set log_opid = 'test1' where log_line in (1, 3, 6)" \
    -c ':switch-to-view timeline' \
    -c ':timeline-metric-sql oops SELECT log_time, raise_error("metric source unavailable") AS value FROM all_metrics' \
    ${test_dir}/logfile_glog.0 ${test_dir}/logfile_glog_metrics.csv

# start/stop tag pairing: a "stop" tag with the same base name as a
# preceding "start" tag should consume the stop and extend the start
# row's span to the stop time
run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_logs SET log_tags = json_array('#start-query') WHERE log_line = 1" \
    -c ";UPDATE all_logs SET log_tags = json_array('#stop-query') WHERE log_line = 4" \
    -c ";UPDATE all_logs SET log_tags = json_array('#begin-backup') WHERE log_line = 5" \
    -c ";UPDATE all_logs SET log_tags = json_array('#end-backup') WHERE log_line = 6" \
    -c ':switch-to-view timeline' \
    ${test_dir}/logfile_glog.0

# Each named search becomes one row spanning its first to its last match.
# ':goto 0' is needed because the headless writer starts from the view's
# current top, which is not necessarily the first row.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search am automount" \
    -c ":create-named-search sud sudo" \
    -c ':switch-to-view timeline' \
    -c ':goto 0' \
    ${test_dir}/logfile_syslog.0

# A search that matches nothing does not get a row.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search nope does-not-appear-anywhere" \
    -c ':switch-to-view timeline' \
    -c ':goto 0' \
    ${test_dir}/logfile_syslog.0

run_cap_test ${lnav_test} -n \
    -c ":create-named-search am automount" \
    -c ':switch-to-view timeline' \
    -c ':hide-in-timeline search' \
    -c ':goto 0' \
    ${test_dir}/logfile_syslog.0

# A match landing on the continuation lines of a multi-line message must
# count that message once, not once per line.
run_cap_test ${lnav_test} -n -I ${test_dir} \
    -c ":create-named-search multi extra-multi" \
    -c ':switch-to-view timeline' \
    -c ':goto 0' \
    ${test_dir}/logfile_json.json

# Deleting the search removes its row.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search am automount" \
    -c ":delete-named-search am" \
    -c ':switch-to-view timeline' \
    -c ':goto 0' \
    ${test_dir}/logfile_syslog.0

# ... as does resetting the session.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search am automount" \
    -c ":reset-session" \
    -c ':switch-to-view timeline' \
    -c ':goto 0' \
    ${test_dir}/logfile_syslog.0

# Showing only a couple of row types should not require naming all of the
# others.
run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':show-only-in-timeline opid' \
    -c ':goto 0' \
    ${test_dir}/logfile_syslog.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':show-only-in-timeline opid thread' \
    -c ':goto 0' \
    ${test_dir}/logfile_syslog.0

# With no arguments, only the focused row's type is shown, like
# :show-only-this-file.  Row 3 is an opid row.
run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':goto 3' \
    -c ':show-only-in-timeline' \
    -c ':goto 0' \
    ${test_dir}/logfile_syslog.0

# ... and the existing show/hide commands still compose with it.
run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':show-only-in-timeline opid' \
    -c ':show-in-timeline logfile' \
    -c ':goto 0' \
    ${test_dir}/logfile_syslog.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':show-only-in-timeline bogus' \
    ${test_dir}/logfile_syslog.0

# A tag attached to a continuation line of a multi-line message belongs to
# that message: bookmark metadata is keyed by the exact line, so the row and
# its preview both have to look past the first line.
run_cap_test ${lnav_test} -n -I ${test_dir} \
    -c ':goto 26' \
    -c ':tag #probe' \
    -c ';SELECT log_line, log_tags FROM all_logs WHERE log_tags IS NOT NULL' \
    -c ':switch-to-view timeline' \
    -c ':goto 0' \
    ${test_dir}/logfile_json.json

# The current search gets a row of its own, labelled with its pattern since it
# has no name to go by.
run_cap_test ${lnav_test} -n \
    -c "/automount" \
    -c ':switch-to-view timeline' \
    -c ':goto 0' \
    ${test_dir}/logfile_syslog.0

# It sits alongside the named searches rather than replacing them, and the
# quoting keeps it apart from a named search that happens to use the same
# word, which is a name a search can actually have.
run_cap_test ${lnav_test} -n \
    -c "/automount" \
    -c ":create-named-search automount automount" \
    -c ':switch-to-view timeline' \
    -c ':goto 0' \
    ${test_dir}/logfile_syslog.0

# Clearing the search takes its row away.
run_cap_test ${lnav_test} -n \
    -c "/automount" \
    -c ":create-named-search sud sudo" \
    -c "/" \
    -c ':switch-to-view timeline' \
    -c ':goto 0' \
    ${test_dir}/logfile_syslog.0

# Naming the current search hands it over, so the row it had is replaced by
# the named one rather than being shown twice.
run_cap_test ${lnav_test} -n \
    -c "/automount" \
    -c ":create-named-search am" \
    -c ':switch-to-view timeline' \
    -c ':goto 0' \
    ${test_dir}/logfile_syslog.0

# A search that matches nothing does not get a row, the same as a named one.
run_cap_test ${lnav_test} -n \
    -c "/does-not-appear-anywhere" \
    -c ':switch-to-view timeline' \
    -c ':goto 0' \
    ${test_dir}/logfile_syslog.0

# ':hide-in-timeline search' covers the current search too.
run_cap_test ${lnav_test} -n \
    -c "/automount" \
    -c ":create-named-search sud sudo" \
    -c ':switch-to-view timeline' \
    -c ':hide-in-timeline search' \
    -c ':goto 0' \
    ${test_dir}/logfile_syslog.0

# A row name that begins with a multi-byte character must survive rendering.
# The console printer segments a line at attribute boundaries, and a boundary
# that landed inside the character used to split it, printing the tail as
# "\x80" escapes.  The name comes from the file here since a search name has
# to work as an SQL table name.
cp ${test_dir}/logfile_syslog.0 “quoted.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':goto 0' \
    “quoted.0

# The nicknames given to operations and threads are shown before the
# description, including one set after the rows were built.
run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_opids SET nickname = 'first login' WHERE opid = '7e1280cf'" \
    -c ':switch-to-view timeline' \
    -c ";UPDATE all_thread_ids SET nickname = 'the first' WHERE thread_id = '45709'" \
    ${test_dir}/logfile_vpxd.0

# filters match the nickname
run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_opids SET nickname = 'first login' WHERE opid = '7e1280cf'" \
    -c ':switch-to-view timeline' \
    -c ':filter-in first login' \
    ${test_dir}/logfile_vpxd.0

# a nickname and description set after the rows were built are filtered on and
# shown
run_cap_test ${lnav_test} -n \
    -c ':switch-to-view timeline' \
    -c ':filter-in first login' \
    -c ";UPDATE all_opids SET nickname = 'first login', description = 'my desc' WHERE opid = '7e1280cf'" \
    ${test_dir}/logfile_vpxd.0
