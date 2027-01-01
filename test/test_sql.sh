#! /bin/bash

export TZ=UTC
export YES_COLOR=1

lnav_test="${top_builddir}/src/lnav-test"
unset XDG_CONFIG_HOME

run_cap_test ${lnav_test} -nN \
    -c ";SELECT 1 = ?"

# XXX The timestamp on the file is used to determine the year for syslog files.
touch -t 200711030923 ${test_dir}/logfile_syslog.0
run_cap_test ${lnav_test} -n \
    -c ";.dump syslog_log.sql syslog_log" \
    ${test_dir}/logfile_syslog.0

run_cap_test cat syslog_log.sql

run_cap_test ${lnav_test} -n \
    -c ";CREATE TABLE syslog_copy AS SELECT * FROM syslog_log" \
    -c ";.save syslog_copy.db" \
    ${test_dir}/logfile_syslog.0

run_cap_test sqlite3 syslog_copy.db "SELECT * FROM syslog_copy"

run_cap_test ${lnav_test} -n \
    -c ";CREATE TABLE syslog_copy AS SELECT * FROM syslog_log" \
    -c ";.save /bad/bad/bad" \
    ${test_dir}/logfile_syslog.0

run_cap_test ${lnav_test} -n \
    -c ";.read nonexistent-file" \
    ${test_dir}/logfile_empty.0

run_test ${lnav_test} -n \
    -c ";.read ${test_dir}/file_for_dot_read.sql" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_syslog.0

check_output ".read did not work?" <<EOF
log_line,log_body
1, attempting to mount entry /auto/opt
EOF


run_cap_test ${lnav_test} -n \
    -c ";SELECT replicate('foobar', 120)" \
    ${test_dir}/logfile_empty.0

cp ${srcdir}/logfile_syslog.2 logfile_syslog_test.2
touch -t 201511030923 logfile_syslog_test.2
run_cap_test ${lnav_test} -n \
    -c ";SELECT *, log_msg_schema FROM all_logs" \
    -c ":write-csv-to -" \
    logfile_syslog_test.2

run_cap_test ${lnav_test} -n \
    -c ";SELECT fields FROM logfmt_log" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_logfmt.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT sc_substatus FROM w3c_log" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_w3c.3

run_cap_test ${lnav_test} -n \
    -c ";SELECT cs_headers FROM w3c_log" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_w3c.3

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM generate_series()" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM generate_series(1)" \
    ${test_dir}/logfile_access_log.0

# json_value_stats() counts the values, and with a limit keeps ten times that
# many: exact while there are no more distinct values than that (the states),
# else, by Filtered Space-Saving, only the values known to be seen more often
# than min_count, each count at most its error too high (the ids, where only
# the three "hot" ones are returned among 2,000 others).  Keys nest.
VALUE_STATS_ROWS="(SELECT value AS i, CASE WHEN value % 100 = 0 THEN 'Failed' WHEN value % 10 = 0 THEN 'Stopped' ELSE 'Completed' END AS state, CASE WHEN value % 7 = 0 THEN 'hot-' || (value % 3) ELSE 'id-' || value END AS id, value / 1000 AS k, 'h' || (value % 2) AS host FROM generate_series(1, 2000))"
run_cap_test ${lnav_test} -n \
    -c ";SELECT json_value_stats(state, NULL, k, host) AS exact, json_value_stats(state, 2, k) AS few, json_value_stats(id, 3) AS many FROM ${VALUE_STATS_ROWS}" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT json_value_stats(value, 0) FROM generate_series(1, 3)" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT 1 AS inum, NULL AS nul, 2.0 AS fnum, 'abc' AS str" \
    -c ";SELECT \$inum, \$nul, \$fnum, \$str, raise_error('oops!')" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT raise_error('oops!')" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT basename(filepath) as name, content, length(content) FROM lnav_file" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_empty.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT distinct xp.node_text FROM lnav_file, xpath('//author', content) as xp" \
    -c ":write-csv-to -" \
    ${test_dir}/books.xml

gzip -c ${srcdir}/logfile_json.json > logfile_json.json.gz
dd if=logfile_json.json.gz of=logfile_json-trunc.json.gz bs=64 count=2

# TODO re-enable this
#run_test ${lnav_test} -n \
#    -c ";SELECT content FROM lnav_file" \
#    logfile_json-trunc.json.gz

#check_error_output "invalid gzip file working?" <<EOF
#command-option:1: error: unable to uncompress: logfile_json-trunc.json.gz -- buffer error
#EOF

run_test ${lnav_test} -n \
    -c ";SELECT jget(rc.content, '/ts') AS ts FROM lnav_file, regexp_capture(lnav_file.content, '.*\n') as rc" \
    -c ":write-csv-to -" \
    logfile_json.json.gz

check_output "jget on file content not working?" <<EOF
ts
2013-09-06T20:00:48.124817Z
2013-09-06T20:00:49.124817Z
2013-09-06T22:00:49.124817Z
2013-09-06T22:00:59.124817Z
2013-09-06T22:00:59.124817Z
xxx
2013-09-06T22:00:59.124817Z
2013-09-06T22:00:59.124817Z
2013-09-06 22:01:00Z
2013-09-06T22:01:49.124817Z
2013-09-06T22:01:49.124817Z
2013-09-06T22:01:49.124817Z
2013-09-06T22:01:49.124817Z
2013-09-06T22:01:49.124817Z
EOF

run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_file SET filepath='foo' WHERE endswith(filepath, '_log.0')" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c "|rename-stdin" \
    ${test_dir}/logfile_access_log.0 < /dev/null

run_cap_test ${lnav_test} -n \
    -c "|rename-stdin foo" \
    ${test_dir}/logfile_access_log.0 < /dev/null

run_cap_test ${lnav_test} -n \
    -c "|rename-stdin foo" \
    -c ";SELECT filepath FROM lnav_file" <<EOF
Hello, World!
EOF

run_test ${lnav_test} -n \
    -c ";SELECT basename(filepath),format,lines,time_offset FROM lnav_file LIMIT 2" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.0 \
    ${test_dir}/logfile_access_log.1

check_output "lnav_file table is not working?" <<EOF
basename(filepath),format,lines,time_offset
logfile_access_log.0,access_log,3,0
logfile_access_log.1,access_log,1,0
EOF

# The format_type is for the log format, so a plain text file has none.
run_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ";SELECT basename(filepath) AS name, format_type FROM lnav_file ORDER BY name" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.0 \
    ${test_dir}/logfile_json.json \
    ${test_dir}/logfile_plain.0 \
    ${test_dir}/logfile_tabular.csv

check_output "lnav_file.format_type is not working?" <<EOF
name,format_type
logfile_access_log.0,text
logfile_json.json,json
logfile_plain.0,<NULL>
logfile_tabular.csv,tabular
EOF

# Only the filepath and time_offset can be changed.
for col in device inode mimetype content_id format lines options_path options \
    stats archive_path archive_member details format_type content; do
    run_test env -u YES_COLOR ${lnav_test} -n \
        -c ";UPDATE lnav_file SET time_offset = 1500, ${col} = NULL" \
        ${test_dir}/logfile_access_log.0

    grep 'reason: the ' `test_err_filename` > test_sql.fileupd.out
    mv test_sql.fileupd.out `test_err_filename`
    check_error_output "lnav_file.${col} was updated" <<EOF
 reason: the ${col} column cannot be updated
EOF
done

# A time offset keeps its milliseconds, whichever way it goes.
run_cap_test env TEST_COMMENT="lnav_file positive ms offset" ${lnav_test} -n \
    -c ";UPDATE lnav_file SET time_offset = 1500" \
    -c ";SELECT time_offset, (SELECT log_time FROM access_log WHERE log_line = 0) AS first_time FROM lnav_file" \
    ${test_dir}/logfile_access_log.0

run_cap_test env TEST_COMMENT="lnav_file negative ms offset" ${lnav_test} -n \
    -c ";UPDATE lnav_file SET time_offset = -1500" \
    -c ";SELECT time_offset, (SELECT log_time FROM access_log WHERE log_line = 0) AS first_time FROM lnav_file" \
    ${test_dir}/logfile_access_log.0

