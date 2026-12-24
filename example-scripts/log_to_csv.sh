#!/usr/bin/env bash

#
# An example script that converts the messages in log files of any format
# into a single CSV-formatted file.  The CSV file is written to the current
# directory.  If the script is run on the same files multiple times, it will
# only convert newly added lines.
#
# The arguments are passed through to lnav, so directories and options like
# '-S' can be used.  For example, to convert the messages since a given date:
#
#   log_to_csv.sh -S '2026-12-01' /var/log
#
# When running the script repeatedly, use the same absolute time for '-S'.
# Changing the cutoff, which includes using a relative time like
# '24 hours ago', can cause lines that were already converted to be converted
# again.
#
# NOTE: lnav is going to save some state in $HOME; you might want to change
# $HOME to something else...
#
# NOTE 2: lnav is going to store the entire result of the SQL SELECT in
# memory, so use '-S' to limit the amount of data that is converted.
#

if test $# -lt 1; then
    echo "usage: $0 [-S <since-time>] <path> ..."
    echo "Convert log files into CSV format."
    exit 1
fi

# Figure out a unique file name.
if test $# -eq 1; then
    out_file_base=$(basename "$1")
else
    out_file_base="logs"
fi
counter=0
while test -e "${out_file_base}.${counter}.csv"; do
    counter=$((counter + 1))
done
export OUT_FILE="${out_file_base}.${counter}.csv"

# Here's a quick summary of what this is doing:
#
# 1. ':load-session' will load the session data which stores which lines
#    are bookmarked in a file.  We're using bookmarks to keep track of the
#    last line in each file that we converted in a previous run of this
#    script.
# 2. ';CREATE TABLE helper' creates a temporary table with the last line that
#    was converted and the current last line for each file.
# 3. ';UPDATE all_logs' will set a bookmark on the current last line of each
#    file.
# 4. ';SELECT' will pull the log messages after the last converted line in
#    each file.  The 'log_format_values' column is a JSON object with the
#    fields that are specific to the format of the log message.
# 5. ':write-csv-to' will write out the log messages SELECTed in step #4.
# 6. ':save-session' will save the bookmarks we set so they can be loaded on
#    future runs of this script.

lnav -nq \
    -c ":load-session" \
    -c ";CREATE TABLE helper AS \
        SELECT log_path AS path, \
               max(CASE WHEN log_mark = 1 THEN log_line END) AS done_line, \
               max(log_line) AS last_line \
          FROM all_logs GROUP BY log_path" \
    -c ";UPDATE all_logs SET log_mark = 1 WHERE log_line IN (\
        SELECT last_line FROM helper)" \
    -c ";SELECT log_time, log_level, log_format, log_path, log_body, \
               log_format_values, log_text \
          FROM all_logs JOIN helper ON path = log_path \
         WHERE log_line > coalesce(done_line, -1) \
         ORDER BY log_line" \
    -c ':write-csv-to $OUT_FILE' \
    -c ":save-session" \
    "$@"
