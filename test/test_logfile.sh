#! /bin/bash

export TZ=UTC
echo ${top_srcdir}
echo ${top_builddir}

run_cap_test ${lnav_test} -n \
    -c ':goto 3' \
    ${test_dir}/logfile_invalid_utf8.0

printf '#Date:\t20\x800-2-02\n0\n' | run_cap_test \
    env TEST_COMMENT="short timestamp" ${lnav_test} -n

printf '000\n000\n#Fields: 0\n0\n#Fields: 0\n0' | run_cap_test \
    env TEST_COMMENT="invalid w3c log" ${lnav_test} -n

printf '#Date:\t3/9/3/0\x85 2\n0\n' | run_cap_test \
    env TEST_COMMENT="invalid w3c timestamp" ${lnav_test} -n

printf '[8.0000]0\n' | run_cap_test \
    env TEST_COMMENT="zero timestamp" ${lnav_test} -n

printf '#Fields: date time 0 date\n2000/2 00:00 0 2000/80' | run_cap_test \
    env TEST_COMMENT="invalid w3c #1451" ${lnav_test} -n

cat > rollover_in.0 <<EOF
2600/2 0 00:00:00 0:
00:2 0 00:00:00 0:
00:2 0 00:00:00 0:
EOF
touch -t 200711030923 rollover_in.0

run_cap_test env TEST_COMMENT="invalid date rollover" ${lnav_test} -n rollover_in.0

printf '#Fields: 0\tcs-bytes\n#Fields: 0\n\t0 #\n0' | run_cap_test \
    env TEST_COMMENT="w3c with dupe #Fields" ${lnav_test} -n

printf '#Fields: \xf9\t)\n0\n' | run_cap_test \
    env TEST_COMMENT="garbage w3c fields #1" ${lnav_test} -n

run_cap_test env TEST_COMMENT="w3c with bad header" ${lnav_test} -n <<EOF
#Fields: 0 time
 00:00
#Date:
EOF

printf '\x2b0\x1b[a' | run_cap_test \
    env TEST_COMMENT="log line with an ansi escape" ${lnav_test} -n

run_cap_test ${lnav_test} -n \
    -c ';SELECT * FROM logline' \
    ${test_dir}/logfile_block.1

if test x"${TSHARK_CMD}" != x""; then
  run_test env TZ=UTC ${lnav_test} -n ${test_dir}/dhcp.pcapng

  check_output "pcap file is not recognized" <<EOF
2004-12-05 19:16:24.317453 0.0.0.0 → 255.255.255.255 DHCP 314 DHCP Discover - Transaction ID 0x3d1d
2004-12-05 19:16:24.317748 192.168.0.1 → 192.168.0.10 DHCP 342 DHCP Offer    - Transaction ID 0x3d1d
2004-12-05 19:16:24.387484 0.0.0.0 → 255.255.255.255 DHCP 314 DHCP Request  - Transaction ID 0x3d1e
2004-12-05 19:16:24.387798 192.168.0.1 → 192.168.0.10 DHCP 342 DHCP ACK      - Transaction ID 0x3d1e
EOF

  # make sure piped binary data is left alone
  run_test cat ${test_dir}/dhcp.pcapng | env TZ=UTC ${lnav_test} -n

  check_output "pcap file is not recognized" <<EOF
2004-12-05 19:16:24.317453 0.0.0.0 → 255.255.255.255 DHCP 314 DHCP Discover - Transaction ID 0x3d1d
2004-12-05 19:16:24.317748 192.168.0.1 → 192.168.0.10 DHCP 342 DHCP Offer    - Transaction ID 0x3d1d
2004-12-05 19:16:24.387484 0.0.0.0 → 255.255.255.255 DHCP 314 DHCP Request  - Transaction ID 0x3d1e
2004-12-05 19:16:24.387798 192.168.0.1 → 192.168.0.10 DHCP 342 DHCP ACK      - Transaction ID 0x3d1e
EOF

  run_cap_test ${lnav_test} -n ${test_dir}/dhcp-trunc.pcapng

  gunzip -c ${test_dir}/capture.btsnoop.gz > capture.btsnoop
  run_cap_test ${lnav_test} -n -c ':goto 790' capture.btsnoop
fi


cp ${srcdir}/logfile_syslog.0 truncfile.0
chmod u+w truncfile.0

run_test ${lnav_test} -d /tmp/lnav.err -n \
    -c ";update syslog_log set log_mark = 1 where log_line = 1" \
    -c ":write-to truncfile.0" \
    -c ":goto 1" \
    truncfile.0

check_output "truncated log file not detected" <<EOF
Nov  3 09:23:38 veridian automount[16442]: attempting to mount entry /auto/opt
EOF


if locale -a | grep fr_FR; then
    cp ${srcdir}/logfile_syslog_fr.0 logfile_syslog_fr_test.0
    touch -t 200711030923 logfile_syslog_fr_test.0
    run_test env LC_ALL=fr_FR.UTF-8 ${lnav_test} -n \
        -c ";SELECT log_time FROM syslog_log" \
        -c ":write-csv-to -" \
        logfile_syslog_fr_test.0

    check_output "french locale is not recognized" <<EOF
log_time
2007-08-19 11:08:37.000000
EOF
fi

unset YES_COLOR
if test x"${LIBARCHIVE_LIBS}" != x""; then
    rm -rf logfile-tmp
    mkdir logfile-tmp
    run_test env TMPDIR=logfile-tmp ${lnav_test} -n \
      -c ':config /tuning/archive-manager/min-free-space -1' \
      ${srcdir}/logfile_syslog.0

    check_error_output "invalid min-free-space allowed?" <<EOF
  error: “-1” is not a valid value for option “/tuning/archive-manager/min-free-space”
 reason: value must be greater than or equal to 0
 --> input:1
 = help: Property Synopsis
           /tuning/archive-manager/min-free-space <bytes>
         Description
           The minimum free space, in bytes, to maintain when unpacking archives