# lnav_file.stats: pin the JSON shape without locking in
# timing-dependent values.  json_type() returns the SQLite type
# string for each path, so an unexpected schema change shows up
# as a diff while the actual counters stay free to vary.
run_test ${lnav_test} -n \
    -c ";SELECT json_valid(stats)                                AS valid, \
                json_type(stats, '\$.polls')                     AS polls, \
                json_type(stats, '\$.reads')                     AS reads, \
                json_type(stats, '\$.index')                     AS idx, \
                json_type(stats, '\$.index.\"wall-us\"')         AS wall, \
                json_type(stats, '\$.index.\"cpu-us\"')          AS cpu, \
                json_type(stats, '\$.index.\"memory-bytes\"')    AS mem, \
                json_type(stats, '\$.\"line-buffer-memory-bytes\"') AS lb, \
                json_type(stats, '\$.\"metric-cache-memory-bytes\"') AS mc \
         FROM lnav_file LIMIT 1" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.0

check_output "lnav_file.stats JSON shape changed?" <<EOF
valid,polls,reads,idx,wall,cpu,mem,lb,mc
1,integer,integer,object,integer,integer,integer,integer,integer
EOF

run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_file SET time_offset = 60 * 1000" \
    ${test_dir}/logfile_access_log.0 \
    ${test_dir}/logfile_access_log.1

run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_file SET time_offset=14400000 WHERE endswith(filepath, 'logfile_block.1')" \
    ${test_dir}/logfile_block.1 \
    ${test_dir}/logfile_block.2

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM access_log LIMIT 0" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c "|${test_dir}/empty-result.lnav" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":goto 2" \
    -c ";SELECT log_top_line(), log_msg_line()" \
    ${test_dir}/logfile_uwsgi.0

run_cap_test ${lnav_test} -n \
    -c ":goto 2" \
    -c ";SELECT log_top_line(), log_msg_line()" \
    ${test_dir}/logfile_empty.0

run_cap_test ${lnav_test} -n \
    -c ":goto 1" \
    -c ";SELECT log_top_line(), log_msg_line()" \
    ${test_dir}/logfile_multiline.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line, log_msg_line_count FROM generic_log" \
    ${test_dir}/logfile_multiline.0

# The whole stylesheet changes with the theme, so only check for a rule.
run_cap_test ${lnav_test} -n \
    -c ";SELECT lnav_theme_css() LIKE '%.-lnav_styles_error {%' AS has_error_rule" \
    ${test_dir}/logfile_multiline.0

run_cap_test ${lnav_test} -n \
    -c ":goto 2" \
    -c ";SELECT log_top_datetime()" \
    ${test_dir}/logfile_uwsgi.0

run_cap_test ${lnav_test} -n \
    -c ":goto 2" \
    -c ";SELECT log_top_datetime()" \
    ${test_dir}/logfile_empty.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM uwsgi_log LIMIT 1" \
    -c ':switch-to-view db' \
    ${test_dir}/logfile_uwsgi.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT s_runtime FROM uwsgi_log LIMIT 5" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_uwsgi.0

run_cap_test env TZ=UTC ${lnav_test} -n \
    -c ";SELECT bro_conn_log.bro_duration as duration, bro_conn_log.bro_uid, group_concat( distinct (bro_method || ' ' || bro_host)) as req from bro_http_log, bro_conn_log where bro_http_log.bro_uid = bro_conn_log.bro_uid group by bro_http_log.bro_uid order by duration desc limit 10" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_bro_http.log.0 ${test_dir}/logfile_bro_conn.log.0

run_cap_test env TZ=UTC ${lnav_test} -n \
    -c ";SELECT * FROM bro_http_log LIMIT 5" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_bro_http.log.0

run_cap_test env TZ=UTC ${lnav_test} -n \
    -c ";SELECT * FROM bro_http_log WHERE log_level = 'error'" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_bro_http.log.0

run_cap_test env TZ=UTC ${lnav_test} -n \
    -c ":close" \
    -c ";SELECT * FROM bro_http_log WHERE log_level = 'error'" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_bro_http.log.0

run_test ${lnav_test} -n \
    -c ';select log_time from access_log where log_line > 100000' \
    -c ':switch-to-view db' \
    ${test_dir}/logfile_access_log.0

check_output "out-of-range query failed?" <<EOF
EOF

run_cap_test ${lnav_test} -n \
    -c ';select log_time from access_log where log_line > -100000' \
    ${test_dir}/logfile_access_log.0

run_test ${lnav_test} -n \
    -c ';select log_time from access_log where log_line < -10000' \
    -c ':switch-to-view db' \
    ${test_dir}/logfile_access_log.0

check_output "out-of-range query failed?" <<EOF
EOF

run_cap_test ${lnav_test} -n \
    -c ';select log_time from access_log where log_line > -10000' \
    ${test_dir}/logfile_access_log.0

run_test ${lnav_test} -n \
    -c ';select log_time from access_log where log_line < 0' \
    -c ':switch-to-view db' \
    ${test_dir}/logfile_access_log.0

check_output "out-of-range query failed?" <<EOF
EOF

run_cap_test ${lnav_test} -n \
    -c ';select log_time from access_log where log_line <= 0' \
    -c ':switch-to-view db' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ';select log_time from access_log where log_line >= 0' \
    -c ':switch-to-view db' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ';select sc_bytes from access_log' \
    -c ':spectrogram sc_bytes' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ';select log_time,sc_bytes from access_log' \
    -c ':spectrogram sc_byes' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ';select log_time,c_ip from access_log' \
    -c ':spectrogram c_ip' \
    ${test_dir}/logfile_access_log.0

run_cap_test env TZ=UTC LC_ALL=C ${lnav_test} -n \
    -c ':spectrogram bro_response_body_len' \
    ${test_dir}/logfile_bro_http.log.0

run_cap_test ${lnav_test} -n \
    -c ';select log_time,sc_bytes from access_log order by log_time desc' \
    -c ':spectrogram sc_bytes' \
    ${test_dir}/logfile_access_log.0

cp ${srcdir}/logfile_syslog_with_mixed_times.0 logfile_syslog_with_mixed_times_test.0
touch -t 201511030923 logfile_syslog_with_mixed_times_test.0
run_test ${lnav_test} -n \
    -c ";select log_time,log_actual_time from syslog_log" \
    -c ':write-csv-to -' \
    logfile_syslog_with_mixed_times_test.0

check_output "log_actual_time column not working" <<EOF
log_time,log_actual_time
2015-09-13 00:58:45.000000,2015-09-13 00:58:45.000000
2015-09-13 00:59:30.000000,2015-09-13 00:59:30.000000
2015-09-13 01:23:54.000000,2015-09-13 01:23:54.000000
2015-09-13 03:12:04.000000,2015-09-13 03:12:04.000000
2015-09-13 03:12:04.000000,2015-09-13 03:12:04.000000
2015-09-13 03:12:04.000000,2015-09-13 01:25:39.000000
2015-09-13 03:12:04.000000,2015-09-13 03:12:04.000000
2015-09-13 03:12:58.000000,2015-09-13 03:12:58.000000
2015-09-13 03:46:03.000000,2015-09-13 03:46:03.000000
2015-09-13 03:46:03.000000,2015-09-13 03:46:03.000000
2015-09-13 03:46:03.000000,2015-09-13 03:46:03.000000
2015-09-13 03:46:03.000000,2015-09-13 03:13:16.000000
2015-09-13 03:46:03.000000,2015-09-13 03:46:03.000000
EOF

# The actual time of an out-of-order line with a zone in its timestamp should
# be converted to local time, like log_time.
run_cap_test env TZ=America/Chicago ${lnav_test} -n \
    -c ";SELECT log_line, log_time, log_actual_time FROM access_log" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log_with_mixed_times.0

# The file options saved by :set-file-timezone go in the config dir, so these
# tests get a HOME of their own.
saved_home="${HOME}"
export HOME="./sql-file-tz"
rm -rf "./sql-file-tz"
mkdir -p $HOME

# The timestamp in a rendered JSON line is already in local time, it should not
# be converted again.
run_cap_test env TZ=America/Chicago ${lnav_test} -n \
    -I ${test_dir} \
    -c ":set-file-timezone Etc/UTC" \
    -c ";SELECT log_line, log_time, log_actual_time FROM json_log2" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_mixed_times_json2.json

