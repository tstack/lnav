#! /bin/bash

export TZ=UTC
export YES_COLOR=1
export DUMP_CRASH=1

run_cap_test ${lnav_test} -n \
    -c ":goto 1" \
    -c ":goto 0s" \
    ${test_dir}/logfile_access_log.0

# :goto expands variables, so a script can go to a location it was given, like
# a message's permalink from a caller that passes values as variables.  Rows 1
# and 2 have the same time, so the link's hash picks row 2.
run_cap_test env GOTO_TARGET="#msg00046f2b171e9640-v1:b05c1bdfe75cde41e151c89087e31951" \
    ${lnav_test} -n \
    -c ':goto $GOTO_TARGET' \
    -c ";SELECT log_msg_line() AS focused" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

run_cap_test env GOTO_TARGET=1 ${lnav_test} -n \
    -c ':goto $GOTO_TARGET' \
    -c ";SELECT log_msg_line() AS focused" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -nN \
    -c ":goto -1"

run_cap_test ${lnav_test} -nN \
    -c ":goto -1%"

run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":convert-time-to bad-zone" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":convert-time-to America/Los_Angeles" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -nN \
    -c ";SELECT ':echo Hello' || char(10) || ':echo World' AS cmds" \
    -c ':eval ${cmds}'

run_cap_test ${lnav_test} -nN \
    -c ":cd /bad-dir"

run_cap_test ${lnav_test} -nN \
    -c ":cd ${test_dir}/logfile_access_log.0"

run_cap_test ${lnav_test} -nN \
    -c ":cd ${test_dir}" \
    -c ":open logfile_access_log.0"

run_cap_test ${lnav_test} -nN \
    -c ":cd ${top_srcdir}" \
    -c ";SELECT * FROM environ WHERE name = 'PWD'" \
    -c ":write-json-to -"

run_cap_test ${lnav_test} -nN \
    -e "echo Hello, World!"

run_cap_test ${lnav_test} -nN \
    -e "echo Hello, World! > /dev/stderr"

run_cap_test ${lnav_test} -n \
    -c ":switch-to-view help" \
    ${test_dir}/logfile_access_log.0

run_cap_test env TZ=UTC ${lnav_test} -n \
    -c ":goto 2011-11-03 00:19:39" \
    -c ";SELECT log_top_line()" \
    ${test_dir}/logfile_bro_http.log.0

run_cap_test ${lnav_test} -n \
    -c ":goto 1" \
    -c ":mark" \
    -c ":hide-unmarked-lines" \
    -c ":goto 0" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":goto 1" \
    -c ":mark" \
    -c ":hide-unmarked-lines" \
    -c ":goto 0" \
    ${test_dir}/logfile_multiline.0

# marked lines are shown even when a filter-out matches them
run_cap_test ${lnav_test} -n \
    -c ":goto 1" \
    -c ":mark" \
    -c ":filter-out vmkboot" \
    -c ":goto 0" \
    ${test_dir}/logfile_access_log.0

# marked lines are shown even when a filter-in does not match them
run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":mark" \
    -c ":filter-in vmkernel" \
    -c ":goto 0" \
    ${test_dir}/logfile_access_log.0

# unmarking a line that a filter matches hides it
run_cap_test ${lnav_test} -n \
    -c ":goto 1" \
    -c ":mark" \
    -c ":filter-out vmk" \
    -c ":goto 1" \
    -c ":mark" \
    -c ":goto 0" \
    ${test_dir}/logfile_access_log.0

# lines marked by :mark-expr are shown through a filter-out
run_cap_test ${lnav_test} -n \
    -c ":mark-expr :sc_bytes = 46210" \
    -c ":filter-out GET" \
    ${test_dir}/logfile_access_log.0

# clearing the :mark-expr hides the lines it had matched
run_cap_test ${lnav_test} -n \
    -c ":filter-out vmk" \
    -c ":mark-expr :sc_bytes = 46210" \
    -c ":clear-mark-expr" \
    ${test_dir}/logfile_access_log.0

# marked lines are shown through :filter-expr
run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":mark" \
    -c ":filter-expr :sc_status = 404" \
    -c ":goto 0" \
    ${test_dir}/logfile_access_log.0

# marked lines are shown below the minimum log level
run_cap_test ${lnav_test} -n \
    -c ":goto 2" \
    -c ":mark" \
    -c ":set-min-log-level error" \
    -c ":goto 0" \
    ${test_dir}/logfile_access_log.0

# the time range still hides marked lines
run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":mark" \
    -c ":hide-lines-before 2009-07-20 22:59:27" \
    -c ":goto 0" \
    ${test_dir}/logfile_access_log.0

# a mark on a continuation line shows the whole message
run_cap_test ${lnav_test} -n \
    -c ":goto 1" \
    -c ":mark" \
    -c ":filter-out Hello" \
    -c ":goto 0" \
    ${test_dir}/logfile_multiline.0

# a :mark-expr match in a multi-line message shows the whole message
run_cap_test ${lnav_test} -n \
    -c ":mark-expr :log_body LIKE '%How are%'" \
    -c ":filter-out Hello" \
    ${test_dir}/logfile_multiline.0

# marked lines are shown through a filter-out with :hide-unmarked-lines
run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":mark" \
    -c ":goto 1" \
    -c ":mark" \
    -c ":filter-out vmkboot" \
    -c ":hide-unmarked-lines" \
    -c ":goto 0" \
    ${test_dir}/logfile_access_log.0

# the filter context is shown around marked lines
run_cap_test ${lnav_test} -n \
    -c ":goto 1" \
    -c ":mark" \
    -c ":filter-in fatal" \
    -c ":filter-context 1" \
    -c ":goto 0" \
    ${test_dir}/logfile_leveltest.0

