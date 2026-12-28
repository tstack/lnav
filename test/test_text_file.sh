#! /bin/bash

export TZ=UTC
export YES_COLOR=1
unset XDG_CONFIG_HOME

run_cap_test ${lnav_test} -n \
    -c ":goto 2" \
    ${test_dir}/textfile_invalid_utf8.0

run_cap_test ${lnav_test} -n \
    ${test_dir}/textfile_broken_gz.txt.gz

run_cap_test ${lnav_test} -n \
    -c ':goto 5' \
    -c ':filter-out Lorem|sed' \
    ${test_dir}/textfile_plain.0

run_cap_test ${lnav_test} -n \
    -c ':goto 5' \
    -c ':mark' \
    ${test_dir}/textfile_plain.0

run_cap_test ${lnav_test} -n \
    -c ':goto 5' \
    -c ':mark' \
    -c ':mark' \
    ${test_dir}/textfile_plain.0

run_cap_test ${lnav_test} -n \
    -c ':goto 5' \
    -c ':mark' \
    -c ':filter-out Lorem' \
    -c ':goto 0' \
    -c ':next-mark user' \
    ${test_dir}/textfile_plain.0

# marked lines are shown even when a filter-out matches them
run_cap_test ${lnav_test} -n \
    -c ':goto 1' \
    -c ':mark' \
    -c ':filter-out Lorem|sed' \
    -c ':goto 0' \
    ${test_dir}/textfile_plain.0

# marked lines are shown even when a filter-in does not match them
run_cap_test ${lnav_test} -n \
    -c ':goto 1' \
    -c ':mark' \
    -c ':filter-in Duis' \
    -c ':goto 0' \
    ${test_dir}/textfile_plain.0

# unmarking a line that a filter matches hides it
run_cap_test ${lnav_test} -n \
    -c ':goto 1' \
    -c ':mark' \
    -c ':filter-out Lorem|sed' \
    -c ':goto 1' \
    -c ':mark' \
    -c ':goto 0' \
    ${test_dir}/textfile_plain.0

# the filter context is shown around marked lines
run_cap_test ${lnav_test} -n \
    -c ':goto 1' \
    -c ':mark' \
    -c ':filter-in officia' \
    -c ':filter-context 1' \
    -c ':goto 0' \
    ${test_dir}/textfile_plain.0

run_cap_test ${lnav_test} -n \
    -c ':goto 1' \
    -c ':toggle-sticky-header' \
    -c ':goto 4' \
    ${test_dir}/textfile_plain.0

run_cap_test ${lnav_test} -n \
    -c ':goto 1' \
    -c ':toggle-sticky-header' \
    -c ':goto 3' \
    -c ':toggle-sticky-header' \
    -c ':goto 8' \
    ${test_dir}/textfile_plain.0

run_cap_test ${lnav_test} -n \
    -c ':goto 1' \
    -c ':toggle-sticky-header' \
    -c ':goto 4' \
    -c ':goto 1' \
    -c ':toggle-sticky-header' \
    -c ':goto 4' \
    ${test_dir}/textfile_plain.0

run_cap_test ${lnav_test} -n \
    ${top_srcdir}/README.md

run_cap_test ${lnav_test} -n -c ':goto #badanchor' \
    ${srcdir}/textfile_0.md

run_cap_test ${lnav_test} -n -c ':goto #screenshot' \
    ${top_srcdir}/README.md

run_cap_test ${lnav_test} -n -c ':goto #custanchor' \
    ${srcdir}/textfile_0.md

run_cap_test ${lnav_test} -n ${top_srcdir}/README.md#screenshot

# run_cap_test ${lnav_test} -n ${test_dir}/non-existent:4

run_cap_test ${lnav_test} -n ${top_srcdir}/README.md:-4

run_cap_test ${lnav_test} -n ${top_srcdir}/README.md:-10000000

run_cap_test ${lnav_test} -n \
    -c ':goto 115' \
    -c ";SELECT top_meta FROM lnav_views WHERE name = 'text'" \
    -c ':write-json-to -' \
    ${top_srcdir}/README.md

# Opening a text file with a line location should move to that line.
run_cap_test env TEST_COMMENT="open a text file to a specific line" \
    ${lnav_test} -nN \
    -c ":open ${test_dir}/textfile_plain.0:3" \
    -c ";SELECT name, selection FROM lnav_views WHERE name = 'text'" \
    -c ':write-json-to -'

