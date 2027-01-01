#!/bin/bash
# a5tream both, end to end on this machine: two programs send to each other, and what each hears and keeps is checked
# against what the other put in. the parts run side by side:
#   good   a good line: what is played is right, and both stores end with both masters
#   slow   a line too slow for all the bits, both ways: fewer bits live, the rest filled in afterwards
#   cuts   a line that loses packets and is cut twice
#   kill   one side is killed with -9 and started again with other sound, on the same store
#   whole  stopped by hand on a good line: no warning, no claim of more than is known
#   dead   the other side is killed, and this one plays on
#   finish stopped before all is filled in, then completed with --finish
#   idle   quiet input: whole blocks arrive while the input is still open
#   meet   through the meeting page (needs php)
cd "$(dirname "$0")/.." || exit 1
W=$(mktemp -d)
trap 'kill $(jobs -p) 2> /dev/null; wait 2> /dev/null; rm -rf "$W"' EXIT

echo "the right one" > "$W/key"
chmod 600 "$W/key"
BASE=$(( 10000 + RANDOM % 9000 ))

bin/streamcheck make 6 > "$W/a6.pcm"
bin/streamcheck make 6 quiet=1 > "$W/b6.pcm"
bin/streamcheck make 12 > "$W/a12.pcm"
bin/streamcheck make 12 quiet=1 > "$W/b12.pcm"
bin/streamcheck make 7 quiet=2 > "$W/c7.pcm"
bin/streamcheck make 14 quiet=16 > "$W/qa.pcm"
bin/streamcheck make 14 quiet=17 > "$W/qb.pcm"

# say what did not hold
fail() {
  echo "NOT SO: $*"
  touch "$W/failed"
}

# side NAME INPUT options...: one a5tream both, with the store NAME. what it hears, its map and its words go by NAME
side() {
  name=$1
  input=$2
  shift 2
  exec timeout 90 bin/a5tream both --config /dev/null --key-file "$W/key" --store "$W/$name" --map "$W/$name.map" "$@" \
    < "$W/$input" >> "$W/$name.pcm" 2>> "$W/$name.log"
}

# ended NAME PID: it stopped by itself, with all well
ended() {
  wait "$2" || fail "$1 did not end by itself: $(tail -4 "$W/$1.log")"
}

# same A B INPUT...: every run that either store holds is whole and the same in both, as far as its owner has it, and is
# the sound that was put in. the inputs are those of the runs, each named as NAME=FILE; a run belongs to one of them
same() {
  python3 - "$W" "$@" << 'P' || fail "the stores $1 and $2 are not as they should be"
import os, struct, sys, zlib

W, names, inputs = sys.argv[1], sys.argv[2:4], [x.split('=') for x in sys.argv[4:]]
BLOCK = 160 * 2 * 4
me = {n: open(f'{W}/{n}/me', 'rb').read().hex() for n in names}
sources = {n: [open(f'{W}/{f}', 'rb').read() for m, f in inputs if m == n] for n in names}
runs = set()
for n in names:
    for who in os.listdir(f'{W}/{n}'):
        if len(who) == 32:
            runs |= {(who, f[:16]) for f in os.listdir(f'{W}/{n}/{who}') if f.endswith('.map')}

def bad(text):
    print(text)
    sys.exit(1)

used = set()
for who, run in sorted(runs):
    owner = [n for n in names if me[n] == who]
    if not owner:
        bad(f'a run of nobody: {who}/{run}')
    owner = owner[0]
    head = open(f'{W}/{owner}/{who}/{run}.map', 'rb').read(64)
    blocks, closed = struct.unpack_from('<II', head, 44)
    if not closed:
        bad(f'{owner} did not close its run {run}')
    held = []
    for n in names:
        try:
            rows = open(f'{W}/{n}/{who}/{run}.map', 'rb').read()[64:64 + 8 * blocks]
            pcm = open(f'{W}/{n}/{who}/{run}.s32', 'rb').read(blocks * BLOCK)
        except FileNotFoundError:
            bad(f'{n} has no run {run} of {owner}')
        if len(rows) != 8 * blocks or len(pcm) != blocks * BLOCK:
            bad(f'{n} holds less than {blocks} blocks of {run}')
        for i in range(blocks):
            level, crc = struct.unpack_from('<II', rows, 8 * i)
            if level != 1:
                bad(f'{n}: block {i} of {run} of {owner} is not whole (row {level})')
            if crc != zlib.crc32(pcm[i * BLOCK:(i + 1) * BLOCK]):
                bad(f'{n}: block {i} of {run}: wrong crc')
        held.append(pcm)
    if held[0] != held[1]:
        bad(f'the two stores differ in the run {run} of {owner}')
    match = [i for i, s in enumerate(sources[owner]) if s[:len(held[0])] == held[0]]
    if blocks and not match:
        bad(f'the run {run} of {owner} is not the sound that was put in')
    used |= {(owner, i) for i in match if blocks}
    print(f'run of {owner}: {blocks} blocks', file=sys.stderr)
for n in names:
    for i in range(len(sources[n])):
        if (n, i) not in used:
            bad(f'a run of {n} is missing')
P
}

