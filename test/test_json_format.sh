#! /bin/bash

export TZ=UTC
export YES_COLOR=1

# journald json log format is not working"
run_cap_test env TZ=UTC ${lnav_test} -n \
    -I ${test_dir} \
    ${test_dir}/logfile_journald.json

cat ${test_dir}/logfile_journald.json | \
    run_cap_test env TZ=UTC ${lnav_test} -n \
    -c ':test-comment json format on stdin'

# json log format is not working"
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    ${test_dir}/logfile_json.json

run_cap_test env TZ=America/New_York ${lnav_test} -n \
    -I ${test_dir} \
    ${test_dir}/logfile_json.json

run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ':filter-in up service' \
    ${test_dir}/logfile_json.json

# json log format is not working"
run_cap_test ${lnav_test} -n -I ${test_dir} \
    -c ':switch-to-view pretty' \
    -c ':switch-to-view log' \
    -c ':switch-to-view pretty' \
    ${test_dir}/logfile_json.json

# multi-line-format json log format is not working"
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    ${test_dir}/log.clog

# log levels not working"
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ';select * from test_log' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_json.json

# log levels not working" < ${test_dir}/logfile_jso
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ';select log_raw_text from test_log' \
    -c ':write-raw-to -' \
    ${test_dir}/logfile_json.json

# write-raw-to with json is not working" <
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ':goto 0' \
    -c ':mark' \
    -c ':goto 1' \
    -c ':mark' \
    -c ':goto 2' \
    -c ':mark' \
    -c ':write-raw-to -' \
    ${test_dir}/log.clog

# json output not working"
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ';select * from test_log' \
    -c ':write-json-to -' \
    ${test_dir}/logfile_json.json

# timestamp-format not working"
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    ${test_dir}/logfile_json2.json

# log levels not working"
run_cap_test ${lnav_test} -n -d /tmp/lnav.err \
    -I ${test_dir} \
    -c ';select * from json_log2' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_json2.json

# pipe-line-to is not working"
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ":goto 4" \
    -c ":pipe-line-to sed -e 's/2013//g'" \
    -c ":switch-to-view text" \
    ${test_dir}/logfile_json.json

# json log format is not working"
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    ${test_dir}/logfile_nested_json.json

# log levels not working"
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ';select * from ntest_log' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_nested_json.json

# pipe-line-to is not working"
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ":goto 4" \
    -c ":pipe-line-to sed -e 's/2013//g'" \
    -c ":switch-to-view text" \
    ${test_dir}/logfile_nested_json.json

# json log3 format is not working"
run_cap_test env TZ=UTC ${lnav_test} -n \
    -I ${test_dir} \
    ${test_dir}/logfile_json3.json

# json log3 format is not working"
run_cap_test env TZ=UTC ${lnav_test} -n \
    -I ${test_dir} \
    -c ';select * from json_log3' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_json3.json

run_cap_test env TZ=America/New_York ${lnav_test} -n \
    -I ${test_dir} \
    ${test_dir}/logfile_json3.json

# json log3 format is not working"
run_cap_test env TZ=America/New_York ${lnav_test} -n \
    -I ${test_dir} \
    -c ';select * from json_log3' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_json3.json

# json log format is not working"
run_cap_test ${lnav_test} -n \
    -d /tmp/lnav.err \
    -I ${test_dir} \
    ${test_dir}/logfile_invalid_json.json

# json log format is not working"
run_cap_test ${lnav_test} -n \
    -d /tmp/lnav.err \
    -I ${test_dir} \
    ${test_dir}/logfile_invalid_json2.json

run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    ${test_dir}/logfile_mixed_json2.json

run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    ${test_dir}/logfile_json_subsec.json

# +epoch timestamps are converted to local time across DST changes
run_cap_test env TZ=America/Los_Angeles ${lnav_test} -n \
    -I ${test_dir} \
    ${test_dir}/logfile_json_epoch_plus.json

run_cap_test ${lnav_test} -n \
    ${test_dir}/logfile_bunyan.0

run_cap_test ${lnav_test} -n \
    -c ":filter-expr :type = 'PushEvent'" \
    -c ":hide-fields payload/commits#/message" \
    ${test_dir}/gharchive_log.jsonl

