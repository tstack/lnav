#! /bin/bash

export TZ=UTC
export YES_COLOR=1
unset XDG_CONFIG_HOME

run_cap_test ${lnav_test} -nN \
    -c ":add-source-path"

run_cap_test ${lnav_test} -nN \
    -c ":add-source-path non-existent"

run_cap_test ${lnav_test} -nN \
    -c ":add-source-path ~root"

run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/python" \
    -c ";SELECT log_line, log_stmt_src, log_stmt_format, log_stmt_values FROM all_logs" \
    -c ":write-jsonlines-to -" \
    ${test_dir}/log2src/python/python-example.0

# The schema column is left out since it hashes the source file's full path,
# which differs from one checkout to another.
run_cap_test ${lnav_test} -nN \
    -c ":add-source-path ${test_dir}/log2src/python" \
    -c ";SELECT begin_line, end_line, language, function_name, qualified_name, block_id, level, pattern, path FROM source_log_stmt('log_example.py')" \
    -c ":write-jsonlines-to -"

# A NULL path, as from a join, has no statements.
run_cap_test ${lnav_test} -nN \
    -c ":add-source-path ${test_dir}/log2src/python" \
    -c ";SELECT p.path, count(s.begin_line) AS stmts FROM (SELECT 'log_example.py' AS path UNION ALL SELECT NULL) p LEFT JOIN source_log_stmt(p.path) s GROUP BY 1" \
    -c ":write-csv-to -"

# Only the first search_path constraint is the argument; the others filter
# the rows.
run_cap_test ${lnav_test} -nN \
    -c ":add-source-path ${test_dir}/log2src/python" \
    -c ";SELECT (SELECT count(*) FROM source_log_stmt('log_example.py') WHERE search_path = 'log_example.py') AS same_path, (SELECT count(*) FROM source_log_stmt('log_example.py') WHERE search_path = 'other.py') AS other_path" \
    -c ":write-csv-to -"

run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT log_line, log_stmt_src, log_stmt_format, log_stmt_values FROM all_logs" \
    -c ":write-jsonlines-to -" \
    ${test_dir}/log2src/java/java-example.0

run_cap_test ${lnav_test} -nN \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT begin_line, end_line, language, function_name, qualified_name, block_id, level, pattern, path FROM source_log_stmt('Server.java')" \
    -c ":write-jsonlines-to -"

# A printf() that writes the timestamp and level that the format reads as the
# header, so its message is matched with the header and the body, and not to
# the logging call that matches the body by itself with less text.
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java-header" \
    -c ";SELECT log_line, log_stmt_src, log_stmt_format, log_stmt_values FROM all_logs" \
    -c ":write-jsonlines-to -" \
    ${test_dir}/log2src/java-header/java-header.0

# Once the statement map has the messages, all_logs reads a statement's
# pattern and the values in a message with log2src's id for the statement,
# instead of matching the message again, and gives the same rows as above.
# The Python log has a message followed by a traceback.
for src in java python; do
    run_cap_test ${lnav_test} -n \
        -c ":add-source-path ${test_dir}/log2src/${src}" \
        -c ";SELECT count(*) FROM log_stmt_stats" \
        -c ";SELECT log_line, log_stmt_src, log_stmt_format, log_stmt_values FROM all_logs" \
        -c ":write-jsonlines-to -" \
        ${test_dir}/log2src/${src}/${src}-example.0
done


# all_opids' stmt_fingerprint is the hash grouping all_logs by opid gives,
# here for operations the user gave the lines.
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/python" \
    -c ";SELECT count(*) FROM log_stmt_stats" \
    -c ";UPDATE all_logs SET log_opid = 'op' || (log_line % 3) WHERE log_line < 12" \
    -c ";SELECT o.opid, o.stmt_fingerprint IS a.fp AS same, o.stmt_fingerprint IS NOT NULL AS has_fp FROM all_opids o LEFT JOIN (SELECT log_opid, group_spooky_hash(DISTINCT log_stmt_schema ORDER BY log_stmt_schema) AS fp FROM all_logs WHERE log_opid IS NOT NULL AND log_stmt_schema IS NOT NULL GROUP BY log_opid) a ON a.log_opid = o.opid ORDER BY 1" \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/python/python-example.0

# log_stmt_fingerprints has each fingerprint's statements: the ones its
# operations' messages were mapped to.
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/python" \
    -c ";UPDATE all_logs SET log_opid = 'op' || (log_line % 3) WHERE log_line < 12" \
    -c ";WITH want AS (SELECT o.stmt_fingerprint AS fp, l.log_stmt_schema AS schema FROM all_logs l JOIN all_opids o ON o.opid = l.log_opid WHERE l.log_stmt_schema IS NOT NULL GROUP BY 1, 2), have AS (SELECT fingerprint AS fp, schema FROM log_stmt_fingerprints) SELECT (SELECT count(*) FROM want) > 0 AS some, (SELECT count(*) FROM (SELECT * FROM want EXCEPT SELECT * FROM have)) AS missing, (SELECT count(*) FROM (SELECT * FROM have EXCEPT SELECT * FROM want)) AS extra" \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/python/python-example.0

# A self-join rewinds the inner cursor while the outer cursor retains its
# position.  Rowids number the fingerprint/statement pairs across groups.
run_cap_test ${lnav_test} -n \
    -c ";SELECT count(*) AS empty FROM log_stmt_fingerprints" \
    -c ":write-csv-to -" \
    -c ":add-source-path ${test_dir}/log2src/python" \
    -c ";SELECT count(*) AS no_ids FROM log_stmt_fingerprints f JOIN all_thread_opids p ON f.fingerprint = p.stmt_fingerprint WHERE p.thread_id IS NULL AND p.opid IS NULL" \
    -c ":write-csv-to -" \
    -c ";UPDATE all_logs SET log_opid = 'op' || (log_line % 3)" \
    -c ";SELECT count(DISTINCT a.fingerprint) AS groups_seen, count(*) AS pairs, min(a.rowid) AS first, max(a.rowid) AS last, sum(a.fingerprint = b.fingerprint AND a.schema = b.schema) AS same FROM log_stmt_fingerprints a CROSS JOIN log_stmt_fingerprints b WHERE a.rowid = b.rowid" \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/python/python-example.0

# The same statements can occur in different groupings.  Repeated messages
# count once, and the last thread and pair have no matching statement.
cat > fingerprint-java.log <<'LOG'
2025-09-26 21:12:39,384 [a INFO com.example.net.Server opId=x] - constructing server on port 8080
2025-09-26 21:12:39,385 [a INFO com.example.net.Server opId=x] - constructing server on port 8081
2025-09-26 21:12:39,386 [a DEBUG com.example.net.Server opId=y] - handling request from 10.0.0.1
2025-09-26 21:12:39,387 [b WARN com.example.net.Server opId=x] - client 10.0.0.1 is slow
2025-09-26 21:12:39,388 [b ERROR com.example.net.Server] - inner worker failed
2025-09-26 21:12:39,389 [c WARN com.example.net.Server opId=z] - unmatched
LOG

# Compare each grouping with the non-NULL schemas from all_logs.  Asking
# for the catalog first must work even before any ID column has been read.
FP_HASH="group_spooky_hash(DISTINCT log_stmt_schema ORDER BY log_stmt_schema)"
run_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";CREATE TEMP TABLE catalog AS SELECT * FROM log_stmt_fingerprints" \
    -c ";SELECT count(*) AS threads, count(stmt_fingerprint) AS mapped, sum(stmt_fingerprint IS (SELECT ${FP_HASH} FROM all_logs WHERE log_thread_id = t.thread_id AND log_stmt_schema IS NOT NULL HAVING count(*) > 0)) AS same FROM all_thread_ids t" \
    -c ":write-csv-to -" \
    -c ";SELECT count(*) AS pairs, count(stmt_fingerprint) AS mapped, sum(stmt_fingerprint IS (SELECT ${FP_HASH} FROM all_logs WHERE log_thread_id IS p.thread_id AND log_opid IS p.opid AND log_stmt_schema IS NOT NULL HAVING count(*) > 0)) AS same FROM all_thread_opids p" \
    -c ":write-csv-to -" \
    -c ";WITH want AS (
            SELECT o.stmt_fingerprint, l.log_stmt_schema FROM all_opids o JOIN all_logs l ON o.opid = l.log_opid
            UNION SELECT t.stmt_fingerprint, l.log_stmt_schema FROM all_thread_ids t JOIN all_logs l ON t.thread_id = l.log_thread_id
            UNION SELECT p.stmt_fingerprint, l.log_stmt_schema FROM all_thread_opids p JOIN all_logs l ON p.thread_id IS l.log_thread_id AND p.opid IS l.log_opid
         ), mapped AS (SELECT * FROM want WHERE log_stmt_schema IS NOT NULL)
         SELECT count(DISTINCT fingerprint) AS sets, count(*) AS entries,
                (SELECT count(*) FROM (SELECT * FROM mapped EXCEPT SELECT * FROM catalog)) AS missing,
                (SELECT count(*) FROM (SELECT * FROM catalog EXCEPT SELECT * FROM mapped)) AS extra FROM catalog" \
    -c ":write-csv-to -" \
    fingerprint-java.log
