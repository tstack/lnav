#! /bin/bash

export YES_COLOR=1
export TZ=UTC

# The stdin captures this test makes get demuxed into per-container files.
# lnav's work directory is keyed on the uid alone, so without a private one
# those show up in another test that happens to be reading stdin at the same
# time -- the suite runs its test files in parallel.
export LNAV_WORK_DIR="${PWD}/demux-work"
rm -rf "${LNAV_WORK_DIR}"
mkdir -p "${LNAV_WORK_DIR}"

cat ${test_dir}/logfile_docker_compose.0 | run_cap_test env TEST_COMMENT="docker-demux-no-ts" \
     ${lnav_test} -n

cat ${test_dir}/logfile_docker_compose_with_ts.0 | run_cap_test env TEST_COMMENT="docker-demux-with-ts" \
     ${lnav_test} -n

run_cap_test ${lnav_test} -n ${test_dir}/logfile_docker_compose_with_ts.0

# The first message has an empty body
run_cap_test ${lnav_test} -n ${test_dir}/logfile_docker_compose_empty_body.0

run_cap_test ${lnav_test} -n ${test_dir}/logfile_mux_zookeeper.0

run_cap_test ${lnav_test} -n \
    -c ';SELECT * FROM lnav_file_demux_metadata' \
    ${test_dir}/logfile_mux_zookeeper.0

run_cap_test ${lnav_test} -n ${test_dir}/logfile_docker_compose_with_noise.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view text' \
    ${test_dir}/logfile_docker_compose_with_noise.0

run_cap_test ${lnav_test} -n ${test_dir}/logfile_muxed_syslog.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM syslog_log" \
    ${test_dir}/logfile_muxed_syslog.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT * FROM lnav_file_demux_metadata ORDER BY filepath ASC" \
    ${test_dir}/logfile_muxed_syslog.0

# The output of "kubectl logs --prefix", with and without "--timestamps"
run_cap_test ${lnav_test} -n ${test_dir}/logfile_kubectl_prefix.0

cat ${test_dir}/logfile_kubectl_prefix_with_ts.0 | run_cap_test env TEST_COMMENT="kubectl-demux-with-ts" \
     ${lnav_test} -n

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line, log_time, log_level, log_format, regexp_replace(log_path, '.*/(web-)', '\\1') AS container, log_body FROM all_logs" \
    -c ":write-json-to -" \
    ${test_dir}/logfile_kubectl_prefix_with_ts.0

# A custom format that matches the whole line is preferred over the demuxer
run_cap_test ${lnav_test} -n -I ${test_dir}/demux-custom \
    -c ';SELECT log_line, log_format, log_level, log_body FROM all_logs' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_demux_custom.0

cat ${test_dir}/logfile_demux_custom.0 | run_cap_test env TEST_COMMENT="custom-format-no-demux" \
     ${lnav_test} -n -I ${test_dir}/demux-custom \
    -c ';SELECT log_line, log_format, log_level, log_body FROM all_logs' \
    -c ':write-csv-to -'

# A custom format that only matches the body does not prevent demuxing
run_cap_test ${lnav_test} -n -I ${test_dir}/demux-custom \
    -c ';SELECT log_line, log_format, log_level, log_body, basename(log_path) AS name FROM all_logs' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_demux_custom_body.0

# A custom format whose file-pattern does not match does not prevent demuxing
run_cap_test ${lnav_test} -n -I ${test_dir}/demux-custom \
    -c ';SELECT log_line, log_format, log_level, log_body, basename(log_path) AS name FROM all_logs' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_demux_custom_name.0

# Escape sequences are ignored when checking for a custom format
run_cap_test ${lnav_test} -n -I ${test_dir}/demux-custom \
    -c ';SELECT log_line, log_format, log_level, log_body, basename(log_path) AS name FROM all_logs' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_demux_custom_ansi.0

# One regex in a custom format that matches the whole line is enough
run_cap_test ${lnav_test} -n -I ${test_dir}/demux-custom \
    -c ';SELECT log_line, log_format, log_level, log_body, basename(log_path) AS name FROM all_logs' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_demux_custom_loose.0