# A numeric timestamp in a JSON line.
run_cap_test env TZ=America/Chicago ${lnav_test} -n \
    -I ${test_dir} \
    -c ":set-file-timezone Etc/UTC" \
    -c ";SELECT log_line, log_time, log_actual_time FROM json_log3" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_mixed_times_json3.json

# A tabular format that renders the timestamp with __timestamp__.
run_cap_test env TZ=America/Chicago ${lnav_test} -n \
    -I ${test_dir} \
    -c ":set-file-timezone Etc/UTC" \
    -c ";SELECT log_line, log_time, log_actual_time FROM windows_event_log" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_win_events_mixed_times.csv

export HOME="${saved_home}"


run_test ${lnav_test} -n \
    -c ";update access_log set log_part = 'middle' where log_line = 1" \
    -c ';select log_line, log_part from access_log' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

check_output "setting log_part is not working" <<EOF
log_line,log_part
0,<NULL>
1,middle
2,middle
EOF

run_test ${lnav_test} -n \
    -c ";update access_log set log_part = 'middle' where log_line = 1" \
    -c ";update access_log set log_part = NULL where log_line = 1" \
    -c ';select log_line, log_part from access_log' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

check_output "setting log_part is not working" <<EOF
log_line,log_part
0,<NULL>
1,<NULL>
2,<NULL>
EOF

run_test ${lnav_test} -n \
    -c ";update access_log set log_part = 'middle' where log_line = 1" \
    -c ";update access_log set log_part = NULL where log_line = 2" \
    -c ';select log_line, log_part from access_log' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

check_output "setting log_part is not working" <<EOF
log_line,log_part
0,<NULL>
1,middle
2,middle
EOF


run_cap_test ${lnav_test} -n \
    -I "${top_srcdir}/test" \
    -c ";select * from web_status" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";select * from access_log" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";select * from access_log where log_level >= 'warning'" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";select * from syslog_log" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_syslog.0

run_test ${lnav_test} -n \
    -c ";select * from syslog_log where log_time >= NULL" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_syslog.0

check_output "log_time collation failed on null" <<EOF
log_line,log_time,log_level,log_hostname,log_msgid,log_pid,log_pri,log_procname,log_struct,log_syslog_tag,syslog_version,log_part,log_idle_msecs,log_mark,log_comment,log_tags,log_annotations,log_filters
EOF


run_test ${lnav_test} -n \
    -c ";select log_line from syslog_log where log_time >= datetime('2007-11-03T09:47:02.000')" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_syslog.0

check_output "log_time collation is wrong" <<EOF
log_line
3
EOF


run_cap_test ${lnav_test} -n \
    -c ':filter-in sudo' \
    -c ";select * from logline" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_syslog.0

run_test ${lnav_test} -n \
    -c ':goto 1' \
    -c ";select log_line, log_pid, col_0 from logline" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_syslog.1

check_output "logline table is not working" <<EOF
log_line,log_pid,col_0
1,16442,/auto/opt
EOF

run_test ${lnav_test} -n \
    -c ";select sc_bytes from logline" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

check_output "logline table is not working for defined columns" <<EOF
sc_bytes
134
46210
78929
EOF

# the value of a named group has its closing bracket
cat > logline_named_group.log <<EOF
Nov  3 09:23:38 veridian app[1]: a: 1; b: Some(2); c: x (y) z; d: Foo()
EOF

run_test ${lnav_test} -n \
    -c ";select a, b, c, d from logline" \
    -c ':write-csv-to -' \
    logline_named_group.log

check_output "named groups in the logline table are not working" <<EOF
a,b,c,d
1,Some(2),x (y) z,Foo()
EOF


run_test ${lnav_test} -n \
    -c ':goto 1' \
    -c ":summarize col_0" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_syslog.1

check_output "summarize is not working" <<EOF
c_col_0,count_col_0
/auto/opt,1
EOF

# An error raised by an lnav function is a user_message that goes through
# SQLite as JSON, so the commands that run SQL have to turn it back into one.
run_cap_test ${lnav_test} -n \
    -c ":summarize raise_error('oops!','because')" \
    ${test_dir}/logfile_syslog.1


run_cap_test ${lnav_test} -n \
    -c ";update access_log set log_mark = 1 where sc_bytes > 60000" \
    -c ':write-to -' \
    ${test_dir}/logfile_access_log.0

export SQL_ENV_VALUE="foo bar,baz"

run_test ${lnav_test} -n \
    -c ';select $SQL_ENV_VALUE as val' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

check_output "env vars are not working in SQL" <<EOF
val
"foo bar,baz"
EOF


run_test ${lnav_test} -n \
    -c ";SELECT name,value FROM environ WHERE name = 'SQL_ENV_VALUE'" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

check_output "environ table is not working in SQL" <<EOF
name,value
SQL_ENV_VALUE,"foo bar,baz"
EOF


run_cap_test ${lnav_test} -n \
    -c ';INSERT INTO environ (name) VALUES (null)' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ';INSERT INTO environ (name, value) VALUES (null, null)' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO environ (name, value) VALUES ('', null)" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO environ (name, value) VALUES ('foo=bar', 'bar')" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO environ (name, value) VALUES ('SQL_ENV_VALUE', 'bar')" \
    ${test_dir}/logfile_access_log.0

run_test ${lnav_test} -n \
    -c ";INSERT OR IGNORE INTO environ (name, value) VALUES ('SQL_ENV_VALUE', 'bar')" \
    -c ";SELECT * FROM environ WHERE name = 'SQL_ENV_VALUE'" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

check_output "insert into environ table works" <<EOF
name,value
SQL_ENV_VALUE,"foo bar,baz"
EOF


run_test ${lnav_test} -n \
    -c ";REPLACE INTO environ (name, value) VALUES ('SQL_ENV_VALUE', 'bar')" \
    -c ";SELECT * FROM environ WHERE name = 'SQL_ENV_VALUE'" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

check_output "replace into environ table works" <<EOF
name,value
SQL_ENV_VALUE,bar
EOF


run_test ${lnav_test} -n \
    -c ";INSERT INTO environ (name, value) VALUES ('foo_env', 'bar')" \
    -c ';SELECT $foo_env as val' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

check_output "insert into environ table does not work" <<EOF
val
bar
EOF


run_test ${lnav_test} -n \
    -c ";UPDATE environ SET name='NEW_ENV_VALUE' WHERE name='SQL_ENV_VALUE'" \
    -c ";SELECT * FROM environ WHERE name like '%ENV_VALUE'" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

check_output "update environ table does not work" <<EOF
name,value
NEW_ENV_VALUE,"foo bar,baz"
EOF

# Renaming a variable onto one that already exists follows the conflict
# clause, like an insert does.
run_cap_test env TEST_COMMENT="rename environ conflict" ${lnav_test} -n \
    -c ";UPDATE environ SET name='HOME' WHERE name='SQL_ENV_VALUE'" \
    ${test_dir}/logfile_access_log.0

run_cap_test env TEST_COMMENT="rename environ or replace" ${lnav_test} -n \
    -c ";INSERT INTO environ (name, value) VALUES ('RENAME_DEST', 'dest')" \
    -c ";UPDATE OR REPLACE environ SET name='RENAME_DEST' WHERE name='SQL_ENV_VALUE'" \
    -c ";SELECT * FROM environ WHERE name IN ('RENAME_DEST', 'SQL_ENV_VALUE')" \
    ${test_dir}/logfile_access_log.0

run_cap_test env TEST_COMMENT="rename environ or ignore" ${lnav_test} -n \
    -c ";INSERT INTO environ (name, value) VALUES ('RENAME_DEST', 'dest')" \
    -c ";UPDATE OR IGNORE environ SET name='RENAME_DEST' WHERE name='SQL_ENV_VALUE'" \
    -c ";SELECT * FROM environ WHERE name IN ('RENAME_DEST', 'SQL_ENV_VALUE') ORDER BY name" \
    ${test_dir}/logfile_access_log.0


run_test ${lnav_test} -n \
    -c ";DELETE FROM environ WHERE name='SQL_ENV_VALUE'" \
    -c ";SELECT * FROM environ WHERE name like '%ENV_VALUE'" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

check_output "delete from environ table does not work" <<EOF
name,value
EOF


