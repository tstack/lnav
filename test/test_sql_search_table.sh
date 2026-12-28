#! /bin/bash

export TZ=UTC
export YES_COLOR=1

run_cap_test ${lnav_test} -n \
    -c ';SELECT * FROM procstate_procs' \
    ${test_dir}/logfile_procstate.0

run_cap_test ${lnav_test} -n \
    -c ';SELECT *,log_body FROM vpx_lro_begin' \
    ${test_dir}/logfile_vpxd.0

run_cap_test ${lnav_test} -n \
    -c ";select * from vpx_lro_begin where log_line > 3 and lro_id = 'lro-846064'" \
    -c ";select * from vpx_lro_begin where lro_id = 'lro-846064'" \
    ${test_dir}/logfile_vpxd.0

run_cap_test ${lnav_test} -n \
    -c ";select * from procstate_procs where cmd_name = '[kthreadd]'" \
    -c ";select * from procstate_procs where cmd_name = '[kthreadd]'" \
    ${test_dir}/logfile_procstate.0

touch -t 202211030923 ${test_dir}/logfile_syslog.3

run_cap_test ${lnav_test} -n \
    -c ':create-search-table asl_mod ASL Module "(?<name>[^"]+)"' \
    -c ';SELECT * FROM asl_mod' \
    ${test_dir}/logfile_syslog.3

run_cap_test ${lnav_test} -n \
    -c ':create-search-table asl_mod ASL Module "(?<name>[^"]+)"' \
    -c ";UPDATE lnav_views SET options = json_object('row-details', 'show') WHERE name = 'log'" \
    -c ":goto 2" \
    ${test_dir}/logfile_syslog.3

# Unnamed groups are shown with the names the table gives their columns.
run_cap_test ${lnav_test} -n \
    -c ':create-search-table asl_unnamed ASL Module "([^"]+)" (?<verb>\w+) (\w+)' \
    -c ";UPDATE lnav_views SET options = json_object('row-details', 'show') WHERE name = 'log'" \
    -c ":goto 2" \
    ${test_dir}/logfile_syslog.3

# A search table defined by the message's format shows the values of its
# captures, with <NULL> for a group that took no part in the match.
run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_views SET options = json_object('row-details', 'show') WHERE name = 'log'" \
    -c ":goto 3" \
    ${test_dir}/logfile_syslog.0

# A pattern that matches several times in the message shows each match, up
# to a limit.
run_cap_test ${lnav_test} -n \
    -c ':create-search-table words (?<word>[a-z]+)(?<digit>\d)?' \
    -c ";UPDATE lnav_views SET options = json_object('row-details', 'show') WHERE name = 'log'" \
    -c ":goto 0" \
    ${test_dir}/logfile_access_log.0

# The fields sudo can log, in the order it writes them, each in its own
# column.  The last line has no command and is not in the table.
run_cap_test ${lnav_test} -n \
    -c ';SELECT log_line, login, error_msg, host, tty, chroot, pwd, user, group_name, tsid, env, command, signal, exit, typeof(exit) AS exit_type FROM sudo_log' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_sudo.0

# The text of this generic_log message matches the sudo_log pattern, but the
# table only covers syslog_log messages, so the details panel leaves it out.
run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_views SET options = json_object('row-details', 'show') WHERE name = 'log'" \
    -c ":goto 0" \
    ${test_dir}/logfile_generic_sudo.0

run_cap_test ${lnav_test} -n \
    -c ';SELECT * FROM mysql_slow_stats' \
    ${test_dir}/logfile_mysql_slow.0

# A named search in the LOG view gets a search table of the same name.
run_cap_test env TEST_COMMENT='named search table' ${lnav_test} -n \
    -c ':create-named-search gpxe gPXE/(?<ver>[\d\.]+)' \
    -c ';SELECT log_line, ver FROM gpxe' \
    ${test_dir}/logfile_access_log.0

# Disabling the search leaves its table alone.
run_cap_test env TEST_COMMENT='disabled search table' ${lnav_test} -n \
    -c ':create-named-search gpxe gPXE' \
    -c ':disable-named-search gpxe' \
    -c ';SELECT count(*) FROM gpxe' \
    ${test_dir}/logfile_access_log.0

# Deleting the search drops its table.
run_cap_test env TEST_COMMENT='deleted search table' ${lnav_test} -n \
    -c ':create-named-search gpxe gPXE' \
    -c ':delete-named-search gpxe' \
    -c ';SELECT count(*) FROM gpxe' \
    ${test_dir}/logfile_access_log.0

# The table for a named search is driven by the search's own hits, so it has to
# agree with a plain search table for a pattern that matches within a line.
run_cap_test env TEST_COMMENT='named search table matches scan' ${lnav_test} -n \
    -c ':create-named-search gpxe gPXE/(?<ver>[\d\.]+)' \
    -c ':create-search-table gpxe_scan gPXE/(?<ver>[\d\.]+)' \
    -c ';SELECT (SELECT count(*) FROM gpxe) = (SELECT count(*) FROM gpxe_scan) AS same' \
    ${test_dir}/logfile_access_log.0

# A hit on a continuation line still has to bring in its message.
run_cap_test env TEST_COMMENT='named search table continuation' ${lnav_test} -n \
    -c ':create-named-search cont How are' \
    -c ';SELECT log_line FROM cont' \
    ${test_dir}/logfile_multiline.0

