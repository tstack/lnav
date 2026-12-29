#! /bin/bash

export TZ=UTC
export YES_COLOR=1
unset XDG_CONFIG_HOME

run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_top_view SET selection=6" \
    -c ";UPDATE lnav_top_view SET selection=6" \
    ${test_dir}/logfile_caddy_log.1

run_test ${lnav_test} -n \
    -c ";SELECT view_name,basename(filepath),visible FROM lnav_view_files" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.*

check_output "lnav_view_files does not work?" <<EOF
view_name,basename(filepath),visible
log,logfile_access_log.0,1
log,logfile_access_log.1,1
EOF

touch -t 200711030923 ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT view_name,basename(filepath),visible FROM lnav_view_files" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.0 \
    ${test_dir}/logfile_access_log_dupe.0

touch -t 200711030923 ${test_dir}/logfile_spark.0
touch -t 200811030923 ${test_dir}/logfile_spark_dupe.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT view_name,basename(filepath),visible FROM lnav_view_files" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_spark.0 \
    ${test_dir}/logfile_spark_dupe.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_view_files SET visible=0 WHERE endswith(filepath, 'log.0')" \
    ${test_dir}/logfile_access_log.*

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_files VALUES ('log', '/abc/def', 1)" \
    ${test_dir}/logfile_access_log.*

run_cap_test ${lnav_test} -n \
    -c ";DELETE FROM lnav_view_files" \
    ${test_dir}/logfile_access_log.*

run_test ${lnav_test} -n \
    -c ";DELETE FROM lnav_view_stack" \
    ${test_dir}/logfile_access_log.0

check_output "deleting the view stack does not work?" <<EOF
EOF

run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_view_stack SET name = 'foo'" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_stack VALUES ('help')" \
    -c ";DELETE FROM lnav_view_stack WHERE name = 'log'" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -nN \
    -c ";INSERT INTO lnav_view_filters VALUES ('log', 0, 1, 'out', 'bad', '')"

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_filters VALUES ('log', 0, 1, 'out', 'regex', '')" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_filters VALUES ('log', 0, 1, 'out', 'regex', 'abc(')" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_filters VALUES ('bad', 0, 1, 'out', 'regex', 'abc')" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_filters VALUES (NULL, 0, 1, 'out', 'regex', 'abc')" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_filters VALUES ('log', 0 , 1, 'bad', 'regex', 'abc')" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_filters (view_name, pattern) VALUES ('log', 'vmk')" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_filters (view_name, pattern, type) VALUES ('log', 'vmk', 'in')" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_filters (view_name, pattern, type) VALUES ('log', 'vmk', 'in')" \
    -c ";INSERT INTO lnav_view_filters (view_name, pattern, type) VALUES ('log', 'vmk', 'in')" \
    -c ';SELECT * FROM lnav_view_filters' \
    -c ':write-screen-to -' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_filters (view_name, pattern, type) VALUES ('log', 'vmk', 'in')" \
    -c ";INSERT INTO lnav_view_filters (view_name, pattern, type) VALUES ('log', 'vmk1', 'in')" \
    -c ";UPDATE lnav_view_filters SET pattern = 'vmk'" \
    -c ';SELECT * FROM lnav_view_filters' \
    -c ':write-screen-to -' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_filters (view_name, language, pattern) VALUES ('log', 'sql', '1')" \
    -c ";INSERT INTO lnav_view_filters (view_name, language, pattern) VALUES ('log', 'sql', '1')" \
    -c ';SELECT * FROM lnav_view_filters' \
    -c ':write-screen-to -' \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":filter-out vmk" \
    -c ";DELETE FROM lnav_view_filters" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":filter-out vmk" \
    -c ";UPDATE lnav_view_filters SET pattern = 'vmkboot'" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":filter-out vmk" \
    -c ";UPDATE lnav_view_filters SET enabled = 0" \
    ${test_dir}/logfile_access_log.0

run_test ${lnav_test} -n \
    -c ":filter-out vmk" \
    -c ";SELECT * FROM lnav_view_filter_stats" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.0

check_output "view filter stats is not working?" <<EOF
view_name,filter_id,hits
log,1,2
EOF

run_cap_test ${lnav_test} -n \
    -c ":filter-in hello" \
    -c ";SELECT * FROM lnav_view_filter_stats" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_filter.1

run_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_filters (view_name, language, pattern) VALUES ('log', 'sql', ':sc_bytes = 134')" \
    ${test_dir}/logfile_access_log.0