run_test ${lnav_test} -n \
    -c ';DELETE FROM environ' \
    -c ';SELECT * FROM environ' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

check_output "delete environ table does not work" <<EOF
name,value
EOF

${lnav_test} -n -c ';.schema' ${test_dir}/logfile_access_log.0 | \
    run_cap_test env TEST_NAME=schema_dump head -n21

run_cap_test ${lnav_test} -n \
    -c ";select * from nonexistent_table" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";delete from access_log" \
    ${test_dir}/logfile_access_log.0

touch -t 201504070732 ${test_dir}/logfile_pretty.0
run_test ${lnav_test} -n \
    -c ":goto 1" \
    -c ":partition-name middle" \
    -c ":goto 21" \
    -c ":partition-name end" \
    -c ";select log_line,log_part,log_time from syslog_log" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_pretty.0

check_output "partition-name does not work" <<EOF
log_line,log_part,log_time
0,<NULL>,2015-04-07 00:49:42.000000
1,middle,2015-04-07 05:49:53.000000
18,middle,2015-04-07 07:31:56.000000
20,middle,2015-04-07 07:31:56.000000
21,end,2015-04-07 07:31:56.000000
22,end,2015-04-07 07:32:56.000000
EOF

run_cap_test ${lnav_test} -n \
    -c ":goto 1" \
    -c ":partition-name middle" \
    -c ":goto 21" \
    -c ":partition-name end" \
    -c ":goto 0" \
    -c ":next-section" \
    -c ";SELECT log_top_line()" \
    -c ":write-csv-to -" \
    -c ":switch-to-view log" \
    -c ":next-section" \
    -c ";SELECT log_top_line()" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_pretty.0

run_test ${lnav_test} -n \
    -c ":goto 1" \
    -c ":partition-name middle" \
    -c ":clear-partition" \
    -c ";select log_line, log_part from access_log" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.0

check_output "clear-partition does not work" <<EOF
log_line,log_part
0,<NULL>
1,<NULL>
2,<NULL>
EOF

run_test ${lnav_test} -n \
    -c ":goto 1" \
    -c ":partition-name middle" \
    -c ":goto 2" \
    -c ":clear-partition" \
    -c ";select log_line, log_part from access_log" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.0

check_output "clear-partition does not work when in the middle of a part" <<EOF
log_line,log_part
0,<NULL>
1,<NULL>
2,<NULL>
EOF

# test the partitions defined in the format
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ";SELECT log_line, log_part, log_body FROM syslog_log" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_partitions.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM openam_log" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_openam.0

touch -t 200711030000 ${srcdir}/logfile_for_join.0

run_cap_test ${lnav_test} -d "/tmp/lnav.err" -n \
    -c ";select log_line, col_0 from logline" \
    ${test_dir}/logfile_for_join.0

run_cap_test ${lnav_test} -d "/tmp/lnav.err" -n \
    -c ";select col_0 from logline where log_line > 4" \
    ${test_dir}/logfile_for_join.0

run_test ${lnav_test} -d "/tmp/lnav.err" -n \
    -c ":goto 1" \
    -c ":create-logline-table join_group" \
    -c ":goto 2" \
    -c ";select logline.log_line as llline, join_group.log_line as jgline from logline, join_group where logline.col_0 = join_group.col_2" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_for_join.0

check_output "create-logline-table is not working" <<EOF
llline,jgline
2,1
2,8
9,1
9,8
EOF

# The log tables take a log_line IN list whole, its rows in order (NULLs and
# rows that aren't in the table left out): a format's table, a search table
# (every match in a listed line), and a logline table, which takes log_line's
# constraints though it has no indexes.
run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line FROM access_log WHERE log_line IN (2, 0, 99, NULL) ORDER BY log_line DESC" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":create-search-table digits (?<d>\d)" \
    -c ";SELECT log_line, d FROM digits WHERE log_line IN (2, 0) AND d = '5'" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":goto 1" \
    -c ":create-logline-table join_group" \
    -c ";SELECT log_line FROM join_group WHERE log_line IN (8, 1, 2, NULL) ORDER BY log_line DESC" \
    -c ':write-csv-to -' \
    -c ";SELECT log_line FROM join_group WHERE log_line IN (1, 8) AND log_line < 5" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_for_join.0


run_cap_test ${lnav_test} -n \
    -c ";select log_body from syslog_log where log_procname = 'automount'" \
    < ${test_dir}/logfile_syslog.0

run_cap_test ${lnav_test} -n \
    -c ";select log_body from syslog_log where log_procname = 'sudo'" \
    < ${test_dir}/logfile_syslog.0

# Create a dummy database for the next couple of tests to consume.
touch empty
rm simple-db.db
run_test ${lnav_test} -n \
    -c ";ATTACH DATABASE 'simple-db.db' as 'db'" \
    -c ";CREATE TABLE IF NOT EXISTS db.person ( id integer PRIMARY KEY, first_name text, last_name, age integer )" \
    -c ";INSERT INTO db.person(id, first_name, last_name, age) VALUES (0, 'Phil', 'Myman', 30)" \
    -c ";INSERT INTO db.person(id, first_name, last_name, age) VALUES (1, 'Lem', 'Hewitt', 35)" \
    -c ";DETACH DATABASE 'db'" \
    empty

check_output "Could not create db?" <<EOF
EOF

# Test to see if lnav can recognize a sqlite3 db file passed in as an argument.
run_cap_test ${lnav_test} -n -c ";select * from person order by age asc" \
    simple-db.db

# Test to see if lnav can recognize a sqlite3 db file passed in as an argument.
# XXX: Need to pass in a file, otherwise lnav keeps trying to open syslog
# and we might not have sufficient privileges on the system the tests are being
# run on.
run_cap_test ${lnav_test} -n \
    -c ";attach database 'simple-db.db' as 'db'" \
    -c ';select * from person order by age asc' \
    empty

# Test to see if we can attach a database in LNAVSECURE mode.
export LNAVSECURE=1

run_cap_test ${lnav_test} -n \
    -c ";attach database 'simple-db.db' as 'db'" \
    empty

run_cap_test ${lnav_test} -n \
    -c ";attach database ':memdb:' as 'db'" \
    empty

run_cap_test ${lnav_test} -n \
    -c ";attach database '/tmp/memdb' as 'db'" \
    empty

run_cap_test ${lnav_test} -n \
    -c ";attach database 'file:memdb?cache=shared' as 'db'" \
    empty

unset LNAVSECURE

#touch -t 201503240923 ${test_dir}/logfile_syslog_with_access_log.0
#run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
#    -c ";select * from access_log" \
#    -c ':write-csv-to -' \
#    ${test_dir}/logfile_syslog_with_access_log.0

run_test ${lnav_test} -n \
    -c ";select log_text from generic_log" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_multiline.0

check_output "multiline data is not right?" <<EOF
[
    {
        "log_text": "2009-07-20 22:59:27,672:DEBUG:Hello, World!\n  How are you today?"
    },
    {
        "log_text": "2009-07-20 22:59:30,221:ERROR:Goodbye, World!"
    }
]
EOF

run_test ${lnav_test} -n \
    -c ";select log_text from generic_log where log_line = 1" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_multiline.0

check_output "able to select a continued line?" <<EOF
[

]
EOF


run_cap_test ${lnav_test} -n \
    -c ":create-search-table est_size estimated size (?<size>\d+\.\d+ \w+)" \
    -c ";SELECT log_line, size FROM est_size ORDER BY size DESC" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_spark.0


run_test ${lnav_test} -n \
    -c ":create-search-table search_test1 (\w+), world!" \
    -c ";select col_0 from search_test1" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_multiline.0

check_output "create-search-table is not working?" <<EOF
col_0
Hello
Goodbye
EOF

run_test ${lnav_test} -n \
    -c ":create-search-table search_test1 (\w+), World!" \
    -c ";select col_0 from search_test1 where log_line > 0" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_multiline.0

check_output "create-search-table is not working with where clause?" <<EOF
col_0
Goodbye
EOF

run_test ${lnav_test} -n \
    -c ":create-search-table search_test1 (?<word>\w+), World!" \
    -c ";select word, typeof(word) from search_test1" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_multiline.0

check_output "create-search-table is not working?" <<EOF
word,typeof(word)
Hello,text
Goodbye,text
EOF

