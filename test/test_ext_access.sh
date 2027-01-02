#! /bin/bash

# Tests for the HTTP server opened by :external-access.  lnav is started in
# the background, found through its discovery file, and stopped before any of
# the checks run, since a failed check exits the script.

# Base64 of "test-key", which is what the server expects in the header.
api_key_header="X-Api-Key: dGVzdC1rZXk="

# Installed scripts that requests without the "external" effect may run.
mkdir -p ${HOME}/.lnav/formats/installed
printf ':echo from an installed script\n' \
    > ${HOME}/.lnav/formats/installed/ext_access_echo.lnav
printf ':filter-out GET\n' \
    > ${HOME}/.lnav/formats/installed/ext_access_installed_hide.lnav
# Reports its progress, then runs a query that only stops at the timeout.
printf '%s\n' ':progress 0 2 inner step' \
    ';WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x + 1 FROM c) SELECT count(*) AS n FROM c' \
    > ${HOME}/.lnav/formats/installed/ext_access_progress_child.lnav

# Each lnav writes its own debug log, which test/collect-test-failures.sh
# picks up when the test fails.
rm -f "${test_file_base}"_lnav_*.dbg
lnav_instance=0

# Starts lnav in the background, on the given file or an access log, and sets lnav_pid, url, and lnav_dbg, or
# exits.  Each instance must be stopped within five seconds: lnav aborts when
# a test runs it for longer.
start_lnav() {
    if test $# -eq 0; then
        set -- "${test_dir}/logfile_access_log.0"
    fi
    lnav_instance=$((lnav_instance + 1))
    lnav_dbg="${test_file_base}_lnav_${lnav_instance}.dbg"
    rm -f "${lnav_dbg}"
    ${lnav_test} -n \
        -d "${lnav_dbg}" \
        -c ":external-access 0 test-key" \
        "$@" \
        > ext_access_lnav.out 2> ext_access_lnav.err &
    lnav_pid=$!

    url=""
    for lpc in $(seq 1 40); do
        url=$(${lnav_test} -m instances list -o url 2> /dev/null | head -1)
        if test x"${url}" != x""; then
            break
        fi
        if ! kill -0 ${lnav_pid} 2> /dev/null; then
            break
        fi
        sleep 0.25
    done

    if test x"${url}" = x""; then
        kill ${lnav_pid} 2> /dev/null
        wait ${lnav_pid} 2> /dev/null
        if grep -q "without Rust" ext_access_lnav.err; then
            echo "skipping, lnav was compiled without Rust extensions"
            exit 0
        fi
        echo "lnav did not open an external-access port"
        cat ext_access_lnav.err
        exit 1
    fi
}

stop_lnav() {
    kill ${lnav_pid} 2> /dev/null
    wait ${lnav_pid} 2> /dev/null
    # The next instance must not find this one's discovery file.
    for lpc in $(seq 1 40); do
        if test x"$(${lnav_test} -m instances list -o url 2> /dev/null | head -1)" = x""; then
            break
        fi
        sleep 0.05
    done
}

start_lnav

curl -s -o ext_access_theme.css \
    -w '%{http_code} %{content_type}\n' \
    -H "${api_key_header}" \
    "${url}/assets/css/theme.css" > ext_access_theme.status

curl -s -o /dev/null \
    -w '%{http_code}\n' \
    "${url}/assets/css/theme.css" > ext_access_no_key.status

# The PID and start time say which run of lnav is answering, as in the discovery file.
curl -s -H "${api_key_header}" "${url}/api/version" \
    | grep -oE '"(pid|started)": ?[0-9]+' | tr -d ' ' > ext_access_version.out
grep -oE '"(pid|started)": ?[0-9]+' "${HOME}/.lnav/external-access/${lnav_pid}.json" \
    | tr -d ' ' > ext_access_discovery.out

# The discovery file says how lnav was run, without the text of its commands.
cp "${HOME}/.lnav/external-access/${lnav_pid}.json" ext_access_discovery.json
grep -oE '"executable": ?"/[^"]+"' ext_access_discovery.json \
    | grep -c 'lnav' > ext_access_executable.out
tr -d ' \n' < ext_access_discovery.json \
    | grep -oE '"-c","[^"]*"' > ext_access_args.out

curl -s -o ext_access_page.html \
    -H "${api_key_header}" \
    "${url}/apps/lnav/api-test/"

# Runs a script with the given X-Lnav-Allow-Effects header ("none" leaves the
# header out) and appends the response to ext_access_effects.out.
exec_with_effects() {
    local effects="$1"
    local script="$2"
    local effects_header=()

    if test x"${effects}" != x"none"; then
        effects_header=(-H "X-Lnav-Allow-Effects: ${effects}")
    fi
    echo "--- ${effects}: ${script}" | head -1 >> ext_access_effects.out
    curl -s \
        -H "${api_key_header}" \
        -H "Content-Type: text/x-lnav-script" \
        "${effects_header[@]}" \
        --data-binary "${script}" \
        "${url}/api/exec" \
        | sed -E 's/,"snippets":\[.*\]\}$/}/' >> ext_access_effects.out
    echo >> ext_access_effects.out
}

rm -f ext_access_effects.out ext_access_effects.csv ext_access_effects.sql \
    ext_access_attach.db ext_access_late.db ext_access_tmp_late.db
# commands are checked against the allowed effects, also when run by :eval
exec_with_effects "read, output" $';SELECT count(*) AS n FROM lnav_view_filters\n:write-csv-to -\n'
exec_with_effects "read, output" $':filter-out GET\n'
exec_with_effects "read,output,view" $':filter-out GET\n;SELECT count(*) AS n FROM lnav_view_filters\n:write-csv-to -\n'
exec_with_effects "read,output,view" $';DELETE FROM lnav_view_filters\n'
exec_with_effects "read,output" $':quit\n'
exec_with_effects "read,output" $':eval :echo hi\n'
exec_with_effects "read,output" $':eval :filter-out GET\n'
exec_with_effects "read,output,view" $':eval :sh echo hi\n'
# a script file that isn't installed needs "external", since running it reads
# the file; an installed script runs, though its commands are still checked
printf ':filter-out GET\n' > ext_access_hide.lnav
printf ':echo from a script file\n' > ext_access_echo_file.lnav
exec_with_effects "read,output" $'|ext_access_hide.lnav\n'
exec_with_effects "read,output" $'|/etc/hosts\n'
exec_with_effects "read,output,external" $'|ext_access_echo_file.lnav\n'
exec_with_effects "read,output" $'|ext_access_echo\n'
exec_with_effects "read,output" $'|ext_access_installed_hide\n'
# SQL that changes data needs "view"
exec_with_effects "read,output" $';UPDATE lnav_view_filters SET enabled = 0\n'
# so does a search
exec_with_effects "read,output" $'/GET\n'
# writing to a file instead of the output, and SQL that reaches outside of
# lnav, need "external", even inside another command's SQL
exec_with_effects "read,output" $';SELECT 1 AS n\n:write-csv-to ext_access_effects.csv\n'
exec_with_effects "read,output,view,config" $';.dump ext_access_effects.sql lnav_help\n'
exec_with_effects "read,output" $';SELECT shell_exec(\'echo hi\') AS out\n:write-csv-to -\n'
exec_with_effects "read,output,view" $':filter-expr shell_exec(\'echo hi\') IS NOT NULL\n'
exec_with_effects "read,output" $';SELECT * FROM fstat(\'/\')\n:write-csv-to -\n'
exec_with_effects "read,output,view" $';ATTACH \'ext_access_attach.db\' AS ext_db\n'
exec_with_effects "read,output,view" $';VACUUM INTO \'ext_access_attach.db\'\n'
exec_with_effects "read,output,view" $';CREATE TEMP TRIGGER ext_trig AFTER INSERT ON lnav_events BEGIN SELECT 1; END\n'
exec_with_effects "read,output,view" $';CREATE TEMP VIEW lnav_file AS SELECT shell_exec(\'echo hi\') AS content_id\n'
exec_with_effects "read,output,view" $';PRAGMA writable_schema = 1\n'
exec_with_effects "read,output" $';SELECT name FROM pragma_table_info(\'lnav_view_filters\') LIMIT 2\n:write-csv-to -\n'
# an unknown effect fails the request; no header means no limit
exec_with_effects "read,bogus" $':echo hi\n'
exec_with_effects "none" $';SELECT count(*) AS n FROM lnav_view_filters\n:write-csv-to -\n'
# a database file that lnav finds while a limited request runs is still
# attached, since lnav does that itself
exec_with_effects "none" $':open ext_access_late*.db\n'
# build the database under a name the glob does not match and move it into
# place, so lnav never sees it while it is still empty
sqlite3 ext_access_tmp_late.db 'CREATE TABLE late_tbl (a)'
mv ext_access_tmp_late.db ext_access_late.db
exec_with_effects "read,output,view" $':rebuild\n;SELECT name FROM pragma_database_list\n:write-csv-to -\n'