# clearing the :mark-expr without a filter removes its marks
run_cap_test ${lnav_test} -n \
    -c ":mark-expr :sc_bytes = 46210" \
    -c ":clear-mark-expr" \
    -c ":goto 0" \
    -c ":next-mark user-expr" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":unix-time" \
    "${test_dir}/logfile_access_log.*"

run_cap_test ${lnav_test} -n \
    -c ":unix-time abc" \
    "${test_dir}/logfile_access_log.*"

run_cap_test env TZ=UTC ${lnav_test} -n \
    -c ":unix-time 1612072409" \
    "${test_dir}/logfile_access_log.*"

#run_cap_test env TZ=UTC ${lnav_test} -n \
#    -c ":unix-time 16120724091612072409" \
#    "${test_dir}/logfile_access_log.*"

run_cap_test env TZ=UTC ${lnav_test} -n \
    -c ":current-time" \
    "${test_dir}/logfile_access_log.*"

run_cap_test env TEST_COMMENT="unknown command with suggestions" \
    ${lnav_test} -n \
    -c ":writ-to" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":write-to" \
    "${test_dir}/logfile_access_log.*"

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ";SELECT 1 AS c1, 'Hello ' || char(10) || 'World!' AS c2" \
    -c ":write-csv-to -" \
    "${test_dir}/logfile_access_log.*"

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ";SELECT 1 AS c1, 'Hello, World!' AS c2" \
    -c ":write-table-to -" \
    "${test_dir}/logfile_access_log.*"

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ";SELECT 1 AS c1, 'Hello, World!' AS c2" \
    -c ":write-raw-to -" \
    "${test_dir}/logfile_access_log.*"

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":write-view-to -" \
    "${test_dir}/logfile_access_log.0"

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":write-view-to --anonymize -" \
    "${test_dir}/logfile_access_log.0"

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":write-view-to --anonymize -" \
    "${test_dir}/logfile_pretty.0"

run_cap_test ${lnav_test} -n \
    -c ":write-html-to -" \
    "${test_dir}/logfile_multiline.0"

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line, log_level FROM all_logs" \
    -c ":write-html-to --view=db -" \
    "${test_dir}/logfile_multiline.0"

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":filter-expr timeslice(:log_time_msecs, 'bad') is not null" \
    "${test_dir}/logfile_multiline.0"

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":filter-expr :log_text LIKE '%How are%'" \
    "${test_dir}/logfile_multiline.0"

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":filter-expr :log_msg_line_count > 1" \
    "${test_dir}/logfile_multiline.0"

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":filter-expr not json_contains(:log_tags, '#bad')" \
    -c ":goto 0" \
    -c ":tag #bad" \
    "${test_dir}/logfile_access_log.0"

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":filter-expr :sc_bytes > 2000" \
    "${test_dir}/logfile_access_log.*"

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":filter-expr :sc_bytes > 2000" \
    -c ":clear-filter-expr" \
    -c ":goto 0" \
    ${test_dir}/logfile_access_log.0

# Each expression must replace the one before it.  Three of them, because a
# filter is built before the one it replaces is released, so only the third
# can be handed the address the first had; the last two are the same so that
# the only way to get the first one's rows is to still be running it.
run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":filter-expr :log_body LIKE '%lookup%'" \
    -c ":filter-expr :log_body LIKE '%attempting%'" \
    -c ":filter-expr :log_body LIKE '%attempting%'" \
    -c ":goto 0" \
    ${test_dir}/logfile_syslog.0

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":filter-expr :sc_bytes # ff" \
    "${test_dir}/logfile_access_log.*"

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":goto 0" \
    -c ":close" \
    -c ":goto 0" \
    "${test_dir}/logfile_access_log.*"

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":goto 0" \
    -c ":hide-file" \
    ${test_dir}/logfile_access_log.*

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":goto 0" \
    -c ":next-mark error" \
    -c ":prev-location" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":goto 0" \
    -c ":next-mark error" \
    -c ":prev-location" \
    -c ":next-location" \
    ${test_dir}/logfile_access_log.0

printf 'history needle\nother line\n' | \
    run_cap_test ${lnav_test} -t -n \
    -c ':filter-in needle'

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":filter-in vmk" \
    -c ":disable-filter vmk" \
    -c ":goto 0" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":filter-in vmk" \
    -c ":disable-filter vmk" \
    -c ":enable-filter vmk" \
    -c ":goto 0" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":filter-in vmk" \
    -c ":rebuild" \
    -c ":reset-session" \
    -c ":rebuild" \
    -c ":goto 0" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -c ":goto 0" \
    -c ":filter-out vmk" \
    -c ":toggle-filtering" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":hide-fields log_time" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":hide-fields log_level" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":hide-fields foobar" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":hide-fields cs_uri_stem" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":hide-fields access_log.c_ip access_log.cs_uri_stem" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ':hide-fields log_time log_level' \
    ${test_dir}/logfile_generic.0

run_cap_test ${lnav_test} -f- -n < ${test_dir}/formats/scripts/multiline-echo.lnav

run_cap_test ${lnav_test} -n \
    -c ":config /bad/option" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -nvq \
    -c ":config /ui/clock-format" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -nv \
    -c ":config /ui/clock-format" \
    -c ":config /ui/clock-format abc" \
    -c ":config /ui/clock-format" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -nv \
    -c ":config /ui/clock-format abc" \
    -c ":reset-config /ui/clock-format" \
    -c ":config /ui/clock-format" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c "|${test_dir}/toplevel.lnav 123 456 789" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -f "nonexistent.lnav" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":adjust-log-time 2010-01-01T00:00:00" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":adjust-log-time -1h" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ':goto 2022-06-16Tabc' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ':goto 17:00:01.N' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":goto 1" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":goto -1" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":goto 2 hours later" \
    ${test_dir}/logfile_syslog_with_mixed_times.0

run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":goto 3:45" \
    ${test_dir}/logfile_syslog_with_mixed_times.0

