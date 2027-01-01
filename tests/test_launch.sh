#!/bin/bash
# a5tream NAME, a5tream-run.sh and a5tream-setup.sh, with a make-believe arecord and aplay: no card is touched
cd "$(dirname "$0")/.." || exit 1
W=$(mktemp -d)
trap 'kill $(jobs -p) 2> /dev/null; wait 2> /dev/null; rm -rf "$W"' EXIT

ROOT=$PWD
BASE=$(( 20000 + RANDOM % 9000 ))
mkdir -p "$W/bin" "$W/home/.local/etc/a5tream"

# records silence at the speed of a card, ends when nobody reads it, and fails for a card called Gone. with FAKE_DEAF it misses the first interrupt
cat > "$W/bin/arecord" << 'F'
#!/bin/bash
[ "$1" = -l ] && { echo "card 0: Fake [Fake card], device 0: x [x]"; exit 0; }
case "$*" in *Gone*) echo "no such card" >&2; exit 1 ;; esac
seconds=0
while [ $# -gt 0 ]; do [ "$1" = -d ] && seconds=$2; shift; done
[ "$seconds" != 0 ] && exec head -c $(( seconds * 384000 )) /dev/zero
[ -n "${FAKE_DEAF:-}" ] && trap 'trap - INT' INT
while true; do
  head -c 76800 /dev/zero || [ -n "${FAKE_DEAF:-}" ] || exit 1
  sleep 0.2
done
F

# swallows what it is given, and fails for a card called Gone
cat > "$W/bin/aplay" << 'F'
#!/bin/bash
[ "$1" = -l ] && { echo "card 0: Fake [Fake card], device 0: x [x]"; exit 0; }
case "$*" in *Gone*) echo "no such card" >&2; exit 1 ;; esac
[ "${!#}" = /dev/null ] && exit 0
exec cat > /dev/null
F

chmod +x "$W/bin/arecord" "$W/bin/aplay"
export PATH=$W/bin:$PATH
export HOME=$W/home
ETC=$HOME/.local/etc
printf 'room=test\nkey=the right one\n' > "$ETC/a5tream.cfg"
chmod 600 "$ETC/a5tream.cfg"

# say what did not hold
fail() {
  echo "NOT SO: $*"
  touch "$W/failed"
}

# conf NAME LINES...: write the settings of NAME
conf() {
  name=$1
  shift
  printf '%s\n' "$@" > "$ETC/a5tream/$name.conf"
}

# refused NAME WORDS: a5tream NAME ends with an error that holds WORDS
refused() {
  if out=$(timeout 10 "$ROOT/bin/a5tream" "$1" --show 2>&1); then
    fail "$1 was not refused: $out"
  fi

  [[ $out == *"$2"* ]] || fail "$1: expected '$2', got: $out"
}

# the command line that comes of a file, and options that follow the name
conf full "# a comment" "rec=hw:CARD=Fake" "play=plughw:CARD=Fake,DEV=1" from=left card_ms=200 max=900 "store=~/sx" \
  peer=h:1 port=2
shown=$("$ROOT/bin/a5tream" full --show --max 5)

for want in "arecord -D hw:CARD=Fake" "--buffer-time=200000" "a5tream both --card --from left --max 900" \
            "--peer h:1 --port 2" "--store $HOME/sx --max 5" "aplay -D plughw:CARD=Fake\\,DEV=1"; do
  [[ $shown == *"$want"* ]] || fail "--show lacks '$want': $shown"
done

conf out "rec=hw:CARD=Fake"
[[ $("$ROOT/bin/a5tream" out --show) == *"a5tream send"* ]] || fail "only rec= should send"
conf in "play=default"
[[ $("$ROOT/bin/a5tream" in --show) == *"a5tream hear --card"* ]] || fail "only play= should hear"

# files that must not be believed
conf bad1 "rec=file:'|touch $W/run'"
refused bad1 "cannot be"
conf bad2 "rec=hw:0" 'x=$(touch '"$W"'/run)'
refused bad2 "no setting"
conf bad3 "rec=hw:0" 'max=$(touch '"$W"'/run)'
refused bad3 "cannot be"
conf bad4 "before=rm -rf x" "rec=hw:0"
refused bad4 "cannot be"
conf bad5 "from=left"
refused bad5 "names no card"

# no spaces in names
for line in "name=my link" "store=$W/s x"; do
  conf spaced "rec=hw:0" "$line"
  refused spaced "cannot be"
done

if A5TREAM_ASK=pipe timeout 10 bin/a5tream-setup.sh my link < /dev/null > "$W/spaced.log" 2>&1; then
  fail "setup took a name with a space"
fi

grep -q 'one word' "$W/spaced.log" || fail "setup of a spaced name: $(cat "$W/spaced.log")"
[ ! -e "$ETC/a5tream/my.conf" ] || fail "setup saved half a name"

# numbers a5tream would not take are refused before anything starts
for line in idle=33 depth=4 buffer=100 most=20000 port=70000 card_ms=0; do
  conf range "rec=hw:0" "$line"
  refused range "cannot be"
