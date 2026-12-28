#! /bin/bash

export YES_COLOR=1

run_cap_test ./drive_sql "select length(gzip(1))"

run_cap_test ./drive_sql "select gunzip(gzip(1))"

run_cap_test ./drive_sql "select humanize_file_size()"

run_cap_test ./drive_sql "select humanize_file_size('abc')"

run_cap_test ./drive_sql "select humanize_file_size(1, 2)"

run_cap_test ./drive_sql "select humanize_file_size(10 * 1000 * 1000)"

run_cap_test ./drive_sql "select measure_value('4.5ms')"

run_cap_test ./drive_sql "select measure_value('2 KiB')"

run_cap_test ./drive_sql "select measure_value('42')"

# Exponents with and without a sign (Java writes 1.1399502134150852E7) and
# after a whole number.
run_cap_test ./drive_sql "select printf('%.6f', measure_value('1.1399502134150852E7')) AS a, measure_value('1.5e+7') AS b, measure_value('2.5E-3') AS c, measure_value('1E7') AS d, measure_value('-15e6') AS e, measure_unit('1.5E7') AS f"

# A trailing E is still an exa-prefixed count, and a dangling exponent is not
# a number.
run_cap_test ./drive_sql "select measure_value('2E') AS a, measure_value('1.5E') AS b, measure_value('1.5E+') AS c"

run_cap_test ./drive_sql "select measure_value('fast')"

run_cap_test ./drive_sql "select measure_unit('4.5ms')"

run_cap_test ./drive_sql "select measure_unit('2 KiB')"

run_cap_test ./drive_sql "select measure_unit('42')"

run_cap_test ./drive_sql "select measure_unit('fast')"

run_cap_test ./drive_sql "select startswith('.foo', '.')"

run_cap_test ./drive_sql "select startswith('foo', '.')"

run_cap_test ./drive_sql "select endswith('foo', '.')"

run_cap_test ./drive_sql "select endswith('foo.', '.')"

run_cap_test ./drive_sql "select endswith('foo.txt', '.txt')"

run_cap_test ./drive_sql "select endswith('a', '.txt')"

run_cap_test ./drive_sql "SELECT '' REGEXP '~x'"

run_cap_test ./drive_sql "select regexp('abcd', 'abcd')"

run_cap_test ./drive_sql "select regexp('bc', 'abcd')"

run_cap_test ./drive_sql "select regexp('[e-z]+', 'abcd')"

run_cap_test ./drive_sql "select regexp('[e-z]+', 'ea')"

run_cap_test ./drive_sql "select regexp_replace('test 1 2 3', '\\d+', 'N')"

run_cap_test env TEST_COMMENT=regexp_replace_with_bs1 ./drive_sql <<'EOF'
select regexp_replace('test 1 2 3', '\s+', '{\0}') as repl
EOF

run_cap_test env TEST_COMMENT=regexp_replace_with_bs2 ./drive_sql <<'EOF'
select regexp_replace('test 1 2 3', '\w*', '{\0}') as repl
EOF

run_cap_test ./drive_sql "select regexp_replace('123 abc', '(\w*)', '<\3>') as repl"

run_cap_test env TEST_COMMENT=regexp_replace_with_bs3 ./drive_sql <<'EOF'
select regexp_replace('123 abc', '(\w*)', '<\\>') as repl
EOF

run_cap_test ./drive_sql "select regexp_replace('abc: def', '(\w*):\s*(.*)', '\1=\2') as repl"

run_cap_test ./drive_sql "select regexp_match('abc', 'abc')"

run_cap_test ./drive_sql "select regexp_match(null, 'abc')"

run_cap_test ./drive_sql "select regexp_match('abc', null) as result"

run_cap_test ./drive_sql "select typeof(result), result from (select regexp_match('(\d*)abc', 'abc') as result)"

run_cap_test ./drive_sql "select typeof(result), result from (select regexp_match('(\d*)abc(\d*)', 'abc') as result)"

run_cap_test ./drive_sql "select typeof(result), result from (select regexp_match('(\d+)', '123') as result)"

run_cap_test ./drive_sql "select typeof(result), result from (select regexp_match('a(\d+\.\d+)a', 'a123.456a') as result)"