check_output "thread and operation fingerprints disagree with all_logs" <<EOF_EXPECTED
threads,mapped,same
3,2,3
pairs,mapped,same
5,4,5
sets,entries,missing,extra
7,10,0,0
EOF_EXPECTED

# Read the thread index first, then the pairs, then the catalog.  The
# LOG view filter doesn't hide statements from any of the three indexes.
run_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ":filter-out slow" \
    -c ";SELECT stmt_fingerprint AS thread_fp FROM all_thread_ids WHERE thread_id = 'b'" \
    -c ";SELECT stmt_fingerprint AS pair_fp FROM all_thread_opids WHERE thread_id = 'b' AND opid IS NULL" \
    -c ";SELECT count(*) AS entries, sum(fingerprint = \$thread_fp) AS thread_stmts, sum(fingerprint = \$pair_fp) AS pair_stmts FROM log_stmt_fingerprints" \
    -c ":write-csv-to -" \
    -c ":switch-to-view log" \
    -c ";UPDATE all_logs SET log_opid = 'x' WHERE log_body LIKE '%inner worker%'" \
    -c ";SELECT thread_id, opid, stmt_fingerprint = \$thread_fp AS merged FROM all_thread_opids WHERE thread_id = 'b'" \
    -c ":write-csv-to -" \
    fingerprint-java.log
check_output "fingerprints lost filtered rows or missed an opid edit" <<EOF_EXPECTED
entries,thread_stmts,pair_stmts
10,2,1
thread_id,opid,merged
b,x,1
EOF_EXPECTED

# A message_schema breakpoint is the schema of the message's text, so it stops
# at a message log2src found a statement for too.
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";INSERT INTO lnav_log_breakpoints (schema_id, description, type) SELECT log_msg_schema, 'java_log:#:0', 'message_schema' FROM all_logs WHERE log_stmt_src IS NOT NULL AND log_line > 0 LIMIT 1" \
    -c ":switch-to-view log" \
    -c ":goto 0" \
    -c "|lnav-moveto-breakpoint next" \
    -c ";SELECT selection AS stopped_at, (SELECT log_stmt_src IS NOT NULL FROM all_logs WHERE log_line = selection) AS is_stmt FROM lnav_views WHERE name = 'log'" \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/java/java-example.0

# A source breakpoint keeps the format's file/line hash when log2src
# matches the same message to a statement with a different ID.
printf '%s\n' \
    '2024-04-23 09:17:33,457 INFO  com.example.net.Server (Server.java:init(10)) - constructing server on port 8080' \
    '2024-04-23 09:17:33,458 DEBUG com.example.net.Server (Server.java:handle(14)) - handling request from 10.0.0.1' > breakpoint-src.log
run_cap_test ${lnav_test} -n \
    -c ":goto 0" \
    -c ":breakpoint Server.java:14" \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT count(*) FROM log_stmt_stats" \
    -c ":switch-to-view log" \
    -c "|lnav-moveto-breakpoint next" \
    -c "|lnav-breakpoint-handler left" \
    -c ";SELECT log_line, log_stmt_src IS NOT NULL AS matched, log_src_schema <> log_stmt_schema AS distinct_ids, enabled FROM all_logs JOIN lnav_log_breakpoints ON schema_id = log_src_schema WHERE log_line = log_msg_line()" \
    -c ":write-csv-to -" \
    breakpoint-src.log

# log_stmt_stats counts the same messages per statement as grouping
# all_logs does, and follows the LOG view's filters.
STMT_STATS_CHECK=";SELECT count(*) AS stmts, sum(s.hits = a.n) AS same_hits FROM log_stmt_stats s JOIN (SELECT log_stmt_schema AS schema, count(*) AS n FROM all_logs WHERE log_stmt_src IS NOT NULL GROUP BY 1) a ON s.schema = a.schema"
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c "${STMT_STATS_CHECK}" \
    -c ":write-csv-to -" \
    -c ":switch-to-view log" \
    -c ":filter-out is slow" \
    -c "${STMT_STATS_CHECK}" \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/java/java-example.0

# A format's table has all_logs' log_stmt_* columns too, hidden, with the same
# values for its messages, and log_stmt_schema finds a statement's rows there
# as in all_logs.  log_stmt_stats' format says which table has a statement's
# messages; the other formats' tables have none of them.
FORMAT_STMT_CHECK=";SELECT count(*) AS n, sum(j.log_stmt_format IS a.log_stmt_format AND j.log_stmt_values IS a.log_stmt_values AND j.log_stmt_src IS a.log_stmt_src AND j.log_stmt_schema IS a.log_stmt_schema) AS same FROM java_log j JOIN all_logs a USING (log_line)"
FORMAT_SCHEMA_CHECK=";SELECT s.format, count(*) AS stmts, sum(s.hits = (SELECT count(*) FROM all_logs WHERE log_stmt_schema = s.schema AND log_format = s.format)) AS one_format, sum((SELECT count(*) FROM java_log WHERE log_stmt_schema = s.schema) = iif(s.format = 'java_log', s.hits, 0)) AS java_rows FROM log_stmt_stats s GROUP BY 1 ORDER BY 1"
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ":add-source-path ${test_dir}/log2src/python" \
    -c "${FORMAT_SCHEMA_CHECK}" \
    -c ":write-csv-to -" \
    -c "${FORMAT_STMT_CHECK}" \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/java/java-example.0 \
    ${test_dir}/log2src/python/python-example.0

# log_stmt_stats' hidden src_path column is the file in src, so the statements
# of some files can be selected without reading src.
STMT_FILE_CHECK=";SELECT count(*) AS stmts, sum(src_path = jget(src, '/file')) AS same_file, (SELECT count(*) FROM log_stmt_stats WHERE src_path LIKE '%.py') AS python, (SELECT count(*) FROM log_stmt_stats WHERE src_path IN (SELECT src_path FROM log_stmt_stats WHERE src_path LIKE '%.java')) AS java FROM log_stmt_stats"
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ":add-source-path ${test_dir}/log2src/python" \
    -c "${STMT_FILE_CHECK}" \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/java/java-example.0 \
    ${test_dir}/log2src/python/python-example.0

# log_stmt_stats' times are log_time_usecs, to the microsecond: first_time and
# last_time are the statement's first and last messages', and each bucket key is
# a message's log_time_usecs >> 22, merged (aligned to 1 << bucket_shift) so
# there are at most 32.  java-spread.0's statements log over two hours, with
# messages in the same millisecond, so their buckets are merged.
STMT_TIMES_CHECK=";SELECT count(*) AS stmts, sum(s.bucket_shift > 0) AS merged, sum(s.first_time = a.lo) AS same_first, sum(s.last_time = a.hi) AS same_last, sum(json(s.buckets) = (SELECT json_group_array(json_array(k, n)) FROM (SELECT (log_time_usecs >> (22 + s.bucket_shift)) << s.bucket_shift AS k, count(*) AS n FROM all_logs WHERE log_stmt_schema = s.schema GROUP BY k ORDER BY k))) AS same_buckets FROM log_stmt_stats s JOIN (SELECT log_stmt_schema AS schema, min(log_time_usecs) AS lo, max(log_time_usecs) AS hi FROM all_logs WHERE log_stmt_src IS NOT NULL GROUP BY 1) a ON s.schema = a.schema"
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c "${STMT_TIMES_CHECK}" \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/java/java-spread.0

# source_log_stmt() gives each statement's log_stmt_schema, so a statement's
# messages can be found through it.
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT count(*) AS stmts, sum((SELECT count(*) FROM all_logs WHERE log_stmt_schema = s.schema) = (SELECT count(*) FROM all_logs WHERE jget(log_stmt_src, '/begin_line') = s.begin_line AND jget(log_stmt_src, '/file') = s.path)) AS same_count, sum((SELECT count(*) FROM all_logs WHERE log_stmt_schema = s.schema) > 0) AS logged FROM source_log_stmt('${test_dir}/log2src/java/com/example/net/Server.java') s" \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/java/java-example.0

