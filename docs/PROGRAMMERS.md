# For programmers

How the repository is put together, what can be built on without changing it, and the rules a change has to keep. `INDEX.md` lists every file.

## One repository, two programs

- **a5pace** is the looper: a core without devices or clocks, a store, and shells around them.
- **a5tream** is live sound over the network.

They run as separate programs, joined by a pipe if at all. They live in one repository because they share a core:

| file | what both use it for |
|---|---|
| `include/a5tick.h` | the tick: 9600 frames |
| `codec.h`, `codec_flac.c`, `codec_raw.c` | sound to bytes and back |
| `aspchip.h/.c` | crc32 |
| `sha256.c` | sums, and a5tream's key |
| `plat.h` | byte order and large files |
| `ctlsrv.h/.c` | the control port |

A change to one of these is a change to both, and one `make test` proves both. a5tream still builds alone, without the database:

```
make a5tream
make check-a5tream
make install-a5tream PREFIX=$HOME/.local
```

**a5muse** is the name of the experiment with several players in one loop. Its design is in `A5TREAM-PLAN.md`. None of it is built.

## Building

For everything: a C compiler, make, libFLAC 1.4 or later, and sqlite (`third_party/fetch.sh`, or the system's). README has the commands.

- `make` builds all but `a5sdl`, which needs SDL2: `make bin/a5sdl`.
- `make lib` builds `build/libaspace.a`.
- `make CODEC=raw` builds without compression, to keep FLAC out of a test. Takes made by one codec are not read by the other.

Built and run on Linux only, on x86-64 and armv7. `PORTABILITY.md` lists what another system needs.

## Interfaces to build on

### The pipe

Sound everywhere is raw: signed 32 bit little endian, two channels interleaved, 48000 frames a second, no header. `a5pace run` and `a5tream` take it on stdin and give it on stdout. Anything that can read and write a pipe can be a sound card for them. `EDGE.md` has the rules for that, and the first is that input and output share one clock.

### The control port

Both programs serve lines of text over TCP, on 127.0.0.1 only. You send a line, and get any number of lines back, the last being `OK` or `ERR` and a reason.

- a5pace always has one. Its port is in the file `DIR/ctl`, and its commands are in `SHELL.md`. `WATCH` turns a connection into a stream of events.
- a5tream has one when started with `--ctl PORT`. With `--ctl 1` it takes any free port and prints which. The commands are `STATUS` and `QUIT`, for `send` also `MAX` and `DEPTH`, and for `both` also `MAX`, `DEPTH` and `IDLE`.

`STATUS` of `both` gives three lines of `name=value`, beginning with `in:`, `out:` and `store:`. Read them by name, as more may be added. `SOUND.md` says what they mean.

```
printf 'STATUS\n' | nc -q 1 127.0.0.1 47310
```

There is no password on a control port: any program on the machine can use it.

### The settings of a link

`~/.local/etc/a5tream/NAME.conf` is lines of `name=value`, listed in `A5TREAM-LAUNCH.md`. Write the file yourself and `a5tream NAME` runs it. `a5tream NAME --show` prints the command line and starts nothing.

### The library

`include/aspace.h` is the one header for a program that holds the looper itself. You open a store and a loop, call `asp_core_tick` once for every 9600 frames, and close. `examples/embed.c` is the smallest complete one. A tick reads and writes files, so call it from a worker thread and never from an audio callback.

a5tream has no library. Its parts can be linked one by one: the table below says which have no sockets.

### a5tream's store

Each run is two files, and `include/a5keep.h` has the format. The sound can be read without our code:

- `RUN.s32` is the samples. A block that never came reads as silence.
- `RUN.map` is a head of 64 bytes, then 8 bytes for each block of 160 frames: the level plus one, and a crc32, both unsigned 32 bit little endian. Level 0 is complete, and 1 to 31 is how many low bits are missing. A first number of 0 means the block never came.
- **Clear the low bits that the level says are missing** before you use a block. The crc is of the block after that.

This counts the complete blocks of a run:

```python
import struct
import sys

rows = open(sys.argv[1], "rb").read()[64:]
levels = [level for level, crc in struct.iter_unpack("<II", rows)]
print(levels.count(1), "of", len(levels), "blocks are complete")
```

Only a5tream may write to a store, and only one program at a time. It may be read while it is being written.

## How a5tream is divided

The parts that decide have no sockets and no clock. Time is an argument, so a test can play any line.

| part | decides | sockets or clock |
|---|---|---|
| `a5chunk` | a tick to bytes (`send`, `hear`) | none |
| `a5pack` | blocks to one packet, and low bits sent later (`both`) | none |
| `a5rate` | how fast to send | none |
| `a5say` | what goes in the next packet, with how many bits | none |
| `a5jit`, `a5ear` | the listener's buffer, for `hear` and `both` | none |
| `a5seal` | secrets | none |
| `a5fill` | what is missing, and answering the other side | none; threads that read the disk |
| `a5keep` | the store | a clock only for flushing |
| `a5meet`, `a5net` | finding the other side, packets on the wire | sockets |
| `a5tream.c`, `a5both.c` | threads, clock, and what goes first | both |

The packets are described at the top of `a5tream.c`, `a5both.c` and `a5fill.h`. There is no promise yet that two versions understand each other: use the same one at both ends.

## Where the latency is set

| what | value | where |
|---|---|---|
| a tick | 200 ms | `ASP_TICK`, `a5tick.h` |
| a block (`both`) | 3.3 ms | `A5K_BLOCK`, `a5keep.h` |
| listener's buffer, and its limit | 1000, 5000 ms | `--buffer`, `--most` |
| the most either may be | 10 s | `MOST_BUFFER`, `a5ear.c` and `a5jit.c` |
| how much the buffer grows by | 2 ticks | `GROW`, the same files |
| time a tick should be early (`send`) | 200 ms | `MARGIN_MS`, `a5tream.c` |
| the same for a block (`both`) | half of `rtt`, plus `held`, plus 40 ms | `pace()`, `a5both.c` |
| reports to the sender (`both`) | every 50 ms | `REPORT_MS`, `a5both.c` |
| card buffers | 500 ms | `card_ms`; `A5CARD_BUFFER_MS` for a5pace |

The tick is the floor for a5tream as it stands: sound goes in and comes out a tick at a time, so a shorter `--buffer` cannot bring the delay near zero. `both` already sends blocks of 3.3 ms, but fills and plays whole ticks. Going lower means changing that, and not the packets.

## Where quality is decided

- **How many bits:** `a5rate_depth` for `send`, `a5say_next` for `both`. The mask counts from the peak of the tick in `a5chunk_shift`, and from the peak of up to the first 8 blocks of a packet in `a5pack_shift`. Down happens at once, up as the line allows.
- **When the line counts as full:** packets held up for more than 100 ms, or 10% lost beyond what the line usually loses. The constants are at the top of `a5rate.c`.
- **Gain in the loop:** `asp_place_shifts` is the one place where gain and pan become shifts.
- **The output:** `asp_mix_out` in `a5tick.c` brings a 64 bit sum down to 32, with a fade when the shift changes.

## Rules a change has to keep

- **The count of samples is exact.** One tick out for every tick in, whatever happens. What is missing is silence of the same length. Nothing is resampled or stretched.
- **Live sound never waits** for the disk, the database, or the network.
- **Nothing in the audio path is decided by a clock** in a5pace. Time is only reported.
- **Gain and pan are shifts.** No floating point and no multiplying in anything that changes a sample, outside the output fade. `tests/test_pure.sh` checks that the tick has no floating point.
- **The loop only adds.** A change adds the new and takes away the old, and the loop is never rebuilt while running. See `DESIGN-NOTES.md` before touching `aspcore.c`.
- **Loss is reported,** never hidden.
- **Files and packets are little endian,** written a field at a time with `asp_st32` and `asp_st64`, never by copying a struct.
- **A take is never changed** after it is closed.

## Testing

```
timeout 500 make test
make check-san
make check-a5tream
```

- `make test` runs everything, several at once, and takes about a minute. `JOBS=2 make test` is easier on the machine. `make check-san` runs the unit tests again with checks for bad memory use. Run it after changing C in the library or in a5tream's parts.
- `test_golden` holds the checksums of a fixed performance. If they change, the sound has changed.
- **No sound card is needed.** `a5pace run -S 7001 DIR` simulates one, with a round trip of 7001 frames.
- **A bad line in a box:** `bin/a5line` delays, drops and limits packets. `bin/streamcheck` makes sound in which every sample can be checked. `A5TREAM.md` shows both, and `tests/test_duplex.sh` puts them together.
- `a5tream-echo.sh` keeps an echo running to test against. See `A5TREAM-LAUNCH.md`.

If you change a figure in `SOUND.md`, measure it, and say there how.

## Style

- Plain C99, with a short comment above each function and a blank line between blocks. Lay new files out with `tools/layout.sh FILE`, which also proves that the compiled code is the same.
- Shell scripts have one command to a line.
- Every tool's name begins with `a5`: see `NAMING.md`.
- Markdown: `tools/mdlayout.py --check FILE`.

## Security, as it stands

- a5tream seals every packet with ChaCha20-Poly1305, with a key made from the room and the password. The code is our own, and no outside expert has reviewed it.
- The meeting page sees internet addresses, and not the sound or the room's name.
- The store on the disk is not encrypted.
