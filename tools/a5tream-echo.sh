#!/bin/bash
# a5tream-echo.sh NAME
#
# an echo to test against: whoever comes into the room hears themselves. it keeps "a5tream NAME" running, where
# NAME.conf plays into one end of the loopback card and records from the other (docs/A5TREAM-LAUNCH.md).
#
# both sides of a5tream keep a store and fill in each other's older sound. so that nobody is sent hours of old
# silence, or what somebody else said, the echo starts again with an empty store when nobody has been there for a
# while. its own store is thrown away each time.

NAME=${1:-}
ALONE=${A5ECHO_ALONE:-300}      # start afresh after so many seconds with nobody there
LEAST=${A5ECHO_LEAST:-20}       # stop when the disk has less than so many GB
LOOK=10                         # seconds between looks

HERE=$(dirname "$(readlink -f "$0")")
WORK=""
JOB=""

# a line for the log
say() {
  echo "$(date '+%F %T') $NAME: $*"
}

# the GB free where the store is
free_gb() {
  df -Pk "$WORK" | awk 'NR == 2 { print int( $4 / 1048576 ) }'
}

# ask the running a5tream how it is. nothing if it does not answer
status() {
  local line

  exec 3<> "/dev/tcp/127.0.0.1/$PORT" || return 1
  echo STATUS >&3

  while IFS= read -r -t 2 line <&3; do
    echo "$line"

    case $line in
      *store:*)
        break
        ;;
    esac
  done

  exec 3>&-
}

# stop the a5tream that we started, and throw its store away
finish() {
  if [ -n "$JOB" ]; then
    kill -TERM "$JOB" 2> /dev/null
    wait "$JOB" 2> /dev/null
    JOB=""
  fi

  if [ -n "$WORK" ]; then
    rm -rf "$WORK"
    WORK=""
  fi
}

# one a5tream, until it ends or nobody has been there for a while
one_run() {
  local seen=$SECONDS
  local with=0
  local now

  WORK=$(mktemp -d "$HOME/a5tream/echo-$NAME.XXXXXX") || exit 1
  PORT=$(( 20000 + RANDOM % 9000 ))

  "$HERE/a5tream-run.sh" "$NAME" --store "$WORK" --ctl "$PORT" &
  JOB=$!

  while kill -0 "$JOB" 2> /dev/null; do
    sleep "$LOOK"
    now=$(status 2> /dev/null)

    if [[ $now == *connected=1* ]]; then
      [ $with = 1 ] || say "somebody is here"
      with=1
      seen=$SECONDS
      say "$(grep -o -E '(played|gaps|missing|bits|rtt|kbit)=[0-9]+' <<< "$now" | tr '\n' ' ')"
    elif [ $with = 1 ]; then
      say "nobody is here now"
      with=0
    fi

    if [ "$(free_gb)" -lt "$LEAST" ]; then
      say "the disk has less than $LEAST GB: stopping"
      exit 1
    fi

    if (( SECONDS - seen >= ALONE )); then
      break
    fi
  done
}

[[ $NAME =~ ^[A-Za-z0-9_-]{1,64}$ ]] || { echo "usage: a5tream-echo.sh NAME" >&2; exit 2; }

mkdir -p "$HOME/a5tream" || exit 1
trap finish EXIT
trap 'exit 0' INT TERM HUP

while true; do
  one_run
  finish
  sleep 2
done