# log_stmt_schema_rows() lists a statement's rows, numbered, as reading them
# from all_logs does (the unary + keeps the map out of that): all of them, a
# range of numbers, where a row falls among them, and the last one, after a
# filter too.  A schema no message was mapped to has no rows.
SCHEMA_ROWS_TVF_CHECK=";SELECT count(*) AS stmts, sum((SELECT group_concat(log_line || ':' || msg_index) FROM log_stmt_schema_rows(s.schema)) IS (SELECT group_concat(log_line || ':' || (rn - 1)) FROM (SELECT log_line, row_number() OVER (ORDER BY log_line) AS rn FROM all_logs WHERE +log_stmt_schema = s.schema))) AS same_rows, sum((SELECT group_concat(log_line) FROM log_stmt_schema_rows(s.schema) WHERE msg_index BETWEEN 1 AND 2) IS (SELECT group_concat(log_line) FROM (SELECT log_line FROM all_logs WHERE +log_stmt_schema = s.schema ORDER BY log_line LIMIT 2 OFFSET 1))) AS same_page, sum((SELECT count(*) FROM (SELECT log_line AS at FROM all_logs WHERE log_line % 7 = 3) p WHERE coalesce((SELECT msg_index FROM log_stmt_schema_rows(s.schema) WHERE log_line >= p.at LIMIT 1), (SELECT count(*) FROM all_logs WHERE +log_stmt_schema = s.schema)) = (SELECT count(*) FROM all_logs WHERE +log_stmt_schema = s.schema AND log_line < p.at)) = (SELECT count(*) FROM all_logs WHERE log_line % 7 = 3)) AS same_before, sum((SELECT msg_index + 1 FROM log_stmt_schema_rows(s.schema) ORDER BY log_line DESC LIMIT 1) = (SELECT count(*) FROM all_logs WHERE +log_stmt_schema = s.schema)) AS same_total, sum((SELECT count(*) FROM log_stmt_schema_rows('nope')) = 0) AS unknown_empty FROM log_stmt_stats s WHERE s.hits > 0"
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT count(*) FROM log_stmt_stats" \
    -c "${SCHEMA_ROWS_TVF_CHECK}" \
    -c ":write-csv-to -" \
    -c ":switch-to-view log" \
    -c ":filter-out is slow" \
    -c "${SCHEMA_ROWS_TVF_CHECK}" \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/java/java-example.0

# SQLite can merge the OR branches by rowid.  Both messages have msg_index
# zero in their own schemas and must have distinct rowids.
run_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ';WITH picked AS (
            SELECT schema FROM log_stmt_stats WHERE hits > 0
            ORDER BY schema LIMIT 2
        )
        SELECT count(*) AS matches, count(CASE WHEN rowid = log_line THEN 1 END) AS matching_rowids
        FROM log_stmt_schema_rows
        WHERE (schema = (SELECT min(schema) FROM picked) AND msg_index = 0)
           OR (schema = (SELECT max(schema) FROM picked) AND log_line >= 0)' \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/java/java-example.0

check_output "log_stmt_schema_rows row IDs must be unique across schemas" <<EOF
matches,matching_rowids
2,2
EOF

# Compare pushed bounds with SQLite's own comparisons, including values
# outside the signed 64-bit range and fractional boundaries.
run_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ';WITH bounds(value) AS (
            VALUES (-9223372036854775808), (9223372036854775807),
                   (-1e100), (1e100), (-1e999), (1e999), (-0.5), (0), (0.5)
        )
        SELECT count(*) AS cases,
               sum((SELECT count(*) FROM log_stmt_schema_rows(s.schema) WHERE msg_index < b.value)
                 = (SELECT count(*) FROM log_stmt_schema_rows(s.schema) WHERE +msg_index < b.value)) AS index_upper,
               sum((SELECT count(*) FROM log_stmt_schema_rows(s.schema) WHERE msg_index > b.value)
                 = (SELECT count(*) FROM log_stmt_schema_rows(s.schema) WHERE +msg_index > b.value)) AS index_lower,
               sum((SELECT count(*) FROM log_stmt_schema_rows(s.schema) WHERE log_line <= b.value)
                 = (SELECT count(*) FROM log_stmt_schema_rows(s.schema) WHERE +log_line <= b.value)) AS line_upper,
               sum((SELECT count(*) FROM log_stmt_schema_rows(s.schema) WHERE log_line >= b.value)
                 = (SELECT count(*) FROM log_stmt_schema_rows(s.schema) WHERE +log_line >= b.value)) AS line_lower
        FROM log_stmt_stats s CROSS JOIN bounds b WHERE s.hits > 0' \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/java/java-example.0

check_output "log_stmt_schema_rows must handle large and fractional bounds" <<EOF
cases,index_upper,index_lower,line_upper,line_lower
36,36,36,36,36
EOF

# Once the statement map is running (querying log_stmt_stats starts it),
# all_logs finds a statement's messages through it for log_stmt_schema
# constraints.  The rows are the same as when SQLite checks every message
# (the unary + keeps the constraint from being pushed down), in either
# direction and after a filter.
SCHEMA_ROWS_CHECK=";SELECT count(*) AS stmts, sum((SELECT group_concat(log_line) FROM all_logs WHERE log_stmt_schema = s.schema) IS (SELECT group_concat(log_line) FROM all_logs WHERE +log_stmt_schema = s.schema)) AS same_rows, sum((SELECT group_concat(r) FROM (SELECT log_line AS r FROM all_logs WHERE log_stmt_schema = s.schema ORDER BY log_line DESC)) IS (SELECT group_concat(r) FROM (SELECT log_line AS r FROM all_logs WHERE +log_stmt_schema = s.schema ORDER BY log_line DESC))) AS same_desc, sum((SELECT count(*) FROM all_logs WHERE log_stmt_schema = s.schema) > 0) AS logged FROM source_log_stmt('${test_dir}/log2src/java/com/example/net/Server.java') s"
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT count(*) FROM log_stmt_stats" \
    -c "${SCHEMA_ROWS_CHECK}" \
    -c ":write-csv-to -" \
    -c ":switch-to-view log" \
    -c ":filter-out is slow" \
    -c "${SCHEMA_ROWS_CHECK}" \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/java/java-example.0

# A log_stmt_schema IN (...) list is taken whole when the statement map can
# answer: each statement's rows are looked up and merged in order, so ORDER BY
# log_line ... LIMIT stops early instead of SQLite reading every row of each
# statement.  The rows match SQLite's own check (the unary +), in either
# direction, with a LIMIT, and after a filter.
SCHEMA_IN_CHECK=";SELECT (SELECT group_concat(r) FROM (SELECT log_line AS r FROM all_logs WHERE log_stmt_schema IN (SELECT schema FROM source_log_stmt('${test_dir}/log2src/java/com/example/net/Server.java')) ORDER BY log_line)) IS (SELECT group_concat(r) FROM (SELECT log_line AS r FROM all_logs WHERE +log_stmt_schema IN (SELECT schema FROM source_log_stmt('${test_dir}/log2src/java/com/example/net/Server.java')) ORDER BY log_line)) AS same_rows, (SELECT group_concat(r) FROM (SELECT log_line AS r FROM all_logs WHERE log_stmt_schema IN (SELECT schema FROM source_log_stmt('${test_dir}/log2src/java/com/example/net/Server.java')) ORDER BY log_line DESC LIMIT 3)) IS (SELECT group_concat(r) FROM (SELECT log_line AS r FROM all_logs WHERE +log_stmt_schema IN (SELECT schema FROM source_log_stmt('${test_dir}/log2src/java/com/example/net/Server.java')) ORDER BY log_line DESC LIMIT 3)) AS same_last3, (SELECT count(*) FROM all_logs WHERE log_stmt_schema IN (SELECT schema FROM source_log_stmt('${test_dir}/log2src/java/com/example/net/Server.java'))) AS msgs"
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT count(*) FROM log_stmt_stats" \
    -c "${SCHEMA_IN_CHECK}" \
    -c ":write-csv-to -" \
    -c ":switch-to-view log" \
    -c ":filter-out is slow" \
    -c "${SCHEMA_IN_CHECK}" \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/java/java-example.0

# With the statement map running, all_logs takes log_stmt_src and
# log_stmt_schema from it when nothing else needs log2src (no pattern, values,
# or stack trace), and knows which messages have no statement.  Both give
# the same answers as matching every message (log_stmt_values forces that).
SRC_MAP_CHECK=";SELECT count(*) AS msgs, sum(m.src IS f.src) AS same_src, sum(m.schema IS f.schema) AS same_schema, sum(f.src IS NULL) AS unmatched FROM (SELECT log_line, log_stmt_src AS src, log_stmt_schema AS schema FROM all_logs) m JOIN (SELECT log_line, log_stmt_src AS src, log_stmt_schema AS schema, log_stmt_values AS v FROM all_logs) f USING (log_line)"
cp ${test_dir}/log2src/java/java-example.0 log2src-unmatched.0
chmod ug+w log2src-unmatched.0
printf '2025-09-26 21:12:40,001 [main] INFO com.example.net.Server - no statement logs this\n' \
    >> log2src-unmatched.0
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT count(*) FROM log_stmt_stats" \
    -c "${SRC_MAP_CHECK}" \
    -c ":write-csv-to -" \
    log2src-unmatched.0

