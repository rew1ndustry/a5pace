#!/bin/bash
# a5tream-run.sh NAME [--show | --stop | --finish] [a5tream options]
#
# runs a5tream with the settings saved as ~/.local/etc/a5tream/NAME.conf. it is what "a5tream NAME" starts
# (docs/A5TREAM-LAUNCH.md). options that follow the name go to a5tream and win over the file. --show only prints
# the command line. --stop stops what is running under this name, as ctrl-c would. --finish fills in what an earlier
# run left out of the two stores: no card is touched.
#
# the file is read, never run: it may have come from somebody else.

# the names a settings file may hold
KNOWN="rec play from card_ms buffer most max depth idle store peer port meet stun name cfg before"

# what was read, by name
declare -A SET

# a line to the player
say() {
  echo "a5tream: $*" >&2
}

# a fault that ends the script
die() {
  say "$*"
  exit 2
}

# is NAME one that settings can be saved under
good_name() {
  case $1 in
    send | hear | both | -*)
      return 1
      ;;
  esac

  [[ $1 =~ ^[A-Za-z0-9_-]{1,64}$ ]]
}

# where the settings of NAME are
conf_file() {
  echo "$HOME/.local/etc/a5tream/$1.conf"
}

# a path as written in the file: a leading ~/ is the home folder
full_path() {
  case $1 in
    "~/"*)
      echo "$HOME/${1#??}"
      ;;
    *)
      echo "$1"
      ;;
  esac
}

# only plain sound cards: other alsa device strings can write files and start programs
good_device() {
  [[ $1 =~ ^(default|pulse|pipewire|(plug)?hw:[A-Za-z0-9_=,]+)$ ]]
}

# is VALUE a whole number from LEAST to MOST
within() {
  [[ $1 =~ ^[0-9]{1,7}$ ]] || return 1
  (( 10#$1 >= $2 && 10#$1 <= $3 ))
}

# is VALUE right for NAME, by the limits a5tream itself has. an empty value is the same as no line at all
good_value() {
  local name=$1
  local value=$2

  [ -n "$value" ] || return 0

  case $name in
    rec | play)
      good_device "$value"
      ;;
    from)
      [[ $value =~ ^(left|right|both)$ ]]
      ;;
    card_ms)
      within "$value" 10 10000
      ;;
    buffer | most)
      within "$value" 200 10000
      ;;
    max)
      within "$value" 0 1000000
      ;;
    depth)
      within "$value" 8 32
      ;;
    idle)
      within "$value" 0 32
      ;;
    port)
      within "$value" 0 65535
      ;;
    name | store)
      [[ $value != *[[:space:]]* ]]
      ;;
    before)
      [ "$value" = ur22c-loopback-off ]
      ;;
    *)
      return 0
      ;;
  esac
}

# read a settings file into SET. 0 ok, 1 with a word about the first thing wrong
read_conf() {
  local file=$1
  local line
  local name
  local value

  SET=()

  if [ ! -r "$file" ]; then
    say "cannot read $file"
    return 1
  fi

  while IFS= read -r line || [ -n "$line" ]; do
    line=${line%$'\r'}

    case $line in
      "" | "#"*)
        continue
        ;;
      *=*)
        ;;
      *)
        say "$file: not name=value: $line"
        return 1
        ;;
    esac

    name=${line%%=*}
    value=${line#*=}

    if [[ " $KNOWN " != *" $name "* ]] || [[ $name == *" "* ]]; then
      say "$file: no setting $name"
      return 1
    fi

    if ! good_value "$name" "$value"; then
      say "$file: $name cannot be $value"
      return 1
    fi

    SET[$name]=$value
  done < "$file"

  return 0
}

# a setting, or nothing
get() {
  echo "${SET[$1]:-}"
}

# send, hear or both: by which cards are named
mode_of() {
  if [ -n "$(get rec)" ] && [ -n "$(get play)" ]; then
    echo both
  elif [ -n "$(get rec)" ]; then
    echo send
  elif [ -n "$(get play)" ]; then
    echo hear
  fi
}