EOF

    rm -rf logfile-tmp/lnav-*
    if test x"${XZ_CMD}" != x""; then
        ${XZ_CMD} -z -c ${srcdir}/logfile_syslog.1 > logfile_syslog.1.xz

        run_test env TMPDIR=logfile-tmp ${lnav_test} -n \
            -c ':config /tuning/archive-manager/min-free-space 1125899906842624' \
            -c ':config /tuning/archive-manager/cache-ttl 1d' \
            ${srcdir}/logfile_syslog.0

        run_test env TMPDIR=logfile-tmp ${lnav_test} -d /tmp/lnav.err -n \
            logfile_syslog.1.xz

        sed -e "s|lnav-user-[0-9]*-work|lnav-user-NNN-work|g" \
            -e "s|arc-[0-9a-z]*-logfile|arc-NNN-logfile|g" \
            -e "s|space on disk \(.*\) is|space on disk (NNN) is|g" \
            -e "s|${builddir}||g" \
            `test_err_filename` > test_logfile.big.out
        mv test_logfile.big.out `test_err_filename`
        check_error_output "decompression worked?" <<EOF
 error: unable to open file: /logfile_syslog.1.xz
 reason: failed to extract archive “/logfile_syslog.1.xz”
 |        reason: available space on disk (NNN) is below the minimum-free threshold (1.1PB).  Unable to unpack 'logfile_syslog.1.xz' to 'logfile-tmp/lnav-user-NNN-work/archives/arc-NNN-logfile_syslog.1.xz'
EOF

        run_test env TMPDIR=logfile-tmp ${lnav_test} -n \
            -c ':config /tuning/archive-manager/min-free-space 33554432' \
            ${srcdir}/logfile_syslog.0

        run_test env TMPDIR=logfile-tmp ${lnav_test} -n \
            logfile_syslog.1.xz

        check_output "decompression not working" <<EOF
Dec  3 09:23:38 veridian automount[7998]: lookup(file): lookup for foobar failed
Dec  3 09:23:38 veridian automount[16442]: attempting to mount entry /auto/opt
Dec  3 09:23:38 veridian automount[7999]: lookup(file): lookup for opt failed
Jan  3 09:47:02 veridian sudo: timstack : TTY=pts/6 ; PWD=/auto/wstimstack/rpms/lbuild/test ; USER=root ; COMMAND=/usr/bin/tail /var/log/messages
EOF
    fi

    tar cfz ${builddir}/test-logs.tgz -C ${top_srcdir} test/logfile_access_log.0 test/logfile_access_log.1 test/logfile_empty.0 -C ${builddir}/.. src/lnav

    dd if=test-logs.tgz of=test-logs-trunc.tgz bs=4096 count=20

    mkdir -p logfile-tmp
    run_test env TMPDIR=logfile-tmp ${lnav_test} \
        -c ':config /tuning/archive-manager/cache-ttl 1d' \
        -n test-logs.tgz

    check_output "archive not unpacked" <<EOF
192.168.202.254 - - [20/Jul/2009:22:59:26 +0000] "GET /vmw/cgi/tramp HTTP/1.0" 200 134 "-" "gPXE/0.9.7"
192.168.202.254 - - [20/Jul/2009:22:59:29 +0000] "GET /vmw/vSphere/default/vmkboot.gz HTTP/1.0" 404 46210 "-" "gPXE/0.9.7"
192.168.202.254 - - [20/Jul/2009:22:59:29 +0000] "GET /vmw/vSphere/default/vmkernel.gz HTTP/1.0" 200 78929 "-" "gPXE/0.9.7"
10.112.81.15 - - [15/Feb/2013:06:00:31 +0000] "-" 400 0 "-" "-"
EOF

    if ! test -f logfile-tmp/*/archives/*-test-logs.tgz/test/logfile_access_log.0; then
        echo "archived file not unpacked"
        exit 1
    fi

    if test -w logfile-tmp/*/archives/*-test-logs.tgz/test/logfile_access_log.0; then
        echo "archived file is writable"
        exit 1
    fi

    env TMPDIR=logfile-tmp ${lnav_test} -d /tmp/lnav.err \
        -c ':config /tuning/archive-manager/cache-ttl 0d' \
        -n -q ${srcdir}/logfile_syslog.0

    if test -f logfile-tmp/lnav*/archives/*-test-logs.tgz/test/logfile_access_log.0; then
        echo "archive cache not deleted?"
        exit 1
    fi

    run_test env TMPDIR=logfile-tmp ${lnav_test} -n\
        -c ';SELECT view_name, basename(filepath), visible FROM lnav_view_files' \
        test-logs.tgz

    check_output "archive files not loaded correctly" <<EOF
view_name  basename(filepath)  visible
log       logfile_access_log.0       1
log       logfile_access_log.1       1
EOF

    run_test env TMPDIR=logfile-tmp ${lnav_test} -n \
        -c ';SELECT basename(filepath), basename(archive_path), archive_member FROM lnav_file ORDER BY archive_member' \
        -c ':write-csv-to -' \
        test-logs.tgz

    check_output "archive columns not set correctly" <<EOF
basename(filepath),basename(archive_path),archive_member
lnav,test-logs.tgz,src/lnav
logfile_access_log.0,test-logs.tgz,test/logfile_access_log.0
logfile_access_log.1,test-logs.tgz,test/logfile_access_log.1
logfile_empty.0,test-logs.tgz,test/logfile_empty.0
EOF

    run_test env TMPDIR=logfile-tmp ${lnav_test} -n \
        -c ";UPDATE lnav_file SET archive_member = 'other' WHERE archive_member = 'test/logfile_access_log.0'" \
        test-logs.tgz

    grep 'reason: the archive' `test_err_filename` > test_logfile.arcupd.out
    mv test_logfile.arcupd.out `test_err_filename`
    check_error_output "archive columns were updated" <<EOF
 reason: the archive_member column cannot be updated
EOF

    # The binary in the archive isn't indexed, and the details say why.
    run_test env TMPDIR=logfile-tmp ${lnav_test} -n \
        -c ";SELECT archive_member, details->>'\$.provenance' AS provenance, details->>'\$.actual-path' IS NOT NULL AS has_actual_path, (SELECT group_concat(value->>'\$.kind') FROM json_each(details->'\$.notes')) AS notes FROM lnav_file ORDER BY archive_member" \
        -c ':write-csv-to -' \
        test-logs.tgz

    check_output "file details not reported correctly" <<EOF
archive_member,provenance,has_actual_path,notes
src/lnav,archive,1,not-utf
test/logfile_access_log.0,archive,1,<NULL>
test/logfile_access_log.1,archive,1,<NULL>
test/logfile_empty.0,archive,1,<NULL>
EOF

    run_test env TMPDIR=logfile-tmp ${lnav_test} -n \
        test-logs-trunc.tgz

    sed -e "s|${builddir}||g" \
        -e 's/truncated gzip input/truncated/g' \
        -e 's/Truncated tar archive detected while reading data/truncated/g' \
        `test_err_filename` | head -2 \
        > test_logfile.trunc.out
    mv test_logfile.trunc.out `test_err_filename`
    check_error_output "truncated tgz not reported correctly" <<EOF
  error: unable to open file: /test-logs-trunc.tgz
 reason: failed to extract archive “/test-logs-trunc.tgz”
EOF

    mkdir -p rotmp
    chmod ugo-w rotmp
    run_test env TMPDIR=rotmp ${lnav_test} -n test-logs.tgz

    sed -e "s|lnav-user-[0-9]*-work|lnav-user-NNN-work|g" \
        -e 's|log\.0 -- .*|log\.0 -- ...|g' \
        -e "s|arc-[0-9a-z]*-test|arc-NNN-test|g" \
        -e "s|${builddir}||g" \
        `test_err_filename` | head -2 \
        > test_logfile.rotmp.out
    cp test_logfile.rotmp.out `test_err_filename`
    check_error_output "archive not unpacked" <<EOF
  error: unable to open file: /test-logs.tgz
 reason: failed to extract archive “/test-logs.tgz”
EOF

    run_cap_test env TMPDIR=logfile-tmp ${lnav_test} -n \
        ${srcdir}/abs-archive.tar.gz
fi

touch unreadable.log
chmod ugo-r unreadable.log

run_test ${lnav_test} -n unreadable.log

sed -e "s|/.*/unreadable.log|unreadable.log|g" `test_err_filename` | head -3 \
    > test_logfile.unreadable.out