# log_stmt_schema is the statement's, and NULL for the unmatched message,
# since this format has no source fields; log_msg_schema is the text's for
# every message, a statement's too, so it's never the statement's.  The
# statement map answers log_stmt_schema, and log_msg_schema for the unmatched
# message, without reading it; they're the same as when it's read
# (log_format_values reads it first).
SCHEMA_KIND_CHECK=";SELECT CASE WHEN f.src IS NOT NULL THEN 'statement' WHEN c.s IS NOT NULL THEN 'src_location' ELSE 'none' END AS kind, count(*) AS n, sum(c.s IS f.s) AS same_stmt, sum(c.m IS f.m) AS same_msg, count(f.m) AS msg_schemas, sum(f.s IS f.m) AS stmt_is_msg FROM (SELECT log_line, log_stmt_schema AS s, log_msg_schema AS m FROM all_logs) c JOIN (SELECT log_line, length(log_format_values) AS x, log_stmt_schema AS s, log_msg_schema AS m, log_stmt_src AS src FROM all_logs) f USING (log_line) GROUP BY 1 ORDER BY 1"
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT count(*) FROM log_stmt_stats" \
    -c "${SCHEMA_KIND_CHECK}" \
    -c ":write-csv-to -" \
    log2src-unmatched.0

# A format with source fields gives unmatched messages a log_stmt_schema from
# them, when the message has both, so it's read even though the statement map
# knows the messages are unmatched.
run_cap_test ${lnav_test} -n \
    -I ${test_dir} \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT count(*) FROM log_stmt_stats" \
    -c "${SCHEMA_KIND_CHECK}" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_tabular.csv

# A time range with no rows leaves nothing for the statement map's rows to
# be taken from, in either direction.
EMPTY_TIME_CHECK=";SELECT (SELECT count(*) FROM all_logs WHERE log_stmt_schema = s.schema AND log_time > '2026-01-01') AS asc_rows, (SELECT count(*) FROM (SELECT log_line FROM all_logs WHERE log_stmt_schema = s.schema AND log_time > '2026-01-01' ORDER BY log_line DESC)) AS desc_rows FROM source_log_stmt('${test_dir}/log2src/java/com/example/net/Server.java') s LIMIT 1"
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT count(*) FROM log_stmt_stats" \
    -c "${EMPTY_TIME_CHECK}" \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/java/java-example.0

# A partial last line that is finished later is matched again.
head -3 ${test_dir}/log2src/java/java-example.0 > log2src-partial.0
printf '2025-09-26 21:12:39,386 [main] ERROR com.example.net.Server - inner' \
    >> log2src-partial.0
printf ' worker failed\n' > log2src-partial.rest
PARTIAL_CHECK=";SELECT (SELECT sum(hits) FROM log_stmt_stats) AS stats_hits, (SELECT count(*) FROM all_logs WHERE log_stmt_src IS NOT NULL) AS matched"
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c "${PARTIAL_CHECK}" \
    -c ":write-csv-to -" \
    -c ":sh cat log2src-partial.rest >> log2src-partial.0" \
    -c ":rebuild" \
    -c "${PARTIAL_CHECK}" \
    -c ":write-csv-to -" \
    log2src-partial.0

# A multi-line last message that gains a line later is matched again, so the
# statement map gives the statement that matches the whole message.
printf '2025-09-26 21:12:39,384 [main] INFO  com.example.Job - status ok\ndetails: all good\n' \
    > log2src-grow.0
printf 'trace: abc\n' > log2src-grow.rest
GROW_CHECK=";SELECT (SELECT group_concat(jget(src, '/begin_line')) FROM log_stmt_stats) AS stats_line, (SELECT jget(log_stmt_src, '/begin_line') FROM all_logs) AS full_line, (SELECT log_stmt_schema FROM all_logs) = (SELECT log_stmt_schema || substr(log_stmt_src, 1, 0) FROM all_logs) AS same_schema"
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java-multiline" \
    -c "${GROW_CHECK}" \
    -c ":write-csv-to -" \
    -c ":sh cat log2src-grow.rest >> log2src-grow.0" \
    -c ":rebuild" \
    -c "${GROW_CHECK}" \
    -c ":write-csv-to -" \
    log2src-grow.0

# In headless mode, log_stmt_stats waits for the source scan to finish, even
# when nothing else waits between commands, as in a script file.  Without the
# wait, the query only sometimes runs before the scan is done, so this check
# can miss a regression.
cat > log2src-scan-wait.lnav <<EOF
:add-source-path ${test_dir}/log2src/java
;SELECT count(*) AS stmts, sum(hits) AS hits FROM log_stmt_stats
:write-csv-to -
EOF
run_cap_test ${lnav_test} -n \
    -f log2src-scan-wait.lnav \
    ${test_dir}/log2src/java/java-example.0

# Matching messages in all_logs doesn't hide them from a logline table.
for i in 1 2 3 4 5; do
    echo "2025-09-26 21:12:39,38$i [main] DEBUG com.example.net.Server - handling request from 10.0.0.$i"
done > log2src-logline.0
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT count(log_stmt_schema) FROM all_logs" \
    -c ":goto 0" \
    -c ":create-logline-table matched" \
    -c ";SELECT count(*) AS n FROM matched" \
    -c ":write-csv-to -" \
    log2src-logline.0

# var_schema describes a statement's argument values, from sampled messages.
cat > log2src-meter.0 <<'METER'
2025-09-26 21:12:39,384 [main] INFO  com.example.net.Meter - batch of 12 took 4.5 ms for orders
2025-09-26 21:12:39,390 [main] INFO  com.example.net.Meter - batch of 3 took null ms for users
2025-09-26 21:12:39,401 [main] INFO  com.example.net.Meter - batch of 40 took 812.25 ms for orders
METER
VAR_SCHEMA_CHECK=";SELECT jget(var_schema, '/prefixItems/0/title') AS t0, jget(var_schema, '/prefixItems/0/type') AS type0, jget(var_schema, '/prefixItems/1/type') AS type1, jget(var_schema, '/prefixItems/2/type') AS type2, jget(var_schema, '/items') AS items FROM log_stmt_stats"
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c "${VAR_SCHEMA_CHECK}" \
    -c ":write-csv-to -" \
    log2src-meter.0

# Arguments that are numbers with units are strings with a "measure" format.
cat > log2src-meter.1 <<'METER'
2025-09-26 21:12:39,384 [main] INFO  com.example.net.Meter - sent 1.5 KiB in 4.5ms
2025-09-26 21:12:39,390 [main] INFO  com.example.net.Meter - sent 512B in 2 s
2025-09-26 21:12:39,401 [main] INFO  com.example.net.Meter - sent 3 MB in 812ms
METER
MEASURE_CHECK=";SELECT jget(var_schema, '/prefixItems/0/title') AS t0, jget(var_schema, '/prefixItems/0/type') AS type0, jget(var_schema, '/prefixItems/0/format') AS format0, jget(var_schema, '/prefixItems/1/title') AS t1, jget(var_schema, '/prefixItems/1/type') AS type1, jget(var_schema, '/prefixItems/1/format') AS format1 FROM log_stmt_stats"
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c "${MEASURE_CHECK}" \
    -c ":write-csv-to -" \
    log2src-meter.1

# The source locations in stack frames are underlined.  Frames without a
# file, like "Unknown Source" and "Native Method", and text that only looks
# like a location are not.
run_cap_test ${lnav_test} -n \
    -c ";SELECT line, content FROM lnav_view_lines('log', 0, 40, 'html') WHERE content LIKE '%underline%'" \
    -c ":write-raw-to -" \
    ${test_dir}/logfile_stack_frames.0

# In the HTML, each frame is an anchor with its location as JSON
# (data-lnav-frame), for clients that open the source themselves, and a
# file:// link when its path is a file here.
printf '2024-03-01T10:00:03.000Z ERROR go server panicked\n\t%s:7 +0x1d\n\t/nope/main.go:9 +0x2a\n' \
    "${test_dir}/log2src/go/cmd/server/main.go" > stack-frame-local.log
run_cap_test ${lnav_test} -n \
    -c ";SELECT line, content FROM lnav_view_lines('log', 0, 5, 'html') WHERE content LIKE '%stack-frame%'" \
    -c ":write-raw-to -" \
    stack-frame-local.log

# In a JSON log, a trace in a field is shown on detail lines, like
# "  exc: <frame>", and the scanner starts at the value.
run_cap_test ${lnav_test} -n \
    -c ";SELECT line, content FROM lnav_view_lines('log', 0, 10, 'html') WHERE content LIKE '%underline%'" \
    -c ":write-raw-to -" \
    ${test_dir}/logfile_stack_frames.json

