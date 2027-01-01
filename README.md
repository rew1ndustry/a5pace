# a5pace and a5tream

Two programs for playing music, in one repository because they share a core:

- **a5pace** is a looper. It measures the delay of your sound card and takes it out, so a take lands in the loop to about a sample of where you played it. Every take is kept, lossless and unchanged, and every action is logged, so you can go back to any earlier state.
- **a5tream** is live sound over the network, from one machine to others, or both ways at once. Every sample keeps its place. When the line is slow, low bits are left out first, and with `both` they follow later, until each side has a complete recording of both.

They run on Linux. a5pace has been used with a Steinberg UR22C, and has a simulated card for trying it without one.

| you are | read |
|---|---|
| a musician or a producer | [docs/GUIDE.md](docs/GUIDE.md) |
| a programmer | [docs/PROGRAMMERS.md](docs/PROGRAMMERS.md) |
| here only for live sound | [docs/A5TREAM-START.md](docs/A5TREAM-START.md): it builds alone, with few packages |

## Latency and quality, in short

- **In the loop** the round trip of the card is long (0.63 s on the UR22C) and does not matter to the timing, because it is measured and taken out. You hear yourself through the card's own monitoring.
- **Over the network** the sound is one to two seconds behind, on purpose. a5tream is for listening and for playing in turn, not for playing in time together.
- **Nothing is hidden.** Lost samples, gaps and missing bits are counted and shown.

The figures, and how they were measured, are in [docs/SOUND.md](docs/SOUND.md).

## Parts

(Names: the project is `rew1ndustry/a5pace`; every tool is `a5` + its name, and a name that starts with s lets the `5` be that S. See docs/NAMING.md.)

- `a5pace` the runner: a pipe (raw s32 stereo 48 kHz on stdin/stdout) or a simulated card, and a control port
- `a5hell` a terminal shell that fills the window: a map of the loop (an iteration a row, coloured by level), meters, a cursor to mix takes, and a few keys (live/safe, undo, history, export, automix, profile; guide docs/A5HELL-GUIDE.md, how it works docs/SHELL.md)
- `a5peaks` works out the level of takes that have none yet (older takes, or after a5recover)
- `a5control` one command to a running space or a running a5tream link (also how a program, or Claude, drives a session without a sound card): docs/CONTROL.md
- `a5create` makes a space (seconds, bars, or an audio file); `a5click` makes metronome tracks and `a5import` brings in an audio file as a track, for a space that is closed or running (docs/CREATE.md)
- `a5recover` after a run that died: finds the takes it left behind and puts them back (docs/RECOVER.md)
- `a5rebuild` the last resort: checks `session.db` and makes its derived tables and the loop file again from the store (docs/REBUILD.md)
- `a5export` takes the audio out as flac: every take, the takes in the loop, or the loop itself (docs/EXPORT.md)
- `tickbench` (in `tools/`, `make bin/tickbench`) times the parts of a tick on this machine
- `a5cal` (in `tools/`) prepares a gate profile for a named setup, outside any session (docs/CALIBRATION.md)
- `a5sdl` (`make bin/a5sdl`, needs SDL2) the portable audio edge for any card SDL opens; see docs/GUI.md
- `a5tream` live sound over the network, one way or both ways with a store: docs/A5TREAM.md. `a5tream-setup.sh NAME` saves a link, and `a5tream NAME` runs it: docs/A5TREAM-LAUNCH.md
- `a5card` (in `tools/`) aspace on an ALSA card: the loopback for the sync, dropout reporting
- `a5doctor` (in `tools/`) gathers what is needed to find out what is wrong on a machine, into one file to send
- a session is a directory: `session.db` (SQLite: the log and the facts), `takes.<artist>/` (the takes: a header, then the codec's bytes, FLAC by default; docs/STORE-DESIGN.md), `cache/` (the loop)

## Build

Needs a C compiler, make, cmake (for libFLAC), curl and unzip.

```
git clone https://github.com/rew1ndustry/a5pace.git aspace && cd aspace
third_party/fetch.sh             # the SQLite amalgamation (or install libsqlite3-dev)
make FLACDIR=/path/to/flac       # a libFLAC source tree; it is built into build/flac (or FLACDIR= with libflac-dev)
make test
```

## Try it with no sound card

```
bin/a5pace new /tmp/demo demo 8
bin/a5pace run -S 7001 /tmp/demo &      # a simulated card, 7001 frames of round trip
bin/a5control /tmp/demo SIM BURST 2 0.1    # a tone burst in
bin/a5control /tmp/demo TAKES
bin/a5hell /tmp/demo                    # the map, meters and keys: docs/A5HELL-GUIDE.md
```

## Read next

- Using it: [GUIDE](docs/GUIDE.md), [A5HELL-GUIDE](docs/A5HELL-GUIDE.md), [A5WEB](docs/A5WEB.md), [A5TREAM](docs/A5TREAM.md), [A5TREAM-LAUNCH](docs/A5TREAM-LAUNCH.md), [CREATE](docs/CREATE.md), [EXPORT](docs/EXPORT.md), [CALIBRATION](docs/CALIBRATION.md).
- When something went wrong: [RECOVER](docs/RECOVER.md), [REBUILD](docs/REBUILD.md).
- Working on it: [PROGRAMMERS](docs/PROGRAMMERS.md), [INDEX](docs/INDEX.md) (every file), [DESIGN-NOTES](docs/DESIGN-NOTES.md), [TODO](docs/TODO.md).

MIT licence. The idea and the method are by James Knight; the implementation was written with Claude (Anthropic).