run_test ${lnav_test} -n \
    -c ":create-search-table search_test1 eth(?<ethnum>\d+)" \
    -c ";select typeof(ethnum) from search_test1" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_syslog.2

check_output "regex type guessing is not working?" <<EOF
typeof(ethnum)
integer
integer
integer
EOF

run_cap_test ${lnav_test} -n \
    -c ":delete-search-table search_test1" \
    ${test_dir}/logfile_multiline.0

run_cap_test ${lnav_test} -n \
    -c ":create-logline-table search_test1" \
    -c ":delete-search-table search_test1" \
    ${test_dir}/logfile_multiline.0

run_cap_test ${lnav_test} -n \
    -c ":create-search-table search_test1 bad(" \
    ${test_dir}/logfile_multiline.0

# Deleting a search table only drops it from lnav_db, not a table with the
# same name in the main database.
run_cap_test ${lnav_test} -n \
    -c ";CREATE TABLE main.search_test1 (x)" \
    -c ";INSERT INTO main.search_test1 VALUES (42)" \
    -c ":create-search-table search_test1 GET" \
    -c ":delete-search-table search_test1" \
    -c ";SELECT (SELECT count(*) FROM main.search_test1) AS main_rows, (SELECT count(*) FROM lnav_db.sqlite_master WHERE name = 'search_test1') AS in_lnav_db" \
    ${test_dir}/logfile_access_log.0

NULL_GRAPH_SELECT_1=$(cat <<EOF
;SELECT value FROM (
              SELECT 10 as value
    UNION ALL SELECT null as value)
EOF
)

run_test ${lnav_test} -n \
    -c "$NULL_GRAPH_SELECT_1" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_multiline.0

check_output "number column with null does not work?" <<EOF
value
10
<NULL>
EOF

run_test ${lnav_test} -n \
    -c ";SELECT regexp_capture.content FROM access_log, regexp_capture(access_log.cs_version, 'HTTP/(\d+\.\d+)') WHERE regexp_capture.capture_index = 1" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

check_output "joining log table with regexp_capture is not working?" <<EOF
content
1.0
1.0
1.0
EOF

run_cap_test ${lnav_test} -n \
    -c ';SELECT echoln(sc_bytes), 123 FROM access_log' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ';SELECT lnav_top_file()' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view db' \
    -c ';SELECT lnav_top_file()' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -Nn \
     -c ";select *,case match_index when 2 then replicate('abc', 1000) else '' end from regexp_capture_into_json('10;50;50;50;', '(\d+);')"

run_cap_test ${lnav_test} -n \
     -c ";.msgformats" \
     ${test_dir}/logfile_for_join.0

run_cap_test ${lnav_test} -Nn \
    -c ";SELECT log_line, sc_bytes, json_object('columns', json_object('sc_bytes', json_object('color', '#f00'))) AS __lnav_style__ FROM access_log"  \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -Nn \
    -c ";SELECT log_line, sc_bytes, json_object('columns', json_object('sc_ytes', json_object('color', '#f00'))) AS __lnav_style__ FROM access_log"  \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT bro_response_body_len AS bro_response_body_len1, humanize_file_size(bro_response_body_len) AS bro_response_body_len2 FROM bro_http_log ORDER BY bro_response_body_len DESC" \
    ${test_dir}/logfile_bro_http.log.0

run_cap_test ${lnav_test} -nN \
    -c ";SELECT '1us' AS Duration UNION ALL SELECT '500ms' UNION ALL SELECT '1s'"

run_cap_test env TEST_COMMENT="alignment demo" ${lnav_test} -nN -f- <<'EOF'
;SELECT 'left' AS "Alignment Demo", '{"columns": {"Alignment Demo": {"text-align": "start"}}}' AS __lnav_style__
 UNION ALL
 SELECT 'center', '{"columns": {"Alignment Demo": {"text-align": "center"}}}' AS __lnav_style__
 UNION ALL
 SELECT 'right', '{"columns": {"Alignment Demo": {"text-align": "end"}}}' AS __lnav_style__
:switch-to-view db
EOF

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM access_log" \
    -c ":hide-fields log_time" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM access_log" \
    -c ":hide-fields bad" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line FROM vmw_log WHERE log_opid = '7e1280cf'" \
    ${test_dir}/logfile_vpxd.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line_link FROM access_log WHERE log_line = 1" \
    -c ';SELECT log_line FROM access_log WHERE log_line_link = $log_line_link' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line_link FROM access_log WHERE log_line = 1" \
    -c ';SELECT log_line FROM access_log WHERE log_line_link > $log_line_link' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line_link FROM access_log WHERE log_line = 1" \
    -c ':switch-to-view log' \
    -c ':eval :goto $log_line_link' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM lnav_focused_msg" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_focused_msg SET log_mark = 1" \
    -c ":switch-to-view log" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line, log_src_file, log_src_line FROM all_logs" \
    ${test_dir}/logfile_glog.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM all_thread_ids" \
    ${test_dir}/logfile_glog.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM all_thread_ids" \
    ${test_dir}/logfile_generic.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM all_opids" \
    ${test_dir}/logfile_vpxd.0

# A thread_id constraint looks the threads up instead of listing them all;
# the rows match the unconstrained table's.
run_cap_test ${lnav_test} -n \
    -c ";SELECT (SELECT count(*) FROM all_thread_ids WHERE thread_id = (SELECT min(thread_id) FROM all_thread_ids)) AS eq_rows, (SELECT total FROM all_thread_ids WHERE thread_id = (SELECT min(thread_id) FROM all_thread_ids)) = (SELECT total FROM (SELECT * FROM all_thread_ids) WHERE thread_id = (SELECT min(thread_id) FROM all_thread_ids)) AS eq_same, (SELECT count(*) FROM all_thread_ids WHERE thread_id = 'no-such-thread') AS missing_rows, (SELECT count(*) FROM all_thread_ids WHERE thread_id IN (SELECT thread_id FROM all_thread_ids LIMIT 2)) AS in_rows, (SELECT sum(total) FROM all_thread_ids WHERE thread_id IN (SELECT thread_id FROM all_thread_ids)) = (SELECT sum(total) FROM all_thread_ids) AS in_same" \
    ${test_dir}/logfile_vpxd.0

# all_thread_ids' hidden earliest_usecs/latest_usecs are earliest/latest in
# microseconds.  A query with an ORDER BY skips the table's own sort by time
# (SQLite sorts it anyway) and still comes out in its order.
run_test ${lnav_test} -n \
    -c ";SELECT count(*) AS n, sum(earliest_usecs = CAST(strftime('%s', earliest) AS INTEGER) * 1000000 + CAST(substr(earliest, 21, 6) AS INTEGER)) AS same_earliest, sum(latest_usecs = CAST(strftime('%s', latest) AS INTEGER) * 1000000 + CAST(substr(latest, 21, 6) AS INTEGER)) AS same_latest, (SELECT group_concat(thread_id) FROM (SELECT thread_id FROM all_thread_ids ORDER BY total DESC, thread_id)) IS (SELECT group_concat(thread_id) FROM (SELECT thread_id FROM (SELECT * FROM all_thread_ids LIMIT -1) ORDER BY total DESC, thread_id)) AS same_order FROM all_thread_ids" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_vpxd.0

check_output "all_thread_ids' microsecond columns or ordered rows differ?" <<EOF
n,same_earliest,same_latest,same_order
7,7,7,1
EOF

# all_opids' hidden earliest_usecs/latest_usecs are earliest/latest in
# microseconds.  A query with an ORDER BY skips the table's own sort by time
# and still comes out in its order, and descriptions (made into text only when
# read) are the same either way.
run_test ${lnav_test} -n \
    -c ";SELECT count(*) AS n, sum(earliest_usecs = CAST(strftime('%s', earliest) AS INTEGER) * 1000000 + CAST(substr(earliest, 21, 6) AS INTEGER)) AS same_earliest, sum(latest_usecs = CAST(strftime('%s', latest) AS INTEGER) * 1000000 + CAST(substr(latest, 21, 6) AS INTEGER)) AS same_latest, (SELECT group_concat(opid || ':' || coalesce(description, '')) FROM (SELECT opid, description FROM all_opids ORDER BY total DESC, opid)) IS (SELECT group_concat(opid || ':' || coalesce(description, '')) FROM (SELECT opid, description FROM (SELECT * FROM all_opids LIMIT -1) ORDER BY total DESC, opid)) AS same_order, count(description) AS described FROM all_opids" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_vpxd.0

