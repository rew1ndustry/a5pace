#!/bin/sh
# the library alone: examples/embed.c (linked against libaspace.a only) records a tone, closes, and on a second run plays it back
here=$(cd "$(dirname "$0")/.." && pwd)
t=$(mktemp -d); fail=0
chk() { if ! eval "$2"; then echo "FAIL $1"; fail=1; fi; }
$here/bin/embed $t/s 8 > $t/a.out
chk "the tone was heard" "grep -q 'in=-1[0-9] dB' $t/a.out"
$here/bin/embed $t/s 2 > $t/b.out
chk "the take is in the loop on the next open" "grep -q 'takes in loop=1' $t/b.out"
chk "and it plays" "grep -q 'out=-2[0-9] dB' $t/b.out"
chk "the loop file is where a5pace keeps it" "[ -s $t/s/cache/loop.d64 ]"
$here/bin/a5pace run --safe -S 7001 --fast $t/s 2> $t/c.err &
pid=$!
n=0
while [ ! -s $t/s/ctl ] && [ $n -lt 50 ]; do sleep 0.1; n=$((n + 1)); done
chk "a5pace opens the same space" "$here/bin/a5control $t/s TAKES | grep -q ."
$here/bin/a5control $t/s QUIT > /dev/null 2>&1
wait $pid
chk "the library has no main" "! nm $here/build/libaspace.a 2>/dev/null | grep -q ' T main'"
[ $fail = 0 ] && echo "embed test passed" || exit 1
rm -rf "$t"