# the three command lines, in the arrays REC, TREAM and PLAY. $1: the a5tream program, $2: the name
build() {
  local program=$1
  local name=$2
  local mode
  local us
  local option

  mode=$(mode_of)
  us=$(( $(get card_ms | grep . || echo 500) * 1000 ))

  REC=()
  PLAY=()
  TREAM=("$program" "$mode")

  if [ "$mode" != hear ]; then
    REC=(arecord -D "$(get rec)" -q -t raw -f S32_LE -r 48000 -c 2 "--buffer-time=$us")
  fi

  if [ "$mode" != send ]; then
    PLAY=(aplay -D "$(get play)" -q -t raw -f S32_LE -r 48000 -c 2 "--buffer-time=$us")
    TREAM+=(--card)
  fi

  if [ -n "$(get cfg)" ]; then
    TREAM+=(--config "$(full_path "$(get cfg)")")
  fi

  for option in from buffer most max depth idle peer port meet stun name; do
    if [ -n "$(get $option)" ]; then
      TREAM+=("--$option" "$(get $option)")
    fi
  done

  if [ "$mode" = both ]; then
    option=$(get store)
    TREAM+=(--store "$(full_path "${option:-~/a5tream/$name}")")
  fi
}

# the folder given to --store, if there is one
store_of() {
  local i
  local folder=""

  for (( i = 0; i < ${#TREAM[@]} - 1; i++ )); do
    if [ "${TREAM[i]}" = --store ]; then
      folder=${TREAM[i + 1]}
    fi
  done

  echo "$folder"
}

# make the store's folder and say how long the disk will last
show_space() {
  local folder=$1
  local free

  mkdir -p "$folder" || die "cannot make the store $folder"
  free=$(df -Pk "$folder" | awk 'NR == 2 { print int( $4 / 1048576 ) }')
  say "store $folder: $free GB free, about $(( free * 10 / 28 )) hours both ways"
}

# can the card be had at all. $1: rec or play, $2: the device. nothing is heard from the speakers
try_card() {
  local why

  if [ "$1" = rec ]; then
    why=$(arecord -D "$2" -q -t raw -f S32_LE -r 48000 -c 2 -d 1 2>&1 > /dev/null < /dev/null)
  else
    why=$(aplay -D "$2" -q -t raw -f S32_LE -r 48000 -c 2 /dev/null 2>&1 > /dev/null < /dev/null)
  fi

  if [ $? != 0 ]; then
    say "cannot open $2: $why"
    say "is it plugged in, and does a5pace, Reaper, Audacity or another a5tream have it? a5tream-setup.sh lists the cards"
    return 1
  fi

  return 0
}

# what arecord or aplay said, without the noise of being stopped
their_words() {
  grep -v -E 'Interrupted system call|Aborted by signal' "$1" >&2
}

# the recording end of the pipe, with a word if it ends by itself
record() {
  "${REC[@]}" 2> "$TMP/rec"

  if [ ! -e "$TMP/stop" ]; then
    say "the recording stopped"
    their_words "$TMP/rec"
  fi
}

# the playing end of the pipe, with a word if it ends by itself
playback() {
  "${PLAY[@]}" 2> "$TMP/play"

  if [ $? != 0 ] && [ ! -e "$TMP/stop" ]; then
    say "the playing stopped"
    their_words "$TMP/play"
  fi
}

# a5tream in the middle, its exit status kept. when it ends by itself, or by QUIT, the ends of the pipe end because of
# it, and that is no fault of theirs
middle() {
  "${TREAM[@]}"
  echo $? > "$TMP/status"
  : > "$TMP/stop"
}

# stop the whole pipe. interrupt is what a5tream closes its store on
stop() {
  : > "$TMP/stop"

  if [ -n "$GROUP" ]; then
    kill -INT -- "-$GROUP" 2> /dev/null
  fi
}

# run the pipe, wait for all of it, and give a5tream's exit status
run_pipe() {
  local i

  TMP=$(mktemp -d) || die "no temporary folder"
  trap 'rm -rf "$TMP" "${MARK:-}"' EXIT

  # from here on a stop is never lost: one that comes before the pipe is known is carried out below
  GROUP=""
  trap stop INT TERM HUP

  # job control: the pipe gets a process group of its own, so that it can be stopped as one
  set -m

  case $1 in
    both)
      record | middle | playback &
      ;;
    send)
      record | middle &
      ;;
    hear)
      middle | playback &
      ;;
    finish)
      middle < /dev/null > /dev/null &
      ;;
  esac

  GROUP=$(jobs -p)
  set +m

  if [ -e "$TMP/stop" ]; then
    stop
  fi

  # a signal ends a wait early, so wait until nothing of the pipe is left. a part that was only just starting can miss
  # the interrupt, so it is given again every second
  while kill -0 -- "-$GROUP" 2> /dev/null; do
    if [ -e "$TMP/stop" ]; then
      for (( i = 0; i < 10; i++ )); do
        kill -0 -- "-$GROUP" 2> /dev/null || break 2
        sleep 0.1
      done

      stop
    else
      wait 2> /dev/null
    fi
  done

  return "$(cat "$TMP/status" 2> /dev/null || echo 1)"
}