check_output "all_opids' microsecond columns, ordered rows, or descriptions differ?" <<EOF
n,same_earliest,same_latest,same_order,described
7,7,7,1,5
EOF

# An opid constraint looks the opids up instead of listing them all; the
# rows match the unconstrained table's.
run_cap_test ${lnav_test} -n \
    -c ";SELECT (SELECT count(*) FROM all_opids WHERE opid = (SELECT min(opid) FROM all_opids)) AS eq_rows, (SELECT total FROM all_opids WHERE opid = (SELECT min(opid) FROM all_opids)) = (SELECT total FROM (SELECT * FROM all_opids) WHERE opid = (SELECT min(opid) FROM all_opids)) AS eq_same, (SELECT count(*) FROM all_opids WHERE opid = 'no-such-opid') AS missing_rows, (SELECT count(*) FROM all_opids WHERE opid IN (SELECT opid FROM all_opids LIMIT 3)) AS in_rows, (SELECT sum(total) FROM all_opids WHERE opid IN (SELECT opid FROM all_opids)) = (SELECT sum(total) FROM all_opids) AS in_same" \
    ${test_dir}/logfile_vpxd.0

# all_thread_opids has a row per thread and opid with the same counts and
# times as grouping all_logs by both, and looks threads up with = and IN.
run_test ${lnav_test} -n \
    -c ";CREATE TEMP TABLE a AS SELECT log_thread_id AS th, log_opid AS op, count(*) AS n, min(log_time_usecs) AS lo, max(log_time_usecs) AS hi, sum(log_level IN ('error', 'critical', 'fatal')) AS e, sum(log_level = 'warning') AS w FROM all_logs GROUP BY 1, 2" \
    -c ";CREATE TEMP TABLE b AS SELECT thread_id AS th, opid AS op, total AS n, earliest_usecs AS lo, latest_usecs AS hi, errors AS e, warnings AS w FROM all_thread_opids" \
    -c ";SELECT (SELECT count(*) FROM b) AS pairs, (SELECT count(*) FROM (SELECT * FROM a EXCEPT SELECT * FROM b)) AS only_logs, (SELECT count(*) FROM (SELECT * FROM b EXCEPT SELECT * FROM a)) AS only_table, (SELECT count(*) FROM all_thread_opids WHERE thread_id = (SELECT min(th) FROM b)) = (SELECT count(*) FROM b WHERE th = (SELECT min(th) FROM b)) AS eq_same, (SELECT count(*) FROM all_thread_opids WHERE thread_id IN (SELECT th FROM b WHERE th IS NOT NULL LIMIT 3)) = (SELECT count(*) FROM b WHERE th IN (SELECT th FROM b WHERE th IS NOT NULL LIMIT 3)) AS in_same, (SELECT count(*) FROM all_thread_opids WHERE thread_id = 'no-such-thread') AS missing, (SELECT count(description) FROM all_thread_opids) AS described" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_vpxd.0 \
    ${test_dir}/logfile_glog.0

check_output "all_thread_opids differs from grouping all_logs?" <<EOF
pairs,only_logs,only_table,eq_same,in_same,missing,described
14,0,0,1,1,0,5
EOF

# all_thread_ids and all_opids keep their rows merged across files between
# queries, until the LOG view's index or the id maps change: appended lines,
# an opid's description, and a line's opid set by hand all show up.
head -6 ${test_dir}/logfile_vpxd.0 > all_ids_cache.log
tail -n +7 ${test_dir}/logfile_vpxd.0 > all_ids_cache.rest
run_test ${lnav_test} -n \
    -c ";SELECT 'before' AS step, (SELECT count(*) FROM all_thread_ids) AS threads, (SELECT sum(total) FROM all_thread_ids) AS thread_total, (SELECT count(*) FROM all_opids) AS opids, (SELECT sum(total) FROM all_opids) AS opid_total, (SELECT sum(total) FROM all_thread_opids) AS pair_total" \
    -c ":write-csv-to -" \
    -c ":sh cat all_ids_cache.rest >> all_ids_cache.log" \
    -c ":rebuild" \
    -c ":rebuild" \
    -c ";SELECT 'appended' AS step, (SELECT count(*) FROM all_thread_ids) AS threads, (SELECT sum(total) FROM all_thread_ids) AS thread_total, (SELECT count(*) FROM all_opids) AS opids, (SELECT sum(total) FROM all_opids) AS opid_total, (SELECT sum(total) FROM all_thread_opids) AS pair_total" \
    -c ":write-csv-to -" \
    -c ";UPDATE all_opids SET description = 'changed' WHERE opid = (SELECT min(opid) FROM all_opids)" \
    -c ";SELECT (SELECT description FROM all_opids ORDER BY opid LIMIT 1) AS first_description" \
    -c ":write-csv-to -" \
    all_ids_cache.log

check_output "all_thread_ids or all_opids kept stale rows?" <<EOF
step,threads,thread_total,opids,opid_total,pair_total
before,3,6,3,6,6
step,threads,thread_total,opids,opid_total,pair_total
appended,7,12,7,12,12
first_description
changed
EOF

run_test ${lnav_test} -n \
    -c ";SELECT count(*) AS opids FROM all_opids" \
    -c ":write-csv-to -" \
    -c ";UPDATE all_logs SET log_opid = 'user-op' WHERE log_line = 0" \
    -c ";SELECT count(*) AS opids, sum(opid = 'user-op') AS user_op, (SELECT count(*) FROM all_thread_opids WHERE opid = 'user-op') AS user_pairs FROM all_opids" \
    -c ":write-csv-to -" \
    -c ";UPDATE all_logs SET log_opid = NULL WHERE log_line = 0" \
    -c ";SELECT count(*) AS opids FROM all_opids" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_generic.0

check_output "all_opids missed an opid set by hand?" <<EOF
opids
0
opids,user_op,user_pairs
1,1,1
opids
0
EOF

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM lnav_format_values WHERE format = 'access_log'" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT format, name, unit_suffix, unit_divisor FROM lnav_format_values WHERE unit_divisor != 1 AND format = 'haproxy_log'" \
    ${test_dir}/logfile_access_log.0

# A value can have several roles, like a thread ID that is also the subid.
run_cap_test ${lnav_test} -n \
    -c ";SELECT format, name, roles, description FROM lnav_format_values WHERE format IN ('vmw_log', 'mysql_error_log') AND roles != '[]' ORDER BY format, name" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT name, count, text_count, min, max, mean, p50, p90, p99, distinct_estimate FROM lnav_file_value_stats" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT s.name, s.max / v.unit_divisor AS max, v.unit_suffix FROM lnav_file_value_stats AS s JOIN lnav_format_values AS v USING (format, name) WHERE v.unit_suffix IS NOT NULL" \
    ${test_dir}/logfile_access_log.0

# The last message is rolled back and scanned again when the file grows, which
# must not count it twice in the stats.
cp ${test_dir}/logfile_access_log.0 value_stats_append.0
chmod ug+w value_stats_append.0
run_cap_test ${lnav_test} -n \
    -c ":shexec tail -1 ${test_dir}/logfile_access_log.0 >> value_stats_append.0" \
    -c ":rebuild" \
    -c ":shexec tail -1 ${test_dir}/logfile_access_log.0 >> value_stats_append.0" \
    -c ":rebuild" \
    -c ";SELECT (SELECT count(*) FROM access_log) AS lines, (SELECT count FROM lnav_file_value_stats WHERE name = 'sc_bytes') AS sc_bytes_count, (SELECT text_count FROM lnav_file_value_stats WHERE name = 'c_ip') AS c_ip_count, (SELECT sum(total) FROM all_opids) AS opid_total" \
    value_stats_append.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM lnav_format_value_stats WHERE format = 'access_log' AND (count > 0 OR text_count > 0)" \
    ${test_dir}/logfile_access_log.0 \
    ${test_dir}/logfile_access_log.1