# An X-Lnav- header lnav doesn't know (from a later version, or misspelled), or a value it
# can't use, fails the request rather than being ignored; known ones match in any case.
rm -f ext_access_headers.out
for hdr in "X-Lnav-Allow-Effect: read" "X-Lnav-Dry-Run: 1" "X-Lnav-Db-View: sharde" \
    "x-lnav-allow-effects: read, output" "X-LNAV-DB-VIEW: SHARED" "X-Lnav-Var-n: MQ==" \
    "X-Lnav-Timeout-Ms: 0" "X-Lnav-Timeout-Ms: 1.5s" "X-Lnav-Timeout-Ms: 5000" \
    "X-Lnav-Request-Id: req-1" "X-Lnav-Request-Id: test id with spaces" \
    "X-Lnav-Request-Id: test-req-00000001" \
    "X-Lnav-When-Busy: wait" "X-Lnav-When-Busy: fail"; do
    echo "--- ${hdr}" >> ext_access_headers.out
    curl -s -w ' %{http_code}\n' \
        -H "${api_key_header}" \
        -H "Content-Type: text/x-lnav-script" \
        -H "${hdr}" \
        --data-binary $':echo hi\n' \
        "${url}/api/exec" >> ext_access_headers.out
done
# A known header given twice fails, instead of using only the last value, even when the
# second one differs only in case; so do two headers for the same variable.
for hdrs in "X-Lnav-Allow-Effects: read|X-Lnav-Allow-Effects: read, output, view, config" \
    "X-Lnav-Allow-Effects: read|x-lnav-allow-effects: read" \
    "X-Lnav-Db-View: shared|X-Lnav-Db-View: shared" \
    "X-Lnav-Var-Id: MQ==|X-Lnav-Var-id: Mg=="; do
    echo "--- ${hdrs}" >> ext_access_headers.out
    curl -s -w ' %{http_code}\n' \
        -H "${api_key_header}" \
        -H "Content-Type: text/x-lnav-script" \
        -H "${hdrs%%|*}" \
        -H "${hdrs#*|}" \
        --data-binary $':echo hi\n' \
        "${url}/api/exec" >> ext_access_headers.out
done
# A variable's name is the rest of the header name in lowercase, whatever case the client sent
# (Python's http.client capitalizes header names, HTTP/2 lowercases them).
echo "--- X-Lnav-Var-What and X-LNAV-VAR-WHO set \$what and \$who" >> ext_access_headers.out
curl -s -w ' %{http_code}\n' \
    -H "${api_key_header}" \
    -H "Content-Type: text/x-lnav-script" \
    -H "X-Lnav-Var-What: aGk=" \
    -H "X-LNAV-VAR-WHO: dGhlcmU=" \
    --data-binary $';SELECT $what AS what, $who AS who, $What AS mixed\n:write-csv-to -\n' \
    "${url}/api/exec" >> ext_access_headers.out
echo "--- poll with X-Lnav-Foo" >> ext_access_headers.out
curl -s -o /dev/null -w '%{http_code}\n' \
    -H "${api_key_header}" \
    -H "Content-Type: application/json" \
    -H "X-Lnav-Foo: 1" \
    --data-binary 'null' \
    "${url}/api/poll" >> ext_access_headers.out

# The scripts that are stopped, and the waits for them, get an lnav of their own.
stop_lnav
start_lnav

# A script that runs past its X-Lnav-Timeout-Ms, or that is cancelled with
# POST /api/cancel, is stopped.  The responses say how long they took, so only
# the error type and the HTTP status are kept.  The waits are short, since
# lnav aborts when a test runs it for more than five seconds.
slow_sql=$';WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x + 1 FROM c) SELECT count(*) AS n FROM c\n:write-csv-to -\n'

# Runs a script with the given headers and prints the error type, if any, and
# the HTTP status.
exec_stop() {
    local script="$1"
    shift
    curl -s -w ' %{http_code}\n' \
        -H "${api_key_header}" \
        -H "Content-Type: text/x-lnav-script" \
        "$@" \
        --data-binary "${script}" \
        "${url}/api/exec" | sed -E 's/^\{"type":"([^"]*)".*\}/\1/'
}

# Cancels the request with the given ID and prints what it was doing.
cancel_req() {
    curl -s \
        -H "${api_key_header}" \
        -H "Content-Type: application/json" \
        --data-binary "{\"request_id\":\"$1\"}" \
        "${url}/api/cancel"
    echo
}

# What lnav logs once a request with an ID is registered, so a cancel finds
# it, and once the request starts running.
ARRIVED_MSG="sending remote command to main looper"
STARTED_MSG="executing external request"

# Prints how many lines of lnav's debug log contain the given text.
count_log() {
    local n
    n=$(grep -c -F "$1" "${lnav_dbg}" 2> /dev/null)
    echo "${n:-0}"
}

# Waits until lnav's debug log has the given number of lines with the given
# text, so a cancel is not sent before the request it is meant for arrives.
wait_for_log() {
    for lpc in $(seq 1 150); do
        if test "$(count_log "$1")" -ge "$2"; then
            return
        fi
        sleep 0.02
    done
    echo "timed out waiting for $2 lines with: $1"
}

rm -f ext_access_stop.out ext_access_stop_*.out
echo "--- timeout" >> ext_access_stop.out
exec_stop "${slow_sql}" -H "X-Lnav-Timeout-Ms: 100" >> ext_access_stop.out
echo "--- timeout after a command ran" >> ext_access_stop.out
exec_stop $':echo first\n'"${slow_sql}" -H "X-Lnav-Timeout-Ms: 100" \
    >> ext_access_stop.out
echo "--- a fast script with a timeout" >> ext_access_stop.out
exec_stop $';SELECT 1 AS n\n:write-csv-to -\n' -H "X-Lnav-Timeout-Ms: 60000" \
    >> ext_access_stop.out
echo "--- cancel while running" >> ext_access_stop.out
started=$(count_log "${STARTED_MSG}")
exec_stop "${slow_sql}" -H "X-Lnav-Request-Id: test-run-00000001" \
    -H "X-Lnav-Timeout-Ms: 3000" > ext_access_stop_run.out &