# source_find_file() takes an existing absolute path as-is and looks for
# others in the source paths, by their full path and then by their suffixes,
# for any language.
run_cap_test ${lnav_test} -nN \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ":add-source-path ${test_dir}/log2src/go" \
    -c ";SELECT source_find_file('${test_dir}/log2src/python/log_example.py') AS abs_path, source_find_file('com/example/net/Server.java') AS rel_path, source_find_file('/build/agent/work/com/example/net/Server.java') AS foreign_path, source_find_file('./cmd/server/main.go') AS go_path, source_find_file('nope/Missing.java') AS missing_path" \
    -c ":write-json-to -"

run_cap_test ${lnav_test} -nN \
    -c "|lnav-stack-frame-handler right 'com/example/net/Server.java' 10"

run_cap_test ${lnav_test} -nN \
    -c "|lnav-stack-frame-handler left 'nope/Missing.java' 10"

# log_stack_frames counts, for each location in a stack trace, the messages
# whose trace has it.  With no source paths, all formats are recognized; frames
# without a line, like "Unknown Source" and "Native Method", aren't counted.
run_cap_test ${lnav_test} -n \
    -c ";SELECT path, line, hits, src_path FROM log_stack_frames ORDER BY path, line" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_stack_frames.0

# In a JSON log, the frames come from the decoded values.
run_cap_test ${lnav_test} -n \
    -c ";SELECT path, line, hits FROM log_stack_frames ORDER BY path, line" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_stack_frames.json

# A message is counted once for a frame, however often the frame is in its
# trace.
printf '2024-03-01T10:00:00.000Z ERROR deep\njava.lang.StackOverflowError\n\tat com.foo.Rec.down(Rec.java:5)\n\tat com.foo.Rec.down(Rec.java:5)\n\tat com.foo.Rec.down(Rec.java:5)\n2024-03-01T10:00:01.000Z ERROR again\njava.lang.IllegalStateException: once\n\tat com.foo.Rec.down(Rec.java:5)\n\tat com.foo.Rec.start(Rec.java:9)\n' > stack-frame-repeat.log
run_cap_test ${lnav_test} -n \
    -c ";SELECT path, line, hits FROM log_stack_frames ORDER BY path, line" \
    -c ":write-csv-to -" \
    stack-frame-repeat.log

# The counts are for the messages the LOG view shows, after filters.
run_cap_test ${lnav_test} -n \
    -c ":filter-out again" \
    -c ";SELECT path, line, hits FROM log_stack_frames ORDER BY path, line" \
    -c ":write-csv-to -" \
    stack-frame-repeat.log

# src_path is the file under the source paths that a frame's path is, found
# by its trailing directories, or NULL.
printf '2024-03-01T10:00:00.000Z ERROR server failed\njava.lang.IllegalStateException: boom\n\tat com.example.net.Server.handle(Server.java:14)\n\tat com.example.other.Missing.run(Missing.java:3)\n' > stack-frame-src.log
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT path, line, hits, src_path LIKE '%/log2src/java/com/example/net/Server.java' AS in_source FROM log_stack_frames ORDER BY path, line" \
    -c ":write-csv-to -" \
    stack-frame-src.log

# Once log2src has found log statements, only frames for the source
# languages are counted. This source tree contains just Java.
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT path, line, hits FROM log_stack_frames ORDER BY path, line" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_stack_frames.0

# A JSON message with bytes that aren't UTF-8, and one with a lone low
# surrogate escape, which is decoded as "?": their frames are still found.
printf '{"name":"w","hostname":"h","pid":1,"level":50,"msg":"bad \xff byte","time":"2024-03-01T10:00:00.000Z","v":0,"exc":"java.lang.X: x\\n\\tat com.foo.A.b(A.java:1)"}\n{"name":"w","hostname":"h","pid":1,"level":50,"msg":"lone \\udc80 here","time":"2024-03-01T10:00:01.000Z","v":0,"exc":"java.lang.Y: y\\n\\tat com.foo.A.c(A.java:2)"}\n' > stack-frame-utf.json
run_cap_test ${lnav_test} -n \
    -c ";SELECT path, line, hits FROM log_stack_frames ORDER BY path, line" \
    -c ":write-csv-to -" \
    stack-frame-utf.json

run_cap_test ${lnav_test} -n \
    stack-frame-utf.json

# When more of a message is read, its frames are found again, without
# counting the earlier ones twice.
printf '2024-03-01T10:00:00.000Z ERROR boom\njava.lang.X: x\n\tat com.foo.G.a(G.java:1)\n' > stack-frame-grow.log
printf '\tat com.foo.G.b(G.java:2)\n2024-03-01T10:00:01.000Z ERROR boom2\njava.lang.Y: y\n\tat com.foo.G.a(G.java:1)\n' > stack-frame-grow.more
run_cap_test ${lnav_test} -n \
    -c ";SELECT count(*) FROM log_stack_frames" \
    -c ":sh cat stack-frame-grow.more >> stack-frame-grow.log" \
    -c ":rebuild" \
    -c ";SELECT path, line, hits FROM log_stack_frames ORDER BY path, line" \
    -c ":write-csv-to -" \
    stack-frame-grow.log

# log_stack_frame_rows(src_path) lists the rows of the messages with a frame in
# the file in their stack trace, in order, with the frame's line.
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/frame-src" \
    -c ";SELECT log_line, line FROM log_stack_frame_rows('${test_dir}/frame-src/com/foo/Rec.java') WHERE line = 5" \
    -c ":write-csv-to -" \
    stack-frame-repeat.log

# A NULL file or no argument at all give no rows; ORDER BY log_line DESC is
# SQLite's to sort.
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/frame-src" \
    -c ";SELECT (SELECT count(*) FROM log_stack_frame_rows(NULL)) AS null_file, (SELECT count(*) FROM log_stack_frame_rows) AS no_file" \
    -c ":write-csv-to -" \
    -c ";SELECT log_line FROM log_stack_frame_rows('${test_dir}/frame-src/com/foo/Rec.java') WHERE line = 5 ORDER BY log_line DESC" \
    -c ":write-csv-to -" \
    stack-frame-repeat.log

# The rows are the LOG view's, so a message a filter hides isn't listed.
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/frame-src" \
    -c ":filter-out again" \
    -c ";SELECT log_line FROM log_stack_frame_rows('${test_dir}/frame-src/com/foo/Rec.java') WHERE line = 5" \
    -c ":write-csv-to -" \
    stack-frame-repeat.log

# When more of a message is read, its rows are listed again for the frames it
# has now, and a message after it is listed too.
printf '2024-03-01T10:00:00.000Z ERROR boom\njava.lang.X: x\n\tat com.foo.H.a(H.java:1)\n' > stack-frame-grow-rows.log
printf '\tat com.foo.H.b(H.java:2)\n2024-03-01T10:00:01.000Z ERROR boom2\njava.lang.Y: y\n\tat com.foo.H.a(H.java:1)\n' > stack-frame-grow-rows.more
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/frame-src" \
    -c ";SELECT 'before' AS w, log_line FROM log_stack_frame_rows('${test_dir}/frame-src/com/foo/H.java') WHERE line = 1" \
    -c ":write-csv-to -" \
    -c ":sh cat stack-frame-grow-rows.more >> stack-frame-grow-rows.log" \
    -c ":rebuild" \
    -c ";SELECT f.line AS frame_line, r.log_line FROM log_stack_frames f, log_stack_frame_rows(f.src_path) r WHERE f.path = 'com/foo/H.java' AND r.line = f.line ORDER BY f.line, r.log_line" \
    -c ":write-csv-to -" \
    stack-frame-grow-rows.log

# The same for a log_msg_schema lookup, which the statement map answers for a
# message without a statement: the grown message has another schema, and
# it's found by that one, not the one it had before.
printf '2024-03-01T10:00:00.000Z ERROR boom\njava.lang.X: x\n\tat com.foo.H.a(H.java:1)\n' > stack-frame-grow-schema.log
run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line FROM all_logs WHERE log_msg_schema = (SELECT log_msg_schema FROM all_logs WHERE log_line = 0)" \
    -c ":sh cat stack-frame-grow-rows.more >> stack-frame-grow-schema.log" \
    -c ":rebuild" \
    -c ";SELECT log_line FROM all_logs WHERE log_msg_schema = (SELECT log_msg_schema FROM all_logs WHERE log_line = 0)" \
    -c ":write-csv-to -" \
    stack-frame-grow-schema.log

# all_logs takes a log_line IN list whole: its rows in order, NULLs and rows
# that aren't a message's start left out, clipped by other log_line bounds.
run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line FROM all_logs WHERE log_line IN (5, 0, 1, NULL, 5) ORDER BY log_line DESC" \
    -c ":write-csv-to -" \
    -c ";SELECT log_line FROM all_logs WHERE log_line IN (0, 5) AND log_line > 0" \
    -c ":write-csv-to -" \
    stack-frame-repeat.log

