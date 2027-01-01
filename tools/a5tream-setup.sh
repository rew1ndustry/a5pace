#!/bin/bash
# a5tream-setup.sh NAME
#
# asks about the sound cards and the other side, tries the cards, and saves the answers as
# ~/.local/etc/a5tream/NAME.conf, so that "a5tream NAME" runs with them (docs/A5TREAM-LAUNCH.md).
# run it again to change them: return keeps what is there. it plays nothing.

# the reading and checking of settings files is the run script's
. "$(dirname "$(readlink -f "$0")")/a5tream-run.sh"

# ask a question with a default. the answer goes to ANSWER. "none" empties it
ask() {
  local question=$1
  local default=$2

  if ! read -r -p "$question [${default:-none}]: " ANSWER; then
    echo >&2
    die "no answer: nothing saved"
  fi

  [ -n "$ANSWER" ] || ANSWER=$default
  [ "$ANSWER" != none ] || ANSWER=""
}

# the cards that can do it, one per line: id, device number, long name. $1: arecord or aplay
cards() {
  LC_ALL=C "$1" -l 2> /dev/null |
    sed -n -E 's/^card [0-9]+: ([^ ]+) \[([^]]*)\], device ([0-9]+):.*/\1 \3 \2/p'
}

# the name to save for a card: by name, as numbers move about. without conversion if the card allows it
device_for() {
  local way=$1
  local id=$2
  local number=$3
  local name="CARD=$id"

  [ "$number" = 0 ] || name="$name,DEV=$number"

  if try_card "$way" "hw:$name" 2> /dev/null; then
    echo "hw:$name"
  else
    echo "plughw:$name"
  fi
}