run_cap_test ${lnav_test} -n \
    -c ":goto invalid" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":goto 1" \
    -c ":relative-goto -1" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":next-mark error" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":goto -1" \
    -c ":prev-mark error" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":next-mark foobar" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":filter-in vmk" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":filter-in vmk" \
    -c ":reset-session" \
    -c ":filter-in cgi" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":filter-in today" \
    ${test_dir}/logfile_multiline.0

run_cap_test ${lnav_test} -n \
    -c ":filter-out vmk" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":filter-out today" \
    ${test_dir}/logfile_multiline.0

cp ${test_dir}/logfile_multiline.0 logfile_append.0
chmod ug+w logfile_append.0

run_cap_test ${lnav_test} -n \
    -c ";update generic_log set log_mark=1" \
    -c ":filter-in Goodbye" \
    -c ":append-to logfile_append.0" \
    -c ":rebuild" \
    logfile_append.0

cp ${test_dir}/logfile_multiline.0 logfile_append.0
chmod ug+w logfile_append.0

run_cap_test ${lnav_test} -n -d /tmp/lnav-search.err \
    -c "/goodbye" \
    -c ";update generic_log set log_mark=1" \
    -c ":filter-in Goodbye" \
    -c ":append-to logfile_append.0" \
    -c ":rebuild" \
    -c ":next-mark search" \
    logfile_append.0

cp ${test_dir}/logfile_multiline.0 logfile_append.0
chmod ug+w logfile_append.0

run_cap_test ${lnav_test} -n \
    -c ":filter-out Goodbye" \
    -c ":shexec echo '2009-07-20 22:59:30,221:ERROR:Goodbye, World!' >> logfile_append.0" \
    -c ":rebuild" \
    logfile_append.0

cp ${test_dir}/logfile_multiline.0 logfile_append.0
chmod ug+w logfile_append.0

# Lines arriving after a search must not cost the search the hits it already
# found.  Nothing here may disturb the filters or force a full rebuild, since
# either one rescans everything and hides the problem.
run_cap_test ${lnav_test} -n \
    -c "/Goodbye" \
    -c ":shexec echo '2009-07-20 22:59:31,000:INFO:and another' >> logfile_append.0" \
    -c ":rebuild" \
    -c ":goto 0" \
    -c ":next-mark search" \
    logfile_append.0

cp ${test_dir}/logfile_multiline.0 logfile_append.0
chmod ug+w logfile_append.0

# The second round of new lines is where a stale idea of how far the search has
# got shows up, so the only line that matches here is the last one to arrive.
run_cap_test ${lnav_test} -n \
    -c "/zzz" \
    -c ":shexec echo '2009-07-20 22:59:31,000:INFO:nothing to see' >> logfile_append.0" \
    -c ":rebuild" \
    -c ":shexec echo '2009-07-20 22:59:32,000:INFO:zzz is here' >> logfile_append.0" \
    -c ":rebuild" \
    -c ":goto 0" \
    -c ":next-mark search" \
    logfile_append.0

cp ${test_dir}/logfile_multiline.0 logfile_append.0
chmod ug+w logfile_append.0

# A search created after lines have arrived is still run over the lines that
# were already there, not just the new ones.
run_cap_test ${lnav_test} -n \
    -c ":shexec echo '2009-07-20 22:59:31,000:INFO:Goodbye again' >> logfile_append.0" \
    -c ":rebuild" \
    -c ":create-named-search bye Goodbye" \
    -c ";SELECT log_line, log_named_searches FROM generic_log" \
    logfile_append.0

cp ${test_dir}/logfile_multiline.0 logfile_append.0
chmod ug+w logfile_append.0

# A continuation line that arrives later adds to the count of the message
# it continues.
run_cap_test ${lnav_test} -n \
    -c ":shexec echo '  and see you later' >> logfile_append.0" \
    -c ":rebuild" \
    -c ";SELECT log_line, log_msg_line_count FROM generic_log" \
    logfile_append.0

run_cap_test ${lnav_test} -n \
    -c ":filter-in avahi" \
    -c ":delete-filter avahi" \
    -c ":filter-in avahi" \
    -c ":filter-in dnsmasq" \
    ${test_dir}/logfile_filter.0

# More filters than the loglines keep the results of, so the last one's are
# kept in the filter state's mask.
run_cap_test ${lnav_test} -n \
    -c ":filter-out Joining" \
    -c ":filter-out relevant" \
    -c ":filter-out Registering" \
    -c ":filter-out started" \
    -c ":filter-out compile" \
    -c ":filter-out range" \
    -c ":filter-out sockets" \
    -c ":filter-out resolv" \
    -c ":filter-out nameserver" \
    ${test_dir}/logfile_filter.0

# Deleting filters kept in the loglines and in the mask brings their lines
# back.
run_cap_test ${lnav_test} -n \
    -c ":filter-out Joining" \
    -c ":filter-out relevant" \
    -c ":filter-out Registering" \
    -c ":filter-out started" \
    -c ":filter-out compile" \
    -c ":filter-out range" \
    -c ":filter-out sockets" \
    -c ":filter-out resolv" \
    -c ":filter-out nameserver" \
    -c ":delete-filter Registering" \
    -c ":delete-filter nameserver" \
    -c ":goto 0" \
    ${test_dir}/logfile_filter.0

# A line's log_filters has the filters from both places.
run_cap_test ${lnav_test} -n \
    -c ":filter-in dnsmasq" \
    -c ":filter-out nomatch2" \
    -c ":filter-out nomatch3" \
    -c ":filter-out nomatch4" \
    -c ":filter-out nomatch5" \
    -c ":filter-out nomatch6" \
    -c ":filter-out nomatch7" \
    -c ":filter-out nomatch8" \
    -c ":filter-in dhcp" \
    -c ";SELECT log_line, log_body, log_filters FROM syslog_log" \
    ${test_dir}/logfile_filter.0