check_output "inserted filter-out did not work?" <<EOF
192.168.202.254 - - [20/Jul/2009:22:59:26 +0000] "GET /vmw/cgi/tramp HTTP/1.0" 200 134 "-" "gPXE/0.9.7"
EOF

run_test ${lnav_test} -n \
    -c ';DELETE FROM lnav_views' \
    -c ';SELECT count(*) FROM lnav_views' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

check_output "delete from lnav_views table works?" <<EOF
count(*)
9
EOF


run_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_views (name) VALUES ('foo')" \
    -c ';SELECT count(*) FROM lnav_views' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_access_log.0

check_output "insert into lnav_views table works?" <<EOF
count(*)
9
EOF

run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_views SET top = 1 WHERE name = 'log'" \
    ${test_dir}/logfile_access_log.0

run_test ${lnav_test} -n \
    -c ";UPDATE lnav_views SET top = inner_height - 1 WHERE name = 'log'" \
    ${test_dir}/logfile_access_log.0

check_output "updating lnav_views.top using inner_height does not work?" <<EOF
192.168.202.254 - - [20/Jul/2009:22:59:29 +0000] "GET /vmw/vSphere/default/vmkernel.gz HTTP/1.0" 200 78929 "-" "gPXE/0.9.7"
EOF


run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_views SET top_time = 'bad-time' WHERE name = 'log'" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_views SET top_time = '2014-10-08T00:00:00' WHERE name = 'log'" \
    ${test_dir}/logfile_generic.0

# A valid time for a view with nothing in it has nothing to move to.
run_cap_test env TEST_COMMENT="top_time on an empty view" ${lnav_test} -n \
    -c ";UPDATE lnav_views SET top_time = '2014-10-08T00:00:00' WHERE name = 'log'" \
    -c ";SELECT name, selection FROM lnav_views WHERE name = 'log'" \
    ${test_dir}/textfile_0.md

run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_views SET search = 'warn' WHERE name = 'log'" \
    -c ";SELECT search FROM lnav_views WHERE name = 'log'" \
    ${test_dir}/logfile_generic.0

# A NULL search is the same as no search.
run_cap_test env TEST_COMMENT="NULL search" ${lnav_test} -n \
    -c ";UPDATE lnav_views SET search = 'warn' WHERE name = 'log'" \
    -c ";UPDATE lnav_views SET search = NULL WHERE name = 'log'" \
    -c ";SELECT quote(search) AS search FROM lnav_views WHERE name = 'log'" \
    ${test_dir}/logfile_generic.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_views SET search = 'warn' WHERE name = 'log'" \
    -c ":goto 0" \
    -c ":next-mark search" \
    ${test_dir}/logfile_generic.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_views SET top_meta = json_object('anchor', '#build') WHERE name = 'text'" \
    ${top_srcdir}/README.md

run_cap_test ${lnav_test} -n \
    -c ":goto 5" \
    -c ";SELECT top_meta FROM lnav_top_view" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_xml_msg.0

run_cap_test ${lnav_test} -n -I ${test_dir} \
    -c ";UPDATE lnav_views SET options = json_object('row-details', 'show') WHERE name = 'log'" \
    -c ":goto 2" \
    ${test_dir}/logfile_xml_msg.0

run_cap_test ${lnav_test} -n -I ${test_dir} \
    -c ";UPDATE lnav_views SET options = json_object('row-details', 'show') WHERE name = 'log'" \
    -c ":goto 9" \
    ${test_dir}/logfile_bunyan.0

run_cap_test ${lnav_test} -n -I ${test_dir} \
    -c ";UPDATE lnav_views SET options = json_object('row-details', 'show') WHERE name = 'log'" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_views SET options = json_object('row-time-offset', 'show') WHERE name = 'log'" \
    ${test_dir}/logfile_w3c_big.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_views SET top_meta = json_object('file', 'bad') WHERE name = 'text'" \
    ${test_dir}/textfile_ansi.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM lnav_views" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_filters (view_name, language, pattern) VALUES ('text', 'sql', ':sc_bytes = 134')" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_filters (view_name, language, pattern) VALUES ('log', 'sql', ':sc_bytes # 134')" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM access_log" \
    -c ";CREATE TABLE row_deets AS SELECT row_details FROM lnav_views WHERE name = 'db'" \
    -c ";SELECT json(row_details) as row_details FROM row_deets" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM lnav_top_view" \
    -c ":write-json-to -" \
    ${test_dir}/textfile_patch.0

