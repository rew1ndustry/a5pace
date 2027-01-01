# a5tream: live sound over the network

`a5tream` sends live sound from one machine to one or several others, straight across the network. A small web page helps the two sides find each other; the sound never passes through it.

What the listener gets is exact. For every second, 48000 samples come out, whatever the network does. A tick (1/5 s) that did not arrive in time is silence of exactly its length, so the sound after it is still in its right place.

It is made for listening, not for playing in time together: the sound is one to two seconds behind. The figures for delay and quality are in `SOUND.md`.

To get started on a new machine, see `A5TREAM-START.md`. To save a link under a name and start it with `a5tream NAME`, see `A5TREAM-LAUNCH.md`.

## Setting up

Both machines need the same room and password. Put them in `~/.local/etc/a5tream.cfg`, and make it yours alone (`chmod 600`):

```
room=music
key=a long password
meet=http://your.host/path/a5meet.php
```

Leave out `meet` if there is no meeting page.

## Sending and hearing

Sound is 32 bit little endian stereo at 48 kHz, the same as a5pace gives and takes.

```
a5tream send < sound.pcm
arecord -q -t raw -f S32_LE -r 48000 -c 2 | a5tream send
```

`a5live` does that second one for a UR22C, with the left input on both sides. `A5LIVE_DEV` and `A5LIVE_FROM` choose another card or side. In general, `--from left` or `--from right` sends one side of the source to both.

On the other machine:

```
a5tream hear --card | aplay -q -t raw -f S32_LE -r 48000 -c 2 --buffer-time=500000
a5tream hear --seconds 60 > sound.pcm
```

- `--card` lets the sound card set the pace. Use it only when a card is at the end of the pipe: a program that reads as fast as it can would be given endless silence.
- Without `--card`, the machine's clock sets the pace.
- Up to 16 listeners can hear one sender. Each has its own speed, so a slow line does not hold up the others.
- One sender to a room. A listener stays with the first it finds, and looks for another when that one is gone.

## Without the meeting page

Each side names the other, and both use a fixed port:

```
a5tream send --port 47001 --peer LAPTOP:47002 < sound.pcm
a5tream hear --port 47002 --peer DESKTOP:47001 --card | aplay -q -t raw -f S32_LE -r 48000 -c 2
```

Because both sides call out, this also works through an ordinary firewall.

## The throttle

The sender measures each line, and sends as many bits as fit. Bits are counted down from the tick's own peak, so quiet playing keeps its detail.

- Packets held up by more than 100 ms, or one in ten lost: it sends less at once, a little under what got through.
- All well: it tries a little more, and adds one bit a tick.
- When not even 8 bits can be there in time, a tick is left out, and is silence at the listener.
- A line that is cut for a moment says nothing about its speed: the sender holds everything back until the listener is heard again, and goes on as fast as before.
- Loss that stays when less is sent is a poor radio, not a full line: the sender keeps its speed and sends the lost pieces again.

To try it by hand with a link that was started by name, use `a5control NAME COMMAND`. `CONTROL.md` has all commands and figures. The main ones:

- `STATUS` shows each listener: kbit/s, bits, how long packets are held up, loss.
- `MAX 500` allows no more than 500 kbit/s to each listener. `MAX 0` takes the limit away.
- `DEPTH 24` never sends more than the top 24 bits. `DEPTH 32` sends all.
- `QUIT` stops.

On a terminal, one line says how it goes and is written over every half second. `-v` shows all figures every second instead, and `-q` shows neither. Both the line and `STATUS` warn when the input clips.

## How it corrects itself

- **A lost piece** is asked for again, as long as there is time before it is due.
- **A line that is cut** gives silence. The listener looks for the sender again, and when it is back the sound is in its right place.
- **A sender that is started again** is found and heard as a new stream.
- **A line that has become slower** than the buffer: after 8 late ticks the listener adds whole ticks of silence, so that later ones come in time.
- **A buffer that is too short** grows by itself, by 2 ticks at a time, up to `--most` (5000 ms). It waits only where there would have been silence anyway, so nothing is lost, but the sound is then heard later than before. It does not shrink until a new stream begins. With `--most` the same as `--buffer` it never grows, and the sound always keeps its place.
- **Two clocks that differ:** sound cards are never exactly alike, so after some hours the buffer runs empty or full. The listener then puts in or leaves out whole ticks. It never stretches the sound. The count of such moves is `shifts` in the figures.

## Both ways at once, and kept

`a5tream both` sends and hears in one program, between two machines. Each side also keeps everything, its own sound and the other's, in a folder called the store. What the line could not carry in time follows later, until both stores hold both sides' sound at all 32 bits, bit for bit.

On one machine:

```
arecord -q -t raw -f S32_LE -r 48000 -c 2 --buffer-time=500000 | a5tream both --store ~/a5store --card | aplay -q -t raw -f S32_LE -r 48000 -c 2 --buffer-time=500000
```

The other machine runs the same line, with the same room and password. The folder can also be named in the settings file, as `store=`. Wear headphones, so that you do not send back what you hear.