mv test_logfile.unreadable.out `test_err_filename`
check_error_output "able to read an unreadable log file?" <<EOF
  error: file exists, but is not readable: unreadable.log
 reason: Permission denied
EOF

run_test ${lnav_test} -n 'unreadable.*'

check_output "unreadable file was not skipped" <<EOF
EOF

rm -rf rglob-tree
mkdir -p rglob-tree/a/b/c rglob-tree/.hidden
cp ${test_dir}/logfile_access_log.0 rglob-tree/top.log
cp ${test_dir}/logfile_access_log.1 rglob-tree/a/one.log
cp ${test_dir}/logfile_syslog.0 rglob-tree/a/b/c/deep.log
cp ${test_dir}/logfile_syslog.1 rglob-tree/.hidden/secret.log
ln -sf .. rglob-tree/a/loop

run_cap_test ${lnav_test} -n \
    -c ";SELECT substr(filepath, instr(filepath, 'rglob-tree')) AS path FROM lnav_file ORDER BY path" \
    'rglob-tree/**/*.log'

run_cap_test ${lnav_test} -n \
    -c ";SELECT substr(filepath, instr(filepath, 'rglob-tree')) AS path FROM lnav_file ORDER BY path" \
    'rglob-tree/**/c/*.log'

run_cap_test ${lnav_test} -n \
    -c ':hide-file **/rglob-tree/**/top.log' \
    'rglob-tree/**/*.log'

# HOME is set outside of the command so the absolute path is not part of the
# hash that names the expected output.
HOME=${PWD} run_cap_test ${lnav_test} -n \
    -c ";SELECT substr(filepath, instr(filepath, 'rglob-tree')) AS path FROM lnav_file ORDER BY path" \
    '~/rglob-tree/**/*.log'

run_test ./drive_logfile -f syslog_log ${srcdir}/logfile_syslog.0

on_error_fail_with "Didn't infer syslog log format?"

run_test ./drive_logfile -f tcsh_history ${srcdir}/logfile_tcsh_history.0

on_error_fail_with "Didn't infer tcsh-history log format?"

run_test ./drive_logfile -f access_log ${srcdir}/logfile_access_log.0

on_error_fail_with "Didn't infer access_log log format?"

run_test ./drive_logfile -f strace_log ${srcdir}/logfile_strace_log.0

on_error_fail_with "Didn't infer strace_log log format?"

run_test ./drive_logfile -f zblued_log ${srcdir}/logfile_blued.0

on_error_fail_with "Didn't infer blued_log that collides with syslog?"

run_test ./drive_logfile -f bro_http_log ${srcdir}/logfile_bro_http.log.0

on_error_fail_with "Didn't infer bro_http_log log format?"

run_test ./drive_logfile -f bro_conn_log ${srcdir}/logfile_bro_conn.log.0

on_error_fail_with "Didn't infer bro_conn_log log format?"

run_test ./drive_logfile -f w3c_log ${srcdir}/logfile_w3c.0

on_error_fail_with "Didn't infer w3c_log log format?"


run_test ./drive_logfile -n -f test_log ${srcdir}/logfile_json.json

check_output "find_line_number() did not return the first line?" <<EOF
34 lines, 20 sub-lines, 15 numbers
EOF

run_test ./drive_logfile ${srcdir}/logfile_empty.0

on_error_fail_with "Didn't handle empty log?"

run_test ./drive_logfile -o -f w3c_log ${srcdir}/logfile_w3c.0

check_output "ordered w3c file needs a time order?" <<EOF
identity
EOF

run_test ./drive_logfile -o -f bro_conn_log ${srcdir}/logfile_bro_conn.log.0

cp ${test_file_base}_${test_num}.tmp logfile_bro_conn_order.full
awk '$2 < prev { exit 1 } { prev = $2 }' logfile_bro_conn_order.full
on_error_fail_with "bro time order is not sorted?"

head -20 ${srcdir}/logfile_bro_conn.log.0 > logfile_bro_conn_append.0
tail -n +21 ${srcdir}/logfile_bro_conn.log.0 > logfile_bro_conn_append.tail
run_test ./drive_logfile -o -f bro_conn_log -a logfile_bro_conn_append.tail \
    logfile_bro_conn_append.0