run_cap_test ${lnav_test} -n \
    -c ":create-named-search every vmw" \
    -c ":create-named-search one cgi" \
    -c ";SELECT view_name, name, pattern FROM lnav_view_searches" \
    ${test_dir}/logfile_access_log.0

# A line matched by more than one search lists every name.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search every vmw" \
    -c ":create-named-search one cgi" \
    -c ";SELECT log_line, log_named_searches FROM access_log" \
    ${test_dir}/logfile_access_log.0

# Deleting one search drops only its own name from the column.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search every vmw" \
    -c ":create-named-search one cgi" \
    -c ":delete-named-search one" \
    -c ";SELECT log_line, log_named_searches FROM access_log" \
    ${test_dir}/logfile_access_log.0

# The column is NULL when nothing is searching for the line.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search one cgi" \
    -c ";SELECT log_line, log_named_searches FROM access_log" \
    ${test_dir}/logfile_access_log.0

# A multi-line message whose match falls only on a continuation line must
# still be attributed to the search -- log_line is the message's first line,
# but the search matched further down.
run_cap_test ${lnav_test} -n -I ${test_dir} \
    -c ":create-named-search multi extra-multi" \
    -c ";SELECT log_line, log_named_searches FROM all_logs WHERE log_named_searches IS NOT NULL" \
    ${test_dir}/logfile_json.json

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_searches (view_name, name, pattern) VALUES ('log', 'sql', 'tramp')" \
    -c ";SELECT name, pattern FROM lnav_view_searches" \
    -c ";SELECT log_line, log_named_searches FROM access_log" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":create-named-search every vmw" \
    -c ":create-named-search one cgi" \
    -c ";DELETE FROM lnav_view_searches WHERE name = 'one'" \
    -c ";SELECT name FROM lnav_view_searches" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":create-named-search every vmw" \
    -c ";UPDATE lnav_view_searches SET pattern = 'cgi' WHERE name = 'every'" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":create-named-search every vmw" \
    -c ";INSERT INTO lnav_view_searches (view_name, name, pattern) VALUES ('log', 'every', 'cgi')" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_searches (view_name, name, pattern) VALUES ('log', 'bad', '(unclosed')" \
    ${test_dir}/logfile_access_log.0

# A name with a space in it could not be restored from the session, since the
# saved command would parse it as a name and part of a pattern.
run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_searches (view_name, name, pattern) VALUES ('log', 'my search', 'vmw')" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_searches (view_name, name, pattern) VALUES ('log', '', 'vmw')" \
    ${test_dir}/logfile_access_log.0

# The enabled column can be updated to turn a search off and back on.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search one cgi" \
    -c ";UPDATE lnav_view_searches SET enabled = 0 WHERE name = 'one'" \
    -c ";SELECT view_name, enabled, name, pattern FROM lnav_view_searches" \
    -c ";SELECT log_line, log_named_searches FROM access_log" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":create-named-search one cgi" \
    -c ":disable-named-search one" \
    -c ";UPDATE lnav_view_searches SET enabled = 1 WHERE name = 'one'" \
    -c ";SELECT enabled, name FROM lnav_view_searches" \
    -c ";SELECT log_line, log_named_searches FROM access_log" \
    ${test_dir}/logfile_access_log.0

# A search can be created in the disabled state.
run_cap_test ${lnav_test} -n \
    -c ";INSERT INTO lnav_view_searches (view_name, enabled, name, pattern) VALUES ('log', 0, 'one', 'cgi')" \
    -c ";SELECT enabled, name FROM lnav_view_searches" \
    -c ";SELECT log_line, log_named_searches FROM access_log" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM lnav_view_lines('log', 0, 1, 'text')" \
    ${test_dir}/logfile_multiline.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT line, content FROM lnav_view_lines('log', 1, NULL, 'html')" \
    -c ":write-raw-to -" \
    ${test_dir}/logfile_multiline.0

# The link is unsupported in the log view, so it is shown in reverse with the
# warning role, inside the error level.
run_cap_test ${lnav_test} -n \
    -c ";SELECT line, content FROM lnav_view_lines('log', 0, NULL, 'html')" \
    -c ":write-raw-to -" \
    ${test_dir}/logfile_hyperlink.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT line, content FROM lnav_view_lines('log', 0, NULL, 'ansi')" \
    -c ":write-raw-to -" \
    ${test_dir}/logfile_hyperlink.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT content FROM lnav_view_lines('log', 0, 2, 'ansi')" \
    -c ":write-raw-to -" \
    ${test_dir}/logfile_multiline.0