run_cap_test ./drive_sql "select regexp_match('foo=(?<foo>\w+); (\w+)', 'foo=abc; 123') as result"

run_cap_test ./drive_sql "select regexp_match('foo=(?<foo>\w+); (\w+\.\w+)', 'foo=abc; 123.456') as result"

# captures that only look like numbers stay strings, so the JSON is valid
run_cap_test ./drive_sql "select regexp_match('(\w+) (\S+) (\S+) (\S+)', 'nan inf .5 1.50') as result"

run_cap_test ${lnav_test} -nN \
   -c ";SELECT regexp_match('^(\w+)=([^;]+);', 'abc=def;ghi=jkl;')"

run_cap_test ./drive_sql "select extract('foo=1') as result"

run_cap_test ./drive_sql "select extract('foo=1; bar=2') as result"

run_cap_test ./drive_sql "select extract(null) as result"

run_cap_test ./drive_sql "select extract(1) as result"

# a named group is the value of the key before it, not a field of its own
run_cap_test ./drive_sql "select extract('[File { path: \"/a\", link: Some(\"/b\"), dest: Some(\"/c\"), kind: Normal }, File { path: \"/d\", link: None, dest: None, kind: Debug }]') as result"

run_cap_test ./drive_sql "select extract('Dog{name=Rex, owner=User(id=5, name=Bob), tags=[a, b]}') as result"

run_cap_test ./drive_sql "select extract('err: Some(\"x\")') as result"

# a group in the middle of a value does not split the value
run_cap_test ./drive_sql "select extract('a: 1; b: c (d) e; f: 2') as result"

# an empty string is a value, so the group after it is a separate field
run_cap_test ./drive_sql "select extract('Foo { a: \"\", Some(1) }') as result"

# quoted names in a group are keys
run_cap_test ./drive_sql "select extract('{\"a\": 1, \"b\": [1, 2], \"c d\": {\"e\": null}}') as result"

run_cap_test ./drive_sql "select extract('settings {''days'': 90, ''keep'': True, ''tags'': [''x'', ''y'']}') as result"

# but, not in text
run_cap_test ./drive_sql "select extract('failed \"x\": no such file') as result"

# a single named value is a map, the same as if there were several
run_cap_test ./drive_sql "select extract('P { x: 2, u: User(id=5), l: [File { path: \"/a\" }] }') as result"

# a path in parentheses does not include the closing one, and is part of an unquoted value
run_cap_test ./drive_sql "select extract('prepare{force=false id=foo v0.1.0 (/src/foo) target=\"foo\"}') as result"

# but, a path can have its own parentheses
run_cap_test ./drive_sql "select extract('open(/a/b(c)/d) x=1') as result"

run_cap_test ./drive_sql "select logfmt2json('foo=1 bar=2 baz=2e1 msg=hello') as result"

run_cap_test ./drive_sql "SELECT substr('#foo', range_start) AS value FROM regexp_capture('#foo', '(\w+)') WHERE capture_index = 1"

run_cap_test ./drive_sql "SELECT * FROM regexp_capture('foo bar', '\w+ (\w+)')"

run_cap_test ./drive_sql "SELECT * FROM regexp_capture('foo bar', '\w+ \w+')"

run_cap_test ./drive_sql "SELECT * FROM regexp_capture('foo bar', '\w+ (?<word>\w+)')"

run_cap_test ./drive_sql "SELECT * FROM regexp_capture('foo bar', '(bar)|\w+ (?<word>\w+)')"

run_cap_test ./drive_sql "SELECT * FROM regexp_capture()"

run_cap_test ./drive_sql "SELECT * FROM regexp_capture('foo bar')"

run_cap_test ./drive_sql "SELECT * FROM regexp_capture('foo bar', '(')"

run_cap_test ./drive_sql "SELECT * FROM regexp_capture('1 2 3 45', '(\d+)')"

run_cap_test ./drive_sql "SELECT * FROM regexp_capture('foo foo', '^foo')"

run_cap_test ./drive_sql "SELECT * FROM regexp_capture_into_json('foo=1 bar=2; foo=3 bar=4', 'foo=(\d+) bar=(\d+)')"