# Each match within a message is still its own row.
run_cap_test env TEST_COMMENT='named search table match_index' ${lnav_test} -n \
    -c ':create-named-search segs vmw/(?<seg>\w+)' \
    -c ';SELECT log_line, match_index, seg FROM segs' \
    ${test_dir}/logfile_access_log.0

# The hits are used whichever way the scan goes.
run_cap_test env TEST_COMMENT='named search table in reverse' ${lnav_test} -n \
    -c ':create-named-search segs vmw/(?<seg>\w+)' \
    -c ';SELECT log_line, match_index, seg FROM segs ORDER BY log_line DESC' \
    ${test_dir}/logfile_access_log.0

run_cap_test env TEST_COMMENT='named search table range in reverse' ${lnav_test} -n \
    -c ':create-named-search every GET' \
    -c ';SELECT log_line FROM every WHERE log_line BETWEEN 1 AND 2 ORDER BY log_line DESC' \
    ${test_dir}/logfile_access_log.0

# The hit is on a line after the one asked for.
run_cap_test env TEST_COMMENT='named search table hit past the range' ${lnav_test} -n \
    -c ':create-named-search cont How are' \
    -c ';SELECT m.log_line, (SELECT count(*) FROM cont WHERE log_line = m.log_line) AS n FROM all_logs AS m' \
    ${test_dir}/logfile_multiline.0

# Nothing has been searched yet when the lines of a script run right after each
# other, so the requests are all there and the table has to do the looking.
cat > named_search_unfinished.lnav <<'EOF'
:create-named-search unfinished GET
;SELECT name, hits, json_group_array(json(value)) AS reqs, max(key + 0) > 0 AS has_ids FROM lnav_view_searches, json_each(requests) WHERE json_extract(value, '$.stop') > 0
:write-json-to -
;SELECT group_concat(log_line) AS fwd FROM unfinished
:write-json-to -
;SELECT group_concat(log_line) AS rev FROM (SELECT log_line FROM unfinished ORDER BY log_line DESC)
:write-json-to -
EOF
run_cap_test env TEST_COMMENT='named search table before the search' ${lnav_test} -n \
    -f named_search_unfinished.lnav \
    -c ';SELECT hits, requests, typeof(requests) FROM lnav_view_searches' \
    ${test_dir}/logfile_access_log.0

# The name has to work as a table name.
run_cap_test env TEST_COMMENT='search name not an identifier' ${lnav_test} -n \
    -c ':create-named-search my-search gPXE' \
    ${test_dir}/logfile_access_log.0

# A name that is already taken by a table is refused.
run_cap_test env TEST_COMMENT='search name collides' ${lnav_test} -n \
    -c ':create-named-search access_log gPXE' \
    -c ';SELECT count(*) FROM lnav_view_searches' \
    ${test_dir}/logfile_access_log.0

# a branch reset group has fewer captures than groups in the pattern
run_cap_test ${lnav_test} -n \
    -c ':create-search-table st (?|(GET)|(POST))' \
    -c ';SELECT log_line, col_0, typeof(col_0) FROM st LIMIT 3' \
    ${test_dir}/logfile_access_log.0

# The second scan starts one line outside of what the first one indexed.
run_cap_test env TEST_COMMENT='reverse scan starting next to the index' ${lnav_test} -n \
    -c ':create-search-table st GET' \
    -c ';SELECT count(*) FROM st WHERE match_index = 0 AND log_line BETWEEN 0 AND 1' \
    -c ';SELECT log_line FROM st WHERE match_index = 0 AND log_line BETWEEN 0 AND 2 ORDER BY log_line DESC' \
    ${test_dir}/logfile_access_log.0

run_cap_test env TEST_COMMENT='reverse format table scan next to the index' ${lnav_test} -n \
    -c ";SELECT count(*) FROM access_log WHERE cs_method = 'GET' AND log_line BETWEEN 0 AND 1" \
    -c ";SELECT log_line FROM access_log WHERE cs_method = 'GET' AND log_line BETWEEN 0 AND 2 ORDER BY log_line DESC" \
    ${test_dir}/logfile_access_log.0

run_cap_test env TEST_COMMENT='forward format table scan next to the index' ${lnav_test} -n \
    -c ";SELECT count(*) FROM access_log WHERE cs_method = 'GET' AND log_line BETWEEN 1 AND 2" \
    -c ";SELECT log_line FROM access_log WHERE cs_method = 'GET' AND log_line BETWEEN 0 AND 2" \
    ${test_dir}/logfile_access_log.0

# The columns every log table has come from the message, not the pattern.
run_cap_test env TEST_COMMENT='common columns of a search table' ${lnav_test} -n \
    -c ':create-search-table st .' \
    -c ';SELECT s.log_line, s.log_opid, s.log_thread_id, s.log_opid IS a.log_opid AND s.log_thread_id IS a.log_thread_id AS same FROM st AS s JOIN all_logs AS a USING (log_line) WHERE s.match_index = 0 LIMIT 3' \
    ${test_dir}/logfile_vmw_log.0

run_cap_test env TEST_COMMENT='source columns of a search table' ${lnav_test} -n \
    -c ':create-search-table st .' \
    -c ';SELECT log_line, log_src_file, log_src_line, log_thread_id FROM st WHERE match_index = 0 LIMIT 3' \
    ${test_dir}/logfile_glog.0