# where the running ones are noted, one file for each, named NAME.PID. a5tream writes its control port into it
running_dir() {
  echo "$HOME/.local/state/a5tream"
}

# is process PID still this script running NAME
is_running() {
  local words

  words=$(tr '\0' ' ' 2> /dev/null < "/proc/$1/cmdline")
  [[ $words == *"a5tream-run.sh $2 "* ]]
}

# stop what runs under NAME, and wait until it has closed its store
stop_named() {
  local name=$1
  local mark
  local pid
  local found=()
  local i

  for mark in "$(running_dir)/$name".*; do
    pid=${mark##*.}
    [[ $pid =~ ^[0-9]+$ ]] || continue

    if is_running "$pid" "$name"; then
      found+=("$pid")
      kill -TERM "$pid"
    else
      rm -f "$mark"
    fi
  done

  if [ ${#found[@]} = 0 ]; then
    say "nothing is running as $name"
    return 1
  fi

  for pid in "${found[@]}"; do
    for (( i = 0; i < 150; i++ )); do
      is_running "$pid" "$name" || break
      sleep 0.1
    done

    if is_running "$pid" "$name"; then
      say "$name (process $pid) has not stopped yet"
      return 1
    fi

    say "$name stopped (process $pid)"
  done

  return 0
}

# check, build and run
main() {
  local here
  local program
  local name
  local file
  local mode
  local show=0
  local finish=0
  local kept=()
  local arg
  local extra=()

  here=$(dirname "$(readlink -f "$0")")
  program=$here/a5tream
  [ -x "$program" ] || program=$(command -v a5tream)
  [ -n "$program" ] || die "no a5tream: make install"

  name=${1:-}
  good_name "$name" || die "usage: a5tream NAME [--show] [options]; a5tream-setup.sh NAME makes the settings"
  shift

  # before the settings are read, so that a file gone wrong does not stand in the way of stopping
  if [ "${1:-}" = --stop ]; then
    stop_named "$name"
    exit
  fi

  for arg in "$@"; do
    if [ "$arg" = --show ]; then
      show=1
    elif [ "$arg" = --finish ]; then
      finish=1
    else
      extra+=("$arg")
    fi
  done

  file=$(conf_file "$name")
  read_conf "$file" || exit 2
  mode=$(mode_of)
  [ -n "$mode" ] || die "$file names no card: rec= or play="

  build "$program" "$name"
  TREAM+=("${extra[@]}")
  export A5TREAM_NAME=$name

  # finishing takes no card and no sound: only the two stores and the line
  if [ $finish = 1 ]; then
    [ "$mode" = both ] || die "$name only ${mode}s: there is no store to finish"

    for arg in "${TREAM[@]}"; do
      [ "$arg" = --card ] || kept+=("$arg")
    done

    TREAM=("${kept[@]}" --finish)
    mode=finish
  fi

  if [ $show = 1 ]; then
    if [ "$mode" = finish ]; then
      printf '%q ' "${TREAM[@]}"
      echo '< /dev/null > /dev/null'
      exit 0
    fi

    if [ "$mode" != hear ]; then
      printf '%q ' "${REC[@]}"
      printf '| '
    fi

    printf '%q ' "${TREAM[@]}"

    if [ "$mode" != send ]; then
      printf '| '
      printf '%q ' "${PLAY[@]}"
    fi

    echo
    exit 0
  fi

  # without a trap, bash forgets a signal that comes while it waits for a command which then ends well
  trap 'exit 130' INT TERM HUP

  if [ "$mode" != finish ] && [ "$(get before)" = ur22c-loopback-off ]; then
    PATH=$PATH:$here ur22c loopback off > /dev/null 2>&1 || say "could not switch the UR22C's loopback off"
  fi

  if [ "$mode" != hear ] && [ "$mode" != finish ]; then
    try_card rec "$(get rec)" || exit 1
  fi

  if [ "$mode" != send ] && [ "$mode" != finish ]; then
    try_card play "$(get play)" || exit 1
  fi

  if [ "$mode" = both ] || [ "$mode" = finish ]; then
    show_space "$(store_of)"
  fi

  say "$name: $mode. ctrl-c, or a5tream $name --stop, stops"
  MARK=$(running_dir)/$name.$$
  mkdir -p "$(running_dir)"
  : > "$MARK"

  # every named link has a control port, and its number goes into the note, where a5control NAME finds it
  if [[ " ${extra[*]} " != *" --ctl "* ]]; then
    TREAM+=(--ctl 1)
  fi

  TREAM+=(--ctl-file "$MARK")
  run_pipe "$mode"
}

# run, unless another script only wants the functions
if [ "${BASH_SOURCE[0]}" = "$0" ]; then
  main "$@"
fi