# Re-opening an already-loaded text file with a different line location
# should move to the new line (see issue #1720).
run_cap_test env TEST_COMMENT="re-open a text file to a different line" \
    ${lnav_test} -nN \
    -c ":open ${test_dir}/textfile_plain.0:3" \
    -c ":open ${test_dir}/textfile_plain.0:6" \
    -c ";SELECT name, selection FROM lnav_views WHERE name = 'text'" \
    -c ':write-json-to -'

run_cap_test ${lnav_test} -n \
    ${top_srcdir}/src/log_level.cc

cp ${test_dir}/UTF-8-test.txt UTF-8-test.md
run_cap_test ${lnav_test} -n \
    UTF-8-test.md

run_cap_test ${lnav_test} -n \
    -c ';SELECT * FROM lnav_file_metadata' \
    ${test_dir}/textfile_0.md

run_cap_test ${lnav_test} -n \
    ${test_dir}/textfile_ansi_expanding.0

run_cap_test ${lnav_test} -n \
    ${test_dir}/textfile_0.md

run_cap_test ${lnav_test} -n \
    -c ':set-text-view-mode raw' \
    ${test_dir}/textfile_0.md

run_cap_test ${lnav_test} -n \
    ${test_dir}/pyfile_0.py

run_cap_test ${lnav_test} -n \
    ${test_dir}/man_echo.txt

run_cap_test ${lnav_test} -n \
    -c ";SELECT top_meta FROM lnav_views WHERE name = 'text'" \
    -c ':write-json-to -' \
    ${test_dir}/man_echo.txt

run_cap_test ${lnav_test} -n \
    -c ':goto 8' \
    -c ";SELECT top_meta FROM lnav_views WHERE name = 'text'" \
    -c ':write-json-to -' \
    < ${test_dir}/man_echo.txt

run_cap_test ${lnav_test} -n \
    -c ':goto 6' \
    -c ";SELECT top_meta FROM lnav_views WHERE name = 'text'" \
    -c ':write-json-to -' \
    < ${test_dir}/example.toml

run_cap_test ${lnav_test} -n \
    -c ':goto 9' \
    -c ";SELECT top_meta FROM lnav_views WHERE name = 'text'" \
    -c ':write-json-to -' \
    < ${test_dir}/example.patch

run_cap_test ${lnav_test} -n \
    < ${top_srcdir}/autogen.sh

run_cap_test ${lnav_test} -n \
    -c ';SELECT content FROM lnav_file' \
    ${test_dir}/textfile_nonl.txt

run_cap_test ${lnav_test} -n \
    -c ':goto 23' \
    -c ';SELECT top_meta FROM lnav_top_view' \
    -c ':write-json-to -' \
    ${test_dir}/formats/jsontest/format.json

run_cap_test ${lnav_test} -n \
    -c ':goto 3' \
    -c ':next-section' \
    ${test_dir}/books.json

run_cap_test ${lnav_test} -n \
    -c ':goto 3' \
    -c ':next-section' \
    < ${test_dir}/books.json

run_cap_test ${lnav_test} -n \
    -c ':goto 3' \
    -c ':prev-section' \
    < ${test_dir}/books.json

run_cap_test ${lnav_test} -n \
    -c ':goto #/catalog/1/title' \
    ${test_dir}/books.json

run_cap_test ${lnav_test} -n \
    -c ':goto #/catalog/1/title' \
    < ${test_dir}/books.json

echo "Hello, World!" | run_cap_test env TEST_COMMENT="piper crumbs" ${lnav_test} -n \
    -c ';SELECT top_meta FROM lnav_top_view' \
    -c ':write-json-to -'

echo "Hello, World!" | run_cap_test \
    env TEST_COMMENT="piper crumbs" TZ=America/Los_Angeles \
    ${lnav_test} -n \
    -c ';SELECT top_meta FROM lnav_top_view' \
    -c ':write-json-to -'

echo "Hello, World!" | run_cap_test \
    env TEST_COMMENT="piper crumbs" TZ=America/Los_Angeles \
    ${lnav_test} -nt