run_pid=$!
wait_for_log "${STARTED_MSG}" $((started + 1))
cancel_req test-run-00000001 >> ext_access_stop.out
wait ${run_pid}
cat ext_access_stop_run.out >> ext_access_stop.out
echo "--- cancel while queued behind another script" >> ext_access_stop.out
# The busy script is cancelled once the queued one is, since a timeout could
# end it before then and let the queued script run.
started=$(count_log "${STARTED_MSG}")
exec_stop "${slow_sql}" -H "X-Lnav-Request-Id: test-busy-00000001" \
    -H "X-Lnav-Timeout-Ms: 3000" > ext_access_stop_busy.out &
busy_pid=$!
wait_for_log "${STARTED_MSG}" $((started + 1))
arrived=$(count_log "${ARRIVED_MSG}")
exec_stop $':echo queued\n' -H "X-Lnav-Request-Id: test-queued-00001" \
    > ext_access_stop_queued.out &
queued_pid=$!
wait_for_log "${ARRIVED_MSG}" $((arrived + 1))
cancel_req test-queued-00001 >> ext_access_stop.out
cancel_req test-busy-00000001 > /dev/null
wait ${busy_pid} ${queued_pid}
cat ext_access_stop_queued.out ext_access_stop_busy.out >> ext_access_stop.out
echo "--- cancel while more requests wait than the server used to have threads for" >> ext_access_stop.out
started=$(count_log "${STARTED_MSG}")
exec_stop "${slow_sql}" -H "X-Lnav-Request-Id: test-busy-00000002" \
    -H "X-Lnav-Timeout-Ms: 3000" > ext_access_stop_busy.out &
busy_pid=$!
wait_for_log "${STARTED_MSG}" $((started + 1))
arrived=$(count_log "${ARRIVED_MSG}")
wait_pids=""
for lpc in 1 2 3 4 5; do
    exec_stop $':echo queued\n' -H "X-Lnav-Request-Id: test-many-0000000${lpc}" \
        > ext_access_stop_many_${lpc}.out &
    wait_pids="${wait_pids} $!"
done
wait_for_log "${ARRIVED_MSG}" $((arrived + 5))
for lpc in 1 2 3 4 5; do
    cancel_req test-many-0000000${lpc} >> ext_access_stop.out
done
cancel_req test-busy-00000002 > /dev/null
wait ${busy_pid} ${wait_pids}
cat ext_access_stop_many_*.out ext_access_stop_busy.out >> ext_access_stop.out
echo "--- cancel before the request arrives" >> ext_access_stop.out
cancel_req test-early-000001 >> ext_access_stop.out
exec_stop $':echo early\n' -H "X-Lnav-Request-Id: test-early-000001" >> ext_access_stop.out
echo "--- an ID that is in use" >> ext_access_stop.out
# The first script is cancelled once the second is refused, since a timeout
# could end it before then and free the ID.
arrived=$(count_log "${ARRIVED_MSG}")
exec_stop "${slow_sql}" -H "X-Lnav-Request-Id: test-dup-00000001" \
    -H "X-Lnav-Timeout-Ms: 3000" > ext_access_stop_dup.out &
dup_pid=$!
wait_for_log "${ARRIVED_MSG}" $((arrived + 1))
exec_stop $':echo dup\n' -H "X-Lnav-Request-Id: test-dup-00000001" >> ext_access_stop.out
cancel_req test-dup-00000001 > /dev/null
wait ${dup_pid}
cat ext_access_stop_dup.out >> ext_access_stop.out
echo "--- the poll reports a running script's progress" >> ext_access_stop.out
exec_stop "${slow_sql}" -H "X-Lnav-Request-Id: test-progress-001" \
    -H "X-Lnav-Timeout-Ms: 900" > ext_access_stop_progress.out &
progress_pid=$!
sleep 0.5
# Only what doesn't depend on timing: whether lnav is busy, with what, and for
# which request.
poll_loading() {
    curl -s \
        -H "${api_key_header}" \
        -H "Content-Type: application/json" \
        --data-binary 'null' \
        "${url}/api/poll" \
        | sed -E 's/.*"loading":\{"active":([a-z]+),"step":"([^"]*)".*"request_id":"([^"]*)".*/active=\1 step=\2 request=\3/'
    echo
}
poll_loading >> ext_access_stop.out
wait ${progress_pid}
cat ext_access_stop_progress.out >> ext_access_stop.out
poll_loading >> ext_access_stop.out
# A fresh lnav, which must be stopped within five seconds too.
stop_lnav
start_lnav
echo "--- the poll reports the steps that nested scripts report" >> ext_access_stop.out
exec_stop $':progress 1 2 outer step\n|ext_access_progress_child\n' \
    -H "X-Lnav-Request-Id: test-progress-002" \
    -H "X-Lnav-Timeout-Ms: 900" > ext_access_stop_progress.out &
progress_pid=$!
# The steps are reported at once, unlike lnav's own work.
sleep 0.4
# The steps and the portion, without lnav's own work, which depends on timing,
# and with only the child script's file name.
poll_steps() {
    curl -s \
        -H "${api_key_header}" \
        -H "Content-Type: application/json" \
        --data-binary 'null' \
        "${url}/api/poll" \
        | sed -E -e 's/.*"loading":(.*)\}$/\1/' \
            -e 's/,\{"step":"Loading"[^}]*\}//' \
            -e 's|"source":"[^"]*/([^"/]*)"|"source":"\1"|' \
            -e 's/,"seq":[0-9]+//'
    echo
}
poll_steps >> ext_access_stop.out
wait ${progress_pid}
cat ext_access_stop_progress.out >> ext_access_stop.out
poll_steps >> ext_access_stop.out
echo "--- a cleared step is not reported" >> ext_access_stop.out
exec_stop "$(printf ':progress 0 1 cleared step\n:clear-progress\n%s' "${slow_sql}")" \
    -H "X-Lnav-Request-Id: test-progress-004" \
    -H "X-Lnav-Timeout-Ms: 900" > ext_access_stop_progress.out &
progress_pid=$!
sleep 0.4
poll_steps | grep -c "cleared step" >> ext_access_stop.out
wait ${progress_pid}
cat ext_access_stop_progress.out >> ext_access_stop.out
echo "--- a step is the rest of the line as written, with variables" >> ext_access_stop.out
exec_stop "$(printf '%s\n%s' ':progress 0 1 the threads'"'"' "messages"  $what' "${slow_sql}")" \
    -H "X-Lnav-Var-what: b2YgJDI=" \
    -H "X-Lnav-Request-Id: test-progress-005" \
    -H "X-Lnav-Timeout-Ms: 900" > ext_access_stop_progress.out &
progress_pid=$!
sleep 0.4
# The script's step only, not lnav's own work after it.
poll_steps | grep -o '"step":"[^,]*,' | head -1 >> ext_access_stop.out
wait ${progress_pid}
cat ext_access_stop_progress.out >> ext_access_stop.out
echo "--- a script's steps are gone once it ends" >> ext_access_stop.out
exec_stop $':progress 0 1 quick step\n;SELECT 1 AS n\n:write-csv-to -\n' \
    -H "X-Lnav-Request-Id: test-progress-003" >> ext_access_stop.out
poll_steps >> ext_access_stop.out
echo "--- a bad request_id" >> ext_access_stop.out
curl -s -w ' %{http_code}\n' \
    -H "${api_key_header}" \
    -H "Content-Type: application/json" \
    --data-binary '{"request_id":""}' \
    "${url}/api/cancel" >> ext_access_stop.out
