#! /bin/bash

# Exercise the k8s:// URL scheme using a stub kubectl that records its
# arguments and prints some canned logs.

export TZ=UTC

rm -rf k8s-url-work
mkdir -p k8s-url-work/bin k8s-url-work/home k8s-url-work/work

# This test changes the configuration, so keep it away from the other tests.
export HOME="${PWD}/k8s-url-work/home"
export LNAV_WORK_DIR="${PWD}/k8s-url-work/work"
unset XDG_CONFIG_HOME

ARGS_FILE="${PWD}/k8s-url-work/args"

cat > k8s-url-work/bin/kubectl <<EOF
#! /bin/sh

for arg in "\$@"; do
    printf '[%s]' "\$arg"
done > "${ARGS_FILE}"
echo >> "${ARGS_FILE}"
cat "${test_dir}/logfile_kubectl_prefix_with_ts.0"
EOF
chmod +x k8s-url-work/bin/kubectl
export PATH="${PWD}/k8s-url-work/bin:${PATH}"

check_kubectl_args() {
    rm -f "${ARGS_FILE}"
    ${lnav_test} -n "$1" > /dev/null
    run_test cat "${ARGS_FILE}"
    check_output "unexpected kubectl arguments for $1"
}

run_test ${lnav_test} -n k8s://test-ns/web-0

check_output "the logs for a pod were not split by container?" <<EOF
10.0.0.1 - - [28/Dec/2026:10:00:00 +0000] "GET / HTTP/1.1" 200 612 "-" "curl/8.5.0"
2026-12-28 10:00:00,250 INFO starting up
10.0.0.2 - - [28/Dec/2026:10:00:01 +0000] "GET /missing HTTP/1.1" 404 153 "-" "curl/8.5.0"
2026-12-28T10:00:02.500000+0000 a message without a timestamp
2026-12-28 10:00:03,750 ERROR request failed
  caused by: [pod/other/name] not found
2026-12-28T10:00:04.000000+0000 another message
EOF

check_kubectl_args 'k8s://test-ns/web-0' <<EOF
[--namespace=test-ns][logs][--prefix][--timestamps][--tail=-1][--follow][--all-containers][--][web-0]
EOF

check_kubectl_args 'k8s://test-ns/web-0/nginx?tail=5&since=1h' <<EOF
[--namespace=test-ns][logs][--prefix][--timestamps][--tail=5][--since=1h][--follow][--container=nginx][--][web-0]
EOF

check_kubectl_args 'k8s://test-ns/?selector=app%3Dweb,tier%21%3Dx&max-log-requests=20' <<EOF
[--namespace=test-ns][logs][--prefix][--timestamps][--tail=1000][--max-log-requests=20][--follow][--all-containers][--selector=app=web,tier!=x]
EOF

check_kubectl_args 'k8s://test-ns/web-0?context=arn:aws:eks:us-east-1:12:cluster/foo&previous' <<EOF
[--context=arn:aws:eks:us-east-1:12:cluster/foo][--namespace=test-ns][logs][--prefix][--timestamps][--tail=-1][--previous][--all-containers][--][web-0]
EOF

# Values from the URL must not be interpreted by the shell or as flags
check_kubectl_args 'k8s://test-ns/a%27%3Bid%3B%24(id)%22%20b' <<EOF
[--namespace=test-ns][logs][--prefix][--timestamps][--tail=-1][--follow][--all-containers][--][a';id;\$(id)" b]
EOF

check_kubectl_args 'k8s://test-ns/--help' <<EOF
[--namespace=test-ns][logs][--prefix][--timestamps][--tail=-1][--follow][--all-containers][--][--help]
EOF

# The configured flags are used and a context in the URL comes after them
${lnav_test} -nN \
    -c ":config /tuning/remote/kubectl/flags --context=foo --request-timeout=9s"

check_kubectl_args 'k8s://test-ns/web-0?context=bar' <<EOF
[--context=foo][--request-timeout=9s][--context=bar][--namespace=test-ns][logs][--prefix][--timestamps][--tail=-1][--follow][--all-containers][--][web-0]
EOF

check_url_error() {
    run_test ${lnav_test} -n "$1"
    head -1 "$(test_err_filename)" > k8s-url-work/err
    run_test cat k8s-url-work/err
    check_output "unexpected error for $1"
}

check_url_error 'k8s://test-ns/' <<EOF
  error: a pod name or selector is required in a k8s URL
EOF

check_url_error 'k8s://test-ns/web-0?selector=app=web' <<EOF
  error: a k8s URL cannot have both a pod name and a selector
EOF

check_url_error 'k8s://test-ns/web-0/nginx/extra' <<EOF
  error: too many components in the path of a k8s URL
EOF

check_url_error 'k8s://test-ns/web-0?tial=5' <<EOF
  error: unknown k8s URL parameter: tial
EOF

run_test ${lnav_test} -nN \
    -c ";SELECT lnav_config_value('/tuning/remote/kubectl/command') AS leaf, lnav_config_value('/tuning/remote/kubectl') AS obj, lnav_config_value('/tuning/nope') AS missing" \
    -c ":write-json-to -"

check_output "lnav_config_value() is not working?" <<EOF
[
    {
        "leaf": "kubectl",
        "obj": {
            "command": "kubectl",
            "flags": "--context=foo --request-timeout=9s",
            "start-command": "exec sh -c ./{0:}"
        },
        "missing": null
    }
]
EOF

# Looking up an entry that does not exist must not add it to the configuration
run_test ${lnav_test} -nN \
    -c ";SELECT lnav_config_value('/tuning/url-scheme/bogus/handler') AS leaf, lnav_config_value('/tuning/url-scheme/bogus') AS obj, lnav_config_value('/log/annotations/bogus') AS annotation, lnav_config_value('/tuning/url-scheme/k8s/handler') AS known" \
    -c ";SELECT lnav_config_value('/tuning/url-scheme') LIKE '%bogus%' AS added" \
    -c ":write-json-to -"

check_output "lnav_config_value() changed the configuration?" <<EOF
[
    {
        "added": 0
    }
]
EOF

run_test ${lnav_test} -nN \
    -c ";SELECT lnav_config_value('/tuning/url-scheme/bogus/handler') AS leaf, lnav_config_value('/tuning/url-scheme/bogus') AS obj, lnav_config_value('/log/annotations/bogus') AS annotation, lnav_config_value('/tuning/url-scheme/k8s/handler') AS known" \
    -c ":write-json-to -"

check_output "missing configuration entries are not NULL?" <<EOF
[
    {
        "leaf": null,
        "obj": null,
        "annotation": null,
        "known": "k8s-url-handler"
    }
]
EOF