# A hidden file is not part of the combined stats.
run_cap_test ${lnav_test} -n \
    -c ":hide-file */logfile_access_log.1" \
    -c ";SELECT name, files, count, text_count FROM lnav_format_value_stats WHERE format = 'access_log' AND (count > 0 OR text_count > 0)" \
    ${test_dir}/logfile_access_log.0 \
    ${test_dir}/logfile_access_log.1

# Messages with source file/line fields still go in a logline table.
for i in 1 2 3 4 5; do
    echo "2026-10-08T23:20:2$i.572088-07:00 I t0 [34898::execute_sql-1] log_vtab_impl.cc:2238 table knows the $i lines for column 4"
done > logline-src-fields.0
run_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":create-logline-table src_fields" \
    -c ";SELECT count(*) AS n FROM src_fields" \
    -c ":write-csv-to -" \
    logline-src-fields.0

check_output "logline table misses messages with source fields?" <<EOF
n
5
EOF

# all_logs.log_format_values has the format's non-null values as JSON, with
# numbers as numbers.  (It's hidden, so the SELECT * outputs above don't have it.)
FORMAT_VALUES_CHECK=";SELECT jget(log_format_values, '/c_ip') AS c_ip, typeof(jget(log_format_values, '/sc_status')) AS status_type, json_type(log_format_values, '\$.cs_username') IS NULL AS no_null_user FROM all_logs WHERE log_line = 0"
run_test ${lnav_test} -n \
    -c "${FORMAT_VALUES_CHECK}" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.0

check_output "log_format_values does not have the format's values?" <<EOF
c_ip,status_type,no_null_user
192.168.202.254,integer,1
EOF


# The scan records each line's thread id and opid, so log_thread_id and
# log_opid don't read the message again.  They're the same as what reading it
# gives (log_format_values reads it first in the second subquery), for a text
# and a JSON format, past the lines read while the format is detected.
LINE_IDS_CHECK=";SELECT count(*) AS n, sum(c.th IS f.th) AS same_th, sum(c.op IS f.op) AS same_op, sum(c.th IS NOT NULL) AS th_set, sum(c.op IS NOT NULL) AS op_set FROM (SELECT log_line, log_thread_id AS th, log_opid AS op FROM all_logs) c JOIN (SELECT log_line, length(log_format_values) AS x, log_thread_id AS th, log_opid AS op FROM all_logs) f USING (log_line)"
for i in $(seq 40); do cat ${test_dir}/logfile_asterisk.0; done > line-ids-text.0
run_test ${lnav_test} -n \
    -c "${LINE_IDS_CHECK}" \
    -c ":write-csv-to -" \
    line-ids-text.0

check_output "cached thread ids or opids differ for a text format?" <<EOF
n,same_th,same_op,th_set,op_set
720,720,720,720,440
EOF

for i in $(seq 60); do cat ${test_dir}/logfile_postgres_json.json; done > line-ids-json.json
run_test ${lnav_test} -n \
    -c "${LINE_IDS_CHECK}" \
    -c ":write-csv-to -" \
    line-ids-json.json

check_output "cached thread ids or opids differ for a JSON format?" <<EOF
n,same_th,same_op,th_set,op_set
360,360,360,360,300
EOF

# Constraints on log_opid and log_thread_id are given to the log tables,
# which skip rows using the per-line ids.  Each count is paired with the
# same constraint on `+col`, which SQLite evaluates itself, so the two
# have to agree.
idx_scan_counts() {
    echo "(SELECT count(*) FROM all_logs WHERE $1 $2) AS $3, (SELECT count(*) FROM all_logs WHERE +$1 $2) AS $3_scan"
}

# vmw_log is a text format and bro a builtin one; both files are shorter
# than the number of lines that are checked against every format.
run_test ${lnav_test} -n \
    -c ";SELECT $(idx_scan_counts log_opid "= '7e1280cf'" eq), $(idx_scan_counts log_opid "IN ('7e1280cf', 'CmWpC33jXuKpXNLcie', 'nope')" in_list), $(idx_scan_counts log_opid "IN (NULL, 'SWI-66b629ff')" in_null), $(idx_scan_counts log_opid "IN (NULL)" only_null)" \
    -c ":write-csv-to -" \
    -c ";SELECT $(idx_scan_counts log_opid "IS NULL" is_null), $(idx_scan_counts log_opid "IS NOT NULL" not_null)" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_vmw_log.0 \
    ${test_dir}/logfile_bro_http.log.0 \
    ${test_dir}/logfile_java.0

check_output "log_opid constraints do not match the rows?" <<EOF
eq,eq_scan,in_list,in_list_scan,in_null,in_null_scan,only_null,only_null_scan
2,2,13,13,1,1,0,0
is_null,is_null_scan,not_null,not_null_scan
20,20,200,200
EOF

# The second message is out of order, so it is shown at the time of the first,
# which is after the time range kept for its ids.
cat > out-of-order-ids.0 <<EOF
2026-09-22 14:46:39,000 worker-1 operationID=op-a INFO com.example.Cache - first
2026-09-22 14:46:35,000 worker-2 operationID=op-b ERROR com.example.Cache - slow
2026-09-22 14:46:45,000 worker-1 operationID=op-c INFO com.example.Cache - last
EOF
touch -t 202609221500 out-of-order-ids.0
run_test ${lnav_test} -n \
    -c ";SELECT $(idx_scan_counts log_opid "= 'op-b'" op), $(idx_scan_counts log_opid "IN ('op-b', 'nope')" op_in), $(idx_scan_counts log_thread_id "= 'worker-2'" th)" \
    -c ":write-csv-to -" \
    -c ";SELECT log_time, log_body FROM all_logs WHERE log_opid = 'op-b'" \
    -c ":write-csv-to -" \
    -c ";SELECT earliest, latest, duration FROM all_opids WHERE opid = 'op-b'" \
    -c ":write-csv-to -" \
    out-of-order-ids.0

check_output "ids of an out-of-order message do not find it?" <<EOF
op,op_scan,op_in,op_in_scan,th,th_scan
1,1,1,1,1,1
log_time,log_body
2026-09-22 14:46:39.000000,slow
earliest,latest,duration
2026-09-22 14:46:35.000000,2026-09-22 14:46:35.000000,0
EOF

# The time ranges of the ids move with the messages when a file's times are
# adjusted, both ways of doing it, and go back when that's undone.
ADJUSTED_IDS=";SELECT $(idx_scan_counts log_opid "= 'op-b'" op), $(idx_scan_counts log_thread_id "= 'worker-2'" th), (SELECT earliest FROM all_opids WHERE opid = 'op-b') AS earliest, (SELECT earliest FROM all_thread_ids WHERE thread_id = 'worker-2') AS th_earliest"
run_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":adjust-log-time 2026-09-23 14:46:39" \
    -c "${ADJUSTED_IDS}" \
    -c ":write-csv-to -" \
    -c ":clear-adjusted-log-time" \
    -c "${ADJUSTED_IDS}" \
    -c ":write-csv-to -" \
    -c ";UPDATE lnav_file SET time_offset = -3600000" \
    -c "${ADJUSTED_IDS}" \
    -c ":write-csv-to -" \
    out-of-order-ids.0

check_output "ids do not move with their messages?" <<EOF
op,op_scan,th,th_scan,earliest,th_earliest
1,1,1,1,2026-09-23 14:46:35.000000,2026-09-23 14:46:35.000000
op,op_scan,th,th_scan,earliest,th_earliest
1,1,1,1,2026-09-22 14:46:35.000000,2026-09-22 14:46:35.000000
op,op_scan,th,th_scan,earliest,th_earliest
1,1,1,1,2026-09-22 13:46:35.000000,2026-09-22 13:46:35.000000
EOF

# Lines read after a file's times were adjusted are adjusted as well, which
# includes the last message, since it is scanned again when the file grows.
for offset in 3600000 -3600000; do
    cp out-of-order-ids.0 adjusted-append.0
    run_test ${lnav_test} -n \
        -c ";UPDATE lnav_file SET time_offset = ${offset}" \
        -c ":shexec echo '2026-09-22 14:46:50,000 worker-3 operationID=op-d INFO com.example.Cache - new' >> adjusted-append.0" \
        -c ":rebuild" \
        -c ";SELECT log_opid, timediff(log_time, '2026-09-22 14:46:00') AS since, (SELECT count(*) FROM all_logs AS o WHERE o.log_opid = l.log_opid) AS found FROM all_logs AS l" \
        -c ":write-csv-to -" \
        adjusted-append.0

    if test ${offset} -gt 0; then
        check_output "appended lines are not adjusted forward?" <<EOF