- A room has two machines, no more.
- Without `--card` the machine's clock sets the pace, and the input can be a file: `a5tream both --store DIR --until-full < mine.pcm > theirs.pcm`.
- `--until-full` stops by itself when both inputs have ended and both stores have everything. After the input ends, this can take a while on a slow line, and what comes out meanwhile is silence.
- A link stopped before both stores have everything says `NOT COMPLETE`, and what is lacking.
- `--finish` fills that in later: the same command with `--finish`, without `--card`, with `< /dev/null > /dev/null`. It stops by itself, even while the other side is still sending.
- Without `--until-full` it runs until it is stopped, with Ctrl-C or `QUIT` on the control port.
- When your own input has been quiet for 3 s, live sound drops to the fewest bits, and most of the line goes to filling in. `--idle BITS` sets what counts as quiet (default 20, about -72 dB), and `--idle 0` never does this.
- The other options of sending and hearing work here too: `--max`, `--depth`, `--buffer`, `--most`, `--ctl`, `-v`.

The sound you hear is what arrived in time, so it can have fewer bits than the original, and gaps. The store is what gets completed afterwards.

### Room on the disk

The store takes 1.4 GB an hour for each direction, so 2.8 GB an hour on each machine. Nothing is ever removed from it by `a5tream`.

### What is in the store

A run is one start of one program. Each run is two files, in a folder named for the player:

- `RUN.s32`: the sound, in the same form as the input. What never arrived is silence.
- `RUN.map`: for every block of 3.3 ms, how many low bits are still missing, and a check sum.

The file `me` holds your own player name. This shows it:

```
od -An -tx1 ~/a5store/me | tr -d ' \n'
```

The folder with that name holds your own runs, and the other folder the other side's. A `.s32` file can be played as it is:

```
aplay -t raw -f S32_LE -r 48000 -c 2 RUN.s32
```

Only one program at a time can use a store.

### If it stops, or the power fails

The store survives both. About the last second of sound can be lost. Start the same command again with the same folder: it begins a new run, and the two sides go on filling in what they still lack of the old ones. What the other side had heard of your last second, and you no longer have, stays as it arrived there.

A run can be 31 hours at most. After that the sound is still sent, but not stored.

## The figures of a listener

```
frames=2160000 ticks=225 played=219 gaps=0 holds=5 waits=1 bad=0 skips=0 shifts=0 late=0 ahead=5 buffer=5 bits=32 rtt=5
```

- `ticks` is always the sum of `played`, `gaps`, `holds` and `waits`.
- `waits` is silence with no stream, `gaps` silence for a tick that did not come, `holds` silence put in to fill the buffer.
- `bad` is how many of the played ticks were damaged and became silence. It should be 0.
- `skips` is ticks left out, to catch up.

`--map FILE` writes the same for every tick.

## The meeting page

`cloud/a5meet.php` runs on any web host with PHP 7 or later. It needs no database, and leaves nothing running. It keeps a small file for each program for 60 seconds, in a folder `a5meet_state` beside it.

- A listener asks it every 3 seconds until it has found a sender, and then not at all. A sender asks every 3 to 5 seconds.
- What it stores is sealed with a key made from the password. The page cannot read it, and does not learn the name of the room.
- It does see the internet addresses of the programs, and it tells each its own.

Home routers: the page tells a program its public address, and the program guesses that the router keeps its port number. Many do not, and satellite and mobile providers share one address among many customers. `--stun HOST:PORT` (or `stun=` in the settings file) asks a STUN server for the real port, and is worth having on any line over the internet. That server learns your address. If both sides are behind strict routers, no direct way exists: forward a UDP port on one of them and use `--port`.

Two machines in one house find each other directly, and their sound does not leave the house. To test the way over the internet from there, give both sides `--far`: local addresses are then refused. It needs `stun`, and a router or provider that lets sound turn round and come back in.

## For developers

- The parts that decide have no sockets and no clock: `a5chunk` codes a tick, `a5rate` is the throttle, `a5jit` the listener's buffer, `a5seal` the secrets. `tests/test_stream.c` drives them.
- `a5meet` finds the others, and `a5tream.c` holds the packets, threads and clocks. The packets are described at its top.
- A network needs a clock and a5pace must not have one, so this is a program of its own, and never holds a5pace up.
- Everything is sealed with ChaCha20-Poly1305 (RFC 8439). The code is our own, checked against OpenSSL's results. No outside expert has reviewed it.
- IPv4 only.

`bin/a5line` is a bad line in a box. It passes packets on as slowly and as badly as it is told, and can change with time:

```
bin/a5line 47102 127.0.0.1:47101 rate=8000 delay=15 jitter=5 10:loss=2 20:rate=400 30:up=0 34:up=1
```

`bin/streamcheck` makes a sound in which every sample can be worked out from its place, and proves what came out:

```
bin/streamcheck make 60 > in.pcm
bin/streamcheck check out.pcm out.map
```

`a5line` limits the way back to the client with `rate=`, and the way from it with `rate_up=`. `streamcheck check` also reads the maps that `both` writes, where each block of a tick has a mask of its own.

`tests/test_tream.sh` puts these together for `send` and `hear`, and `tests/test_duplex.sh` for `both`. How `both` works is in `A5TREAM-DUPLEX.md`, and the store in `include/a5keep.h`.

## Not yet

- With `send` and `hear`, the missing low bits are not sent later, and nothing is kept at the far end. `both` does this, between two machines only.
- a5pace and a5tream are joined by a pipe only. Takes do not go into another player's loop yet.