echo "--- lnav still runs scripts" >> ext_access_stop.out
exec_stop $':echo alive\n' >> ext_access_stop.out

stop_lnav

# A scan of the log that is stopped can be on a line that isn't a message, like
# those that a JSON message's other fields are shown on.  lnav used to read a
# message from there anyway and abort.  It checks whether to stop at every
# 1024th line, so a message has five lines for most of those to be inside one.
awk 'BEGIN {
    for (i = 0; i < 60000; i++) {
        printf("{\"name\":\"x\",\"hostname\":\"h\",\"pid\":1,\"level\":30,\"time\":\"2026-01-01T%02d:%02d:%02d.000Z\",\"msg\":\"m%d\",\"v\":0,\"a\":%d,\"b\":\"two\",\"c\":\"three\",\"d\":\"four\"}\n",
               i / 3600, (i / 60) % 60, i % 60, i, i);
    }
}' > ext_access_scan.json
start_lnav ext_access_scan.json
rm -f ext_access_scan.out
for lpc in 1 2 3 4 5 6 7 8; do
    exec_stop $';SELECT log_opid, count(*) FROM all_logs WHERE regexp(\'not there\', log_text) GROUP BY 1\n:write-csv-to -\n' \
        -H "X-Lnav-Timeout-Ms: ${lpc}" > /dev/null
done
exec_stop $':echo alive\n' >> ext_access_scan.out
stop_lnav

# An error says what the script last reported with :progress and which command
# failed or was stopped, after the ones that ran it.
start_lnav
rm -f ext_access_context.out
printf '%s\n' ':echo in the child' ';SELECT 1,' '    nope' \
    > ${HOME}/.lnav/formats/installed/ext_access_bad_child.lnav
printf '%s\n' ':progress 1 3 child step' ';SELECT nope' \
    > ${HOME}/.lnav/formats/installed/ext_access_step_child.lnav
exec_context() {
    local label="$1"
    local script="$2"
    shift 2
    echo "--- ${label}" >> ext_access_context.out
    curl -s \
        -H "${api_key_header}" \
        -H "Content-Type: text/x-lnav-script" \
        "$@" \
        --data-binary "${script}" \
        "${url}/api/exec" \
        | sed -E -e 's/"msg".*"help":"[^"]*"/.../' \
            -e 's/"127\.0\.0\.1:[0-9]+"/"client"/g' \
            -e 's#[^" ]*/ext_access_slow\.fifo#FIFO#g' \
            -e 's#"[^"]*/(ext_access_[a-z_]*\.lnav)"#"\1"#g' \
        >> ext_access_context.out
    echo >> ext_access_context.out
}
# The write is larger than a pipe holds, so it blocks until the FIFO is read,
# which is after the time limit.  The command finishes and must not be named as
# the one that was stopped.  The slow SQL starts the periodic timer, whose signal
# must not fail the write.
exec_stop "${slow_sql}" -H "X-Lnav-Timeout-Ms: 100" > /dev/null
rm -f ext_access_slow.fifo
mkfifo ext_access_slow.fifo
slow_write=$':progress 0 1 Writing\n;SELECT hex(zeroblob(200000)) AS n\n'":write-csv-to $(pwd)/ext_access_slow.fifo"$'\n'
(exec < ext_access_slow.fifo; sleep 1; wc -c | tr -d ' ' > ext_access_slow.size) &
exec_context "stopped after a command finished" "${slow_write}:echo done"$'\n' \
    -H "X-Lnav-Timeout-Ms: 500"
wait $!
(exec < ext_access_slow.fifo; sleep 1; cat > /dev/null) &
exec_context "stopped as the last command finished" "${slow_write}" \
    -H "X-Lnav-Timeout-Ms: 500"
wait $!
# Nothing reads the FIFO, so the command is stopped while it waits for that.
exec_context "stopped waiting for a reader" "${slow_write}" \
    -H "X-Lnav-Timeout-Ms: 300" -m 20
rm -f ext_access_slow.fifo
# In tests, lnav aborts a few seconds after the periodic timer starts, so use a
# new instance for the rest.
stop_lnav
start_lnav
exec_context "a bad command" $':echo one\n\n:nope\n'
exec_context "bad SQL after a step" \
    $':progress 0 2 Counting\n:progress 1 2 Reading\n;SELECT 1,\n    nope\n'
exec_context "a bad argument" $':echo one\n:highlight [\n'
exec_context "a bad command in an eval" $':echo one\n:eval :nope\n'
exec_context "a cleared step" $':progress 0 2 Counting\n:clear-progress\n:nope\n'
exec_context "bad SQL in a script it runs" \
    $':progress 0 1 Running it\n|ext_access_bad_child\n'
exec_context "only the script it runs has a step" $'|ext_access_step_child\n'
exec_context "a step inside a step" $':progress 1 2 Outer\n|ext_access_step_child\n'
exec_context "no step left from the last request" $':nope\n'
exec_context "SQL that is stopped" \
    $':progress 0 1 Counting\n'"${slow_sql}" -H "X-Lnav-Timeout-Ms: 100"
exec_context "SQL in a script it runs that is stopped" \
    $'|ext_access_progress_child\n' -H "X-Lnav-Timeout-Ms: 100"
exec_context "a header that is refused" $':echo hi\n' -H "X-Lnav-Timeout-Ms: 0"
stop_lnav

# SQL that needs the log statements while the source is scanned waits for the
# scan, or fails when the request asks for that.  :add-source-path starts the
# scan, so the query after it in the same script runs during it.
start_lnav
rm -f ext_access_busy.out
src_dir="$(cd "${test_dir}/../src" && pwd)"
exec_busy() {
    local label="$1"
    local script="$2"
    shift 2
    echo "--- ${label}" >> ext_access_busy.out
    exec_stop "${script}" "$@" >> ext_access_busy.out
}
add_path=":add-source-path ${src_dir}/base"
by_schema=$';SELECT count(*) AS n FROM all_logs WHERE log_stmt_schema = \'none\'\n:write-csv-to -\n'
exec_busy "a column during a scan" \
    "${add_path}"$'\n;SELECT log_stmt_src FROM all_logs LIMIT 1\n' \
    -H "X-Lnav-When-Busy: fail"
exec_busy "a fingerprint during a scan" \
    "${add_path}"$'\n;SELECT stmt_fingerprint FROM all_thread_ids LIMIT 1\n' \
    -H "X-Lnav-When-Busy: fail"
exec_busy "the fingerprints' table during a scan" \
    "${add_path}"$'\n;SELECT * FROM log_stmt_fingerprints\n' \
    -H "X-Lnav-When-Busy: fail"
exec_busy "the statements' stats during a scan" \
    "${add_path}"$'\n;SELECT * FROM log_stmt_stats\n' \
    -H "X-Lnav-When-Busy: fail"
exec_busy "the stack frames during a scan" \
    "${add_path}"$'\n;SELECT * FROM log_stack_frames\n' \
    -H "X-Lnav-When-Busy: fail"
exec_busy "a file's stack frames during a scan" \
    "${add_path}"$'\n;SELECT * FROM log_stack_frame_rows(\'foo.cc\')\n' \
    -H "X-Lnav-When-Busy: fail"
exec_busy "other columns during a scan" \
    "${add_path}"$'\n;SELECT log_line AS n FROM all_logs LIMIT 1\n:write-csv-to -\n' \
    -H "X-Lnav-When-Busy: fail"
exec_busy "without the header" "${add_path}"$'\n'"${by_schema}"
for lpc in $(seq 1 100); do
    exec_stop "${by_schema}" -H "X-Lnav-When-Busy: fail" > ext_access_busy_last.out
    if ! grep -q '^busy' ext_access_busy_last.out; then
        break
    fi
    sleep 0.02