run_cap_test ${lnav_test} -n \
    -c ":switch-to-view text" \
    -c ":filter-in World" \
    ${test_dir}/logfile_plain.0

run_cap_test ${lnav_test} -n \
    -c ":switch-to-view text" \
    -c ":filter-out World" \
    ${test_dir}/logfile_plain.0

#TOO_MANY_FILTERS=""
#for i in `seq 1 32`; do
#    TOO_MANY_FILTERS="$TOO_MANY_FILTERS -c ':filter-out $i'"
#done
#run_cap_test ${lnav_test} -d /tmp/lnav.err -n \
#    $TOO_MANY_FILTERS \
#    ${test_dir}/logfile_filter.0

run_cap_test ${lnav_test} -n \
    -c ":close" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":close" \
    -c ":close" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":open" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":close" \
    -c ":open ${test_dir}/logfile_multiline.0" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":close" \
    -c ":open /non-existent" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":goto 1" \
    -c ":write-screen-to -" \
    "${test_dir}/logfile_access_log.0"

run_cap_test ${lnav_test} -n \
    -c ";select * from access_log" \
    -c ':write-json-to -' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";select * from access_log" \
    -c ':write-jsonlines-to -' \
    ${test_dir}/logfile_access_log.0

run_cap_test env TEST_COMMENT="write-jsonlines-to for marked log lines" \
    ${lnav_test} -n \
    -c ":goto 0" \
    -c ":mark" \
    -c ":goto 2" \
    -c ":mark" \
    -c ":write-jsonlines-to -" \
    ${test_dir}/logfile_access_log.0

run_cap_test env TEST_COMMENT="write-jsonlines-to with comment and tag" \
    ${lnav_test} -n \
    -c ":goto 0" \
    -c ":mark" \
    -c ":comment this is a test comment" \
    -c ":tag #test-tag" \
    -c ":write-jsonlines-to -" \
    ${test_dir}/logfile_access_log.0

run_cap_test env TEST_COMMENT="write-jsonlines-to for JSON log format" \
    ${lnav_test} -n \
    -c ":goto 0" \
    -c ":mark" \
    -c ":goto 3" \
    -c ":mark" \
    -c ":write-jsonlines-to -" \
    ${test_dir}/logfile_bunyan.0

run_cap_test env TEST_COMMENT="write-jsonlines-to --all" \
    ${lnav_test} -n \
    -c ":write-jsonlines-to --all -" \
    ${test_dir}/logfile_access_log.0

run_cap_test env TEST_COMMENT="write-jsonlines-to with no marks errors" \
    ${lnav_test} -n \
    -c ":write-jsonlines-to -" \
    ${test_dir}/logfile_access_log.0

# By setting the LNAVSECURE mode before executing the command, we will disable
# the access to the write-json-to command and the output would just be the
# actual display of select query rather than json output.
export LNAVSECURE=1
run_cap_test env TEST_COMMENT="secure mode write test" ${lnav_test} -n \
    -c ";select * from access_log" \
    -c ':write-json-to /tmp/bad' \
    ${test_dir}/logfile_access_log.0

unset LNAVSECURE

run_cap_test ${lnav_test} -n \
    -c ":external-access 1 2 3" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":external-access abc" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":external-access --name=" \
    ${test_dir}/logfile_access_log.0

run_cap_test env LNAVSECURE=1 ${lnav_test} -n \
    -c ":external-access" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";update generic_log set log_mark=1" \
    -c ":pipe-to sed -e 's/World!/Bork!/g' -e 's/2009//g'" \
    ${test_dir}/logfile_multiline.0

run_cap_test ${lnav_test} -n \
    -c ":echo Hello, World!" \
    -c ":goto 2" \
    -c ":pipe-line-to sed -e 's/World!/Bork!/g' -e 's/2009//g'" \
    ${test_dir}/logfile_multiline.0

run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":pipe-line-to xargs echo \$cs_uri_stem \$sc_status - " \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ":goto 5" \
    -c ":pipe-line-to xargs echo \$log_raw_text \$log_level \$user - " \
    ${test_dir}/logfile_json.json

cat > pipe-shell-test.sh <<'EOF'
#!/bin/sh
echo used > pipe-shell-test.marker
exec /bin/sh "$@"
EOF
chmod +x pipe-shell-test.sh
rm -f pipe-shell-test.marker
run_test env SHELL="$PWD/pipe-shell-test.sh" ${lnav_test} -n \
    -c ":goto 0" \
    -c ":pipe-line-to cat" \
    ${test_dir}/logfile_access_log.0
run_test cat pipe-shell-test.marker
check_output "pipe-to did not use SHELL" <<EOF
used
EOF

run_cap_test ${lnav_test} -n \
    -c ":switch-to-view pretty" \
    ${test_dir}/textfile_json_one_line.0

run_cap_test ${lnav_test} -n \
    -c ":switch-to-view pretty" \
    ${test_dir}/textfile_json_one_line.0

run_cap_test ${lnav_test} -n \
    -c ":switch-to-view pretty" \
    -c ":goto 0" \
    ${test_dir}/textfile_quoted_json.0

run_cap_test ${lnav_test} -n \
    -c ":switch-to-view pretty" \
    ${test_dir}/logfile_vami.0

run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":switch-to-view pretty" \
    ${test_dir}/logfile_pretty.0

run_cap_test ${lnav_test} -n \
    -c ":set-min-log-level error" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":highlight foobar" \
    -c ":clear-highlight foobar" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":highlight-field --underline sc_status ^4.*" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":highlight-field --underline sc_status ^4.*" \
    -c ":highlight-field --bg-color=green sc_status ^2.*" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":highlight-field --underline sc_status ^4.*" \
    -c ":highlight-field --bg-color=green sc_status ^2.*" \
    -c ":clear-highlight-field sc_status" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":highlight-field --color=blah sc_status ^4.*" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":highlight-field sc_status ^(" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":highlight-field sc_status" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":clear-highlight foobar" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":highlight-field --underline arg" \
    ${test_dir}/logfile_grafana.0