# A frame's messages through all_logs; with another term in an OR, the rows
# are the frame's and the other term's.
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/frame-src" \
    -c ";SELECT log_line FROM all_logs WHERE log_line IN (SELECT log_line FROM log_stack_frame_rows('${test_dir}/frame-src/com/foo/Rec.java') WHERE line = 9) OR log_body LIKE '%deep%' ORDER BY log_line" \
    -c ":write-csv-to -" \
    stack-frame-repeat.log

# A message is listed once for each of the file's lines in its trace, however
# many of its frames are at it ('both' has 14 twice and 20).  A condition on
# line is SQLite's to check against the file's rows; a file that isn't one
# under the source paths has none.
printf '2024-03-01T10:00:00.000Z ERROR both\njava.lang.IllegalStateException: a\n\tat com.example.net.Server.handle(Server.java:14)\n\tat com.example.net.Server.run(Server.java:20)\n\tat com.example.net.Server.handle(Server.java:14)\n2024-03-01T10:00:01.000Z ERROR fourteen\njava.lang.IllegalStateException: b\n\tat com.example.net.Server.handle(Server.java:14)\n2024-03-01T10:00:02.000Z ERROR twenty\njava.lang.IllegalStateException: c\n\tat com.example.net.Server.run(Server.java:20)\n2024-03-01T10:00:03.000Z ERROR elsewhere\njava.lang.IllegalStateException: d\n\tat com.example.other.Missing.run(Missing.java:3)\n' > stack-frame-loc.log
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT 'file' AS q, log_line, line FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java')" \
    -c ":write-csv-to -" \
    -c ";SELECT 'line 14' AS q, log_line, line FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE line = 14" \
    -c ":write-csv-to -" \
    -c ";SELECT 'lines in' AS q, log_line, line FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE line IN (20, 21) ORDER BY log_line" \
    -c ":write-csv-to -" \
    -c ";SELECT 'no such line' AS q, count(*) AS rows FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE line = 15" \
    -c ":write-csv-to -" \
    -c ";SELECT 'no such file' AS q, count(*) AS rows FROM log_stack_frame_rows('com/example/net/Server.java')" \
    -c ":write-csv-to -" \
    stack-frame-loc.log

# log_stack_frames' times are log_time_usecs too, as log_stmt_stats': each
# location's first and last messages' and their buckets, from its rows.
FRAME_TIMES_CHECK=";SELECT count(*) AS frames, sum(f.first_time = (SELECT min(a.log_time_usecs) FROM log_stack_frame_rows(f.src_path) r JOIN all_logs a ON a.log_line = r.log_line WHERE r.line = f.line)) AS same_first, sum(f.last_time = (SELECT max(a.log_time_usecs) FROM log_stack_frame_rows(f.src_path) r JOIN all_logs a ON a.log_line = r.log_line WHERE r.line = f.line)) AS same_last, sum(json(f.buckets) = (SELECT json_group_array(json_array(k, n)) FROM (SELECT (a.log_time_usecs >> (22 + f.bucket_shift)) << f.bucket_shift AS k, count(*) AS n FROM log_stack_frame_rows(f.src_path) r JOIN all_logs a ON a.log_line = r.log_line WHERE r.line = f.line GROUP BY k ORDER BY k))) AS same_buckets FROM log_stack_frames f WHERE f.src_path IS NOT NULL"
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c "${FRAME_TIMES_CHECK}" \
    -c ":write-csv-to -" \
    stack-frame-loc.log

# log_stmt_stats and log_stack_frames keep the totals of the LOG view's rows
# before the last 65536, so a walk after lines are appended, or after a partial
# rebuild of the last rows, starts there instead of at the first row.  The
# counts are the same as a walk over every row: after an append, after a line
# from another file lands among the last rows, and after a filter change, which
# counts from the first row again.  Every 500th message has a stack trace.
gen_tail_log() {
    awk -v from="$1" -v to="$2" 'BEGIN {
        split("constructing server on port 8080|handling request from 10.0.0.1|client 10.0.0.1 is slow", msgs, "|");
        for (i = from; i < to; i++) {
            s = int(i / 1000);
            ts = sprintf("2025-09-26 21:%02d:%02d,%03d", int(s / 60), s % 60, i % 1000);
            if (i % 500 == 0) {
                printf "%s [main] ERROR com.example.net.Server - inner worker failed\n", ts;
                printf "java.lang.IllegalStateException: boom\n\tat com.example.net.Server.handle(Server.java:14)\n";
            } else {
                printf "%s [main] INFO  com.example.net.Server - %s\n", ts, msgs[i % 3 + 1];
            }
        }
    }'
}
gen_tail_log 0 70000 > log2src-tail.0
gen_tail_log 70000 71000 > log2src-tail.0.more
printf '2025-09-26 21:00:00,000 [worker-2] WARN  com.example.net.Server - client 10.0.0.1 is slow\n' \
    > log2src-tail.1
printf '2025-09-26 21:01:10,500 [worker-2] WARN  com.example.net.Server - client 10.0.0.1 is slow\n' \
    > log2src-tail.1.more
FRAME_HITS_CHECK=";SELECT count(*) AS frames, sum(f.hits) AS hits, sum(f.hits = (SELECT count(DISTINCT r.log_line) FROM log_stack_frame_rows(f.src_path) r WHERE r.line = f.line)) AS same_hits FROM log_stack_frames f WHERE f.src_path IS NOT NULL"
TAIL_CHECKS=(
    -c ";SELECT sum(hits) AS hits FROM log_stmt_stats"
    -c ":write-csv-to -"
    -c "${STMT_STATS_CHECK}"
    -c ":write-csv-to -"
    -c "${STMT_TIMES_CHECK}"
    -c ":write-csv-to -"
    -c "${FRAME_HITS_CHECK}"
    -c ":write-csv-to -"
    -c "${FRAME_TIMES_CHECK}"
    -c ":write-csv-to -"
)
LNAV_CAP_TIMEOUT=60s run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    "${TAIL_CHECKS[@]}" \
    -c ":sh cat log2src-tail.0.more >> log2src-tail.0" \
    -c ":rebuild" \
    "${TAIL_CHECKS[@]}" \
    -c ":sh cat log2src-tail.1.more >> log2src-tail.1" \
    -c ":rebuild" \
    "${TAIL_CHECKS[@]}" \
    -c ":switch-to-view log" \
    -c ":filter-out is slow" \
    "${TAIL_CHECKS[@]}" \
    log2src-tail.0 \
    log2src-tail.1

# The message's time, thread id and opid are as all_logs has them, so a
# thread's messages are found without all_logs.
printf '2024-03-01 10:00:00,000 [main] ERROR com.example.net.Server - boom\njava.lang.IllegalStateException: a\n\tat com.example.net.Server.handle(Server.java:14)\n2024-03-01 10:00:01,000 [worker-2] ERROR com.example.net.Server - bang\njava.lang.IllegalStateException: b\n\tat com.example.net.Server.run(Server.java:20)\n\tat com.example.net.Server.handle(Server.java:14)\n' > stack-frame-threads.log
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java')" \
    -c ":write-csv-to -" \
    -c ";SELECT line, min(log_line) AS first FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE log_thread_id = 'worker-2' GROUP BY line" \
    -c ":write-csv-to -" \
    -c ";SELECT count(*) AS rows, sum(r.log_time_usecs = a.log_time_usecs) AS same_time, sum(r.log_thread_id IS a.log_thread_id) AS same_thread, sum(r.log_opid IS a.log_opid) AS same_opid FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') r JOIN all_logs a ON a.log_line = r.log_line" \
    -c ":write-csv-to -" \
    stack-frame-threads.log