cmp logfile_bro_conn_order.full ${test_file_base}_${test_num}.tmp
on_error_fail_with "appended bro lines not merged into the time order?"

cat ${srcdir}/logfile_w3c.0 > logfile_w3c_append.0
cat > logfile_w3c_append.tail <<EOF
2002-05-02 17:40:00 172.22.255.255 - 172.30.255.255 80 GET /older.jpg - 200 x
2002-05-02 17:50:00 172.22.255.255 - 172.30.255.255 80 GET /newer.jpg - 200 x
EOF
run_test ./drive_logfile -o -f w3c_log -a logfile_w3c_append.tail \
    logfile_w3c_append.0

check_output "older appended w3c line not put first in the time order?" <<EOF
5 1020361200000000
0 1020361335000000 ignored
1 1020361335000000 ignored
2 1020361335000000 ignored
3 1020361335000000 ignored
4 1020361335000000
6 1020361800000000
EOF


run_test ./drive_logfile -t -f w3c_log ${srcdir}/logfile_w3c.2

check_output "w3c timestamp interpreted incorrectly?" <<EOF
Oct 09 16:44:49 2000 -- 000
Oct 09 16:44:49 2000 -- 000
Oct 09 16:48:05 2000 -- 000
Oct 09 16:48:17 2000 -- 000
Oct 09 16:48:24 2000 -- 000
Oct 09 16:48:35 2000 -- 000
Oct 09 16:48:41 2000 -- 000
Oct 09 16:48:41 2000 -- 000
Oct 09 16:48:41 2000 -- 000
Oct 09 16:48:41 2000 -- 000
Oct 09 16:48:44 2000 -- 000
Oct 10 16:44:49 2000 -- 000
Oct 10 16:44:49 2000 -- 000
Oct 10 16:48:05 2000 -- 000
EOF

run_test ./drive_logfile -t -f w3c_log ${srcdir}/logfile_w3c.4

check_output "quoted w3c timestamp interpreted incorrectly?" <<EOF
Jun 28 07:26:35 2017 -- 000
Jun 26 18:21:17 2017 -- 000
EOF

cp ${srcdir}/logfile_syslog.0 logfile_syslog_test.0
touch -t 200711030923 logfile_syslog_test.0
run_test ./drive_logfile -t -f syslog_log logfile_syslog_test.0

check_output "Syslog timestamp interpreted incorrectly?" <<EOF
Nov 03 09:23:38 2007 -- 000
Nov 03 09:23:38 2007 -- 000
Nov 03 09:23:38 2007 -- 000
Nov 03 09:47:02 2007 -- 000
EOF

env TZ=UTC touch -t 200711030923 ${srcdir}/logfile_syslog.1
run_test ./drive_logfile -t -f syslog_log ${srcdir}/logfile_syslog.1

check_output "Syslog timestamp interpreted incorrectly for year end?" <<EOF
Dec 03 09:23:38 2006 -- 000
Dec 03 09:23:38 2006 -- 000
Dec 03 09:23:38 2006 -- 000
Jan 03 09:47:02 2007 -- 000
EOF

touch -t 200711030000 ${srcdir}/logfile_rollover.0
run_test ./drive_logfile -t -f generic_log ${srcdir}/logfile_rollover.0

check_output "Generic timestamp interpreted incorrectly for day rollover?" <<EOF
Nov 02 00:00:00 2007 -- 000
Nov 02 01:00:00 2007 -- 000
Nov 02 02:00:00 2007 -- 000
Nov 02 03:00:00 2007 -- 000
Nov 03 00:00:00 2007 -- 000
Nov 03 00:01:00 2007 -- 000
EOF

gzip -c ${srcdir}/logfile_syslog.1 > logfile_syslog.1.gz

run_test ./drive_logfile -t -f syslog_log logfile_syslog.1.gz

check_output "Syslog timestamp incorrect for gzipped file?" <<EOF
Dec 03 09:23:38 2006 -- 000
Dec 03 09:23:38 2006 -- 000
Dec 03 09:23:38 2006 -- 000
Jan 03 09:47:02 2007 -- 000
EOF

if [ "$BZIP2_SUPPORT"  -eq 1 ] && [ x"$BZIP2_CMD" != x"" ] ; then
    $BZIP2_CMD -z -c "${srcdir}/logfile_syslog.1" > logfile_syslog.1.bz2

    touch -t 200711030923 logfile_syslog.1.bz2
    run_test ./drive_logfile -t -f syslog_log logfile_syslog.1.bz2

    check_output "bzip2 file not loaded?" <<EOF
Dec 03 09:23:38 2006 -- 000
Dec 03 09:23:38 2006 -- 000
Dec 03 09:23:38 2006 -- 000
Jan 03 09:47:02 2007 -- 000
EOF
fi

touch -t 201404061109 ${srcdir}/logfile_tcf.1
run_test ./drive_logfile -t -f tcf_log ${srcdir}/logfile_tcf.1

check_output "TCF timestamp interpreted incorrectly for hour wrap?" <<EOF
Apr 06 09:59:47 2014 -- 191
Apr 06 10:30:11 2014 -- 474
Apr 06 11:01:11 2014 -- 475
EOF

run_test ${lnav_test} -n ${srcdir}/logfile_tcf.1

check_output "timestamps with no dates are not rewritten?" <<EOF
TCF 2014-04-06 09:59:47.191234: Server-Properties: {"Name":"TCF Protocol Logger","OSName":"Linux 3.2.0-60-generic","UserName":"xavier","AgentID":"1fde3dd1-d4be-4f79-8090-6f8d212f03bf","TransportName":"TCP","Proxy":"","ValueAdd":"1","Port":"1534"}
TCF 2014-04-06 10:30:11.474442: 0: ---> C 2 RunControl getChildren null <eom>
TCF 2014-04-06 11:01:11.475557: 0: <--- R 2  ["P1"] <eom>
EOF


run_test ./drive_logfile -t -f tcsh_history ${srcdir}/logfile_tcsh_history.0

check_output "TCSH timestamp interpreted incorrectly?" <<EOF
Nov 02 17:59:26 2006 -- 000
Nov 02 17:59:26 2006 -- 000
Nov 02 17:59:45 2006 -- 000
Nov 02 17:59:45 2006 -- 000
EOF

