#!/bin/bash
# a5tream end to end on this machine: every sample that comes out is checked against the one that went in (tools/streamcheck.c).
# the parts run side by side, about 25 s in all:
#   clean    one sender, two listeners, a good line: everything arrives, at all 32 bits in the end
#   bad      a line that loses packets, turns slow, and is cut (tools/a5line.c): the count stays exact, the bits go down, the sound
#            comes back in its right place
#   hard     a slow line with jitter, loss and short cuts, as by satellite: the buffer and the throttle ride over all of it
#   meet     through the meeting page (needs php): the sender is killed and another started, and a stranger with the wrong password
#            hears nothing
cd "$(dirname "$0")/.." || exit 1
W=$(mktemp -d)
trap 'kill $(jobs -p) 2> /dev/null; wait 2> /dev/null; rm -rf "$W"' EXIT

echo "the right one" > "$W/key"
echo "the wrong one" > "$W/wrong"
chmod 600 "$W/key" "$W/wrong"
bin/streamcheck make 40 > "$W/in.pcm"
BASE=$(( 20000 + RANDOM % 20000 ))

fail() {
  echo "NOT SO: $*"
  touch "$W/failed"
}

# send ROOM KEY options...
send() {
  room=$1
  key=$2
  shift 2
  exec bin/a5tream send --config /dev/null --room "$room" --key-file "$W/$key" "$@" < "$W/in.pcm" 2>> "$W/send.$room.log"
}

# hear NAME ROOM KEY SECONDS options...
hear() {
  name=$1
  room=$2
  key=$3
  secs=$4
  shift 4
  bin/a5tream hear --config /dev/null --room "$room" --key-file "$W/$key" --seconds "$secs" --map "$W/$name.map" "$@" \
    > "$W/$name.pcm" 2> "$W/$name.log"
}

# proof NAME SECONDS: the exact count, and every sample right. the summary goes to NAME.sum
proof() {
  size=$(stat -c %s "$W/$1.pcm")
  [ "$size" = $(( $2 * 48000 * 8 )) ] || fail "$1: $size bytes for $2 s"
  bin/streamcheck check "$W/$1.pcm" "$W/$1.map" > "$W/$1.sum" || fail "$1: $(cat "$W/$1.sum")"
  grep -q ' bad=0 ' "$W/$1.log" || fail "$1: a tick was damaged: $(tail -1 "$W/$1.log")"
}

# field NAME FIELD
field() {
  grep -o "\b$2=[0-9]*" "$W/$1.sum" | cut -d= -f2
}

clean() {
  send clean key --port "$BASE" &
  s=$!
  hear c1 clean key 15 --peer "127.0.0.1:$BASE" &
  a=$!
  hear c2 clean key 14 --peer "127.0.0.1:$BASE"
  wait $a
  kill $s
  proof c1 15
  proof c2 14
  for n in c1 c2; do
    [ "$(field $n silent)" -le 10 ] || fail "$n: $(cat "$W/$n.sum")"
    [ "$(field $n longest_silence)" = 0 ] || fail "$n had a hole on a good line: $(cat "$W/$n.sum")"
    [ "$(field $n full)" -ge 20 ] || fail "$n did not get to 32 bits: $(cat "$W/$n.sum")"
  done
}

bad() {
  send bad key --port $(( BASE + 1 )) &
  s=$!
  bin/a5line $(( BASE + 2 )) 127.0.0.1:$(( BASE + 1 )) rate=6000 delay=15 jitter=5 loss=1 7:rate=500 15:up=0 18:up=1 18:rate=6000 \
    < /dev/null 2> /dev/null &
  l=$!
  hear b bad key 24 --most 1000 --peer 127.0.0.1:$(( BASE + 2 ))
  kill $s $l
  proof b 24
  [ "$(field b moves)" = 0 ] || fail "the sound moved: $(cat "$W/b.sum")"
  [ "$(field b played)" -ge 70 ] || fail "too much silence: $(cat "$W/b.sum")"
  [ "$(field b longest_silence)" -ge 14 ] || fail "a cut of 3 s was not noticed: $(cat "$W/b.sum")"
  grep -Eq ' (9|1[0-8]):' "$W/b.sum" || fail "the bits did not go down: $(cat "$W/b.sum")"
  tail -5 "$W/b.map" | grep -qv play && fail "it did not come back: $(tail -5 "$W/b.map")"
}