# Bounds on log_line, and line =, log_thread_id = and log_opid =, are done
# by the function: its rows are the same as SQLite's checks give.  The rows
# come in log_line order either way, so a thread's last messages before a row
# are read from that row back.
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT 'log_line >= 3' AS w, (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE log_line >= 3)) = (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE +log_line >= 3)) AS same" \
    -c ":write-csv-to -" \
    -c ";SELECT 'log_line > 3' AS w, (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE log_line > 3)) = (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE +log_line > 3)) AS same" \
    -c ":write-csv-to -" \
    -c ";SELECT 'log_line < 3' AS w, (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE log_line < 3)) = (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE +log_line < 3)) AS same" \
    -c ":write-csv-to -" \
    -c ";SELECT 'log_line <= 3' AS w, (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE log_line <= 3)) = (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE +log_line <= 3)) AS same" \
    -c ":write-csv-to -" \
    -c ";SELECT 'log_line = 3' AS w, (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE log_line = 3)) = (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE +log_line = 3)) AS same" \
    -c ":write-csv-to -" \
    -c ";SELECT 'log_line >= 2.5' AS w, (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE log_line >= 2.5)) = (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE +log_line >= 2.5)) AS same" \
    -c ":write-csv-to -" \
    -c ";SELECT 'log_line < NULL' AS w, (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE log_line < NULL)) = (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE +log_line < NULL)) AS same" \
    -c ":write-csv-to -" \
    -c ";SELECT 'line = 20' AS w, (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE line = 20)) = (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE +line = 20)) AS same" \
    -c ":write-csv-to -" \
    -c ";SELECT 'log_thread_id = "worker-2"' AS w, (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE log_thread_id = 'worker-2')) = (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE +log_thread_id = 'worker-2')) AS same" \
    -c ":write-csv-to -" \
    -c ";SELECT 'log_thread_id = "worker-2" AND log_line < 3' AS w, (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE log_thread_id = 'worker-2' AND log_line < 3)) = (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE +log_thread_id = 'worker-2' AND +log_line < 3)) AS same" \
    -c ":write-csv-to -" \
    -c ";SELECT 'log_thread_id = "nope"' AS w, (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE log_thread_id = 'nope')) = (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE +log_thread_id = 'nope')) AS same" \
    -c ":write-csv-to -" \
    -c ";SELECT 'log_opid IS NULL' AS w, (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE log_opid IS NULL)) = (SELECT json_group_array(log_line || ':' || line) FROM (SELECT * FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE +log_opid IS NULL)) AS same" \
    -c ":write-csv-to -" \
    -c ";SELECT log_line, line FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE log_thread_id = 'worker-2' AND log_line <= 3 ORDER BY log_line DESC LIMIT 1" \
    -c ":write-csv-to -" \
    -c ";SELECT log_line, line FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE log_line >= 0 ORDER BY log_line DESC, line DESC" \
    -c ":write-csv-to -" \
    stack-frame-threads.log

# A location's messages through all_logs, in order.
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT log_line, log_body FROM all_logs WHERE log_line IN (SELECT log_line FROM log_stack_frame_rows('${test_dir}/log2src/java/com/example/net/Server.java') WHERE line = 20) ORDER BY log_line" \
    -c ":write-csv-to -" \
    stack-frame-loc.log

# Frames whose paths are the same file under the source paths are one
# location in log_stack_frames, however the traces write the path, and a
# message with both is counted once; a frame that isn't in the source paths
# is its own location.
printf '2024-03-01T10:00:00.000Z ERROR both\nTraceback (most recent call last):\n  File "/build/agent1/app/log_example.py", line 12, in main\n  File "/home/ci/app/log_example.py", line 12, in main\nValueError: a\n2024-03-01T10:00:01.000Z ERROR one\nTraceback (most recent call last):\n  File "/build/agent1/app/log_example.py", line 12, in main\nValueError: b\n2024-03-01T10:00:02.000Z ERROR other\nTraceback (most recent call last):\n  File "/home/ci/app/log_example.py", line 12, in main\n  File "/home/ci/app/log_example.py", line 20, in run\n  File "/usr/lib/python3/json.py", line 7, in loads\nValueError: c\n' > stack-frame-spellings.log
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/python" \
    -c ";SELECT path, line, hits, src_path FROM log_stack_frames ORDER BY path, line" \
    -c ":write-csv-to -" \
    -c ";SELECT 'line 12' AS q, log_line FROM log_stack_frame_rows('${test_dir}/log2src/python/log_example.py') WHERE line = 12" \
    -c ":write-csv-to -" \
    stack-frame-spellings.log

# A number where the source path goes is an error.
run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line FROM log_stack_frame_rows(0)" \
    stack-frame-loc.log

# log_stack_frames.functions has the functions the traces say a location is in,
# with the messages for each, most first: traces from two builds where a line
# was in different functions name both, and a message whose trace has the
# location twice counts once.  A Python frame's function is after ", in".
printf '2024-03-01T10:00:00.000Z ERROR new\njava.lang.IllegalStateException: a\n\tat com.example.net.Server.handle(Server.java:14)\n\tat com.example.net.Server.handle(Server.java:14)\n2024-03-01T10:00:01.000Z ERROR new2\njava.lang.IllegalStateException: b\n\tat com.example.net.Server.handle(Server.java:14)\n2024-03-01T10:00:02.000Z ERROR old\njava.lang.IllegalStateException: c\n\tat com.example.net.Server$Conn.run(Server.java:14)\n' > stack-frame-funcs.log
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/java" \
    -c ";SELECT path, line, hits, functions FROM log_stack_frames ORDER BY path, line" \
    -c ":write-csv-to -" \
    stack-frame-funcs.log

run_cap_test ${lnav_test} -n \
    -c ";SELECT path, line, hits, functions FROM log_stack_frames ORDER BY path, line" \
    -c ":write-csv-to -" \
    stack-frame-spellings.log

# :filter-out-statement hides the messages a statement logged, and follows it
# through edits to its file.  The edits are made to a copy of the source while
# lnav runs, by copying in versions prepared here (sed -i isn't portable).
# The copy is made writable since distcheck's source tree is read-only.
rm -rf hide-stmt-src
cp -r ${test_dir}/log2src/java hide-stmt-src
chmod -R u+w hide-stmt-src
HIDE_SRC_FILE=hide-stmt-src/com/example/net/Server.java
cp ${HIDE_SRC_FILE} hide-stmt-orig.java
# three lines added above the statements: they all move down by three
awk 'NR == 12 { print "// one"; print "// two"; print "// three" } { print }' \
    hide-stmt-orig.java > hide-stmt-moved.java
# the filtered statement's message changed: it can't be found any more
sed -e 's/is slow/is very slow/' hide-stmt-orig.java > hide-stmt-changed.java
HIDE_ID=';SELECT type, language, pattern FROM lnav_view_filters'
HIDE_COUNT=';SELECT count(*) AS shown, (SELECT count(*) FROM lnav_view_filters) AS filters FROM all_logs'

run_cap_test ${lnav_test} -n \
    -c ":add-source-path hide-stmt-src" \
    -c ":filter-out-statement Server.java:15" \
    -c ";SELECT log_body FROM all_logs" \
    -c ":write-csv-to -" \
    -c "${HIDE_ID}" \
    -c ":write-csv-to -" \
    hide-stmt-src/java-example.0

# :filter-in-statement shows only that statement's messages
run_cap_test ${lnav_test} -n \
    -c ":add-source-path hide-stmt-src" \
    -c ":filter-in-statement Server.java:15" \
    -c ";SELECT log_body FROM all_logs" \
    -c ":write-csv-to -" \
    -c "${HIDE_ID}" \
    -c ":write-csv-to -" \
    hide-stmt-src/java-example.0

# a line without a statement is an error, and so is filtering a statement
# both in and out
run_cap_test ${lnav_test} -n \
    -c ":add-source-path hide-stmt-src" \
    -c ":filter-out-statement Server.java:12" \
    hide-stmt-src/java-example.0

run_cap_test ${lnav_test} -n \
    -c ":add-source-path hide-stmt-src" \
    -c ":filter-out-statement Server.java:15" \
    -c ":filter-in-statement Server.java:15" \
    hide-stmt-src/java-example.0

# the filter commands take the statement's location too (a tail of its path
# will do), as well as the filter's id
run_cap_test ${lnav_test} -n \
    -c ":add-source-path hide-stmt-src" \
    -c ":filter-out-statement Server.java:15" \
    -c ":delete-filter net/Server.java:15" \
    -c "${HIDE_COUNT}" \
    -c ":write-csv-to -" \
    hide-stmt-src/java-example.0

run_cap_test ${lnav_test} -n \
    -c ":add-source-path hide-stmt-src" \
    -c ":filter-in-statement Server.java:15" \
    -c ":disable-filter Server.java:15" \
    -c ";SELECT count(*) AS shown, (SELECT enabled FROM lnav_view_filters) AS enabled FROM all_logs" \
    -c ":write-csv-to -" \
    hide-stmt-src/java-example.0

run_cap_test ${lnav_test} -n \
    -c ":add-source-path hide-stmt-src" \
    -c ":filter-out-statement Server.java:15" \
    -c ";SELECT substr(pattern, 1, instr(pattern, '@') - 1) AS filter_id FROM lnav_view_filters" \
    -c ":switch-to-view log" \
    -c ":eval :delete-filter \$filter_id" \
    -c "${HIDE_COUNT}" \
    -c ":write-csv-to -" \
    hide-stmt-src/java-example.0

