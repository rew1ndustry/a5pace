# aspace (version 5)

A looper with **measured zero latency**, built so that several people can play into the same loop over a network. It measures the round trip of your sound card (a coded tone out, read back), lines every take up to the sample, keeps every take as an immutable file (FLAC by default) and every action as an event in a log, so any earlier state of a session can be rebuilt or returned to.

Status: working, running on Linux/ALSA (a Steinberg UR22C), with a simulated card for testing, and on a cubieboard. The core is plain C99 plus one servant thread, meant to build on Linux, macOS, Windows and AIX; only Linux has been built so far (x86-64 and armv7).

## Parts

(Names: the project is `rew1ndustry/a5pace`; every tool is `a5` + its name, and a name that starts with s lets the `5` be that S. See docs/NAMING.md.)

- `a5pace` the runner: a pipe (raw s32 stereo 48 kHz on stdin/stdout) or a simulated card, and a control port
- `a5hell` a terminal shell that fills the window: a map of the loop (an iteration a row, coloured by level), meters, a cursor to mix takes, and a few keys (live/safe, undo, history, export, automix, profile; guide docs/A5HELL-GUIDE.md, how it works docs/SHELL.md)
- `a5peaks` works out the level of takes that have none yet (older takes, or after a5recover)
- `a5control` one command to a running aspace (also how a program, or Claude, drives a session without a sound card)
- `a5create` makes a space (seconds, bars, or an audio file); `a5click` makes metronome tracks and `a5import` brings in an audio file as a track, for a space that is closed or running (docs/CREATE.md)
- `a5recover` after a run that died: finds the takes it left behind and puts them back (docs/RECOVER.md)
- `a5rebuild` the last resort: checks `session.db` and makes its derived tables and the loop file again from the store (docs/REBUILD.md)
- `a5export` takes the audio out as flac: every take, the takes in the loop, or the loop itself (docs/EXPORT.md)
- `tickbench` (in `tools/`, `make bin/tickbench`) times the parts of a tick on this machine
- `a5cal` (in `tools/`) prepares a gate profile for a named setup, outside any session (docs/CALIBRATION.md)
- `a5sdl` (`make bin/a5sdl`, needs SDL2) the portable audio edge for any card SDL opens; see docs/GUI.md
- `a5tream` live sound from one machine to others over the network, with an exact count of samples and a throttle; see docs/A5TREAM.md. It builds by itself, with few packages: docs/A5TREAM-START.md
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

`docs/SHELL.md` (running it), `docs/A5HELL-GUIDE.md` (the shell, for people), `docs/EDGE.md` (the audio edge and the sync), `docs/DATA.md` and `docs/STORE-DESIGN.md` (the store: how a take is kept, the codec seam, the keeper thread, measurements), `docs/RECOVER.md` (when a run dies, `a5recover`), `docs/REBUILD.md` (`a5rebuild`), `docs/CUBIE.md` (running on a cubieboard), `docs/CREATE.md`, `docs/EXPORT.md`, `docs/CALIBRATION.md`, `docs/PROFILES.md`, `docs/PORTABILITY.md`, `docs/NAMING.md` (why the tools are called what they are), `docs/LESSONS.md`, `docs/TODO.md`.

MIT licence. The idea and the method are by James Knight; the implementation was written with Claude (Anthropic).