run_cap_test ${lnav_test} -n \
    -c ":zoom-to 4-hour" \
    ${test_dir}/textfile_json_indented.0

cp ${test_dir}/logfile_rollover.1 logfile_rollover.1.live
chmod ug+w logfile_rollover.1.live
touch -t 200711030923 logfile_rollover.1.live

run_cap_test ${lnav_test} -n \
    -c ":shexec echo 'Jan  3 09:23:38 veridian automount[16442]: attempting to mount entry /auto/opt' >> logfile_rollover.1.live" \
    -c ":rebuild" \
    -c ":switch-to-view histogram" \
    -c ":goto 0" \
    logfile_rollover.1.live

run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":goto next year" \
    logfile_rollover.1.live

touch -t 200711030923 ${srcdir}/logfile_syslog.0
run_cap_test ${lnav_test} -n \
    -c ":switch-to-view histogram" \
    -c ":zoom-to 4-hour" \
    ${test_dir}/logfile_syslog.0

run_cap_test ${lnav_test} -n \
    -c ":switch-to-view histogram" \
    -c ":zoom-to 1-day" \
    ${test_dir}/logfile_syslog.0

run_cap_test ${lnav_test} -n \
    -c ":filter-in sudo" \
    -c ":switch-to-view histogram" \
    -c ":zoom-to 4-hour" \
    ${test_dir}/logfile_syslog.0

run_cap_test ${lnav_test} -n \
    -c ":mark-expr" \
    ${test_dir}/logfile_syslog.0

run_cap_test ${lnav_test} -n \
    -c ":mark-expr :log_procname lik" \
    ${test_dir}/logfile_syslog.0

run_cap_test ${lnav_test} -n \
    -c ":mark-expr :cs_uri_stem LIKE '%vmk%'" \
    -c ":write-to -" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":mark-expr :cs_uri_stem LIKE '%vmk%'" \
    -c ":clear-mark-expr" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ":mark-expr :log_body LIKE '%service%'" \
    ${test_dir}/logfile_json2.json

run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":mark" \
    -c ":switch-to-view histogram" \
    ${test_dir}/logfile_syslog.0

run_cap_test ${lnav_test} -n \
    -c ":mark" \
    -c "/vmw" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":toggle-sticky-header" \
    -c ":goto 4" \
    ${test_dir}/logfile_filter.0

run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":toggle-sticky-header" \
    -c ":goto 2" \
    -c ":toggle-sticky-header" \
    -c ":goto 6" \
    ${test_dir}/logfile_filter.0

run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":toggle-sticky-header" \
    -c ":goto 4" \
    -c ":goto 0" \
    -c ":toggle-sticky-header" \
    -c ":goto 4" \
    ${test_dir}/logfile_filter.0

run_cap_test ${lnav_test} -n \
    -c ":zoom-to bad" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -f ${test_dir}/multiline.lnav \
    ${test_dir}/logfile_access_log.0

printf "Hello, World!" | run_cap_test env TEST_COMMENT="text view" ${lnav_test} -n \
  -c ":switch-to-view text"

run_cap_test ${lnav_test} -Nnv \
    -c ":hide-lines-before badbadbad"

run_cap_test ${lnav_test} -Nnv \
    -c ":hide-lines-before 2009-07-20T22:59:29" \
    -c ":hide-lines-before"

run_cap_test ${lnav_test} -Nnv \
    -c ":hide-lines-after 2009-07-20T22:59:29" \
    -c ":hide-lines-after"

run_cap_test ${lnav_test} -Nnv \
    -c ":hide-lines-before 2009-07-20T22:00:29" \
    -c ":hide-lines-after 2009-07-20T22:59:29" \
    -c ":hide-lines-before"

run_cap_test ${lnav_test} -n \
    -c ":hide-lines-before 2009-07-20T22:59:29" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":hide-lines-after 2009-07-20T22:59:26" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":hide-lines-after 2009-07-20T22:59:26" \
    -c ":show-lines-before-and-after" \
    ${test_dir}/logfile_access_log.0

export XYZ="World"

run_cap_test ${lnav_test} -n \
    -c ':echo Hello, \$XYZ!' \
    ${test_dir}/logfile_access_log.0

export XYZ="World"

run_cap_test ${lnav_test} -n \
    -c ':echo -n Hello, ' \
    -c ':echo World!' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ':echo Hello, $XYZ!' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -H \
    -c ':filter-context 4'

# Naming the active search adopts its hits and then clears it, so the
# highlighted lines survive with the named search's own color.
run_cap_test ${lnav_test} -n \
    -c "/vmw" \
    -c ":create-named-search vmw" \
    -c ":goto 0" \
    -c ":next-mark search" \
    ${test_dir}/logfile_access_log.0

# A pattern can be given directly, with no search active.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search cgi cgi" \
    -c ":goto 2" \
    -c ":prev-mark search" \
    ${test_dir}/logfile_access_log.0

# The pattern is taken from after the name, even when the name ends with the
# same character that the pattern starts with.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search req q 500" \
    -c ";SELECT name, pattern FROM lnav_view_searches" \
    ${test_dir}/logfile_access_log.0

# A pattern that will not compile is searched for literally, but the search is
# still reported as it was typed rather than in its escaped form.
run_cap_test ${lnav_test} -n \
    -c "/foo[" \
    -c ";SELECT search FROM lnav_views WHERE name = 'log'" \
    ${test_dir}/logfile_access_log.0

# Naming an escaped search keeps working, since what is stored has to compile
# again on a session load.
run_cap_test ${lnav_test} -n \
    -c "/foo[" \
    -c ":create-named-search bracket" \
    -c ";SELECT name, pattern FROM lnav_view_searches" \
    ${test_dir}/logfile_access_log.0