run_test ./drive_logfile -t -f access_log ${srcdir}/logfile_access_log.0

check_output "access_log timestamp interpreted incorrectly?" <<EOF
Jul 20 22:59:26 2009 -- 000
Jul 20 22:59:29 2009 -- 000
Jul 20 22:59:29 2009 -- 000
EOF

run_cap_test env TZ=America/Los_Angeles ./drive_logfile -t -f access_log ${srcdir}/logfile_access_log.0

run_cap_test env TZ=America/Los_Angeles ${lnav_test} -n ${srcdir}/logfile_access_log.0

run_test ./drive_logfile -t -f generic_log ${srcdir}/logfile_tai64n.0

check_output "tai64n timestamps interpreted incorrectly?" <<EOF
Sep 22 03:31:05 2005 -- 997
Sep 22 03:31:05 2005 -- 997
Sep 22 03:31:06 2005 -- 210
Sep 22 03:31:06 2005 -- 210
Sep 22 03:31:07 2005 -- 714
Sep 22 03:31:07 2005 -- 714
Sep 22 03:31:07 2005 -- 715
Sep 22 03:31:07 2005 -- 715
Sep 22 03:31:07 2005 -- 954
Sep 22 03:31:07 2005 -- 954
EOF

touch -t 200711030923 ${srcdir}/logfile_strace_log.0
run_test ./drive_logfile -t -f strace_log ${srcdir}/logfile_strace_log.0

check_output "strace_log timestamp interpreted incorrectly?" <<EOF
Nov 03 08:09:33 2007 -- 814
Nov 03 08:09:33 2007 -- 815
Nov 03 08:09:33 2007 -- 815
Nov 03 08:09:33 2007 -- 815
Nov 03 08:09:33 2007 -- 816
Nov 03 08:09:33 2007 -- 816
Nov 03 08:09:33 2007 -- 816
Nov 03 08:09:33 2007 -- 816
Nov 03 08:09:33 2007 -- 816
EOF


# A line whose timestamp has less precision than the rest is rejected, and
# the lines after it keep being parsed with the format that was working.
run_cap_test ${lnav_test} -nN -I ${test_dir} \
    -c ";SELECT log_line, log_time, log_body FROM relock_log" \
    ${test_dir}/logfile_relock.0

run_test ./drive_logfile -t -f epoch_log ${srcdir}/logfile_epoch.0

check_output "epoch_log timestamp interpreted incorrectly?" <<EOF
Apr 10 02:58:07 2015 -- 123
Apr 10 02:58:07 2015 -- 456
EOF


run_test ./drive_logfile -t -f epoch_log ${srcdir}/logfile_epoch.1

check_error_output "epoch" <<EOF
EOF

check_output "epoch_log timestamp interpreted incorrectly?" <<EOF
Apr 09 19:58:07 2015 -- 123
Apr 09 19:58:07 2015 -- 456
EOF


run_test ./drive_logfile -t -f sim_ps_log ${srcdir}/logfile_sim_ps.0

check_output "sim_ps_log timestamp interpreted incorrectly?" <<EOF
Jan 01 00:00:00 1970 -- 000
Jan 01 00:00:12 1970 -- 345
Jan 02 01:01:01 1970 -- 234
EOF


touch -t 201509130923 ${srcdir}/logfile_syslog_with_mixed_times.0
run_test ./drive_logfile -t -f syslog_log ${srcdir}/logfile_syslog_with_mixed_times.0

check_output "syslog_log with mixed times interpreted incorrectly?" <<EOF
Sep 13 00:58:45 2015 -- 000
Sep 13 00:59:30 2015 -- 000
Sep 13 01:23:54 2015 -- 000
Sep 13 03:12:04 2015 -- 000
Sep 13 03:12:04 2015 -- 000
Sep 13 03:12:04 2015 -- 000
Sep 13 03:12:04 2015 -- 000
Sep 13 03:12:58 2015 -- 000
Sep 13 03:46:03 2015 -- 000
Sep 13 03:46:03 2015 -- 000
Sep 13 03:46:03 2015 -- 000
Sep 13 03:46:03 2015 -- 000
Sep 13 03:46:03 2015 -- 000
EOF


##

run_test ./drive_logfile -v -f syslog_log ${srcdir}/logfile_syslog.0

check_output "Syslog level interpreted incorrectly?" <<EOF
error 0x0
info 0x0
error 0x0
info 0x0
EOF

run_test ./drive_logfile -v -f tcsh_history ${srcdir}/logfile_tcsh_history.0

check_output "TCSH level interpreted incorrectly?" <<EOF
info 0x0
info 0x80
info 0x0
info 0x80
EOF

run_test ./drive_logfile -v -f access_log ${srcdir}/logfile_access_log.0

check_output "access_log level interpreted incorrectly?" <<EOF
info 0x0
error 0x0
info 0x0
EOF

run_test ./drive_logfile -v -f strace_log ${srcdir}/logfile_strace_log.0

check_output "strace_log level interpreted incorrectly?" <<EOF
info 0x0
info 0x0
info 0x0
error 0x0
info 0x0
error 0x0
info 0x0
info 0x0
info 0x0
EOF

run_test ./drive_logfile -t -f generic_log ${srcdir}/logfile_generic.0

check_output "generic_log timestamp interpreted incorrectly?" <<EOF
Jul 02 10:22:40 2012 -- 672
Oct 08 16:56:38 2014 -- 344
EOF

run_test ./drive_logfile -t -f generic_log ${srcdir}/logfile_generic.3

check_output "generic_log timestamp interpreted incorrectly?" <<EOF
Jul 02 10:22:40 2012 -- 672
Oct 08 16:56:38 2014 -- 344
EOF

run_test ./drive_logfile -t -f generic_log ${srcdir}/logfile_generic_nanos.0

check_output "generic_log nanosecond timestamp not parsed?" <<EOF
Jan 01 00:00:00 2025 -- 123
Jan 01 01:00:00 2025 -- 987
EOF

run_test ./drive_logfile -v -f generic_log ${srcdir}/logfile_generic.0

check_output "generic_log level interpreted incorrectly?" <<EOF
debug 0x0
warning 0x0
EOF

run_test ./drive_logfile -v -f generic_log ${srcdir}/logfile_generic.1