run_cap_test ${lnav_test} -n \
    ${test_dir}/logfile_pino.0

# A message rendered into more lines than logline::SUB_LINE_STRIDE, so
# finding a line's place in it skips back a stride at a time.
run_cap_test ${lnav_test} -n \
    ${test_dir}/logfile_pino_many_fields.json

# A field far into the rendering still filters the whole message.
run_cap_test ${lnav_test} -n \
    -c ':filter-out k250' \
    ${test_dir}/logfile_pino_many_fields.json

# A line far into the message maps back to the message's first line, which
# the logline table is made from.
run_cap_test ${lnav_test} -n \
    -c ':goto 280' \
    -c ':create-logline-table many_fields' \
    -c ";SELECT count(*) AS columns FROM pragma_table_info('many_fields')" \
    ${test_dir}/logfile_pino_many_fields.json

run_cap_test ${lnav_test} -n \
    ${test_dir}/logfile_cloudflare.json

run_cap_test ${lnav_test} -n \
    -c ':show-fields RayID' \
    ${test_dir}/logfile_cloudflare.json

run_cap_test ${lnav_test} -n \
    ${test_dir}/logfile_nextcloud.0

run_cap_test ${lnav_test} -n \
    ${test_dir}/gharchive_log.jsonl

run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ':goto 9' \
    ${test_dir}/logfile_json_invalid.json

run_cap_test ${lnav_test} -n \
    ${test_dir}/logfile_ecs_log.json

run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ';SELECT filepath, format FROM lnav_file' \
    ${test_dir}/logfile_jsonid.json

# issue #1712: identifiers on sub-lines after a newline in the line-format
# should still be highlighted.
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    ${test_dir}/logfile_jsonid.json

# issue #1653: highlights without a style should look like identifiers.
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ";SELECT line, content FROM lnav_view_lines('log', 0, NULL, 'html')" \
    -c ":write-raw-to -" \
    ${test_dir}/logfile_jsonid.json

run_cap_test ${lnav_test} -n \
    ${test_dir}/logfile_mongodb.0

run_cap_test ${lnav_test} -n \
    -c ';select * from mongodb_json_log' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_mongodb.0

run_cap_test ${lnav_test} -n \
    -c ";select \"payload/pull_request/updated_at\", \"payload/pull_request/merged_at\", \"payload/pull_request/closed_at\" from github_events_log where type = 'PullRequestEvent' limit 1" \
    -c ':write-csv-to -' \
    ${test_dir}/gharchive_log.jsonl


# postgres_json_log format
run_cap_test env TZ=UTC ${lnav_test} -n \
    ${test_dir}/logfile_postgres_json.json

run_cap_test env TZ=UTC ${lnav_test} -n \
    -c ';select log_level, error_severity, pid, dbname, log_opid, log_body from postgres_json_log' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_postgres_json.json

# A duration must not replace the opid that was captured from the line.
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ';select log_line, log_opid, req, log_duration from test_json_opid_dur_log' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_json_opid_dur.json

# The opids recorded while indexing are what the timeline groups by.
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ':switch-to-view timeline' \
    ${test_dir}/logfile_json_opid_dur.json

# Values over a max-width are cut on character boundaries, and a wide
# character that would overrun the width is left out.
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    ${test_dir}/logfile_json_overflow.json

# Missing and null fields use the default-value, and empty strings do too
# when use-default-for-empty is set.
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    ${test_dir}/logfile_json_default.json

# Numbers are shown using the unit of the field, the width options apply to
# the humanized text, and the SQL columns keep the original values.
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    ${test_dir}/logfile_json_humanize.json

run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ';SELECT log_line, elapsed_ns, size, count FROM test_json_humanize_log' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_json_humanize.json

# ANSI escapes in a field: the format renders the message itself, and the
# SQL tables ask for the rendering without the escapes.  The body's range
# and the values' origins are for the rendering, so they have to move with
# the text when the escapes come out, or log_body picks up bytes from past
# the end of the erased text.
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ";SELECT log_line, log_body, log_text FROM all_logs WHERE log_line < 6 ORDER BY log_line" \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_json.json