done
[ -e "$W/run" ] && fail "something in a settings file was run"
refused nosuch "a5tream send [options]"

# a missing card is said plainly, and nothing starts
conf gone "rec=hw:CARD=Gone" "port=$BASE"

if out=$(timeout 10 bin/a5tream gone 2>&1); then
  fail "a missing card was not refused"
fi

[[ $out == *"cannot open hw:CARD=Gone"* ]] || fail "a missing card: $out"

# two sides by name, then stopped: both close their stores and leave nothing behind
conf left "rec=hw:CARD=Fake" "play=hw:CARD=Fake" "store=$W/sl" "port=$BASE" "peer=127.0.0.1:$(( BASE + 1 ))"
conf right "rec=hw:CARD=Fake" "play=hw:CARD=Fake" "store=$W/sr" "port=$(( BASE + 1 ))" "peer=127.0.0.1:$BASE"

# job control, so that the background scripts do not start with interrupt ignored
set -m
bin/a5tream left -v > "$W/left.log" 2>&1 &
L=$!
bin/a5tream right -v > "$W/right.log" 2>&1 &
R=$!
set +m

sleep 5
kill -INT $L
kill -TERM $R

for side in "left $L" "right $R"; do
  set -- $side

  for i in $(seq 100); do
    kill -0 $2 2> /dev/null || break
    sleep 0.1
  done

  if kill -0 $2 2> /dev/null; then
    fail "$1 did not stop"
    kill -KILL $2
  else
    wait $2 || fail "$1 ended with an error: $(tail -5 "$W/$1.log")"
  fi
done

grep -q 'recording stopped' "$W/left.log" && fail "a stop by hand was told as a fault"
[ -n "$(ls "$W/sl" 2> /dev/null)" ] || fail "the store of left is empty"
sleep 0.5
pgrep -f "$W" > /dev/null && fail "processes were left: $(pgrep -af "$W")"

# --stop ends what runs under a name, and only that
set -m
bin/a5tream left > "$W/stop.log" 2>&1 &
L=$!
bin/a5tream right > /dev/null 2>&1 &
R=$!
set +m
sleep 2
out=$(timeout 30 bin/a5tream left --stop 2>&1) || fail "--stop failed: $out"
[[ $out == *"left stopped"* ]] || fail "--stop said: $out"
kill -0 $L 2> /dev/null && fail "--stop left it running"
wait $L || fail "the stopped one ended with an error: $(tail -5 "$W/stop.log")"
kill -0 $R 2> /dev/null || fail "--stop took the other one too"
bin/a5tream right --stop > /dev/null 2>&1
wait $R

if out=$(bin/a5tream left --stop 2>&1); then
  fail "--stop of nothing went well: $out"
fi

[[ $out == *"nothing is running"* ]] || fail "--stop of nothing: $out"
[ -z "$(ls "$HOME/.local/state/a5tream")" ] || fail "notes of running ones were left"

# a5control by name: every command, and a folder of that name that is no running space does not stand in the way
mkdir -p "$W/here/left"
set -m
bin/a5tream left > "$W/ctl.log" 2>&1 &
L=$!
bin/a5tream right > /dev/null 2>&1 &
R=$!
set +m
sleep 4
out=$(cd "$W/here" && "$ROOT/bin/a5control" left STATUS) || fail "a5control left STATUS: $out"
[[ $out == *"in: "*connected=1*"out: "*"store: "* ]] || fail "a5control left STATUS said: $out"
[ "$(bin/a5control left | wc -l)" = 3 ] || fail "a5control left alone is not STATUS"
[[ $(bin/a5control left HELP) == *MAX*DEPTH*IDLE*QUIT* ]] || fail "a5control left HELP: $(bin/a5control left HELP)"

for line in "MAX 500" "DEPTH 24" "IDLE 0"; do
  bin/a5control left $line || fail "a5control left $line"
done

sleep 1
[[ $(bin/a5control left) =~ kbit=([0-9]+) ]] && [ "${BASH_REMATCH[1]}" -le 500 ] || fail "MAX 500 did nothing: $(bin/a5control left)"
out=$(bin/a5control left DEPTH 99) && fail "DEPTH 99 was taken"
[[ $out == ERR* ]] || fail "DEPTH 99: $out"
bin/a5control left QUIT || fail "a5control left QUIT"
wait $L || fail "QUIT ended with an error: $(tail -5 "$W/ctl.log")"
bin/a5control left STATUS 2> /dev/null && fail "a5control of a link that has ended went well"
echo "$(( BASE + 7 )) 1" > "$HOME/.local/state/a5tream/right.1"
bin/a5control right STATUS > /dev/null || fail "the note of a killed one stood in the way"
rm "$HOME/.local/state/a5tream/right.1"
bin/a5control right QUIT || fail "a5control right QUIT"
wait $R