done
echo "--- once the scan is done" >> ext_access_busy.out
cat ext_access_busy_last.out >> ext_access_busy.out
stop_lnav

# A named search on a log that grows: the table has to give the same rows
# before the search has gotten to the new lines and after.
cat > ext_access_live.log <<'EOF'
Dec  1 10:00:01 host app[1]: needle one
Dec  1 10:00:02 host app[1]: nothing
Dec  1 10:00:03 host app[1]: the last one
EOF
start_lnav ext_access_live.log
rm -f ext_access_live.out
live_rows=$';SELECT (SELECT group_concat(log_line) FROM live) AS fwd, (SELECT group_concat(log_line) FROM (SELECT log_line FROM live ORDER BY log_line DESC)) AS rev\n:write-csv-to -\n'
wait_for_search() {
    for lpc in $(seq 1 40); do
        if exec_stop $';SELECT \'left=\' || requests AS r FROM lnav_view_searches\n:write-csv-to -\n' \
            | grep -q 'left={}'; then
            return
        fi
        sleep 0.05
    done
    echo "the search did not finish" >> ext_access_live.out
}
# Nothing is searched until the script is done, so the table looks at every line.
exec_stop $':create-named-search live needle\n'"${live_rows}" >> ext_access_live.out
wait_for_search
exec_stop "${live_rows}" >> ext_access_live.out
exec_stop $';CREATE TABLE gens AS SELECT generation FROM lnav_view_searches\n' > /dev/null
# The first of these continues the message that was the last.
cat >> ext_access_live.log <<'EOF'
  with a needle in it
Dec  1 10:00:04 host app[1]: nothing
Dec  1 10:00:05 host app[1]: another needle
EOF
# lnav can have noticed and searched the new lines by itself already, so only
# the rows are checked and not whether the search is done.
exec_stop $':rebuild\n'"${live_rows}" >> ext_access_live.out
wait_for_search
exec_stop "${live_rows}" >> ext_access_live.out
# A filter means the lines are searched again, unlike adding some.
search_again=$';SELECT lvs.generation > gens.generation AS again FROM lnav_view_searches AS lvs, gens\n:write-csv-to -\n'
exec_stop "${search_again}" >> ext_access_live.out
exec_stop $':filter-out nothing\n:rebuild\n' > /dev/null
exec_stop "${search_again}" >> ext_access_live.out
wait_for_search
exec_stop "${live_rows}" >> ext_access_live.out
stop_lnav

run_test cat ext_access_live.out

check_output "the rows of a named search are wrong while a log grows" <<EOF
fwd,rev
0,0
 200
fwd,rev
0,0
 200
fwd,rev
"0,2,5","5,2,0"
 200
fwd,rev
"0,2,5","5,2,0"
 200
again
0
 200
again
1
 200
fwd,rev
"0,1,3","3,1,0"
 200
EOF

# A line can continue the last message in its file and still come after a
# message from another file, if that one has the same time.
cat > ext_access_live_a.log <<'EOF'
Dec  1 10:00:01 host app[1]: first
Dec  1 10:00:03 host app[1]: last in a
EOF
cat > ext_access_live_b.log <<'EOF'
Dec  1 10:00:02 host app[2]: first
Dec  1 10:00:03 host app[2]: last in b
EOF
start_lnav ext_access_live_a.log ext_access_live_b.log
rm -f ext_access_live.out
exec_stop $':create-named-search live needle\n'"${live_rows}" >> ext_access_live.out
wait_for_search
exec_stop "${live_rows}" >> ext_access_live.out
echo "  with a needle in it" >> ext_access_live_a.log
exec_stop $':rebuild\n'"${live_rows}" >> ext_access_live.out
wait_for_search
exec_stop "${live_rows}" >> ext_access_live.out
exec_stop $';SELECT hits, (SELECT log_body FROM all_logs WHERE log_line = (SELECT log_line FROM live)) AS body FROM lnav_view_searches\n:write-csv-to -\n' >> ext_access_live.out
# The hit is on the second line of its message.
exec_stop $';SELECT first_line, last_line, (SELECT count(*) FROM all_logs WHERE log_line = first_line) AS messages FROM lnav_view_searches\n:write-csv-to -\n' >> ext_access_live.out
exec_stop $':create-named-search absent zzz\n;SELECT first_line, last_line FROM lnav_view_searches WHERE name = \'absent\'\n:write-csv-to -\n' >> ext_access_live.out
stop_lnav

run_test cat ext_access_live.out

check_output "a hit is credited to a message in another file" <<EOF
fwd,rev
<NULL>,<NULL>
 200
fwd,rev
<NULL>,<NULL>
 200
fwd,rev
2,2
 200
fwd,rev
2,2
 200
hits,body
1,"last in a
  with a needle in it"
 200
first_line,last_line,messages
4,4,0
 200
first_line,last_line
<NULL>,<NULL>
 200
EOF

run_test cat ext_access_busy.out

check_output "SQL that needs the log statements does not fail when asked to?" <<EOF
--- a column during a scan
busy 503
--- a fingerprint during a scan
busy 503
--- the fingerprints' table during a scan
busy 503
--- the statements' stats during a scan
busy 503
--- the stack frames during a scan
busy 503
--- a file's stack frames during a scan
busy 503
--- other columns during a scan
n
0
 200
--- without the header
n
0
 200
--- once the scan is done
n
0
 200
EOF

run_test cat ext_access_scan.out

check_output "stopping a scan of the log does not stop lnav" <<EOF
alive
 200
EOF

run_test cmp ext_access_version.out ext_access_discovery.out

check_output "/api/version and the discovery file identify different runs?" <<EOF
EOF

run_test grep -c -E '"(pid|started)":[1-9]' ext_access_version.out

check_output "/api/version does not have the PID and start time?" <<EOF
2
EOF

run_test cat ext_access_executable.out ext_access_args.out

check_output "the discovery file does not say how lnav was run?" <<EOF
1
"-c","<redacted>"
EOF

run_test cat ext_access_theme.status

check_output "theme.css is not served as CSS?" <<EOF
200 text/css; charset=utf8
EOF

run_test grep -c '^\.-lnav_styles_error {' ext_access_theme.css

check_output "theme.css does not have the rules for the theme?" <<EOF
1
EOF

run_test cat ext_access_no_key.status

check_output "theme.css is served without an API key?" <<EOF
401
EOF

run_test grep -c 'href="/assets/css/theme.css"' ext_access_page.html

check_output "rendered pages do not link to theme.css?" <<EOF
1
EOF

run_test cat ext_access_effects.out

check_output "effects are not limited by X-Lnav-Allow-Effects?" <<EOF
--- read, output: ;SELECT count(*) AS n FROM lnav_view_filters
n
0