# played NAME QUIET: every tick that NAME played is the other side's
played() {
  bin/streamcheck check "$W/$1.pcm" "$W/$1.map" quiet="$2" > "$W/$1.sum" || fail "$1: $(cat "$W/$1.sum")"
}

# holes NAME: ticks without the other's sound between the first played and the last. after the last is not a hole
holes() {
  awk '$2 == "play" { h += gap; gap = 0; seen = 1; next } seen { gap++ } END { print h + 0 }' "$W/$1.map"
}

# field NAME FIELD
field() {
  grep -o "\b$2=[0-9]*" "$W/$1.sum" | head -1 | cut -d= -f2
}

good() {
  side g1 a6.pcm --room good --port "$BASE" --peer "127.0.0.1:$(( BASE + 1 ))" --until-full &
  x=$!
  side g2 b6.pcm --room good --port $(( BASE + 1 )) --peer "127.0.0.1:$BASE" --until-full &
  y=$!
  ended g1 $x
  ended g2 $y
  played g1 1
  played g2 0
  for n in g1 g2; do
    [ "$(field $n played)" -ge 28 ] || fail "$n played too little: $(cat "$W/$n.sum")"
    [ "$(holes $n)" = 0 ] && [ "$(field $n missing_blocks)" = 0 ] ||
      fail "$n had a hole on a good line: $(cat "$W/$n.sum")"
  done
  same g1 g2 g1=a6.pcm g2=b6.pcm
}

slow() {
  bin/a5line $(( BASE + 4 )) 127.0.0.1:$(( BASE + 2 )) rate=900 rate_up=900 delay=25 jitter=10 < /dev/null 2> /dev/null &
  l=$!
  side s1 a6.pcm --room slow --port $(( BASE + 2 )) --until-full &
  x=$!
  side s2 b6.pcm --room slow --port $(( BASE + 3 )) --peer "127.0.0.1:$(( BASE + 4 ))" --until-full &
  y=$!
  ended s1 $x
  ended s2 $y
  kill $l
  played s1 1
  played s2 0
  for n in s1 s2; do
    # on a good line nothing goes below 22 bits of this sound
    grep -Eq '^block_bits:.* (1[0-9]|20):' "$W/$n.sum" || fail "$n: the bits did not go down: $(cat "$W/$n.sum")"
    [ "$(field $n played)" -ge 20 ] || fail "$n played too little: $(cat "$W/$n.sum")"
  done
  same s1 s2 s1=a6.pcm s2=b6.pcm
}

cuts() {
  bin/a5line $(( BASE + 7 )) 127.0.0.1:$(( BASE + 5 )) rate=5000 rate_up=5000 delay=20 jitter=10 loss=3 \
    3:up=0 5:up=1 8:up=0 9:up=1 < /dev/null 2> /dev/null &
  l=$!
  side c1 a12.pcm --room cuts --port $(( BASE + 5 )) --until-full &
  x=$!
  side c2 b12.pcm --room cuts --port $(( BASE + 6 )) --peer "127.0.0.1:$(( BASE + 7 ))" --until-full &
  y=$!
  ended c1 $x
  ended c2 $y
  kill $l
  played c1 1
  played c2 0
  same c1 c2 c1=a12.pcm c2=b12.pcm
}

