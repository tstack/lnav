#! /bin/bash

# Copy the logs and outputs of the failed tests in a build directory into
# a directory that CI can upload as an artifact.
#
# Usage: collect-test-failures.sh <build-dir> <output-dir>
#
# <build-dir> is the top of an automake build tree, the one holding
# test/ and src/tailer/.

if test $# -ne 2; then
    echo "usage: $0 <build-dir> <output-dir>" >&2
    exit 1
fi

build_dir="$1"
out_dir="$2"

mkdir -p "${out_dir}"

if test -f "${build_dir}/config.log"; then
    cp -p "${build_dir}/config.log" "${out_dir}/"
fi

collect_suite() {
    local suite_dir="$1"
    local dest="${out_dir}/$2"

    if ! test -d "${suite_dir}"; then
        return
    fi

    mkdir -p "${dest}"
    if test -f "${suite_dir}/test-suite.log"; then
        cp -p "${suite_dir}/test-suite.log" "${dest}/"
    fi

    local trs
    for trs in "${suite_dir}"/*.trs; do
        test -f "${trs}" || continue
        if ! grep -qE '^:test-result: (FAIL|ERROR|XPASS)' "${trs}"; then
            continue
        fi

        local base
        base=$(basename "${trs}" .trs)
        echo "collecting ${base}"

        cp -p "${suite_dir}/${base}.log" "${suite_dir}/${base}.trs" \
            "${dest}/" 2> /dev/null

        # Outputs of the run_test() calls, which are numbered.
        local f
        local name
        for f in "${suite_dir}/${base}"_[0-9]*; do
            name="${f##*/}"
            if [[ "${name#"${base}"_}" =~ ^[0-9]+\. && "${name}" != *bak ]]; then
                cp -p "${f}" "${dest}/"
            fi
        done

        # Debug logs the test asked lnav to write, like those of the lnav
        # instances it starts in the background.
        for f in "${suite_dir}/${base}"_*.dbg; do
            if test -f "${f}"; then
                cp -p "${f}" "${dest}/"
            fi
        done

        # Outputs and debug logs of the failed run_cap_test() calls.
        if test -f "${suite_dir}/${base}.failed"; then
            cp -p "${suite_dir}/${base}.failed" "${dest}/"
            local hash
            while read -r hash; do
                for f in "${suite_dir}/${base}_${hash}".*  \
                         "${suite_dir}/${base}_${hash}_debug.log"; do
                    if test -f "${f}" && [[ "${f}" != *bak ]]; then
                        cp -p "${f}" "${dest}/"
                    fi
                done
            done < "${suite_dir}/${base}.failed"
        fi

        # Crash logs land in the test's HOME.
        if test -d "${suite_dir}/cfg/${base}"; then
            (cd "${suite_dir}/cfg" \
                 && find "${base}" -path '*/crash/*' -type f) |
                while read -r f; do
                    mkdir -p "${dest}/cfg/$(dirname "${f}")"
                    cp -p "${suite_dir}/cfg/${f}" "${dest}/cfg/${f}"
                done
        fi

        # test_tui.sh has its own HOME and runs lnav under scripty, whose log
        # has every byte sent, so only take the lines about the outcome.
        if test "${base}" = "test_tui.sh"; then
            for f in "${suite_dir}"/tui-home/*.err \
                     "${suite_dir}"/tui-home/.lnav/crash/crash-*.log; do
                if test -f "${f}"; then
                    mkdir -p "${dest}/tui-home"
                    cp -p "${f}" "${dest}/tui-home/"
                fi
            done
            if test -f /tmp/scripty.err; then
                grep -aE ':(startup|child [0-9]+ |replay timed out|error: )' \
                    /tmp/scripty.err > "${dest}/scripty-summary.err"
            fi
        fi
    done
}

collect_suite "${build_dir}/test" test
collect_suite "${build_dir}/src/tailer" src/tailer