# Only the view name is required.
run_cap_test ${lnav_test} -n \
    -c ";SELECT line, format FROM lnav_view_lines('log')" \
    ${test_dir}/logfile_multiline.0

# The arguments can also come from a WHERE clause, with some left out.
run_cap_test ${lnav_test} -n \
    -c ";SELECT line, content FROM lnav_view_lines WHERE view_name = 'log' AND format = 'text'" \
    ${test_dir}/logfile_multiline.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM lnav_view_lines('nope')" \
    ${test_dir}/logfile_multiline.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM lnav_view_lines('log', 0, 1, 'xml')" \
    ${test_dir}/logfile_multiline.0

# By default, the lines are rendered as if the view's display options were at
# their defaults: no time column (the message keeps its timestamp and level),
# no time offsets, hidden fields shown, and no search hits or cursor.
# '{"display": "screen"}' renders them as the screen draws them, and a default
# render leaves the screen's options as they were.
run_cap_test ${lnav_test} -n \
    -c ":config /ui/views/log/time-column default" \
    -c ";UPDATE lnav_views SET options = json_object('row-time-offset', 'show') WHERE name = 'log'" \
    -c ":hide-fields access_log.c_ip" \
    -c "/vmk" \
    -c ":goto 1" \
    -c ";SELECT line, options, content FROM lnav_view_lines('log', 0, 1, 'html')" \
    -c ":write-raw-to -" \
    -c ";SELECT line, options, content FROM lnav_view_lines('log', 0, 1, 'html', json_object('display', 'screen'))" \
    -c ":write-raw-to -" \
    ${test_dir}/logfile_access_log.0

# :config is saved, so put the time column back for the tests after this one.
${lnav_test} -nN -c ':reset-config /ui/views/log/time-column'

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM lnav_view_lines('log', 0, 1, 'text', json_object('display', 'nope'))" \
    ${test_dir}/logfile_multiline.0

# An unknown option is an error, so a typo isn't silently ignored.
run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM lnav_view_lines('log', 0, 1, 'text', json_object('metta', json('true')))" \
    ${test_dir}/logfile_multiline.0

# With "meta", a message's comment (markdown) and tags come after the line
# they're on, numbered in the overlay column: under a multi-line message's
# first line, before the rest of it.  In HTML a link stays a link, without the
# footnote the text output gives it.
run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":comment Seen **twice**, see [the docs](https://lnav.org) and \`retry()\`" \
    -c ":tag #retry" \
    -c ";SELECT line, overlay, content FROM lnav_view_lines('log', 0, 2, 'text', json_object('meta', json('true')))" \
    -c ":write-csv-to -" \
    -c ";SELECT line, overlay, content FROM lnav_view_lines('log', 0, 2, 'html', json_object('meta', json('true')))" \
    -c ":write-raw-to -" \
    -c ";SELECT line, overlay FROM lnav_view_lines('log', 0, 2, 'text')" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_multiline.0

# Without the "margin", lines start with the message's own text: no bar for the
# file and, as the screen draws them, no time offset or time column.  The
# lines about a message lose their indent with it.
run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":comment Seen **twice**" \
    -c ":tag #retry" \
    -c ";SELECT line, overlay, content FROM lnav_view_lines('log', 0, 2, 'text', json_object('meta', json('true'), 'margin', json('false')))" \
    -c ":write-json-to -" \
    -c ";SELECT content FROM lnav_view_lines('log', 0, 1, 'html', json_object('margin', json('false')))" \
    -c ":write-raw-to -" \
    ${test_dir}/logfile_multiline.0

# With "searches", the text that the named searches matched has their names,
# whether they're enabled or not, several where they overlap, on a message's
# later lines and in its comment too.  Without it, nothing is marked.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search words How are you" \
    -c ":create-named-search start ^\\s+how" \
    -c ":create-named-search twice twice" \
    -c ":disable-named-search start" \
    -c ":goto 0" \
    -c ":comment Seen **twice**" \
    -c ";SELECT line, overlay, content FROM lnav_view_lines('log', 0, 2, 'html', json_object('meta', json('true'), 'margin', json('false'), 'searches', json('true')))" \
    -c ":write-raw-to -" \
    -c ";SELECT count(*) AS marked FROM lnav_view_lines('log', 0, 2, 'html') WHERE content LIKE '%data-lnav-search%'" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_multiline.0