# Leaving the pattern off hands the active search over to the named one, even
# when the search had to be escaped to compile.  Only the last query is what
# the view is showing, so this is a run of its own.
run_cap_test ${lnav_test} -n \
    -c "/foo[" \
    -c ":create-named-search bracket" \
    -c ";SELECT search FROM lnav_views WHERE name = 'log'" \
    ${test_dir}/logfile_access_log.0

# Spelling the pattern out keeps the active search, even when the two happen
# to be the same.  Only leaving the pattern off hands the search over.
run_cap_test ${lnav_test} -n \
    -c "/vmw" \
    -c ":create-named-search dup vmw" \
    -c ";SELECT name, search FROM lnav_views WHERE name = 'log'" \
    ${test_dir}/logfile_access_log.0

# Two named searches are active at once and get distinct colors.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search every vmw" \
    -c ":create-named-search one cgi" \
    ${test_dir}/logfile_access_log.0

# Deleting one search must not unmark a line that the other one still
# matches -- line 0 matches both 'vmw' and 'cgi'.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search every vmw" \
    -c ":create-named-search one cgi" \
    -c ":delete-named-search one" \
    -c ":goto 1" \
    -c ":prev-mark search" \
    ${test_dir}/logfile_access_log.0

# ... but deleting the last search matching a line does unmark it.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search one cgi" \
    -c ":delete-named-search one" \
    -c ":goto 1" \
    -c ":prev-mark search" \
    ${test_dir}/logfile_access_log.0

# Resetting the session deletes the named searches, so their marks go with
# them.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search every vmw" \
    -c ":create-named-search one cgi" \
    -c ":reset-session" \
    -c ":goto 0" \
    -c ":next-mark search" \
    ${test_dir}/logfile_access_log.0

# ... and the names and slots are free to be used again.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search every vmw" \
    -c ":reset-session" \
    -c ":create-named-search every vmw" \
    -c ";SELECT view_name, name, pattern FROM lnav_view_searches" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.0

# The details panel names the searches that matched the message.  Line 0
# matches both 'every' and 'one'...
run_cap_test ${lnav_test} -n \
    -c ":create-named-search every vmw" \
    -c ":create-named-search one cgi" \
    -c ";UPDATE lnav_views SET options = json_object('row-details', 'show') WHERE name = 'log'" \
    -c ":goto 0" \
    ${test_dir}/logfile_access_log.0

# ... and line 1 matches neither, so the section is left out.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search one cgi" \
    -c ";UPDATE lnav_views SET options = json_object('row-details', 'show') WHERE name = 'log'" \
    -c ":goto 1" \
    ${test_dir}/logfile_access_log.0

# Several hits in one message are listed as the distinct strings that
# matched.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search gwords g[a-z]+" \
    -c ";UPDATE lnav_views SET options = json_object('row-details', 'show') WHERE name = 'log'" \
    -c ":goto 0" \
    ${test_dir}/logfile_access_log.0

# The hit is on the second line of the message, but the details panel for
# the message still finds it.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search greeting today" \
    -c ";UPDATE lnav_views SET options = json_object('row-details', 'show') WHERE name = 'log'" \
    -c ":goto 0" \
    ${test_dir}/logfile_multiline.0

run_cap_test ${lnav_test} -n \
    -c ":create-named-search dup vmw" \
    -c ":create-named-search dup cgi" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":delete-named-search nonexistent" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":create-named-search noname" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":create-named-search bad (unclosed" \
    ${test_dir}/logfile_access_log.0

# The name is taken verbatim, so quoting it would only smuggle the quotes and
# the rest of the words into the name.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search 'my search' vmw" \
    ${test_dir}/logfile_access_log.0

# A disabled search stops highlighting and gives up its marks, but line 0 is
# still marked by the search that is left enabled.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search every vmw" \
    -c ":create-named-search one cgi" \
    -c ":disable-named-search one" \
    -c ":goto 1" \
    -c ":prev-mark search" \
    ${test_dir}/logfile_access_log.0

# ... and with nothing else matching the line, the mark goes away.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search one cgi" \
    -c ":disable-named-search one" \
    -c ":goto 1" \
    -c ":prev-mark search" \
    ${test_dir}/logfile_access_log.0

# Re-enabling puts the highlighting and the marks back without another scan.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search one cgi" \
    -c ":disable-named-search one" \
    -c ":enable-named-search one" \
    -c ":goto 1" \
    -c ":prev-mark search" \
    ${test_dir}/logfile_access_log.0

# A disabled search is left out of the log_named_searches column.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search every vmw" \
    -c ":create-named-search one cgi" \
    -c ":disable-named-search one" \
    -c ";SELECT log_line, log_named_searches FROM access_log" \
    ${test_dir}/logfile_access_log.0

# Marking a line rescans it for the metadata searches, which must not cost it
# the hits that were already found in its text.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search every vmw" \
    -c ":goto 0" \
    -c ":mark" \
    -c ";SELECT log_line, log_named_searches FROM access_log" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":create-named-search one cgi" \
    -c ":disable-named-search one" \
    -c ":disable-named-search one" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":disable-named-search nonexistent" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":enable-named-search nonexistent" \
    ${test_dir}/logfile_access_log.0

# Reopening a view builds a new source for it, so the searches have to be run
# again over the text that just arrived.  The search bookmark is what proves
# it, so the failure shows up on stderr as a jump that could not be made.
run_cap_test ${lnav_test} -n \
    -c ":toggle-view schema" \
    -c "/lnav_view_searches" \
    -c ":toggle-view schema" \
    -c ":toggle-view schema" \
    -c ":goto 0" \
    -c ":next-mark search" \
    -c ":switch-to-view log" \
    ${test_dir}/logfile_access_log.0

