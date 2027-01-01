# a5tream by name

Set up a link once, save it under a name, and start it with that name:

```
a5tream-setup.sh ur22c
a5tream ur22c
```

Ctrl-C stops it and closes the store, and so does `a5tream ur22c --stop` from another terminal. Linux only, as it uses `arecord` and `aplay`.

## Before the first time

Both sides need the same room and password in `~/.local/etc/a5tream.cfg` (see `A5TREAM.md`).

## Setting up

`a5tream-setup.sh NAME` lists the sound cards, tries the one you choose, shows the level while you speak, measures the hiss, and asks how to reach the other side. It plays nothing. Run it again with the same name to change something: return keeps what is there.

Give `none` as one of the two cards to only send, or only hear.

## Names

A name is one word: letters, digits, `-` and `_`, at most 64, and not `send`, `hear` or `both`. Spaces are not allowed, in it or in the `name=` and `store=` settings.

The name picks four things, on the machine where it is typed:

- The settings file, `~/.local/etc/a5tream/NAME.conf`.
- The store, `~/a5tream/NAME`, unless `store=` or `--store` names another folder. Every run under the name adds to it.
- The note that `a5tream NAME --stop` looks for.
- The control port: `a5control NAME STATUS` shows how the link does, and other commands change it while it runs (`CONTROL.md`).

It is **not** what the two ends meet by. That is `room=` and `key=`, from `a5tream.cfg` or the file that `cfg=` names. The other side may use any name of its own, and the same name on two machines may lead to different rooms.

Two settings files must not share a store while both run: a store takes one program at a time.

## Running

```
a5tream ur22c
a5tream ur22c -v
a5tream ur22c --max 1000
a5tream ur22c --show
```

On a terminal, one line shows how it goes. `-v` gives all figures every second instead, and `-q` neither. `GUIDE.md` explains the line.

Options after the name go to `a5tream` and win over the saved ones. `--show` prints the command line and runs nothing.

If a card is missing, or another program has it, that is said and nothing starts. The card is not taken from anybody.

## Stopping

Ctrl-C in the terminal where it runs is safe: it stops the whole pipe and closes the store.

From anywhere else on the same machine, for the same user:

```
a5tream ur22c --stop
```

It stops what was started under that name, waits until it has ended, and says so. It does not see a `send`, `hear` or `both` started without a name. An echo kept up by `a5tream-echo.sh` starts again after it: stop that script instead.

## When the stores are not complete

Sound goes at fewer bits when the line is slow, and in the first seconds of every link. The missing bits follow while the link runs. Stopped before they have, `a5tream` says so:

```
a5tream: NOT COMPLETE: of the other side's sound, 7.0 s are here at fewer bits and 0.0 s are missing
a5tream: NOT COMPLETE: the other side has not said that it has all of this side's sound
a5tream: to finish, with the other side running: a5tream ur22c --finish
```

To fill in what is left:

```
a5tream ur22c --finish
```

It opens no sound card, sends no sound and plays none. It stops by itself when both stores have everything, and says so. The other side must be running with the same store, either with `--finish` too or as an ordinary link. It fetches what the other side had when they met. What that side plays afterwards belongs to its own link.

- The warning is on the terminal where the link ran, also when `--stop` ended it.
- After `kill -9` or a power cut there is no warning. `--finish` finds the gaps all the same.
- The report claims only what the other side has confirmed. After an ordinary stop the last second or two were still on their way: it says so calmly, without `NOT COMPLETE`. More than 3 s, as when the other side has died, is `NOT COMPLETE`.
- If the other side has since started with a new store, its older sound cannot be had any more, and `--finish` says how much.
- An echo kept by `a5tream-echo.sh` throws its store away after five minutes alone, or when its `a5tream` restarts. Finish before that.
- Both sides need this version. An older one never says that it has all of yours, so you are always warned.

## The settings file

It is `~/.local/etc/a5tream/NAME.conf`: one `name=value` to a line, and lines that begin with `#` are comments. It is read, never run. A name that is not in the table stops the run. A line with no value is the same as no line.

| name | value |
|---|---|
| `rec` | card to record from: `hw:...`, `plughw:...`, `default`, `pulse` or `pipewire` |
| `play` | card to play to, the same forms |
| `from` | `left`, `right` or `both`: which side of the input is sent |
| `card_ms` | buffer of `arecord` and `aplay`, in ms (500) |
| `peer` | the other side, `HOST:PORT` |
| `port` | our UDP port |
| `meet` | meeting page, if not the one in `a5tream.cfg` |
| `stun` | STUN server |
| `name` | what the other side sees |
| `max` | never send faster than this, kbit/s |
| `buffer` | how far behind to listen, ms |
| `most` | the buffer may grow to this, ms |
| `depth` | never send more than this many bits |
| `idle` | input under so many bits counts as idle |
| `store` | folder for both sides' sound (`~/a5tream/NAME`) |
| `cfg` | another file with `room=` and `key=` |
| `before` | `ur22c-loopback-off`, the only choice |

With both `rec` and `play` it runs `a5tream both`, with only `rec` it runs `send`, and with only `play` it runs `hear`. The store is used by `both` only, and takes 1.4 GB an hour in each direction.

A settings file holds no password, so it can be mailed. Read one that you are sent before using it: it says where your sound goes.

## An echo to test against

`a5tream-echo.sh NAME` keeps a link running in which the other side hears itself. It needs Linux's virtual loopback card (`snd-aloop`), and a `NAME.conf` that plays into one end of it and records from the other:

```
rec=hw:Loopback,1,6
play=hw:Loopback,0,6
name=echo
```

To leave it running:

```
screen -dmS a5echo a5tream-echo.sh echo
```

- The other side runs `a5tream both` or a named link, in the same room. One at a time: a second echo needs its own room (`cfg=`) and its own pair of ends (the last number, 0 to 7).
- When nobody has been there for 5 minutes it starts again with an empty store, so nobody is sent old silence or another person's sound. What was said is thrown away then.
- It stops when the disk has less than 20 GB left.
- `a5tream hear` alone hears nothing from it, as it only answers `both`.

## Without these scripts

The scripts only build this line, and nothing else depends on them:

```
arecord -D plughw:CARD=Device -q -t raw -f S32_LE -r 48000 -c 2 --buffer-time=500000 | a5tream both --card --store DIR --peer HOST:PORT --port 47001 | aplay -D plughw:CARD=Device -q -t raw -f S32_LE -r 48000 -c 2 --buffer-time=500000
```

## What has been tried

- `tests/test_launch.sh`, with a make-believe `arecord` and `aplay`.
- Two named links to each other on one machine, through Linux's virtual loopback card (`snd-aloop`), stopped with Ctrl-C.
- Setup and the busy-card message on the same virtual card, and opening a mainboard codec for playing.
- Setup with a USB headset with a mono microphone, and then `a5tream headset` on that machine with a second machine at the other end: 20 s of test sound went there, through the headset and back, with no gap.

Not tried: a UR22C, and a card started by name at both ends at once.

## For developers

`a5tream NAME` (in `src/a5tream.c`) runs `a5tream-run.sh`, found beside the program, when `NAME.conf` exists. `a5tream-setup.sh` takes its reading and checking of settings from the run script. The pipe runs in a process group of its own, so that one signal reaches all of it; `a5tream` closes the store on interrupt.