# every capture in the pattern gets a row, even when this match did not set it
run_cap_test ./drive_sql "SELECT match_index, capture_index, capture_count, content FROM regexp_capture('abc 12', '(?:([a-z]+)|(\d+))')"

# numbers are read as decimal unless they start with 0x, and the JSON is valid
run_cap_test ./drive_sql "SELECT content FROM regexp_capture_into_json('a=0755 b=08 c=nan d=0x1F e=1.50 f=12abc', '(\w)=(\S+)')"

run_cap_test ./drive_sql "SELECT encode('foo', 'bar')"

run_cap_test ./drive_sql "SELECT encode('foo', null)"

run_cap_test ./drive_sql "SELECT encode(null, 'base64')"

run_cap_test ./drive_sql "SELECT encode('hi' || char(10), 'hex')"

run_cap_test ./drive_sql "SELECT decode(encode('Hello, World!', 'hex'), 'hex')"

run_cap_test ./drive_sql "SELECT decode('123', 'hex')"

run_cap_test ./drive_sql "SELECT decode('112g', 'hex')"

run_cap_test ./drive_sql "SELECT gunzip(decode(encode(gzip('Hello, World!'), 'base64'), 'base64'))"

run_cap_test ./drive_sql "SELECT encode('abc & def nl1 ' || char(0x1b) || ' eof', 'html')"

run_cap_test ./drive_sql "SELECT decode('abc &amp; def nl1 &#10; nl2 &#x0a; eof', 'html')"

# base64 output of every length, including those not a multiple of three
run_cap_test ./drive_sql "SELECT encode('a', 'base64'), encode('ab', 'base64'), encode('abcd', 'base64'), encode('abcdefg', 'base64')"

run_cap_test ./drive_sql "SELECT decode(encode('abcdefg', 'base64'), 'base64')"

run_cap_test ./drive_sql "SELECT decode('!!!!', 'base64')"

# numeric entities that are not valid code points are left as-is
run_cap_test ./drive_sql "SELECT decode('&#0;x&#x110000;&#xD800;&#169;&#x2014;&amp;&bogus;', 'html')"

#run_cap_test env TEST_COMMENT=invalid_url ./drive_sql <<'EOF'
#SELECT parse_url('https://bad@[fe::')
#EOF

run_cap_test env TEST_COMMENT=unsupported_url ./drive_sql <<'EOF'
SELECT parse_url('https://example.com:100000')
EOF

run_cap_test env TEST_COMMENT=parse_url1 ./drive_sql <<'EOF'
SELECT parse_url('https://example.com')
EOF

run_cap_test env TEST_COMMENT=parse_url2 ./drive_sql <<'EOF'
SELECT parse_url('https://example.com/')
EOF

run_cap_test env TEST_COMMENT=parse_url3 ./drive_sql <<'EOF'
SELECT parse_url('https://example.com/search?flag')
EOF

run_cap_test env TEST_COMMENT=parse_url4 ./drive_sql <<'EOF'
SELECT parse_url('https://example.com/search?flag&flag2')
EOF

run_cap_test env TEST_COMMENT=parse_url5 ./drive_sql <<'EOF'
SELECT parse_url('https://example.com/search?flag&flag2&=def')
EOF

run_cap_test env TEST_COMMENT=parse_url6 ./drive_sql <<'EOF'
SELECT parse_url('https://example.com/sea%26rch?flag&flag2&=def#frag1%20space')
EOF

run_cap_test env TEST_COMMENT=parse_url7 ./drive_sql <<'EOF'
SELECT parse_url('https://example.com/sea%26rch?flag&flag2&=def&flag3=abc+def#frag1%20space')
EOF

# a value that is not UTF-8 once decoded, and encoded '=' in a key and value
run_cap_test env TEST_COMMENT=parse_url8 ./drive_sql <<'EOF'
SELECT parse_url('https://example.com/?a=%ff&b=1&c%3Dd=e%3Df')
EOF

# keys without a value are decoded too
run_cap_test env TEST_COMMENT=parse_url9 ./drive_sql <<'EOF'
SELECT parse_url('https://example.com/?a%20b&x=')
EOF