# choose a card from a list, or type a device, or none. $1: rec or play, $2: what is there now
choose_card() {
  local way=$1
  local now=$2
  local tool=arecord
  local word="record from"
  local list=()
  local id
  local number
  local long
  local chosen
  local i

  if [ "$way" = play ]; then
    tool=aplay
    word="play to"
  fi

  echo
  echo "Cards to $word:"
  i=0

  while read -r id number long; do
    i=$(( i + 1 ))
    list+=("$id $number")
    echo "  $i  $long ($id, device $number)"
  done < <(cards $tool)

  echo "Give a number, a device such as plughw:CARD=Device, or none."

  while true; do
    ask "Card to $word" "$now"

    if [[ $ANSWER =~ ^[0-9]+$ ]] && [ "$ANSWER" -ge 1 ] && [ "$ANSWER" -le ${#list[@]} ]; then
      read -r id number <<< "${list[ANSWER - 1]}"
      ANSWER=$(device_for "$way" "$id" "$number")
    fi

    if [ -z "$ANSWER" ]; then
      return
    fi

    if ! good_device "$ANSWER"; then
      echo "That is not a sound card."
    elif try_card "$way" "$ANSWER"; then
      echo "$ANSWER opens well."
      return
    else
      chosen=$ANSWER
      ask "Keep it all the same (y/n)" n

      if [ "$ANSWER" = y ]; then
        ANSWER=$chosen
        return
      fi
    fi
  done
}

# sound on stdin: the peak of each second and side. the last line is "LEFT RIGHT", the greatest sample of each
peaks() {
  od -A n -t d4 -w8 -v |
    awk '
      # a sample without its sign
      function size( x ) {
        return x < 0 ? -x : x
      }

      # in dB under full, for reading only
      function db( x ) {
        return x ? sprintf( "%4d dB", 20 * log( x / 2147483648 ) / log( 10 ) ) : "silence"
      }

      {
        l = size( $1 )
        r = size( $2 )

        if( l > left ) left = l
        if( r > right ) right = r
        if( l > all_left ) all_left = l
        if( r > all_right ) all_right = r
      }

      NR % 48000 == 0 {
        print "  left " db( left ) "   right " db( right ) > "/dev/stderr"
        left = 0
        right = 0
      }

      END {
        printf "%.0f %.0f\n", all_left, all_right
      }
    '
}

# record for some seconds and give the greatest sample of each side. $1: device, $2: seconds
listen() {
  arecord -D "$1" -q -t raw -f S32_LE -r 48000 -c 2 -d "$2" < /dev/null | peaks
}

# how many bits a signed sample of this size needs
bits_of() {
  local x=$1
  local bits=1

  while [ "$x" -gt 0 ]; do
    x=$(( x >> 1 ))
    bits=$(( bits + 1 ))
  done

  echo $bits
}

# which side the sound is on, and how loud the card is when nobody plays
measure() {
  local device=$1
  local left
  local right
  local side=both
  local quiet

  echo
  echo "Now speak or play into the input for 5 seconds."
  ask "Press return to begin, or type none to skip" yes

  if [ -n "$ANSWER" ]; then
    read -r left right <<< "$(listen "$device" 5)"

    # one side far under the other (4 bits, some 24 dB) is a side with nothing on it
    if [ "${left:-0}" -gt $(( ${right:-0} * 16 )) ]; then
      side=left
    elif [ "${right:-0}" -gt $(( ${left:-0} * 16 )) ]; then
      side=right
    fi

    [ -n "${SET[from]:-}" ] && side=${SET[from]}
  else
    side=${SET[from]:-both}
  fi

  SET[from]=$side
  ask_for from "Which side of the input is sent (left, right, both)"

  echo
  echo "Now be quiet for 3 seconds, so that the hiss of the card can be measured."
  ask "Press return to begin, or type none to skip" yes

  if [ -n "$ANSWER" ]; then
    read -r left right <<< "$(listen "$device" 3)"
    [ "${SET[from]}" = right ] && left=$right
    [ "${SET[from]}" = both ] && [ "${right:-0}" -gt "${left:-0}" ] && left=$right
    quiet=$(( $(bits_of "${left:-0}") + 1 ))

    # pure silence says nothing about a card, and a loud room is not hiss
    if [ "${left:-0}" -gt 0 ] && [ $quiet -le 26 ]; then
      SET[idle]=$quiet
    fi
  fi

  ask_for idle "The input is idle under how many bits (0: never)" 20
}

# write the settings, for this user's eyes only
save() {
  local file=$1
  local name

  mkdir -p "$(dirname "$file")" || die "cannot make $(dirname "$file")"

  (
    umask 077

    {
      echo "# made by a5tream-setup.sh. the names: docs/A5TREAM-LAUNCH.md"

      for name in $KNOWN; do
        if [ -n "${SET[$name]:-}" ]; then
          echo "$name=${SET[$name]}"
        fi
      done
    } > "$file.new"
  ) || die "cannot write $file"

  mv "$file.new" "$file"
}

# ask for one setting and keep it only if it is right
ask_for() {
  local name=$1
  local question=$2
  local default=${3:-}

  while true; do
    ask "$question" "${SET[$name]:-$default}"

    if good_value "$name" "$ANSWER"; then
      SET[$name]=$ANSWER
      return
    fi

    echo "That will not do."
  done
}

# all the questions
setup() {
  local name=${1:-}
  local file

  # a name with a space comes as two words, and the first alone must not be taken for it
  [ $# = 1 ] && good_name "$name" ||
    die "usage: a5tream-setup.sh NAME (one word: letters, digits, - and _; not send, hear or both)"

  # without somebody to ask there is nothing to do. the tests answer through a pipe
  [ -t 0 ] || [ "${A5TREAM_ASK:-}" = pipe ] || die "a5tream-setup.sh needs a terminal"

  file=$(conf_file "$name")
  SET=()

  if [ -e "$file" ]; then
    read_conf "$file" || die "put $file right or move it away"
    echo "Changing $file. Return keeps what is there."
  fi

  choose_card rec "${SET[rec]:-}"
  SET[rec]=$ANSWER
  choose_card play "${SET[play]:-}"
  SET[play]=$ANSWER
  [ -n "${SET[rec]}" ] || [ -n "${SET[play]}" ] || die "no card at all: nothing saved"

  if [ -n "${SET[rec]}" ]; then
    measure "${SET[rec]}"
  fi

  if [[ "${SET[rec]} ${SET[play]}" == *CARD=UR22C* || "${SET[rec]} ${SET[play]}" == *hw:UR22C* ]]; then
    SET[before]=ur22c-loopback-off
  fi

  if [ -n "${SET[rec]}" ] && [ -n "${SET[play]}" ]; then
    echo
    echo "If the microphone can hear the speakers, both sides will howl. Headphones prevent it."
  fi

  echo
  echo "The other side. With a meeting page in a5tream.cfg, leave peer and port at none."
  ask_for peer "Other side's address, HOST:PORT"
  ask_for port "Our UDP port"
  ask_for max "Never send faster than, in kbit/s (none: no limit)"
  ask_for cfg "File with room= and key= (none: ~/.local/etc/a5tream.cfg)"

  if [ -n "${SET[rec]}" ] && [ -n "${SET[play]}" ]; then
    ask_for store "Folder for the store (1.4 GB an hour each way)" "~/a5tream/$name"
  fi

  save "$file"

  echo
  echo "Saved $file:"
  sed 's/^/  /' "$file"

  if [ -z "${SET[cfg]:-}" ] && [ ! -e "$HOME/.local/etc/a5tream.cfg" ]; then
    echo
    echo "There is no ~/.local/etc/a5tream.cfg yet. It needs room= and key=, the same on both sides (docs/A5TREAM.md)."
  fi

  echo
  echo "Run it with: a5tream $name"
}

setup "$@"
