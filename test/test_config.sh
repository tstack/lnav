#!/usr/bin/env bash

export YES_COLOR=1

export HOME="./test-config"
export XDG_CONFIG_HOME="./test-config/.config"
rm -rf ./test-config
mkdir -p $HOME/.config

# config write global var
run_cap_test ${lnav_test} -nN \
    -c ":config /global/foo bar"

# config read global var
run_cap_test ${lnav_test} -nN \
    -c ":config /global/foo"

# Reading a single entry of a pattern_property_handler map must
# return that entry's value, not the first key in the map.  Earlier
# the gen path flat-emitted every (key, value) pair to yajl_gen at
# top level, which captured only the first key as a JSON string.
run_cap_test ${lnav_test} -nN \
    -c ":config /ui/theme-defs/night-owl/vars/red"

run_cap_test ${lnav_test} -nN \
    -c ":config /ui/theme-defs/night-owl/vars/black"

# Distinct global vars must each return their own value (regression
# for the bug where every key returned the first map entry).
run_cap_test ${lnav_test} -nN \
    -c ":config /global/aaa AAA" \
    -c ":config /global/bbb BBB" \
    -c ":config /global/aaa" \
    -c ":config /global/bbb"

# Reading the parent map still returns the full object — the per-key
# fix must not regress the iterate-all path used here.
run_cap_test ${lnav_test} -nN \
    -c ":config /ui/theme-defs/night-owl/vars"

# config bad color
run_cap_test ${lnav_test} -n \
    -c ":config /ui/theme-defs/default/styles/text/color #f" \
    ${test_dir}/logfile_access_log.0

# invalid min-free-space allowed?
rm -rf config-tmp
mkdir config-tmp
run_cap_test env TMPDIR=config-tmp ${lnav_test} -n \
    -c ':config /tuning/archive-manager/min-free-space abc' \
    ${srcdir}/logfile_syslog.0

# config bad theme
run_cap_test ${lnav_test} -n \
    -c ":config /ui/theme baddy" \
    ${test_dir}/logfile_access_log.0

# config bad theme
run_cap_test ${lnav_test} -W -n \
    -I ${test_dir}/bad-config2 \
    ${test_dir}/logfile_access_log.0

run_cap_test ${lnav_test} -nN \
    -c ":reset-config /bad/path"

run_cap_test ${lnav_test} -n -I ${test_dir} \
    hw://seattle/finn

# an unknown option should not show the value of its parent
run_cap_test ${lnav_test} -nN \
    -c ":config /tuning/nope"

run_cap_test ${lnav_test} -nN \
    -c ":config /tuning/archive-manager/"

# an unset HOME should not write config files to the current directory
rm -rf no-home-cwd no-home-tmp
mkdir no-home-cwd no-home-tmp
lnav_abs=`readlink -f "${lnav_test}"`
run_test bash -c 'cd no-home-cwd && env -u HOME -u XDG_CONFIG_HOME -u LNAV_HOME_DIR -u LNAV_TEST_FILE_BASE TMPDIR="$1/no-home-tmp" "$2" -n -c ";SELECT 1" -c ":write-csv-to -"' _ "${PWD}" "${lnav_abs}"
run_test find no-home-cwd -mindepth 1 -print
check_output "HOME unset should not write config files to the current directory" </dev/null
rm -rf no-home-cwd no-home-tmp