hard() {
  send hard key --port $(( BASE + 4 )) &
  s=$!
  bin/a5line $(( BASE + 5 )) 127.0.0.1:$(( BASE + 4 )) rate=1000 delay=40 jitter=30 loss=2 queue=500 8:up=0 8.4:up=1 12:rate=600 \
    16:up=0 16.4:up=1 < /dev/null 2> /dev/null &
  l=$!
  hear h hard key 24 --peer 127.0.0.1:$(( BASE + 5 ))
  kill $s $l
  proof h 24
  gaps=$(tail -1 "$W/h.log" | grep -o 'gaps=[0-9]*' | cut -d= -f2)
  [ "$gaps" -le 5 ] || fail "$gaps ticks lost on a hard line: $(cat "$W/h.sum")"
}

# one side of the source on both sides of the listener
sides() {
  send sides key --port $(( BASE + 6 )) --from left &
  s=$!
  hear l sides key 6 --peer "127.0.0.1:$(( BASE + 6 ))"
  kill $s
  python3 - "$W/l.pcm" "$W/l.map" "$W/in.pcm" << 'P' || fail "--from left is wrong"
import array, sys
got, src = open(sys.argv[1], 'rb'), open(sys.argv[3], 'rb')
seen = 0
for line in open(sys.argv[2]):
    k, what, tick = line.split()
    a = array.array('I', got.read(76800))
    if what != 'play':
        continue
    seen += 1
    src.seek(int(tick) * 76800)
    b = array.array('I', src.read(76800))
    low = 0
    for v in a:
        low |= v
    keep = 0xffffffff & ~((low & -low) - 1) if low else 0
    if a[0::2] != a[1::2] or list(a[0::2]) != [v & keep for v in b[0::2]]:
        sys.exit(1)
sys.exit(seen < 15)
P
}

meet() {
  mkdir "$W/web"
  cp cloud/a5meet.php "$W/web/"
  php -S 127.0.0.1:$(( BASE + 3 )) -t "$W/web" > /dev/null 2>&1 &
  p=$!
  sleep 0.5
  url=http://127.0.0.1:$(( BASE + 3 ))/a5meet.php
  send meet key --meet "$url" &
  s=$!
  hear m meet key 24 --meet "$url" &
  h=$!
  hear x meet wrong 20 --meet "$url" &
  x=$!
  sleep 10
  kill -9 $s
  send meet key --meet "$url" &
  s=$!
  wait $h $x
  kill $s
  wait $s
  proof m 24
  proof x 20
  [ "$(field x played)" = 0 ] || fail "a stranger heard something"
  [ "$(grep -c 'a5tream: sender' "$W/m.log")" = 2 ] || fail "the second sender was not found: $(cat "$W/m.log")"
  tail -5 "$W/m.map" | grep -qv play && fail "no sound from the second sender: $(cat "$W/m.log")"
  ls "$W"/web/a5meet_state/*/* 2> /dev/null | grep -q . && [ "$(ls "$W"/web/a5meet_state/*/* | wc -l)" -gt 1 ] &&
    fail "those who left are still in the room"
  kill $p
}

clean &
one=$!
bad &
two=$!
hard &
three=$!
sides &
four=$!
if command -v php > /dev/null; then
  meet &
  wait $!
  with="and through the meeting page"
else
  with="(no php: the meeting page was not tried)"
fi
wait $one $two $three $four
[ -e "$W/failed" ] && exit 1
echo "a5tream: exact counts, right samples, on a good line, a bad one, a hard one, $with"