log_opid,since,found
op-a,3639,1
op-b,3639,1
op-c,3645,1
op-d,3650,1
EOF
    else
        check_output "appended lines are not adjusted back?" <<EOF
log_opid,since,found
op-a,-3561,1
op-b,-3561,1
op-c,-3555,1
op-d,-3550,1
EOF
    fi
done

# The time of a row can be on a line after its first, which is then given to
# the lines that were already adjusted.
head -1 ${test_dir}/logfile_win_events_message_first.csv > adjusted-rows.csv
run_test ${lnav_test} -n \
    -c ";UPDATE lnav_file SET time_offset = 3600000" \
    -c ":shexec tail -n +2 ${test_dir}/logfile_win_events_message_first.csv >> adjusted-rows.csv" \
    -c ":rebuild" \
    -c ":open ${test_dir}/logfile_win_events_message_first.csv" \
    -c ";SELECT count(*) > 0 AS has_rows, sum(timediff(a.log_time, b.log_time) = 3600) = count(*) AS adjusted FROM all_logs AS a, all_logs AS b WHERE a.log_path LIKE '%adjusted-rows.csv' AND b.log_path LIKE '%message_first.csv' AND a.log_file_line = b.log_file_line" \
    -c ":write-csv-to -" \
    adjusted-rows.csv

check_output "lines of a row are not adjusted together?" <<EOF
has_rows,adjusted
1,1
EOF

# When timestamps without a year roll over to the next one, the lines before
# that are moved back and the time ranges of their ids have to go with them.
cat > new-year-ids.0 <<EOF
Dec 30 10:00:00 host1 alpha[111]: first
Dec 30 10:00:01 host1 beta[222]: second
Dec 31 10:00:02 host1 alpha[111]: third
EOF
cp new-year-ids.0 new-year-append.0
cat >> new-year-ids.0 <<EOF
Jan  2 10:00:00 host1 gamma[333]: fourth
EOF
touch -t 202601021100 new-year-ids.0
touch -t 202512311200 new-year-append.0
NEW_YEAR_IDS=";SELECT o.opid, o.earliest = min(l.log_time) AS same_earliest, o.latest = max(l.log_time) AS same_latest, count(*) = (SELECT count(*) FROM all_logs WHERE log_opid = o.opid) AS same_count FROM all_opids AS o, all_logs AS l WHERE +l.log_opid = o.opid GROUP BY o.opid ORDER BY o.opid"
run_test ${lnav_test} -n \
    -c "${NEW_YEAR_IDS}" \
    -c ":write-csv-to -" \
    new-year-ids.0

check_output "ids do not move when the year rolls over?" <<EOF
opid,same_earliest,same_latest,same_count
alpha[111],1,1,1
beta[222],1,1,1
gamma[333],1,1,1
EOF

# The same, for ids from an earlier pass over a file that was also adjusted.
run_test ${lnav_test} -n \
    -c "${NEW_YEAR_IDS}" \
    -c ":write-csv-to -" \
    -c ";UPDATE lnav_file SET time_offset = 86400000" \
    -c ":shexec tail -1 new-year-ids.0 >> new-year-append.0" \
    -c ":rebuild" \
    -c "${NEW_YEAR_IDS}" \
    -c ":write-csv-to -" \
    new-year-append.0

check_output "ids from before an append do not move when the year rolls over?" <<EOF
opid,same_earliest,same_latest,same_count
alpha[111],1,1,1
beta[222],1,1,1
opid,same_earliest,same_latest,same_count
alpha[111],1,1,1
beta[222],1,1,1
gamma[333],1,1,1
EOF

# The times in this file are relative until the line with the clock time is
# reached.  The time ranges of the ids have to move with the lines before it.
run_test ${lnav_test} -n \
    -c ";SELECT t.earliest = m.lo AS same_earliest, t.latest = m.hi AS same_latest FROM all_thread_ids t, (SELECT min(log_time) AS lo, max(log_time) AS hi FROM all_logs) m" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_dmesg.0

check_output "ids do not move when an anchor time is found?" <<EOF
same_earliest,same_latest
1,1
EOF

run_test ${lnav_test} -n \
    -c ";SELECT $(idx_scan_counts log_thread_id "= 'Thread-6'" eq), $(idx_scan_counts log_thread_id "IN ('main', 'Thread-6', 'nope')" in_list), $(idx_scan_counts log_thread_id "IN (NULL, 'main')" in_null)" \
    -c ":write-csv-to -" \
    -c ";SELECT $(idx_scan_counts log_thread_id "IS NULL" is_null), $(idx_scan_counts log_thread_id "IS NOT NULL" not_null)" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_java.0 \
    ${test_dir}/logfile_bro_http.log.0

check_output "log_thread_id constraints do not match the rows?" <<EOF
eq,eq_scan,in_list,in_list_scan,in_null,in_null_scan
3,3,14,14,11,11
is_null,is_null_scan,not_null,not_null_scan
197,197,20,20
EOF

# An opid set by hand is in the bookmark metadata rather than the line ids.
# Clearing it from one of its two lines leaves the other line's range.
run_test ${lnav_test} -n \
    -c ";UPDATE all_logs SET log_opid = 'myop' WHERE log_line IN (2, 5)" \
    -c ";SELECT $(idx_scan_counts log_opid "= 'myop'" eq), $(idx_scan_counts log_opid "IN ('myop', 'nope')" in_list), $(idx_scan_counts log_opid "IS NULL" is_null), $(idx_scan_counts log_opid "IS NOT NULL" not_null)" \
    -c ":write-csv-to -" \
    -c ";UPDATE all_logs SET log_opid = NULL WHERE log_line = 2" \
    -c ";SELECT $(idx_scan_counts log_opid "= 'myop'" eq), (SELECT total FROM all_opids WHERE opid = 'myop') AS total, (SELECT earliest = latest FROM all_opids WHERE opid = 'myop') AS one_line" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_java.0

check_output "log_opid constraints do not match an opid set by hand?" <<EOF
eq,eq_scan,in_list,in_list_scan,is_null,is_null_scan,not_null,not_null_scan
2,2,2,2,18,18,2,2
eq,eq_scan,total,one_line
1,1,1,1
EOF

# A result column whose values are all NULL is hidden in the DB view.
NULL_COL_QUERY="SELECT column1 AS a, column2 AS b, column3 AS c FROM (VALUES (1, NULL, 'x'), (2, NULL, 'y'))"
run_cap_test ${lnav_test} -n \
    -c ";${NULL_COL_QUERY}" \
    ${test_dir}/logfile_access_log.0

# :show-fields overrides the hiding.
run_cap_test ${lnav_test} -n \
    -c ";${NULL_COL_QUERY}" \
    -c ":show-fields b" \
    ${test_dir}/logfile_access_log.0

# Exports keep the hidden column.
run_cap_test ${lnav_test} -n \
    -c ";${NULL_COL_QUERY}" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.0

# A NULL in a single row is the answer, so it is shown.
run_cap_test ${lnav_test} -n \
    -c ";SELECT 1 AS a, NULL AS b" \
    ${test_dir}/logfile_access_log.0

# Columns are not all hidden when every value is NULL.
run_cap_test ${lnav_test} -n \
    -c ";SELECT column1 AS a, column2 AS b FROM (VALUES (NULL, NULL), (NULL, NULL))" \
    ${test_dir}/logfile_access_log.0

# A value in the last row keeps the column.
run_cap_test ${lnav_test} -n \
    -c ";SELECT column1 AS a, column2 AS b FROM (VALUES (1, NULL), (2, NULL), (3, 'z'))" \
    ${test_dir}/logfile_access_log.0

# The hiding can be turned off.
run_cap_test ${lnav_test} -n \
    -c ":config /ui/views/db/hide-null-columns false" \
    -c ";${NULL_COL_QUERY}" \
    -c ":reset-config /ui/views/db/hide-null-columns" \
    ${test_dir}/logfile_access_log.0