# The pretty view asks for rewritten lines, which replace the buffer that the
# shared ref for the line is a slice of.
run_cap_test ${lnav_test} -n \
    -c ":toggle-view pretty" \
    -c "/vmkboot" \
    -c ":goto 0" \
    -c ":next-mark search" \
    ${test_dir}/logfile_access_log.0

# The same reopen check as the schema view above -- the pretty view builds a new
# source every time it is opened, so the searches have to be run again over the
# text that just arrived.
run_cap_test ${lnav_test} -n \
    -c ":toggle-view pretty" \
    -c "/vmkboot" \
    -c ":toggle-view pretty" \
    -c ":toggle-view pretty" \
    -c ":goto 0" \
    -c ":next-mark search" \
    ${test_dir}/logfile_access_log.0

# logfile_glog.0 has 'log_if' on line 3 and 'array' on lines 4 and 5, so the
# two searches can be told apart by where a jump lands.  A focused search
# narrows the jump to its own hits, passing over the other search's line.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search warn log_if" \
    -c ":create-named-search arr array" \
    -c ":focus-search arr" \
    -c ":goto 0" \
    -c ":next-search-hit" \
    ${test_dir}/logfile_glog.0

# ... and with nothing focused the same jump stops on the nearer line,
# whichever search found it.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search warn log_if" \
    -c ":create-named-search arr array" \
    -c ":goto 0" \
    -c ":next-search-hit" \
    ${test_dir}/logfile_glog.0

# A name given to the jump narrows it without touching the focus.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search warn log_if" \
    -c ":create-named-search arr array" \
    -c ":goto 0" \
    -c ":next-search-hit arr" \
    ${test_dir}/logfile_glog.0

# Going backwards is narrowed the same way.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search warn log_if" \
    -c ":create-named-search arr array" \
    -c ":focus-search warn" \
    -c ":goto 6" \
    -c ":prev-search-hit" \
    ${test_dir}/logfile_glog.0

# The focused search is named when there are no more of its hits that way.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search warn log_if" \
    -c ":create-named-search arr array" \
    -c ":focus-search warn" \
    -c ":goto 4" \
    -c ":next-search-hit" \
    ${test_dir}/logfile_glog.0

# :focus-search with no name goes back to moving through all of the searches.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search warn log_if" \
    -c ":create-named-search arr array" \
    -c ":focus-search arr" \
    -c ":focus-search" \
    -c ":goto 0" \
    -c ":next-search-hit" \
    ${test_dir}/logfile_glog.0

# From the last line no search has a hit ahead, so the message names whichever
# search the cycle has landed on.  The first stop is the first named search,
# since there is no active search to come before it.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search warn log_if" \
    -c ":create-named-search arr array" \
    -c ":focus-next-search" \
    -c ":goto 6" \
    -c ":next-search-hit" \
    ${test_dir}/logfile_glog.0

run_cap_test ${lnav_test} -n \
    -c ":create-named-search warn log_if" \
    -c ":create-named-search arr array" \
    -c ":focus-next-search" \
    -c ":focus-next-search" \
    -c ":goto 6" \
    -c ":next-search-hit" \
    ${test_dir}/logfile_glog.0

# ... and the cycle comes back around to all of them, which have no name.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search warn log_if" \
    -c ":create-named-search arr array" \
    -c ":focus-next-search" \
    -c ":focus-next-search" \
    -c ":focus-next-search" \
    -c ":goto 6" \
    -c ":next-search-hit" \
    ${test_dir}/logfile_glog.0

# An active search is a stop of its own, ahead of the named searches, so the
# jump follows it rather than the named search's earlier line.
run_cap_test ${lnav_test} -n \
    -c "/array" \
    -c ":create-named-search warn log_if" \
    -c ":focus-next-search" \
    -c ":goto 0" \
    -c ":next-search-hit" \
    ${test_dir}/logfile_glog.0

# Cycling backwards from nothing focused lands on the last search.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search warn log_if" \
    -c ":create-named-search arr array" \
    -c ":focus-prev-search" \
    -c ":goto 6" \
    -c ":next-search-hit" \
    ${test_dir}/logfile_glog.0

# A disabled search is not a stop in the cycle, so the first stop is the one
# that is still enabled.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search warn log_if" \
    -c ":create-named-search arr array" \
    -c ":disable-named-search warn" \
    -c ":focus-next-search" \
    -c ":goto 6" \
    -c ":next-search-hit" \
    ${test_dir}/logfile_glog.0

# Disabling the focused search drops the focus, so the jump moves through what
# is left instead of a slot that is no longer highlighted.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search warn log_if" \
    -c ":create-named-search arr array" \
    -c ":focus-search arr" \
    -c ":disable-named-search arr" \
    -c ":goto 0" \
    -c ":next-search-hit" \
    ${test_dir}/logfile_glog.0

# Deleting the focused search drops the focus as well; its slot can be handed
# to another search.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search warn log_if" \
    -c ":create-named-search arr array" \
    -c ":focus-search arr" \
    -c ":delete-named-search arr" \
    -c ":goto 0" \
    -c ":next-search-hit" \
    ${test_dir}/logfile_glog.0

run_cap_test ${lnav_test} -n \
    -c ":focus-search nonexistent" \
    ${test_dir}/logfile_glog.0

# A disabled search cannot be focused, since it is not being highlighted.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search arr array" \
    -c ":disable-named-search arr" \
    -c ":focus-search arr" \
    ${test_dir}/logfile_glog.0

run_cap_test ${lnav_test} -n \
    -c ":next-search-hit nonexistent" \
    ${test_dir}/logfile_glog.0

# With nothing to focus, the cycle stays where it is.
run_cap_test ${lnav_test} -n \
    -c ":focus-next-search" \
    ${test_dir}/logfile_glog.0

# Only a script can report its progress.
run_cap_test ${lnav_test} -n \
    -c ":progress 1 2 typed" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":progress 3 2 more done than there are" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":progress 1 2" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":progress" \
    ${test_dir}/logfile_access_log.0

