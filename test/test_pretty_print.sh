#! /bin/bash

export YES_COLOR=1

run_cap_test ${lnav_test} -n \
    -c ":switch-to-view pretty" \
    ${test_dir}/logfile_cxx.0

# check for ipv4 strings
run_cap_test ${lnav_test} -n -c ":switch-to-view pretty" <<EOF
2015-04-18T13:16:30.003 8.8.8.8 <foo>8.8.8.8</foo>9 8.8.8.8<1054 198.51.100.1546 544.9.8.7 98.542.241.99 19143.2.5.6
EOF

cat > test_pretty_in.1 <<EOF
2015-04-18T13:16:30.003 {"wrapper": {"msg": r"Hello,\nWorld!\n"}}
EOF

# pretty print can interpret quoted strings correctly
run_cap_test ${lnav_test} -n -c ":switch-to-view pretty" -d /tmp/lnav.err test_pretty_in.1

cat > test_pretty_in.2 <<EOF
{"wrapper": [{"message":"\nselect Id from Account where id = \$sfid\n                                 ^\nERROR at Row:1:Column:34\nline 1:34 no viable alternative at character '$'"}]}
EOF

# pretty print includes leading white space
run_cap_test ${lnav_test} -n -c ":switch-to-view pretty" test_pretty_in.2

cat > test_pretty_in.3 <<EOF
Hello\\nWorld\\n
EOF

run_cap_test ${lnav_test} -d /tmp/lnav.err -n -c ":switch-to-view pretty" test_pretty_in.3

run_cap_test ${lnav_test} -d /tmp/lnav.err -n \
    -I ${test_dir} \
    -c ":switch-to-view pretty" \
    ${test_dir}/logfile_xml_msg.0

run_cap_test ${lnav_test} -n \
    -c ":switch-to-view pretty" \
    ${test_dir}/logfile_ansi.0

run_cap_test ${lnav_test} -n \
    -c ":switch-to-view pretty" \
    ${test_dir}/textfile_ansi.0

run_cap_test ${lnav_test} -n \
    -c ':switch-to-view pretty' \
    -c ':goto 2' \
    -c ';SELECT * FROM lnav_views' \
    -c ':write-json-to -' \
    ${test_dir}/textfile_json_one_line.0

# The top row is in the middle of a message, which is still shown whole.
cat > test_pretty_in.4 <<EOF
Nov  3 09:23:38 host app[12]: first {"x": 1}
Nov  3 09:23:39 host app[12]: multi {
  "a": 1,
  "b": [1, 2]
}
Nov  3 09:23:40 host app[12]: last
EOF

run_cap_test ${lnav_test} -n \
    -c ":goto 3" \
    -c ":switch-to-view pretty" \
    test_pretty_in.4

# As above, but with a message from another file at the same time.
cat > test_pretty_in.5 <<EOF
Nov  3 09:23:39 hostb app[13]: other {
  "z": 9
}
EOF

run_cap_test ${lnav_test} -n \
    -c ":goto 6" \
    -c ":switch-to-view pretty" \
    test_pretty_in.4 test_pretty_in.5

# "struct" fields before the body are pretty-printed
run_cap_test env TZ=UTC ${lnav_test} -n \
    -c ":switch-to-view pretty" \
    ${test_dir}/logfile_rust_tracing_text.3

# The breadcrumbs match the selected line in messages after the first one
cat > test_pretty_in.6 <<EOF
2024-01-02 03:04:00,000 INFO first {aa: {x: 0, y: 1}, bb: {x: 2, y: 3}, cc: {x: 4, y: 5}}
2024-01-02 03:04:01,000 INFO second {dd: {x: 0, y: 1}, ee: {x: 2, y: 3}, ff: {x: 4, y: 5}}
EOF

for line in 2 12 16 18 21 22; do
    run_cap_test ${lnav_test} -n \
        -c ":goto 0" \
        -c ":switch-to-view pretty" \
        -c ":goto ${line}" \
        -c ";SELECT selection, group_concat(jget(value, '/display_value'), ' > ') AS crumbs FROM lnav_views, json_each(top_meta, '\$.breadcrumbs') WHERE name = 'pretty'" \
        -c ":write-csv-to -" \
        test_pretty_in.6
done