check_output "generic_log (1) level interpreted incorrectly?" <<EOF
info 0x0
error 0x0
EOF

run_test ./drive_logfile -v -f generic_log ${srcdir}/logfile_generic.2

check_output "generic_log (2) level interpreted incorrectly?" <<EOF
error 0x0
error 0x0
EOF

run_cap_test ./drive_logfile -t -f generic_log ${test_dir}/logfile_with_zones.0

run_cap_test env TZ=America/Los_Angeles ./drive_logfile -t -f generic_log ${test_dir}/logfile_with_zones.0

run_cap_test env TZ=America/New_York ./drive_logfile -t -f generic_log ${test_dir}/logfile_with_zones.0

touch -t 200711030923 ${srcdir}/logfile_glog.0
run_test ./drive_logfile -t -f glog_log ${srcdir}/logfile_glog.0

check_output "glog_log timestamp interpreted incorrectly?" <<EOF
May 17 15:04:22 2007 -- 619
May 17 15:04:22 2007 -- 619
May 17 15:04:22 2007 -- 619
May 17 15:04:22 2007 -- 619
May 17 15:04:22 2007 -- 619
May 17 15:04:22 2007 -- 619
May 17 15:04:22 2007 -- 619
EOF

run_test ./drive_logfile -v -f glog_log ${srcdir}/logfile_glog.0

check_output "glog_log level interpreted incorrectly?" <<EOF
error 0x0
info 0x0
info 0x0
warning 0x0
info 0x0
info 0x0
error 0x0
EOF

run_test ./drive_logfile -t -f logfmt_log ${srcdir}/logfile_logfmt.0

check_output "logfmt_log time interpreted incorrectly?" <<EOF
Sep 15 21:17:10 2021 -- 220
Sep 15 21:17:11 2021 -- 674
Sep 15 21:17:11 2021 -- 678
Sep 15 21:17:11 2021 -- 679
Sep 15 21:18:20 2021 -- 335
EOF

run_test ./drive_logfile -v -f logfmt_log ${srcdir}/logfile_logfmt.0

check_output "logfmt_log level interpreted incorrectly?" <<EOF
error 0x0
warning 0x0
info 0x0
info 0x0
error 0x0
EOF

run_cap_test ./drive_logfile -t -f logfmt_log ${srcdir}/logfile_grafana.0

run_cap_test ./drive_logfile -t -f postgres_log ${srcdir}/logfile_postgres.0

run_cap_test ./drive_logfile -t -f mysql_slow_log ${srcdir}/logfile_mysql_slow.0

run_cap_test ./drive_logfile -t -f mysql_error_log ${srcdir}/logfile_mysql_error.0

run_cap_test ./drive_logfile -t -f mysql_gen_log ${srcdir}/logfile_mysql_gen.0

run_cap_test ./drive_logfile -t -f asterisk_log ${srcdir}/logfile_asterisk.0

run_test ${lnav_test} -C ${test_dir}/logfile_bad_access_log.0

sed -ibak -e "s|/.*/logfile_bad_access_log.0|logfile_bad_access_log.0|g" `test_err_filename`

check_error_output "bad access_log line not found?" <<EOF
error:logfile_bad_access_log.0:1:line did not match format /access_log/regex/std
error:logfile_bad_access_log.0:1:         line -- 192.168.202.254 [20/Jul/2009:22:59:29 +0000] "GET /vmw/vSphere/default/vmkboot.gz HTTP/1.0" 404 46210 "-" "gPXE/0.9.7"
error:logfile_bad_access_log.0:1:partial match -- 192.168.202.254
EOF

run_test ${lnav_test} -n -I ${test_dir} ${srcdir}/logfile_w3c.2

check_output "metadata lines not ignored?" <<EOF
16:44:49 1.1.1.1 [2]USER anonymous 331
16:44:49 1.1.1.1 [2]PASS - 230
16:48:05 1.1.1.1 [2]QUIT - 226
16:48:17 1.1.1.1 [3]USER anonymous 331
16:48:24 1.1.1.1 [3]PASS user@domain.com 230
16:48:35 1.1.1.1 [3]sent /user/test.c 226
16:48:41 1.1.1.1 [3]created readme.txt 226
16:48:41 1.1.1.1 [3]created fileid.diz 226
16:48:41 1.1.1.1 [3]created names.dll 226
16:48:41 1.1.1.1 [3]created TEST.EXE 226
16:48:44 1.1.1.1 [3]QUIT - 226
16:44:49 1.1.1.1 [2]USER anonymous 331
16:44:49 1.1.1.1 [2]PASS - 230
16:48:05 1.1.1.1 [2]QUIT - 226
EOF

run_test ${lnav_test} -n -I ${test_dir} ${srcdir}/logfile_w3c.6