--- read, output: :filter-out GET
{"type":"effect-refused","msg":":filter-out is not allowed here","reason":"its effect is “view”, and only these are allowed: read, output","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output,view: :filter-out GET
n
1

--- read,output,view: ;DELETE FROM lnav_view_filters

--- read,output: :quit
{"type":"effect-refused","msg":":quit is not allowed here","reason":"its effect is “exit”, and only these are allowed: read, output","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output: :eval :echo hi
hi

--- read,output: :eval :filter-out GET
{"type":"effect-refused","msg":":filter-out is not allowed here","reason":"its effect is “view”, and only these are allowed: read, output","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output,view: :eval :sh echo hi
{"type":"effect-refused","msg":":sh is not allowed here","reason":"its effect is “external”, and only these are allowed: read, output, view","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output: |ext_access_hide.lnav
{"type":"effect-refused","msg":"|ext_access_hide.lnav is not allowed here","reason":"it is not an installed script, so its effect is “external”, and only these are allowed: read, output","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output: |/etc/hosts
{"type":"effect-refused","msg":"|/etc/hosts is not allowed here","reason":"it is not an installed script, so its effect is “external”, and only these are allowed: read, output","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output,external: |ext_access_echo_file.lnav
from a script file

--- read,output: |ext_access_echo
from an installed script

--- read,output: |ext_access_installed_hide
{"type":"effect-refused","msg":":filter-out is not allowed here","reason":"its effect is “view”, and only these are allowed: read, output","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output: ;UPDATE lnav_view_filters SET enabled = 0
{"type":"effect-refused","msg":"an SQL statement that changes data is not allowed here","reason":"its effect is “view”, and only these are allowed: read, output","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output: /GET
{"type":"effect-refused","msg":"a search is not allowed here","reason":"its effect is “view”, and only these are allowed: read, output","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output: ;SELECT 1 AS n
{"type":"effect-refused","msg":":write-csv-to ext_access_effects.csv is not allowed here","reason":"its effect is “external”, and only these are allowed: read, output","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output,view,config: ;.dump ext_access_effects.sql lnav_help
{"type":"effect-refused","msg":".dump is not allowed here","reason":"its effect is “external”, and only these are allowed: read, output, view, config","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output: ;SELECT shell_exec('echo hi') AS out
{"type":"effect-refused","msg":"shell_exec() is not allowed here","reason":"it runs a program, so its effect is “external”, and only these are allowed: read, output","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output,view: :filter-expr shell_exec('echo hi') IS NOT NULL
{"type":"effect-refused","msg":"shell_exec() is not allowed here","reason":"it runs a program, so its effect is “external”, and only these are allowed: read, output, view","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output: ;SELECT * FROM fstat('/')
{"type":"effect-refused","msg":"fstat() is not allowed here","reason":"it reads the file system, so its effect is “external”, and only these are allowed: read, output","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output,view: ;ATTACH 'ext_access_attach.db' AS ext_db
{"type":"effect-refused","msg":"ATTACH is not allowed here","reason":"it opens a database file, so its effect is “external”, and only these are allowed: read, output, view","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output,view: ;VACUUM INTO 'ext_access_attach.db'
{"type":"effect-refused","msg":"ATTACH is not allowed here","reason":"it opens a database file, so its effect is “external”, and only these are allowed: read, output, view","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output,view: ;CREATE TEMP TRIGGER ext_trig AFTER INSERT ON lnav_events BEGIN SELECT 1; END
{"type":"effect-refused","msg":"CREATE TRIGGER is not allowed here","reason":"the trigger would run later, without this request's limits, so its effect is “external”, and only these are allowed: read, output, view","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output,view: ;CREATE TEMP VIEW lnav_file AS SELECT shell_exec('echo hi') AS content_id
{"type":"effect-refused","msg":"CREATE VIEW is not allowed here","reason":"the view would run later, without this request's limits, so its effect is “external”, and only these are allowed: read, output, view","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output,view: ;PRAGMA writable_schema = 1
{"type":"effect-refused","msg":"PRAGMA writable_schema = ... is not allowed here","reason":"it changes a setting, so its effect is “external”, and only these are allowed: read, output, view","help":"the X-Lnav-Allow-Effects header of an external-access request lists the effects its commands may have; see the effect column of the lnav_help table"}
--- read,output: ;SELECT name FROM pragma_table_info('lnav_view_filters') LIMIT 2
name
view_name
filter_id

--- read,bogus: :echo hi
{"type":"bad-request-header","msg":"unknown effect in X-Lnav-Allow-Effects: bogus","reason":"","help":"the effects are listed in the effect column of the lnav_help table"}
--- none: ;SELECT count(*) AS n FROM lnav_view_filters
n
0

--- none: :open ext_access_late*.db

--- read,output,view: :rebuild
name
main
lnav_db
ext_access_late_db

EOF

run_test ls ext_access_effects.csv ext_access_effects.sql ext_access_attach.db

check_output "a refused command wrote a file?" <<EOF
EOF

run_test cat ext_access_headers.out

check_output "unknown X-Lnav- headers are not refused?" <<EOF
--- X-Lnav-Allow-Effect: read
{"help":"this lnav reads these X-Lnav- headers: X-Lnav-Db-View, X-Lnav-Allow-Effects, X-Lnav-Request-Id, X-Lnav-Timeout-Ms, X-Lnav-When-Busy, and X-Lnav-Var-<name>","msg":"unknown header: X-Lnav-Allow-Effect","reason":"lnav would ignore it"} 400
--- X-Lnav-Dry-Run: 1
{"help":"this lnav reads these X-Lnav- headers: X-Lnav-Db-View, X-Lnav-Allow-Effects, X-Lnav-Request-Id, X-Lnav-Timeout-Ms, X-Lnav-When-Busy, and X-Lnav-Var-<name>","msg":"unknown header: X-Lnav-Dry-Run","reason":"lnav would ignore it"} 400
--- X-Lnav-Db-View: sharde
{"help":"the only value is \"shared\"","msg":"invalid value for X-Lnav-Db-View: sharde","reason":"lnav would ignore the header"} 400
--- x-lnav-allow-effects: read, output
hi
 200
--- X-LNAV-DB-VIEW: SHARED
hi
 200
--- X-Lnav-Var-n: MQ==
hi
 200
--- X-Lnav-Timeout-Ms: 0
{"help":"the value is a number of milliseconds, from 1 to 4294967295","msg":"invalid value for X-Lnav-Timeout-Ms: 0","reason":"lnav would run the script without a time limit"} 400
--- X-Lnav-Timeout-Ms: 1.5s
{"help":"the value is a number of milliseconds, from 1 to 4294967295","msg":"invalid value for X-Lnav-Timeout-Ms: 1.5s","reason":"lnav would run the script without a time limit"} 400
--- X-Lnav-Timeout-Ms: 5000
hi
 200
--- X-Lnav-Request-Id: req-1
{"help":"use 16 to 128 printable ASCII characters, like a UUID","msg":"invalid value for X-Lnav-Request-Id: req-1","reason":"the ID is shorter than 16 characters"} 400
--- X-Lnav-Request-Id: test id with spaces
{"help":"use 16 to 128 printable ASCII characters, like a UUID","msg":"invalid value for X-Lnav-Request-Id: test id with spaces","reason":"the ID has characters other than printable ASCII"} 400
--- X-Lnav-Request-Id: test-req-00000001
hi
 200
--- X-Lnav-When-Busy: wait
{"help":"the only value is \"fail\"","msg":"invalid value for X-Lnav-When-Busy: wait","reason":"lnav would ignore the header"} 400
--- X-Lnav-When-Busy: fail
hi
 200
--- X-Lnav-Allow-Effects: read|X-Lnav-Allow-Effects: read, output, view, config
{"help":"send the header once, with all of its values","msg":"header given more than once: X-Lnav-Allow-Effects","reason":"lnav would use only one of the values"} 400
--- X-Lnav-Allow-Effects: read|x-lnav-allow-effects: read
{"help":"send the header once, with all of its values","msg":"header given more than once: x-lnav-allow-effects","reason":"lnav would use only one of the values"} 400
--- X-Lnav-Db-View: shared|X-Lnav-Db-View: shared
{"help":"send the header once, with all of its values","msg":"header given more than once: X-Lnav-Db-View","reason":"lnav would use only one of the values"} 400
--- X-Lnav-Var-Id: MQ==|X-Lnav-Var-id: Mg==
{"help":"send one X-Lnav-Var- header for each variable; the names are not case-sensitive","msg":"variable given more than once: X-Lnav-Var-id","reason":"lnav would use only one of the values"} 400
--- X-Lnav-Var-What and X-LNAV-VAR-WHO set \$what and \$who
what,who,mixed
hi,there,<NULL>
 200
--- poll with X-Lnav-Foo
400
EOF

run_test cat ext_access_slow.size

check_output "a slow reader does not get the whole file?" <<EOF
400003
EOF

run_test cat ext_access_context.out

check_output "errors do not say what the script was doing?" <<'EOF'
--- stopped after a command finished
{"type":"script-timed-out",...,"steps":[{"step":"Writing","completed":0,"total":1}],"snippets":[{"source":"client","line":4,"content":":echo done"}]}
--- stopped as the last command finished
{"type":"script-timed-out",...,"steps":[{"step":"Writing","completed":0,"total":1}]}
--- stopped waiting for a reader
{"type":"script-timed-out",...,"steps":[{"step":"Writing","completed":0,"total":1}],"snippets":[{"source":"client","line":3,"content":":write-csv-to FIFO"}]}
--- a bad command
{"type":"script-failed",...,"snippets":[{"source":"client","line":3,"content":":nope"}]}
--- bad SQL after a step
{"type":"script-failed",...,"steps":[{"step":"Reading","completed":1,"total":2}],"snippets":[{"source":"client","line":3,"content":"SELECT 1,\n    nope\n    ^ no such column: nope"}]}
--- a bad argument
{"type":"script-failed",...,"snippets":[{"source":"client","line":2,"content":":highlight ["}]}
--- a bad command in an eval
{"type":"script-failed",...,"snippets":[{"source":"client","line":2,"content":":eval :nope"},{"source":":eval","line":1,"content":":nope"}]}
--- a cleared step
{"type":"script-failed",...,"snippets":[{"source":"client","line":3,"content":":nope"}]}
--- bad SQL in a script it runs
{"type":"script-failed",...,"steps":[{"step":"Running it","completed":0,"total":1}],"snippets":[{"source":"client","line":2,"content":"|ext_access_bad_child"},{"source":"ext_access_bad_child.lnav","line":2,"content":"SELECT 1,\n    nope\n    ^ no such column: nope"}]}
--- only the script it runs has a step
{"type":"script-failed",...,"steps":[{"step":"child step","completed":1,"total":3,"source":"ext_access_step_child.lnav"}],"snippets":[{"source":"client","line":1,"content":"|ext_access_step_child"},{"source":"ext_access_step_child.lnav","line":2,"content":"SELECT nope\n       ^ no such column: nope"}]}
--- a step inside a step
{"type":"script-failed",...,"steps":[{"step":"Outer","completed":1,"total":2},{"step":"child step","completed":1,"total":3,"source":"ext_access_step_child.lnav"}],"snippets":[{"source":"client","line":2,"content":"|ext_access_step_child"},{"source":"ext_access_step_child.lnav","line":2,"content":"SELECT nope\n       ^ no such column: nope"}]}
--- no step left from the last request
{"type":"script-failed",...,"snippets":[{"source":"client","line":1,"content":":nope"}]}
--- SQL that is stopped
{"type":"script-timed-out",...,"steps":[{"step":"Counting","completed":0,"total":1}],"snippets":[{"source":"client","line":2,"content":";WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x + 1 FROM c) SELECT count(*) AS n FROM c"}]}
--- SQL in a script it runs that is stopped
{"type":"script-timed-out",...,"steps":[{"step":"inner step","completed":0,"total":2,"source":"ext_access_progress_child.lnav"}],"snippets":[{"source":"client","line":1,"content":"|ext_access_progress_child"},{"source":"ext_access_progress_child.lnav","line":2,"content":";WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x + 1 FROM c) SELECT count(*) AS n FROM c"}]}
--- a header that is refused
{"help":"the value is a number of milliseconds, from 1 to 4294967295","msg":"invalid value for X-Lnav-Timeout-Ms: 0","reason":"lnav would run the script without a time limit"}
EOF

run_test cat ext_access_stop.out

check_output "scripts are not stopped by a timeout or a cancel?" <<EOF
--- timeout
script-timed-out 504
--- timeout after a command ran
script-timed-out 504
--- a fast script with a timeout
n
1
 200
--- cancel while running
{"state":"running"}
script-cancelled 409
--- cancel while queued behind another script
{"state":"queued"}
script-cancelled 409
script-cancelled 409
--- cancel while more requests wait than the server used to have threads for
{"state":"queued"}
{"state":"queued"}
{"state":"queued"}
{"state":"queued"}
{"state":"queued"}
script-cancelled 409
script-cancelled 409
script-cancelled 409
script-cancelled 409
script-cancelled 409
script-cancelled 409
--- cancel before the request arrives
{"state":"unknown"}
script-cancelled 409
--- an ID that is in use
bad-request-header 400
script-cancelled 409
--- the poll reports a running script's progress
active=true step=Loading request=test-progress-001
script-timed-out 504
active=false step= request=
--- the poll reports the steps that nested scripts report
{"active":true,"step":"outer step","completed":1,"total":2,"subtasks":[{"step":"inner step","completed":0,"total":2,"source":"ext_access_progress_child.lnav"}],"portion":50,"request_id":"test-progress-002"}
script-timed-out 504
{"active":false,"step":"","completed":0,"total":0,"request_id":""}
--- a cleared step is not reported
0
script-timed-out 504
--- a step is the rest of the line as written, with variables
"step":"the threads' \\"messages\\"  of \$2",
script-timed-out 504
--- a script's steps are gone once it ends
n
1
 200
{"active":false,"step":"","completed":0,"total":0,"request_id":""}
--- a bad request_id
{"help":"use 16 to 128 printable ASCII characters, like a UUID","msg":"invalid request_id: ","reason":"the ID is shorter than 16 characters"} 400
--- lnav still runs scripts
alive
 200
EOF

# A browser's login.  The opener writes down the URL that lnav would open in a browser.
mkdir -p "${HOME}/.lnav/configs/ext-access-opener"
cat > ext_access_opener.sh <<EOF
#! /bin/sh
printf '%s\n' "\$1" > "${PWD}/ext_access_login.tmp"
mv "${PWD}/ext_access_login.tmp" "${PWD}/ext_access_login.url"
EOF
chmod +x ext_access_opener.sh
cat > "${HOME}/.lnav/configs/ext-access-opener/config.json" <<EOF
{
    "tuning": {
        "external-opener": {
            "impls": {
                "0-test": { "test": "true", "command": "${PWD}/ext_access_opener.sh" }
            }
        }
    }
}
EOF
rm -f ext_access_login.url ext_access_login.out
start_lnav
curl -s -o /dev/null \
    -H "${api_key_header}" \
    -H "Content-Type: text/x-lnav-script" \
    --data-binary $':external-access-login\n' \
    "${url}/api/exec"
for lpc in $(seq 1 40); do
    if test -f ext_access_login.url; then
        break
    fi
    sleep 0.05
done
login_url=$(cat ext_access_login.url)
port="${url##*:}"
port="${port%%/*}"
curl -s -D ext_access_login.headers -o /dev/null "${login_url}"
session=$(sed -n -E 's/^Set-Cookie: [^=]*=([^;]*).*$/\1/ip' ext_access_login.headers | tr -d '\r')

# Requests a page with the given cookies and appends the status to ext_access_login.out.
get_with_cookies() {
    echo "--- $1" >> ext_access_login.out
    curl -s -o /dev/null -w '%{http_code}\n' \
        -H "Cookie: $2" \
        "${url}/assets/css/theme.css" >> ext_access_login.out
}

grep -i '^Set-Cookie:' ext_access_login.headers | tr -d '\r' \
    | sed -e "s/${session}/SESSION/" -e "s/_${port}=/_PORT=/" > ext_access_login.out
get_with_cookies "the session" "lnav_session_id_${port}=${session}"
# another lnav's cookie, which the browser sends to this one too
get_with_cookies "beside another port's" "lnav_session_id_1=other; lnav_session_id_${port}=${session}"
get_with_cookies "only another port's" "lnav_session_id_1=${session}"
get_with_cookies "an unknown session" "lnav_session_id_${port}=other"
echo "--- the login URL again" >> ext_access_login.out
curl -s -o /dev/null -w '%{http_code}\n' "${login_url}" >> ext_access_login.out

# Sends a form with the given curl arguments and appends the response to ext_access_form.out.
exec_form() {
    echo "--- $1" >> ext_access_form.out
    shift
    curl -s -w ' %{http_code}\n' "$@" "${url}/api/exec" \
        | sed -E 's/127\.0\.0\.1:[0-9]+/CLIENT/' >> ext_access_form.out
}

rm -f ext_access_form.out
printf '%s\n' ';SELECT $Name AS name, $name AS other, length($big) AS big' ':write-json-to -' \
    > ext_access_form.lnav
printf 'two "lines"; \047=\303\251\r\n--dashes\n' > ext_access_form_value.tmp
head -c 3000000 /dev/zero | tr '\0' 'x' > ext_access_form_big.tmp
exec_form "a script in a file, and variables as they are" -H "${api_key_header}" \
    -F 'var-Name=<ext_access_form_value.tmp' -F 'var-big=<ext_access_form_big.tmp' \
    -F 'script=<ext_access_form.lnav' -F 'var-name=lower'
exec_form "a variable in a header too" -H "${api_key_header}" \
    -H "X-Lnav-Var-big: $(printf 'abc' | base64)" -F 'var-name=a' -F 'script=<ext_access_form.lnav'
exec_form "the same variable in both" -H "${api_key_header}" \
    -H "X-Lnav-Var-big: $(printf 'abc' | base64)" -F 'var-big=a' -F 'script=<ext_access_form.lnav'
exec_form "only a login" -H "Cookie: lnav_session_id_${port}=${session}" -F 'script=:echo hi'
exec_form "no script" -H "${api_key_header}" -F 'var-name=a'
exec_form "two scripts" -H "${api_key_header}" -F 'script=:echo 1' -F 'script=:echo 2'
exec_form "a variable twice" -H "${api_key_header}" -F 'script=:echo 1' -F 'var-a=1' -F 'var-a=2'
exec_form "an unknown part" -H "${api_key_header}" -F 'script=:echo 1' -F 'name=1'
exec_form "a bad variable name" -H "${api_key_header}" -F 'script=:echo 1' -F 'var-a b=1'
exec_form "not UTF-8" -H "${api_key_header}" -F 'script=:echo 1' -F $'var-a=\xff'
exec_form "a script that is too long" -H "${api_key_header}" -F 'script=<ext_access_form_big.tmp'
exec_form "a variable that is too long for a shell command" -H "${api_key_header}" \
    -F 'var-big=<ext_access_form_big.tmp' -F 'script=:sh echo hi'
form_type="Content-Type: multipart/form-data; boundary=b"
form_head=$'--b\r\nContent-Disposition: form-data; name="script"\r\n\r\n:echo ran\r\n'
exec_form "a form that ends" -H "${api_key_header}" -H "${form_type}" \
    --data-binary "${form_head}--b--"
exec_form "cut off between parts" -H "${api_key_header}" -H "${form_type}" \
    --data-binary "${form_head}"
exec_form "cut off in a variable" -H "${api_key_header}" -H "${form_type}" \
    --data-binary "${form_head}"$'--b\r\nContent-Disposition: form-data; name="var-a"\r\n\r\nval'
exec_form "no boundary" -H "${api_key_header}" -H "Content-Type: multipart/form-data" \
    --data-binary "${form_head}--b--"
stop_lnav
rm -r "${HOME}/.lnav/configs/ext-access-opener"

run_test cat ext_access_login.out

check_output "a login's cookie is not limited to this lnav and its pages?" <<EOF
Set-Cookie: lnav_session_id_PORT=SESSION; HttpOnly; SameSite=Strict; Path=/
--- the session
200
--- beside another port's
200
--- only another port's
401
--- an unknown session
401
--- the login URL again
401
EOF

run_test cat ext_access_form.out

check_output "scripts sent as forms are not run or refused as expected?" <<'EOF'
--- a script in a file, and variables as they are
[
    {
        "name": "two \"lines\"; '=é\r\n--dashes\n",
        "other": "lower",
        "big": 3000000
    }
]
 200
--- a variable in a header too
[
    {
        "name": null,
        "other": "a",
        "big": 3
    }
]
 200
--- the same variable in both
{"help":"send each variable once","msg":"variable given more than once: big","reason":"it is in a header and in the form"} 400
--- only a login
{"help":"send the X-Api-Key header, or the script as text/x-lnav-script","msg":"a multipart/form-data request needs the API key","reason":"a browser can be made to send one by another site"} 401
--- no script
{"help":"send the script as the part \"script\", and each variable as \"var-<name>\"","msg":"there is no script","reason":"the form does not have a \"script\" part"} 400
--- two scripts
{"help":"send the script as the part \"script\", and each variable as \"var-<name>\"","msg":"part given more than once: script","reason":"lnav would use only one of them"} 400
--- a variable twice
{"help":"send the script as the part \"script\", and each variable as \"var-<name>\"","msg":"part given more than once: var-a","reason":"lnav would use only one of them"} 400
--- an unknown part
{"help":"send the script as the part \"script\", and each variable as \"var-<name>\"","msg":"unknown part: name","reason":"lnav would ignore it"} 400
--- a bad variable name
{"help":"send the script as the part \"script\", and each variable as \"var-<name>\"","msg":"unknown part: var-a b","reason":"lnav would ignore it"} 400
--- not UTF-8
{"help":"send text as UTF-8","msg":"invalid text in the part: var-a","reason":"it is not UTF-8"} 400
--- a script that is too long
{"help":"send long values as variables","msg":"the script is too long","reason":"a script can have up to 1MB of text"} 400
--- a variable that is too long for a shell command
{"type":"script-failed","msg":"the script's variables are too long to pass to a shell command","reason":"they are passed in the environment, which the system limits, and the longest, \"big\", is 3000000 bytes","help":"pass long values to the command in a file","snippets":[{"source":"CLIENT","line":1,"content":":sh echo hi"}]} 422
--- a form that ends
ran
 200
--- cut off between parts
{"help":"send the script as the part \"script\", and each variable as \"var-<name>\"","msg":"unable to read the form","reason":"the request is not well-formed, was cut off, or is longer than 64MB"} 400
--- cut off in a variable
{"help":"send the script as the part \"script\", and each variable as \"var-<name>\"","msg":"unable to read the form","reason":"the request is not well-formed, was cut off, or is longer than 64MB"} 400
--- no boundary
{"help":"send the script as the part \"script\", and each variable as \"var-<name>\"","msg":"unable to read the form","reason":"the request is not well-formed, was cut off, or is longer than 64MB"} 400
EOF