# the make-believe aplay keeps no time, so the length of the gaps means nothing here.
# on a terminal one line says how it goes, over and over in the same place. -q and -v do without it, and so does a log
( timeout 15 bin/a5tream right -q > "$W/quiet.log" 2>&1 ) &
R=$!
timeout 20 script -qec "timeout -s INT 6 bin/a5tream left" "$W/tty" > /dev/null 2>&1 < /dev/null
timeout 20 script -qec "timeout -s INT 3 bin/a5tream left -q" "$W/ttyq" > /dev/null 2>&1 < /dev/null
bin/a5tream right --stop > /dev/null 2>&1
wait $R
[ "$(grep -o $'\r0:00:0[0-9]  in silent  send' "$W/tty" | wc -l)" -ge 3 ] || fail "no line on a terminal: $(cat -v "$W/tty" | tail -5)"
grep -q 'hear 32 bit silent  gaps [0-9]' "$W/tty" || fail "the line lacks what is heard: $(cat -v "$W/tty" | tail -5)"
grep -q '0:00:0[0-9]  in' "$W/ttyq" "$W/quiet.log" && fail "-q did not keep the line away"
grep -q 'in: ticks' "$W/ttyq" && fail "-q did not keep the figures away"

# --finish takes no card, and two of them complete the stores and end by themselves
shown=$(bin/a5tream left --finish --show)
[[ $shown == *"--finish"*"< /dev/null > /dev/null"* ]] || fail "--finish --show: $shown"
[[ $shown == *arecord* || $shown == *--card* ]] && fail "--finish wants a card: $shown"
refused_finish=$(timeout 10 bin/a5tream out --finish 2>&1) && fail "a link that only sends was finished"
[[ $refused_finish == *"no store to finish"* ]] || fail "--finish of a sender: $refused_finish"

conf goneboth "rec=hw:CARD=Gone" "play=hw:CARD=Gone" "store=$W/sr" "port=$(( BASE + 1 ))" "peer=127.0.0.1:$BASE"
set -m
timeout 40 bin/a5tream left --finish > "$W/fin1.log" 2>&1 &
L=$!
timeout 40 bin/a5tream goneboth --finish > "$W/fin2.log" 2>&1 &
R=$!
set +m
wait $L || fail "--finish did not end well: $(tail -5 "$W/fin1.log")"
wait $R || fail "--finish with no card there did not end well: $(tail -5 "$W/fin2.log")"
grep -q 'both stores have everything up to when this began' "$W/fin1.log" || fail "--finish did not say it was done: $(tail -5 "$W/fin1.log")"

# setup: the answers of one run, and return to keep them in the next
export A5TREAM_ASK=pipe
printf '%s\n' 1 1 none left none 18 h:5 7 800 none "$W/st" |
  timeout 60 bin/a5tream-setup.sh made > "$W/setup.log" 2>&1 || fail "setup failed: $(cat "$W/setup.log")"

want=$'rec=hw:CARD=Fake\nplay=hw:CARD=Fake\nfrom=left\nmax=800\nidle=18\nstore='"$W"$'/st\npeer=h:5\nport=7'
got=$(grep -v '^#' "$ETC/a5tream/made.conf")
[ "$(sort <<< "$got")" = "$(sort <<< "$want")" ] || fail "setup wrote: $got"

printf '%s\n' "" "" none "" none "" "" "" "" "" "" |
  timeout 60 bin/a5tream-setup.sh made > "$W/setup2.log" 2>&1 || fail "setup again failed: $(cat "$W/setup2.log")"
[ "$(grep -v '^#' "$ETC/a5tream/made.conf")" = "$got" ] || fail "return did not keep the settings"

# a card that cannot be opened now may be kept, and wrong answers are asked again
printf '%s\n' hw:CARD=Gone y none none sideways right none lots 19 none none none none |
  timeout 60 bin/a5tream-setup.sh kept > "$W/setup3.log" 2>&1 || fail "setup of a busy card failed: $(cat "$W/setup3.log")"

for want in rec=hw:CARD=Gone from=right idle=19; do
  grep -qx "$want" "$ETC/a5tream/kept.conf" || fail "setup did not save $want: $(cat "$ETC/a5tream/kept.conf")"
done

# stopped at any moment of the start, nothing is left running
for wait in 0.02 0.05 0.08 0.11 0.14 0.17 0.2 0.25 0.3; do
  set -m
  bin/a5tream left > /dev/null 2>&1 &
  L=$!
  set +m
  sleep $wait
  kill -INT $L
  wait $L
done

sleep 1
pgrep -f "$W" > /dev/null && fail "an early stop left something: $(pgrep -af "$W")"

# a part of the pipe that missed the interrupt gets another
set -m
FAKE_DEAF=1 bin/a5tream left > /dev/null 2>&1 &
L=$!
set +m
sleep 2
kill -INT $L

for i in $(seq 80); do
  kill -0 $L 2> /dev/null || break
  sleep 0.1
done

if kill -0 $L 2> /dev/null; then
  fail "a part that missed the interrupt was waited for"
  pkill -KILL -f "$W"
  kill -KILL $L
fi

wait $L

if timeout 10 bin/a5tream-setup.sh made < /dev/null > /dev/null 2>&1; then
  fail "setup went on with no answers"
fi

[ ! -e "$W/failed" ] || exit 1
echo "a5tream NAME, run and setup hold"