check_output "unicode in w3c not working?" <<EOF
2015-01-13 00:32:17 100.79.192.81 GET /robots.txt - 80 - 157.55.39.146 ÄÖÜäöü\ßßßMözillä/5.0+(compatible;+bingbot/2.0;++http://www.bing.com/bingbot.htm) - 404 0 2 1405 242 283
EOF

run_test ${lnav_test} -n -I ${test_dir} ${srcdir}/logfile_epoch.0

check_output "rewriting machine-oriented timestamp didn't work?" <<EOF
2015-04-10 02:58:07.123 Hello, World!
2015-04-10 02:58:07.456 Goodbye, World!
EOF

run_test ${lnav_test} -n -I ${test_dir} ${srcdir}/logfile_crlf.0

check_output "CR-LF line-endings not handled?" <<EOF
2012-07-02 10:22:40,672:DEBUG:foo bar baz
2014-10-08 16:56:38,344:WARN:foo bar baz
EOF

run_test ${lnav_test} -n -I ${test_dir} \
    -c ';SELECT count(*) FROM haproxy_log' \
    ${srcdir}/logfile_haproxy.0

check_output "multi-pattern logs don't work?" <<EOF
count(*)
      17
EOF

run_test ${lnav_test} -n \
    ${srcdir}/logfile_syslog_with_header.0

check_output "multi-pattern logs don't work?" <<EOF
Header1: abc
Header2: def
Nov  3 09:23:38 veridian automount[7998]: lookup(file): lookup for foobar failed
Nov  3 09:23:38 veridian automount[16442]: attempting to mount entry /auto/opt
Nov  3 09:23:38 veridian automount[7999]: lookup(file): lookup for opt failed
Nov  3 09:47:02 veridian sudo: timstack : TTY=pts/6 ; PWD=/auto/wstimstack/rpms/lbuild/test ; USER=root ; COMMAND=/usr/bin/tail /var/log/messages
EOF

run_test ${lnav_test} -n \
    ${srcdir}/logfile_generic_with_header.0

check_output "multi-pattern logs don't work?" <<EOF
Header1: abc
Header2: def
2012-07-02 10:22:40,672:DEBUG:foo bar baz
2014-10-08 16:56:38,344:WARN:foo bar baz
EOF

# XXX get this working...
# run_test ${lnav_test} -n -I ${test_dir} <(cat ${srcdir}/logfile_access_log.0)
#
# check_output "opening a FIFO didn't work?" <<EOF
# 192.168.202.254 - - [20/Jul/2009:22:59:26 +0000] "GET /vmw/cgi/tramp HTTP/1.0" 200 134 "-" "gPXE/0.9.7"
# 192.168.202.254 - - [20/Jul/2009:22:59:29 +0000] "GET /vmw/vSphere/default/vmkboot.gz HTTP/1.0" 404 46210 "-" "gPXE/0.9.7"
# 192.168.202.254 - - [20/Jul/2009:22:59:29 +0000] "GET /vmw/vSphere/default/vmkernel.gz HTTP/1.0" 200 78929 "-" "gPXE/0.9.7"
# EOF

export YES_COLOR=1

touch -t 202211030923 ${test_dir}/logfile_ansi.1

run_cap_test ${lnav_test} -n \
    -c ';SELECT log_time, log_body FROM syslog_log' \
    ${test_dir}/logfile_ansi.1

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view pretty' \
    ${test_dir}/logfile_ansi.1

run_cap_test ${lnav_test} -n \
    -c ';SELECT basename(filepath),descriptor,mimetype,content FROM lnav_file_metadata' \
    logfile_syslog.1.gz

run_cap_test ${lnav_test} -n \
    -c ':filter-in Air Mob' \
    ${test_dir}/logfile_ansi.1

# The file options saved by :set-file-timezone go in the config dir, so these
# tests get a HOME of their own.
saved_home="${HOME}"
export HOME="./file-tz"
rm -rf "./file-tz"
mkdir -p $HOME

touch -t 200711030000 ${srcdir}/logfile_syslog.0

run_cap_test ${lnav_test} -n \
    -c ':set-file-timezone America/Los_Angeles' \
    ${test_dir}/logfile_syslog.0

# make sure the file options were saved and restored
run_cap_test ${lnav_test} -n \
    ${test_dir}/logfile_syslog.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT options_path, options FROM lnav_file" \
    ${test_dir}/logfile_syslog.0

rm -rf "./file-tz"
mkdir -p $HOME

run_cap_test ${lnav_test} -n \
    -c ':set-file-timezone America/New_York' \
    ${test_dir}/logfile_syslog.0

run_cap_test ${lnav_test} -n \
    -c ':clear-file-timezone' \
    -c ':set-file-timezone America/Los_Angeles' \
    ${test_dir}/logfile_syslog.0

# A zone that is already set is not replaced without clearing it first.
run_cap_test env TEST_COMMENT="set-file-timezone when one is set" \
    ${lnav_test} -n \
    -c ':set-file-timezone America/Chicago' \
    ${test_dir}/logfile_syslog.0

# A zone saved by an earlier run is cleared without giving a pattern.
run_cap_test env TEST_COMMENT="clear a saved file timezone" ${lnav_test} -n \
    -c ':clear-file-timezone' \
    -c ";SELECT options_path, options FROM lnav_file" \
    ${test_dir}/logfile_syslog.0

# There is nothing left to clear.
run_cap_test env TEST_COMMENT="clear-file-timezone with nothing set" \
    ${lnav_test} -n \
    -c ':clear-file-timezone' \
    ${test_dir}/logfile_syslog.0

run_cap_test ${lnav_test} -n \
    -c ':set-file-timezone bad' \
    ${test_dir}/logfile_syslog.0

run_cap_test ${lnav_test} -n \
    -c ';SELECT log_time FROM all_logs' \
    ${test_dir}/logfile_yday.0

rm -rf "./file-tz"
mkdir -p $HOME

touch -t 202411030000 ${test_dir}/logfile_dst.0

run_cap_test env TZ=America/Los_Angeles ${lnav_test} -n \
    -c ':set-file-timezone America/Los_Angeles' \
    ${test_dir}/logfile_dst.0

export HOME="${saved_home}"

cat ${test_dir}/logfile_generic.0 | run_cap_test ${lnav_test} -n \
    -c ':test-comment generic before piper'

# A multi-line message from a piper is put together from its lines, and its
# ANSI escapes have to come out of log_text like a single-line one's.  stdin
# has to be a pipe for lnav to read it through a piper (a file is opened as a
# plain log), and run_cap_test can't be on the end of a pipeline: there it
# runs in a subshell, where a failed comparison doesn't fail the script.  So
# the input goes through a named pipe.
rm -f piper_ansi_multiline.fifo
mkfifo piper_ansi_multiline.fifo
printf 'Nov 12 10:00:00 host app[1]: first \033[31mred\033[0m\n  continued \033[32mgreen\033[0m\nNov 12 10:00:01 host app[1]: single \033[34mblue\033[0m\n' \
    > piper_ansi_multiline.fifo &
run_cap_test env TEST_COMMENT="piper multi-line message ansi" \
    ${lnav_test} -n \
    -c ";SELECT log_line, instr(log_text, char(27)) > 0 AS has_escape, log_text FROM all_logs" \
    -c ':write-csv-to -' < piper_ansi_multiline.fifo
rm -f piper_ansi_multiline.fifo

run_cap_test ${lnav_test} -n ${test_dir}/logfile_logfmt.0

run_cap_test ${lnav_test} -n ${test_dir}/logfile_laravel.0

run_cap_test ${lnav_test} -n ${test_dir}/logfile_laravel.1

run_cap_test ${lnav_test} -n ${test_dir}/logfile_asterisk.0

# the query ID is the operation ID and is empty outside of a query
run_cap_test ${lnav_test} -n ${test_dir}/logfile_clickhouse.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line, log_level, thread, query_id, logger, log_body FROM clickhouse_log" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_clickhouse.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT opid, total, errors, description FROM all_opids" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_clickhouse.0

# the details before a query are not part of its description
run_cap_test ${lnav_test} -n \
    -c ";SELECT opid, description FROM all_opids" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_clickhouse_queries.0

run_cap_test ${lnav_test} -n ${test_dir}/logfile_homeassistant.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line, log_level, thread, logger, log_body FROM python_log" \
    -c ":write-csv-to -" \
    ${test_dir}/logfile_homeassistant.0

# make sure logs with anchored timestamps are handled correctly
run_cap_test ${lnav_test} -n \
    -c ";SELECT log_time FROM all_logs LIMIT 1" \
    ${test_dir}/logfile_dmesg.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_time FROM all_logs ORDER BY log_line DESC LIMIT 1" \
    ${test_dir}/logfile_dmesg.0

# piped elapsed times should be based on when the lines arrived, which
# needs a zone with a non-zero offset to check
printf '[    0.000000] Linux version 5.4.0\n' | run_cap_test \
    env TZ=America/Los_Angeles TEST_COMMENT="piped dmesg base time" \
    ${lnav_test} -n \
    -c ";SELECT abs(strftime('%s', log_time) - strftime('%s', 'now', 'localtime')) < 300 AS near_now FROM all_logs"

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_time FROM all_logs LIMIT 1" \
    ${test_dir}/Xorg.log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_time FROM all_logs ORDER BY log_line DESC LIMIT 1" \
    ${test_dir}/Xorg.log.0

run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line, log_time, log_level, target, spans, log_body FROM rust_tracing_text_log" \
    ${test_dir}/logfile_rust_tracing_text.0

# an anchor with an offset from UTC
run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line, log_time, log_body FROM all_logs" \
    ${test_dir}/logfile_rust_tracing_text.1

# the padding before the elapsed time is dropped with the time
run_cap_test ${lnav_test} -n \
    ${test_dir}/logfile_rust_tracing_text.3

# absolute timestamps, in UTC and with an offset, and the optional thread,
# file, and line parts
run_cap_test ${lnav_test} -n \
    -c ";SELECT log_line, log_time, log_level, thread, thread_id, spans, target, file, line, log_body FROM rust_tracing_text_log" \
    ${test_dir}/logfile_rust_tracing_text.2

run_cap_test ${lnav_test} -n ${test_dir}/\#with

run_cap_test ${lnav_test} -n \
    -S "2011-11-03 00:19:26.831473" \
    ${test_dir}/logfile_bro_http.log.0

run_cap_test ${lnav_test} -n \
    -S "2011-11-05 00:19:26.831473" \
    ${test_dir}/logfile_bro_http.log.0

# A file that is outside of the cutoffs should not stop the other files from
# being processed.
printf '2011-11-06 01:02:03,000 INFO in range\n' > since-in-range.log
run_cap_test env TZ=UTC ${lnav_test} -n \
    -S "2011-11-05 00:19:26.831473" \
    -c ';SELECT log_time, log_body FROM all_logs' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_bro_http.log.0 since-in-range.log

# The note about the skipped file is dropped with -q.
run_cap_test env TZ=UTC ${lnav_test} -nq \
    -S "2011-11-05 00:19:26.831473" \
    -c ';SELECT log_time, log_body FROM all_logs' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_bro_http.log.0 since-in-range.log

run_cap_test ${lnav_test} -n \
    -S "2023-03-24T14:26:17" \
    ${test_dir}/logfile_bunyan.0

# The search for the start of the range reads blocks of the file that end in
# the middle of a line, which should not be mistaken for an earlier message.
awk 'BEGIN {
    for (i = 0; i < 150000; i++) {
        s = i % 60; m = int(i / 60) % 60; h = int(i / 3600) % 24;
        printf "2018-10-%02d %02d:%02d:%02d,000 INFO msg %d\n",
            22 + int(i / 86400), h, m, s, i;
    }
}' > since-partial-line.log
run_cap_test env TZ=UTC ${lnav_test} -n \
    -S "2018-10-23T09:20:00" \
    -c ';SELECT count(*), min(log_time) FROM all_logs' \
    since-partial-line.log

