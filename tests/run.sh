#!/bin/bash
# runs the tests named, several at once, each with an artist and settings of its own (never yours).
# JOBS: how many at a time (default: half the processors, 1 to 6). TEST_TIMEOUT: seconds each may take (default 300).
# the output of a test is shown only if it fails.
cd "$(dirname "$0")/.." || exit 1

n=$(getconf _NPROCESSORS_ONLN 2> /dev/null || echo 2)
JOBS=${JOBS:-$(( n / 2 < 1 ? 1 : n / 2 > 6 ? 6 : n / 2 ))}
export TEST_TIMEOUT=${TEST_TIMEOUT:-300}
export LOGS
LOGS=$(mktemp -d)

# one test: its last line if it passed, all of it if not
one() {
  name=$(basename "$1")
  mkdir -p "$LOGS/$name.cfg"
  start=$(date +%s)
  XDG_CONFIG_HOME=$LOGS/$name.cfg timeout "$TEST_TIMEOUT" "$1" > "$LOGS/$name.log" 2>&1
  rc=$?
  took=$(( $(date +%s) - start ))
  if [ $rc = 0 ]; then
    echo "ok    $name (${took} s): $(tail -1 "$LOGS/$name.log")"
  else
    echo "FAIL  $name (${took} s, exit $rc)"
    sed 's/^/      /' "$LOGS/$name.log"
    touch "$LOGS/failed"
  fi
}
export -f one

printf '%s\n' "$@" | xargs -P "$JOBS" -I{} bash -c 'one {}'
bad=0
[ -e "$LOGS/failed" ] && bad=1
rm -rf "$LOGS"
[ $bad = 0 ] && echo "all $# tests passed"
exit $bad