# quiet noise, as of a room with an open microphone: under 14 bits, so idle, and not all zeros
noise() {
  python3 -c 'import array, os, sys
a = array.array("i", os.urandom(384000 * 60))
sys.stdout.buffer.write(array.array("i", (x >> 18 for x in a)).tobytes())'
}

# on a good line, stopped by hand: no warning, and no claim of more than is known. the first to stop is the one asked
whole() {
  noise > "$W/zero2.pcm"
  side w1 zero2.pcm --room whole --port $(( BASE + 23 )) --peer "127.0.0.1:$(( BASE + 24 ))" &
  x=$!
  side w2 zero2.pcm --room whole --port $(( BASE + 24 )) --peer "127.0.0.1:$(( BASE + 23 ))" &
  y=$!
  sleep 12
  kill -TERM $x
  wait $x
  kill -TERM $y
  wait $y
  grep -q 'all but the last moments' "$W/w1.log" || fail "w1 on a good line: $(tail -6 "$W/w1.log")"
  grep -q 'both stores have everything' "$W/w1.log" && fail "w1 claimed what it cannot know: $(tail -6 "$W/w1.log")"
  grep -q 'NOT COMPLETE' "$W/w1.log" && fail "w1 warned on a good line: $(tail -6 "$W/w1.log")"
}

# the other side dies, and this one plays on: it must not say that the stores are complete
dead() {
  side d1 zero3.pcm --room dead --port $(( BASE + 25 )) --peer "127.0.0.1:$(( BASE + 26 ))" &
  x=$!
  side d2 zero3.pcm --room dead --port $(( BASE + 26 )) --peer "127.0.0.1:$(( BASE + 25 ))" &
  y=$!
  sleep 10
  pkill -KILL -P $y
  wait $y 2> /dev/null
  sleep 10
  kill -TERM $x
  wait $x
  grep -q 'has not confirmed the last' "$W/d1.log" || fail "d1 after its peer died: $(tail -6 "$W/d1.log")"
  grep -q 'stores have' "$W/d1.log" && fail "d1 said all was well after its peer died: $(tail -6 "$W/d1.log")"
}

# stopped on a slow line before filling in was done: each says so, and --finish completes the stores
finish() {
  bin/a5line $(( BASE + 22 )) 127.0.0.1:$(( BASE + 20 )) rate=900 rate_up=900 delay=25 < /dev/null 2> /dev/null &
  l=$!
  : > "$W/empty"
  noise > "$W/zero.pcm"

  side f1 a12.pcm --room fin --port $(( BASE + 20 )) &
  x=$!
  side f2 b12.pcm --room fin --port $(( BASE + 21 )) --peer "127.0.0.1:$(( BASE + 22 ))" &
  y=$!
  sleep 8
  kill -TERM $x
  kill -TERM $y
  wait $x
  wait $y
  kill $l
  for n in f1 f2; do
    grep -q 'NOT COMPLETE' "$W/$n.log" || fail "$n stopped early and did not say so: $(tail -5 "$W/$n.log")"
    grep -q 'to finish, with the other side running' "$W/$n.log" || fail "$n did not say how to finish"
    : > "$W/$n.log"
  done

  # one side finishes while the other goes on sending: it has been at it long enough to be idle, so that what it
  # sends live arrives at 8 bits
  side f2 zero.pcm --room fin --port $(( BASE + 21 )) --peer "127.0.0.1:$(( BASE + 20 ))" &
  y=$!
  sleep 5
  start=$SECONDS
  side f1 empty --room fin --port $(( BASE + 20 )) --finish &
  x=$!
  ended f1 $x
  [ $(( SECONDS - start )) -le 25 ] || fail "f1 took $(( SECONDS - start )) s to finish against an open microphone"
  grep -q 'both stores have everything' "$W/f1.log" || fail "f1 finished without saying so: $(tail -5 "$W/f1.log")"
  kill -TERM $y
  wait $y

  # and both together
  side f1 empty --room fin --port $(( BASE + 20 )) --finish &
  x=$!
  side f2 empty --room fin --port $(( BASE + 21 )) --peer "127.0.0.1:$(( BASE + 20 ))" --finish &
  y=$!
  ended f1 $x
  ended f2 $y
  same f1 f2 f1=a12.pcm f2=b12.pcm f2=zero.pcm
}