echo "Hello, World!" | run_cap_test \
    env TEST_COMMENT="piper time offset" TZ=America/Los_Angeles \
    ${lnav_test} -n \
    -c ";UPDATE lnav_views SET options = json_object('row-time-offset', 'show') WHERE name = 'text'"

${test_dir}/naughty_files.py
run_cap_test ${lnav_test} -n naughty/file-with-hidden-text.txt

run_cap_test ${lnav_test} -n naughty/file-with-terminal-controls.txt

run_cap_test ${lnav_test} -nN \
    -c ':set-text-view-mode'

run_cap_test ${lnav_test} -nN \
    -c ':set-text-view-mode blah'

run_cap_test ${lnav_test} -n \
    -c ':set-text-view-mode raw' \
    ${top_srcdir}/README.md

run_cap_test ${lnav_test} -n \
    ${test_dir}/textfile_json_long.0

run_cap_test ${lnav_test} -nN \
    -c ':switch-to-view help' \
    -c ':next-section' \
    -c ':next-section' \
    -c ";SELECT top FROM lnav_views WHERE name = 'help'"

run_cap_test ${lnav_test} -n \
    ${top_srcdir}/src/scripts/lnav-pop-view.lnav

run_cap_test ${lnav_test} -n ${test_dir}/textfile_ctrl.0

# Test that error/warning bookmarks are set for piper text files
run_cap_test ${lnav_test} -n \
    -e "bash ${test_dir}/textfile_stderr_levels.sh" \
    -c ':goto 0'

# Test that error/warning bookmarks are set for piper text files
run_cap_test ${lnav_test} -n \
    -e "bash ${test_dir}/textfile_stderr_levels.sh" \
    -c ':goto 0' \
    -c ':next-mark error'

# filter-context: filter to one line, then add 1 line of context
run_cap_test ${lnav_test} -n \
    -c ':filter-in Duis' \
    -c ':filter-context 1' \
    ${test_dir}/textfile_plain.0

# filter-context: asymmetric context (2 before, 0 after)
run_cap_test ${lnav_test} -n \
    -c ':filter-in Duis' \
    -c ':filter-context 2 0' \
    ${test_dir}/textfile_plain.0


#####

export HOME="./cfg/rotate-test-config"
export XDG_CONFIG_HOME="./cfg/rotate-test-config/.config"
rm -rf ./cfg/rotate-test-config
mkdir -p $HOME/.config

run_cap_test ${lnav_test} -nN -c ':config /tuning/piper/max-size 128'

cat ${test_dir}/textfile_plain.0 | \
  run_cap_test ${lnav_test} -n -d /tmp/lnav-text.err \
    -c ';SELECT filepath FROM lnav_file ORDER BY filepath DESC'

${lnav_test} -Nn -c ':config /tuning/textfile/max-unformatted-line-length 20'

run_cap_test ${lnav_test} -n \
    ${test_dir}/textfile_ansi.0

run_cap_test ${lnav_test} -n \
    ${test_dir}/textfile_json_one_line.0

run_cap_test ${lnav_test} -n \
    -c ":goto 3" \
    -c ";SELECT * FROM lnav_top_view" \
    -c ":write-json-to -" \
    ${test_dir}/textfile_json_one_line.0

#####

# Sections are found in text with ANSI escapes, which are removed before the
# sections are, both in the middle of the escapes and after the last one.
awk 'BEGIN {
    print "{"
    for (i = 0; i < 8; i++) {
        key = "\"key" i "\""
        if (i < 5) {
            key = "\033[32m" key "\033[0m"
        }
        print "  " key ": {\n    \"a\": " i ",\n    \"b\": " i "\n  }" (i < 7 ? "," : "")
    }
    print "}"
}' > textfile_ansi_sections.0

for key in key0 key3 key4 key7; do
    run_cap_test ${lnav_test} -n -t \
        -c ":goto #/${key}" \
        -c ";SELECT selection FROM lnav_views WHERE name = 'text'" \
        -c ":write-csv-to -" \
        textfile_ansi_sections.0
done

# The PRETTY view's sections are for the text it shows, without the escapes
run_cap_test ${lnav_test} -n -t \
    -c ":switch-to-view pretty" \
    -c ":goto #/key7" \
    -c ";SELECT selection FROM lnav_views WHERE name = 'pretty'" \
    -c ":write-csv-to -" \
    textfile_ansi_sections.0