# A "pretty" message has all of its lines in one row, but each is matched on
# its own, like when searching.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search start ^\\s+how" \
    -c ":create-named-search tail_end world!$" \
    -c ";SELECT line, content FROM lnav_view_lines('log', 0, 2, 'html', json_object('pretty', json('true'), 'margin', json('false'), 'searches', json('true')))" \
    -c ":write-raw-to -" \
    ${test_dir}/logfile_multiline.0

# Only the text of a comment, tag, or annotation is matched, not what lnav
# draws around it.
run_cap_test ${lnav_test} -n \
    -c ":create-named-search start ^seen" \
    -c ":create-named-search tag #retry" \
    -c ":create-named-search lead ^\\s*[└├]" \
    -c ":goto 0" \
    -c ":comment Seen twice" \
    -c ":tag #retry" \
    -c ";UPDATE all_logs SET log_annotations = json_object('seen-by', 'seen it') WHERE log_line = 0" \
    -c ";SELECT line, overlay, content FROM lnav_view_lines('log', 0, 1, 'html', json_object('meta', json('true'), 'searches', json('true')))" \
    -c ":write-raw-to -" \
    ${test_dir}/logfile_multiline.0

# The text of a hidden field is searched, so a match in it, across it, or that
# starts or ends in it is on the icon that replaces it on the screen.
run_cap_test ${lnav_test} -n \
    -c ":hide-fields c_ip" \
    -c ":create-named-search across 192.168.202.254 - -" \
    -c ":create-named-search inside 168" \
    -c ":create-named-search tail 254 -" \
    -c ";SELECT line, content FROM lnav_view_lines('log', 0, 1, 'html', json_object('display', 'screen', 'margin', json('false'), 'searches', json('true')))" \
    -c ":write-raw-to -" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":config /ui/views/log/time-column default" \
    -c ";UPDATE lnav_views SET options = json_object('row-time-offset', 'show') WHERE name = 'log'" \
    -c ";SELECT line, content FROM lnav_view_lines('log', 0, 1, 'text', json_object('display', 'screen', 'margin', json('false')))" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_access_log.0

# :config is saved, so put the time column back for the tests after this one.
${lnav_test} -nN -c ':reset-config /ui/views/log/time-column'

# With "pretty", a message is laid out as the PRETTY view does it, on lines of
# its own in one content value.
run_cap_test ${lnav_test} -n \
    -c ";SELECT line, content FROM lnav_view_lines('log', 0, 1, 'text', json_object('pretty', json('true')))" \
    -c ":write-raw-to -" \
    -c ";SELECT content FROM lnav_view_lines('log', 0, 0, 'html', json_object('pretty', json('true')))" \
    -c ":write-raw-to -" \
    ${test_dir}/logfile_zap_console.0

# A message that spans rows is laid out as a whole in the row for its first
# line, with the comments on any of its lines.
cat > views_vtab_multiline.log <<EOF
Nov  3 09:23:38 host app[12]: first {"x": 1}
Nov  3 09:23:39 host app[12]: multi {
  "a": 1,
  "b": [1, 2]
}
Nov  3 09:23:40 host app[12]: last
EOF

run_cap_test ${lnav_test} -n \
    -c ":goto 1" \
    -c ":comment on the first line" \
    -c ":goto 3" \
    -c ":comment on another line" \
    -c ";SELECT line, overlay, content FROM lnav_view_lines('log', 0, NULL, 'text', json_object('pretty', json('true'), 'meta', json('true')))" \
    -c ":write-json-to -" \
    views_vtab_multiline.log

run_cap_test ${lnav_test} -n \
    -c ";SELECT line, content FROM lnav_view_lines('log', 0, NULL, 'text', json_object('pretty', json('true'), 'margin', json('false')))" \
    -c ":write-json-to -" \
    views_vtab_multiline.log

# The range ends in the message, so it is still whole.
run_cap_test ${lnav_test} -n \
    -c ";SELECT line, content FROM lnav_view_lines('log', 0, 1, 'text', json_object('pretty', json('true')))" \
    -c ":write-json-to -" \
    views_vtab_multiline.log

# The range starts in the message, so its rows in the range are left as is.
run_cap_test ${lnav_test} -n \
    -c ";SELECT line, content FROM lnav_view_lines('log', 3, NULL, 'text', json_object('pretty', json('true')))" \
    -c ":write-json-to -" \
    views_vtab_multiline.log

run_cap_test ${lnav_test} -n \
    -c ":filter-context 2 1" \
    -c ";SELECT name, options ->> '\$.filter-context' AS fc FROM lnav_views" \
    ${test_dir}/logfile_access_log.0