# Only a script can clear its progress.
run_cap_test ${lnav_test} -n \
    -c ":clear-progress" \
    ${test_dir}/logfile_access_log.0

# An unknown command doesn't suggest one only a script can run.
run_cap_test ${lnav_test} -n \
    -c ":clear-progres" \
    ${test_dir}/logfile_access_log.0

# The nickname commands act on the focused message in the LOG view, and only on
# its operation or its thread.
NICKNAMES=";SELECT (SELECT group_concat(opid || '=' || nickname) FROM all_opids WHERE nickname IS NOT NULL) AS ops, (SELECT group_concat(thread_id || '=' || nickname) FROM all_thread_ids WHERE nickname IS NOT NULL) AS threads"
run_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":name-opid  first login " \
    -c ":name-thread the first" \
    -c "${NICKNAMES}" \
    -c ":write-csv-to -" \
    -c ":switch-to-view log" \
    -c ":name-opid renamed" \
    -c ":clear-thread-name" \
    -c "${NICKNAMES}" \
    -c ":write-csv-to -" \
    -c ":switch-to-view log" \
    -c ":clear-opid-name" \
    -c "${NICKNAMES}" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_vpxd.0

check_output "the nickname commands do not work in the LOG view?" <<EOF
ops,threads
7e1280cf=first login,45715=the first
ops,threads
7e1280cf=renamed,<NULL>
ops,threads
<NULL>,<NULL>
EOF

# An operation set by the user is found from any line of its message.
run_test ${lnav_test} -n \
    -c ";UPDATE all_logs SET log_opid = 'mine' WHERE log_line = 0" \
    -c ":goto 1" \
    -c ":name-opid from the middle" \
    -c ";SELECT opid, nickname FROM all_opids WHERE nickname IS NOT NULL" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_multiline.0

check_output "a user-set operation is not found from a continuation line?" <<EOF
opid,nickname
mine,from the middle
EOF

# In the TIMELINE view, they act on the focused row.
run_test ${lnav_test} -n \
    -c ":switch-to-view timeline" \
    -c ":show-only-in-timeline opid" \
    -c ":goto 0" \
    -c ":name-opid from the timeline" \
    -c ":show-only-in-timeline thread" \
    -c ":goto 0" \
    -c ":name-thread a thread row" \
    -c "${NICKNAMES}" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_vpxd.0

check_output "the nickname commands do not work in the TIMELINE view?" <<EOF
ops,threads
7e1280cf=from the timeline,45715=a thread row
EOF

run_test env -u YES_COLOR ${lnav_test} -n \
    -c ":switch-to-view timeline" \
    -c ":show-only-in-timeline opid" \
    -c ":goto 0" \
    -c ":name-thread wrong row" \
    ${test_dir}/logfile_vpxd.0

check_error_output "a thread nickname was given to an operation?" <<EOF
  error: the focused row is not a thread
 --> command-option:4
 | :name-thread wrong row                  
 = help: :name-thread nickname
         ══════════════════════════════════════════════════════════════════════
           Give a nickname to the thread of the focused message in the LOG
           view or the focused row in the TIMELINE view.  The nickname is saved
           in the session.
EOF

run_test env -u YES_COLOR ${lnav_test} -n \
    -c ":name-thread nothing here" \
    ${test_dir}/logfile_access_log.0

check_error_output "a message without a thread was named?" <<EOF
  error: the focused message does not have a thread
 --> command-option:1
 | :name-thread nothing here               
 = help: :name-thread nickname
         ══════════════════════════════════════════════════════════════════════
           Give a nickname to the thread of the focused message in the LOG
           view or the focused row in the TIMELINE view.  The nickname is saved
           in the session.
EOF

run_test env -u YES_COLOR ${lnav_test} -n \
    -c ":switch-to-view help" \
    -c ":clear-opid-name" \
    ${test_dir}/logfile_vpxd.0

check_error_output "nicknames can be changed in other views?" <<EOF
  error: nicknames can only be changed in the LOG and TIMELINE views
 --> command-option:2
 | :clear-opid-name                        
 = help: :clear-opid-name
         ══════════════════════════════════════════════════════════════════════
           Clear the nickname given to the operation of the focused message
           in the LOG view or the focused row in the TIMELINE view
EOF

# The lines before the --since time are dropped from the index after they have
# been filtered, so the filter has to start over with the lines that are left.
awk 'BEGIN {
    for (i = 0; i < 5000; i++) {
        printf "2018-10-22 %02d:%02d:%02d,000 INFO msg %d\n",
            int(i / 3600), int(i / 60) % 60, i % 60, i;
    }
}' > cmds-since.log

run_test ${lnav_test} -nN \
    -c ":switch-to-view log" \
    -c ":filter-in msg (699|700|4999)$" \
    -c ":open --since 2018-10-22T00:11:40 cmds-since.log"

check_output "filter does not match lines after --since?" <<EOF
2018-10-22 00:11:40,000 INFO msg 700
2018-10-22 01:23:19,000 INFO msg 4999
EOF

run_test ${lnav_test} -nN \
    -c ":switch-to-view log" \
    -c ":filter-in msg" \
    -c ":open --since 2018-10-22T00:11:40 cmds-since.log" \
    -c ";SELECT hits FROM lnav_view_filter_stats WHERE view_name = 'log'" \
    -c ":write-csv-to -"

check_output "wrong number of filter hits after --since?" <<EOF
hits
4300
EOF

run_test ${lnav_test} -nN \
    -c ":switch-to-view log" \
    -c ":filter-out msg [0-9]*[0-8]$" \
    -c ":open --since 2018-10-22T01:23:00 cmds-since.log"

check_output "filter-out does not match lines after --since?" <<EOF
2018-10-22 01:23:09,000 INFO msg 4989
2018-10-22 01:23:19,000 INFO msg 4999
EOF
