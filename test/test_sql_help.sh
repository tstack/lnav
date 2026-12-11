#! /bin/bash

export TZ=UTC
export YES_COLOR=1

# look up commands by tag, with how to call them and what undoes them
run_cap_test ${lnav_test} -n \
    -c ";SELECT name, synopsis, summary, opposites FROM lnav_help WHERE json_contains(tags, 'filtering') ORDER BY name" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.0

# a command's full entry, with examples that can be run as written
run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM lnav_help WHERE name = ':filter-out'" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_access_log.0

# aliases are listed on the command they name
run_cap_test ${lnav_test} -n \
    -c ";SELECT name, aliases FROM lnav_help WHERE aliases != '[]'" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.0

# SQL functions and keywords, and PRQL transforms (no ORDER BY: sorting
# drops the JSON subtype, so parameters would come out as a string)
run_cap_test ${lnav_test} -n \
    -c ";SELECT kind, name, synopsis, parameters, prql_path FROM lnav_help WHERE name IN ('regexp_match', 'SELECT', 'from')" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_access_log.0

# a table's entry carries its commented CREATE TABLE
run_cap_test ${lnav_test} -n \
    -c ";SELECT kind, summary, synopsis FROM lnav_help WHERE name = 'lnav_view_filters'" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_access_log.0

# every entry, tables included, says what it is
run_cap_test ${lnav_test} -n \
    -c ";SELECT kind, name FROM lnav_help WHERE summary IS NULL OR summary = ''" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.0

# every command declares what running it can change
run_cap_test ${lnav_test} -n \
    -c ";SELECT name FROM lnav_help WHERE kind = 'command' AND effect = 'unknown'" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.0

# one command of each effect; other kinds of entries have none
run_cap_test ${lnav_test} -n \
    -c ";SELECT name, effect FROM lnav_help WHERE name IN (':current-time', ':write-json-to', ':filter-out', ':config', ':sh', ':quit', 'regexp_match', 'lnav_help')" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.0

# every command has a topic, so looking commands up by tag finds them all
run_cap_test ${lnav_test} -n \
    -c ";SELECT name FROM lnav_help WHERE kind = 'command' AND tags = '[]'" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.0

# tables have topics too ("-- Tags:" in their CREATE TABLE), so looking up a
# topic finds the tables for it along with the commands
run_cap_test ${lnav_test} -n \
    -c ";SELECT name FROM lnav_help WHERE kind = 'table' AND tags = '[]'" \
    -c ":write-csv-to -" \
    -c ";SELECT kind, name FROM lnav_help WHERE json_contains(tags, 'filtering') AND kind = 'table'" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_access_log.0

# the tables of the log formats are listed as log_table and search_table
# rows, with the description as the summary and as a comment before the
# CREATE TABLE
run_cap_test ${lnav_test} -n \
    -c ";SELECT kind, name, summary FROM lnav_help WHERE name IN ('syslog_log', 'generic_log', 'sudo_log', 'vpx_lro_finish')" \
    -c ":write-csv-to -" \
    -c ";SELECT synopsis FROM lnav_help WHERE name = 'vpx_lro_finish'" \
    -c ":write-raw-to -" \
    ${test_dir}/logfile_access_log.0