# An UPDATE of the options changes the context like :filter-context does.
run_cap_test ${lnav_test} -n \
    -c ":filter-in vmkboot" \
    -c ";UPDATE lnav_views SET options = json_set(options, '\$.filter-context.before', 1, '\$.filter-context.after', 1) WHERE name = 'log'" \
    -c ":goto 0" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_views SET options = json_set(options, '\$.filter-context.before', 1) WHERE name = 'db'" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_views SET options = json_set(options, '\$.filter-context.after', -1) WHERE name = 'log'" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":hide-in-timeline thread" \
    -c ";UPDATE lnav_views SET options = json_set(options, '\$.row-types.opid', 'hide') WHERE name = 'timeline'" \
    -c ";SELECT options ->> '\$.row-types' AS row_types FROM lnav_views WHERE name = 'timeline'" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_views SET options = json_set(options, '\$.row-types.opid', 'hide') WHERE name = 'log'" \
    ${test_dir}/logfile_access_log.0

# The compact UI is set for each of the LOG and TEXT views on its own.
run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_views SET options = json_set(options, '\$.compact', json('true')) WHERE name = 'log'" \
    -c ";SELECT name, options ->> '\$.compact' AS compact FROM lnav_views WHERE name IN ('log', 'text', 'db')" \
    ${test_dir}/logfile_access_log.0

# Only the LOG and TEXT views have a compact setting, the PRETTY view uses
# the setting of the view below it.
run_cap_test ${lnav_test} -n \
    -c ";UPDATE lnav_views SET options = json_set(options, '\$.compact', json('true')) WHERE name = 'db'" \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -n \
    -c ":create-named-search vmk vmk" \
    -c ";SELECT name, pattern, hits FROM lnav_view_searches" \
    ${test_dir}/logfile_access_log.0

# The operation and thread IDs are marked in the HTML (data-lnav-opid,
# data-lnav-thread), with the values lnav indexes, so a client can show the
# rest of their messages.  In a JSON log whose line-format leaves out the
# opid, it is on the detail line.  A synthesized opid, like access_log's
# hash of its description, is not text in the line, so it is not marked.  The
# level's text is marked too (data-lnav-level, by lnav's name for the level),
# so a client that shows the level elsewhere can leave it out, and so is the
# source location's, from the file through the line (data-lnav-src).
run_cap_test ${lnav_test} -n \
    -c ";SELECT line, content FROM lnav_view_lines('log', 0, NULL, 'html')" \
    -c ":write-raw-to -" \
    ${test_dir}/logfile_lnav_debug_ids.0

run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ";SELECT line, content FROM lnav_view_lines('log', 0, NULL, 'html')" \
    -c ":write-raw-to -" \
    ${test_dir}/logfile_json_opid_extra.json

# The nicknames given to operations and threads are in the LOG view's
# breadcrumbs, listed first, and in the message details.  One for an ID that
# isn't in the log is not listed.
run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_opids SET nickname = 'last login' WHERE opid = 'e3979f6'" \
    -c ";UPDATE all_opids SET nickname = 'not here' WHERE opid = 'zzz'" \
    -c ";UPDATE all_thread_ids SET nickname = 'the first' WHERE thread_id = '45715'" \
    -c ":goto 0" \
    -c ";SELECT key, jget(value, '/display_value') AS crumb, jget(value, '/possibilities/0/display_value') AS first, jget(value, '/possibilities/1/display_value') AS second FROM lnav_views, json_each(top_meta, '\$.breadcrumbs') WHERE name = 'log' AND key >= 3" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_vpxd.0

run_cap_test ${lnav_test} -n \
    -c ";UPDATE all_opids SET nickname = 'first login' WHERE opid = '7e1280cf'" \
    -c ";UPDATE all_thread_ids SET nickname = 'the first' WHERE thread_id = '45709'" \
    -c ";UPDATE lnav_views SET options = json_object('row-details', 'show') WHERE name = 'log'" \
    -c ":goto 0" \
    ${test_dir}/logfile_vpxd.0

# HTTP and TCP access logs mixed with messages from the proxy agent
run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line, log_time, log_level, scope, cs_method, cs_uri_stem, sc_status, response_flags, duration, upstream_cluster, log_body FROM istio_proxy_log" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_istio_proxy.0

# Continuation lines and quotes in client-supplied values should not keep an
# access log message from being recognized
run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line, log_level, cs_uri_stem, cs_uri_query, sc_status, cs_user_agent, x_request_id, log_body FROM istio_proxy_log" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_istio_proxy_quotes.0