killed() {
  side k1 a12.pcm --room kill --port $(( BASE + 8 )) --peer "127.0.0.1:$(( BASE + 9 ))" --until-full &
  x=$!
  side k2 b12.pcm --room kill --port $(( BASE + 9 )) --peer "127.0.0.1:$(( BASE + 8 ))" --until-full &
  sleep 4.5
  # the program itself, not the timeout around it
  pkill -9 -P $! || fail "there was nothing to kill"
  wait $! 2> /dev/null
  sleep 0.5
  side k2 c7.pcm --room kill --port $(( BASE + 9 )) --peer "127.0.0.1:$(( BASE + 8 ))" --until-full &
  y=$!
  ended k1 $x
  ended k2 $y
  same k1 k2 k1=a12.pcm k2=b12.pcm k2=c7.pcm
}

idle() {
  bin/a5line $(( BASE + 12 )) 127.0.0.1:$(( BASE + 10 )) rate=1500 rate_up=1500 delay=20 < /dev/null 2> /dev/null &
  l=$!
  side i1 qa.pcm --room idle --port $(( BASE + 10 )) --until-full -v &
  x=$!
  side i2 qb.pcm --room idle --port $(( BASE + 11 )) --peer "127.0.0.1:$(( BASE + 12 ))" --until-full -v &
  y=$!
  ended i1 $x
  ended i2 $y
  kill $l
  for n in i1 i2; do
    # what had arrived whole when the input ended, and that it was idle
    sed '/the input has ended/q' "$W/$n.log" > "$W/$n.open"
    grep -q ' idle=1 ' "$W/$n.open" || fail "$n did not see that its input was quiet"
    # of the 4200 blocks, all but those still waiting to be played should be whole by then, and filled in at that
    whole=$(grep -o ' whole=[0-9]*' "$W/$n.open" | tail -1 | cut -d= -f2)
    part=$(grep -o ' part=[0-9]*' "$W/$n.open" | tail -1 | cut -d= -f2)
    filled=$(grep -o ' fill_bytes=[0-9]*' "$W/$n.open" | tail -1 | cut -d= -f2)
    [ "${whole:-0}" -ge 2700 ] || fail "$n had only ${whole:-0} whole blocks while the input was open"
    [ "${part:-9999}" -le 900 ] || fail "$n had $part blocks in part while the input was open"
    [ "${filled:-0}" -gt 0 ] || fail "$n filled nothing in while idle"
  done
  same i1 i2 i1=qa.pcm i2=qb.pcm
}

meet() {
  mkdir "$W/web"
  cp cloud/a5meet.php "$W/web/"
  php -S 127.0.0.1:$(( BASE + 13 )) -t "$W/web" > /dev/null 2>&1 &
  p=$!
  sleep 0.5
  url=http://127.0.0.1:$(( BASE + 13 ))/a5meet.php
  side m1 a6.pcm --room meet --meet "$url" --until-full &
  x=$!
  side m2 b6.pcm --room meet --meet "$url" --until-full &
  y=$!
  ended m1 $x
  ended m2 $y
  kill $p
  played m1 1
  played m2 0
  same m1 m2 m1=a6.pcm m2=b6.pcm
}

head -c $(( 384000 * 60 )) /dev/zero > "$W/zero3.pcm"
parts="good slow cuts killed whole dead finish idle"
with="and through the meeting page"
if command -v php > /dev/null; then
  parts="$parts meet"
else
  with="(no php: the meeting page was not tried)"
fi
pids=
for part in $parts; do
  $part > "$W/$part.out" 2> "$W/$part.err" &
  pids="$pids $!"
done
wait $pids
for part in $parts; do
  sed "s/^/$part: /" "$W/$part.out"
  [ -n "$DUPLEX_VERBOSE" ] && sed "s/^/$part: /" "$W/$part.err"
done
[ -e "$W/failed" ] && exit 1
echo "a5tream both: both stores get both masters, on a good, a slow, a cut line, after a kill, stopped and finished, when idle, $with"