run_cap_test env TEST_COMMENT=unparse_url3 ./drive_sql <<'EOF'
SELECT unparse_url(parse_url('https://example.com/search?flag'))
EOF

run_cap_test env TEST_COMMENT=unparse_url4 ./drive_sql <<'EOF'
SELECT unparse_url(parse_url('https://example.com/search?flag&flag2'))
EOF

run_cap_test env TEST_COMMENT=unparse_url5 ./drive_sql <<'EOF'
SELECT unparse_url(parse_url('https://example.com/search?flag&flag2&=def'))
EOF

run_cap_test env TEST_COMMENT=unparse_url6 ./drive_sql <<'EOF'
SELECT unparse_url(parse_url('https://example.com/search?flag&flag2&=def#frag1%20space'))
EOF

run_cap_test env TEST_COMMENT=unparse_url7 ./drive_sql <<'EOF'
SELECT unparse_url(NULL)
EOF

run_cap_test env TEST_COMMENT=unparse_url8 ./drive_sql <<'EOF'
SELECT unparse_url(123)
EOF

run_cap_test env TEST_COMMENT=unparse_url9 ./drive_sql <<'EOF'
SELECT unparse_url('[1, 2, 3]')
EOF

run_cap_test env TEST_COMMENT=unparse_url10 ./drive_sql <<'EOF'
SELECT unparse_url(json_object('unknown', 'abc'))
EOF

run_cap_test env TEST_COMMENT=unparse_url11 ./drive_sql <<'EOF'
SELECT unparse_url('{}')
EOF

run_cap_test ./drive_sql "SELECT pretty_print('{a: 1, b:2}')"

run_cap_test ${lnav_test} -nN \
    -c ";SELECT pretty_print('{\"a\": 1, \"b\": [\"x\", null]}', 'html') AS p" \
    -c ':write-jsonlines-to -'

# highlighting is kept after a quoted string that is expanded
run_cap_test ${lnav_test} -nN \
    -c ";SELECT pretty_print('{\"msg\": \"failed to open (a, b, c) for reading\", \"n\": 1, \"k\": [true, \"zz\"]}', 'html') AS p" \
    -c ':write-jsonlines-to -'

run_cap_test ./drive_sql "SELECT pretty_print('Foo(a=1, b=Bar(c=\"x\"))', 'text')"

run_cap_test ./drive_sql "SELECT pretty_print('{a: 1}', 'bogus')"

run_cap_test ${lnav_test} -n \
    -c ';SELECT log_body, extract(log_body) from vmw_log' \
    -c ':write-json-to -' \
    ${test_dir}/logfile_vmw_log.0

run_cap_test ${lnav_test} -n \
    -c ';SELECT anonymize(bro_id_resp_h) FROM bro_http_log' \
    ${test_dir}/logfile_bro_http.log.0

run_cap_test ${lnav_test} -nN \
    -c ";SELECT humanize_id('foo'), humanize_id('bar')"

# the bounds can be given in either order
run_cap_test ./drive_sql "SELECT sparkline(value, 0, 100), sparkline(value, 100, 0) FROM json_each('[10, 50, 90]')"

run_cap_test ./drive_sql "SELECT sparkline(value) FROM json_each('[10, 50, 90]')"

# percentile_disc() is nearest-rank: always one of the values
run_cap_test ./drive_sql "SELECT percentile_disc(value, 50), percentile_disc(value, 90), percentile_disc(value, 10), percentile_disc(value, 0), percentile_disc(value, 100) FROM json_each('[10, 9, 8, 7, 6, 5, 4, 3, 2, 1]')"

# integers stay integers, a double makes the result a double, and
# non-numbers are skipped
run_cap_test ./drive_sql "SELECT percentile_disc(value, 50), typeof(percentile_disc(value, 50)) FROM json_each('[1, 2.5, null, \"x\", 4]')"

run_cap_test ./drive_sql "SELECT percentile_disc(value, 50) FROM json_each('[1791597600123456, 1791597600123457, 3]')"

run_cap_test ./drive_sql "SELECT percentile_disc(value, 50) FROM json_each('[]')"

run_cap_test ./drive_sql "SELECT percentile_disc(value, 120) FROM json_each('[1]')"