run_cap_test env TZ=UTC ${lnav_test} -n \
    -I ${test_dir} \
    ${test_dir}/logfile_ts_value.0

run_cap_test env TZ=America/Los_Angeles ${lnav_test} -n \
    -I ${test_dir} \
    ${test_dir}/logfile_ts_value.0

run_cap_test env TZ=UTC ${lnav_test} -n \
    -I ${test_dir} \
    -c ';select session_start from ts_value_log' \
    -c ':write-csv-to -' \
    ${test_dir}/logfile_ts_value.0

# filter-context: filter to "sudo" messages, then add 1 message of context
run_cap_test ${lnav_test} -n \
    -c ':filter-in sudo' \
    -c ':filter-context 1' \
    ${test_dir}/logfile_syslog.0 ${test_dir}/logfile_syslog.1

run_cap_test ${lnav_test} -n \
    -c ':set-min-log-level error' \
    -c ':filter-context 1' \
    ${test_dir}/logfile_postgres.1

run_cap_test ${lnav_test} -n \
    ${test_dir}/logfile_win_events_csv.0

# indexing stops at /tuning/logfile/max-lines, without keeping part of the
# JSON message that crossed it
${lnav_test} -nN -c ':config /tuning/logfile/max-lines 4'

run_cap_test ${lnav_test} -n \
    ${test_dir}/logfile_bunyan.0

${lnav_test} -nN -c ':reset-config /tuning/logfile/max-lines'

# the limit cannot be raised above what the log view can address
run_cap_test ${lnav_test} -nN \
    -c ':config /tuning/logfile/max-lines 134217729'

# The lines before the first message should stay at the top, even if the format
# changed while indexing.  The time zone is behind UTC so that using the file's
# modification time by mistake would put them after the messages.
run_cap_test env TZ=America/Los_Angeles ${lnav_test} -n \
    ${test_dir}/logfile_istio_proxy_preamble.0