# an edit that moves the statement moves the filter with it, and its new
# location finds the filter
run_cap_test ${lnav_test} -n \
    -c ":add-source-path hide-stmt-src" \
    -c ":filter-out-statement Server.java:15" \
    -c ";SELECT shell_exec('cp hide-stmt-moved.java ${HIDE_SRC_FILE}') AS r" \
    -c ":add-source-path hide-stmt-src" \
    -c ";SELECT count(*) AS stmts FROM source_log_stmt('Server.java')" \
    -c ";SELECT 1" \
    -c "${HIDE_ID}" \
    -c ":write-csv-to -" \
    -c ";SELECT log_body FROM all_logs" \
    -c ":write-csv-to -" \
    -c ":switch-to-view log" \
    -c ":delete-filter Server.java:18" \
    -c "${HIDE_COUNT}" \
    -c ":write-csv-to -" \
    -c ";SELECT shell_exec('cp hide-stmt-orig.java ${HIDE_SRC_FILE}') AS r" \
    hide-stmt-src/java-example.0

# an edit to the statement's message leaves the filter unresolved: it says
# why and does nothing, so its messages are shown again, and the location it
# shows still finds it
run_cap_test ${lnav_test} -n \
    -c ":add-source-path hide-stmt-src" \
    -c ":filter-out-statement Server.java:15" \
    -c ";SELECT count(*) AS shown FROM all_logs" \
    -c ":write-csv-to -" \
    -c ";SELECT shell_exec('cp hide-stmt-changed.java ${HIDE_SRC_FILE}') AS r" \
    -c ":add-source-path hide-stmt-src" \
    -c ";SELECT count(*) AS stmts FROM source_log_stmt('Server.java')" \
    -c ";SELECT 1" \
    -c ";SELECT count(*) AS shown FROM all_logs" \
    -c ":write-csv-to -" \
    -c ":switch-to-view log" \
    -c ":delete-filter Server.java:15" \
    -c "${HIDE_COUNT}" \
    -c ":write-csv-to -" \
    -c ";SELECT shell_exec('cp hide-stmt-orig.java ${HIDE_SRC_FILE}') AS r" \
    hide-stmt-src/java-example.0

# an unresolved "in" filter does nothing too, rather than hiding everything
run_cap_test ${lnav_test} -n \
    -c ":add-source-path hide-stmt-src" \
    -c ":filter-in-statement Server.java:15" \
    -c ";SELECT count(*) AS shown FROM all_logs" \
    -c ":write-csv-to -" \
    -c ";SELECT shell_exec('cp hide-stmt-changed.java ${HIDE_SRC_FILE}') AS r" \
    -c ":add-source-path hide-stmt-src" \
    -c ";SELECT count(*) AS stmts FROM source_log_stmt('Server.java')" \
    -c ";SELECT 1" \
    -c ";SELECT count(*) AS shown FROM all_logs" \
    -c ":write-csv-to -" \
    -c ";SELECT shell_exec('cp hide-stmt-orig.java ${HIDE_SRC_FILE}') AS r" \
    hide-stmt-src/java-example.0

# a saved filter (path:line@id) finds its statement where it is now, and one
# given before the source is added waits for it, filtering nothing meanwhile
cp hide-stmt-moved.java ${HIDE_SRC_FILE}
run_cap_test ${lnav_test} -n \
    -c ":filter-in-statement Server.java:15@3089d4c38cc0" \
    -c "${HIDE_ID}" \
    -c ":write-csv-to -" \
    -c ";SELECT count(*) AS shown FROM all_logs" \
    -c ":write-csv-to -" \
    -c ":add-source-path hide-stmt-src" \
    -c ";SELECT count(*) AS stmts FROM source_log_stmt('Server.java')" \
    -c ";SELECT 1" \
    -c "${HIDE_ID}" \
    -c ":write-csv-to -" \
    -c ";SELECT log_body FROM all_logs" \
    -c ":write-csv-to -" \
    hide-stmt-src/java-example.0
cp hide-stmt-orig.java ${HIDE_SRC_FILE}

# a statement filter can't be made by SQL in a view other than LOG, by
# changing a filter's language either
run_cap_test ${lnav_test} -n \
    -c ":add-source-path hide-stmt-src" \
    -c ";INSERT INTO lnav_view_filters (view_name, pattern) VALUES ('text', 'logger')" \
    -c ";UPDATE lnav_view_filters SET language = 'statement', pattern = 'Server.java:15' WHERE view_name = 'text'" \
    hide-stmt-src/java-example.0 \
    ${HIDE_SRC_FILE}

# SQL can't filter a statement in that's already filtered out, the same as
# :filter-in-statement
run_cap_test ${lnav_test} -n \
    -c ":add-source-path hide-stmt-src" \
    -c ":filter-out-statement Server.java:15" \
    -c ";INSERT INTO lnav_view_filters (view_name, type, language, pattern) VALUES ('log', 'in', 'statement', 'Server.java:15')" \
    hide-stmt-src/java-example.0

# or move a filter to a statement another filter has
run_cap_test ${lnav_test} -n \
    -c ":add-source-path hide-stmt-src" \
    -c ":filter-out-statement Server.java:14" \
    -c ":filter-out-statement Server.java:15" \
    -c ";UPDATE lnav_view_filters SET pattern = 'Server.java:15' WHERE pattern LIKE '%:14@%'" \
    hide-stmt-src/java-example.0

# a filter waiting for its source is found by a longer path than the one it
# was given
run_cap_test ${lnav_test} -n \
    -c ":filter-out-statement Server.java:15" \
    -c ":delete-filter hide-stmt-src/com/example/net/Server.java:15" \
    -c "${HIDE_COUNT}" \
    -c ":write-csv-to -" \
    hide-stmt-src/java-example.0

# a filter given by a line with no statement waits for its source; once the
# source is added, it says there's no statement there
run_cap_test ${lnav_test} -n \
    -c ":filter-out-statement Server.java:12" \
    -c ":add-source-path hide-stmt-src" \
    -c ";SELECT count(*) AS stmts FROM source_log_stmt('Server.java')" \
    -c ";SELECT 1" \
    -c "${HIDE_COUNT}" \
    -c ":write-csv-to -" \
    hide-stmt-src/java-example.0

# any line of a statement that spans several finds its filter
rm -rf wrap-stmt-src
cp -r ${test_dir}/log2src/java wrap-stmt-src
chmod -R u+w wrap-stmt-src
awk 'NR == 15 { print "        Runnable r = () -> logger.warn(\"client {} \""; print "            + \"is slow\", client);"; next } { print }' \
    hide-stmt-orig.java > wrap-stmt-src/com/example/net/Server.java
run_cap_test ${lnav_test} -n \
    -c ":add-source-path wrap-stmt-src" \
    -c ":filter-out-statement Server.java:15" \
    -c ":delete-filter Server.java:16" \
    -c "${HIDE_COUNT}" \
    -c ":write-csv-to -" \
    wrap-stmt-src/java-example.0

# a path tail that two filters' files end with is the file log2src finds for
# it
rm -rf tail-stmt-src
cp -r ${test_dir}/log2src/java tail-stmt-src
chmod -R u+w tail-stmt-src
mkdir -p tail-stmt-src/com/example/other
cp hide-stmt-orig.java tail-stmt-src/com/example/other/Server.java
run_cap_test ${lnav_test} -n \
    -c ":add-source-path tail-stmt-src" \
    -c ":filter-out-statement net/Server.java:15" \
    -c ":filter-out-statement other/Server.java:15" \
    -c ";SELECT source_find_file('Server.java') AS found" \
    -c ":write-csv-to -" \
    -c ":switch-to-view log" \
    -c ":delete-filter Server.java:15" \
    -c "${HIDE_ID}" \
    -c ":write-csv-to -" \
    tail-stmt-src/java-example.0

# a log without levels, like dmesg's, gets the level of the statement that
# each message came from, unless the statement is too generic to say
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/c" \
    -c ";SELECT count(*) AS stmts FROM log_stmt_stats" \
    -c ";SELECT log_line, log_level, log_body FROM all_logs" \
    -c ":write-csv-to -" \
    -c ":set-min-log-level warning" \
    -c ";SELECT inner_height AS rows_at_warning FROM lnav_views WHERE name = 'log'" \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/c/dmesg.0

# with 'dmesg --decode', a message has a level of its own, so only the
# lines without one get the level of their statement
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/c" \
    -c ";SELECT count(*) AS stmts FROM log_stmt_stats" \
    -c ";SELECT log_line, log_level, facility, log_body FROM dmesg_log" \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/c/dmesg_decoded.0

# without a query of the statements, the map is started for just the files
# with messages without levels, and a query of the statements maps the rest
run_cap_test ${lnav_test} -n \
    -c ":add-source-path ${test_dir}/log2src/c" \
    -c ";SELECT log_line, log_level, log_body FROM all_logs" \
    -c ":write-csv-to -" \
    -c ":set-min-log-level warning" \
    -c ";SELECT inner_height AS rows_at_warning FROM lnav_views WHERE name = 'log'" \
    -c ":write-csv-to -" \
    -c ";SELECT count(*) AS stmts FROM log_stmt_stats" \
    -c ":write-csv-to -" \
    ${test_dir}/log2src/c/dmesg.0
