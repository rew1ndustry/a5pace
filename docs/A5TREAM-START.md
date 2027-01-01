# a5tream on a new machine

From nothing to hearing someone, on Linux. Written for Debian 13; other systems need the same packages, with libFLAC 1.4 or later.

## Build it

```
sudo apt install git build-essential pkg-config libflac-dev alsa-utils python3
git clone https://github.com/rew1ndustry/a5pace.git
cd a5pace
make a5tream
make check-a5tream
```

The check takes about a minute and a half. It uses no sound card and no internet: it sends sound to itself over good and bad lines, and compares every sample.

The program is `bin/a5tream`, and runs from there. To put it in `~/.local/bin`:

```
make install-a5tream PREFIX=$HOME/.local
```

## Settings

The person who invites you gives you a small settings file with the room, the password and the meeting page. It is private, so it is not on GitHub. Save it as `~/.local/etc/a5tream.cfg`, and make it yours alone:

```
mkdir -p ~/.local/etc
chmod 600 ~/.local/etc/a5tream.cfg
```

It looks like this:

```
room=music
key=the password
meet=http://your.host/path/a5meet.php
stun=stun.example.org:3478
```

Nothing has to be opened in your router or firewall.

## First: does the line work

This plays nothing. It listens for 30 seconds while the other side sends, and shows how the line does:

```
bin/a5tream hear -v --seconds 30 > /dev/null
```

`sender ... at ...` means that the two of you are connected. After that, `bits` says how much detail comes through (32 is all of it), and `gaps` how many ticks of 1/5 s were lost.

## Listen

```
bin/a5tream hear --card | aplay -D plughw:0,0 -q -t raw -f S32_LE -r 48000 -c 2 --buffer-time=500000
```

`plughw:0,0` is the first sound card. `aplay -l` lists yours. Leave out `-D plughw:0,0` to use the desktop's sound.

## Play to the others

```
arecord -D plughw:0,0 -q -t raw -f S32_LE -r 48000 -c 2 --buffer-time=500000 | bin/a5tream send -v
```

It sends whatever the card records: choose line in or mic with `alsamixer`.

## Both ways at once

To hear each other at the same time, both of you run this one command instead, with headphones on:

```
arecord -D plughw:0,0 -q -t raw -f S32_LE -r 48000 -c 2 --buffer-time=500000 | bin/a5tream both --store ~/a5store --card -v | aplay -D plughw:0,0 -q -t raw -f S32_LE -r 48000 -c 2 --buffer-time=500000
```

Everything you both play is kept in `~/a5store`, and what the line could not carry in time follows when there is room. It takes about 2.8 GB of disk an hour. More is in `A5TREAM.md`, under "Both ways at once, and kept".

To choose the cards by answering questions and save all this under a name, run `bin/a5tream-setup.sh NAME`, and then `bin/a5tream NAME`. See `A5TREAM-LAUNCH.md`.

The sound is a second or more behind, on purpose: that is what keeps it whole. It is for listening, not for playing in time together.

## If it does not work

- **Nothing after `UDP port`:** the other side is not sending, or the room or password differs, even by a space.
- **Many gaps, or few bits:** add `--buffer 3000`. Send the last line it prints to the other side: it has all the figures.
- **`no libFLAC 1.4 or later`** from make: install `pkg-config` and `libflac-dev`. On older systems, get the source from https://github.com/xiph/flac and cmake, and use `make a5tream FLACDIR=/path/to/flac`.
