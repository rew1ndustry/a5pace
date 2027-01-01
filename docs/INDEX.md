# Index: where everything is

One line each. Written 2026-11-12 so that a later session need not scan the tree. Layout: `src/` programs and library, `include/` headers (the library API, one header a module), `tools/` shell scripts and offline tools, `tests/`, `docs/`, `web/` (the a5web page), `profiles/` gate profiles, `share/` and `etc/` installed data. `bin/` and `build/` are generated.

## Data, bottom up

- `aspchip.h/.c` the 128-byte chip header (crc, endian-safe pack/unpack). `asptank.h/.c` the loop file: chips back to back, streamed with `chip_read/write`.
- `takefile.h/.c` one take on disk (header + codec stream). `codec.h`, `codec_flac.c`, `codec_raw.c` the only place that knows the bytes. `flacio.*`, `aspflac.c` libFLAC.
- `aspstore.h/.c` a session = a directory + `session.db` (sqlite; schema `tools/schema.sql`, `src/schema_sql.h` is generated). State is a fold of a log; the `moves` table lists started moves. `keeper.*` a servant thread (disk waits); `scribe.*` another, which writes the rows of the store so the loop does not wait for the database. `sha256.c`.
- `asppeaks.*` a level byte a tick per take. `settings.*` key=value setups and the config dir. `plat.h` the platform shims (byte order, fseek). `aspjson.*` picks one value out of our own JSON; `aspdir.*` makes a folder and says whether a space is running on it. Use these, do not write another.

## The core (a pure function over buffers, no clocks)

- `a5tick.h/.c` the loop's part of a tick, whole numbers only: window of chips, adds, peak, output and its fade.
- `aspcore.h/.c` the tick loop, host of `a5tick`: sync phase, play phase, chips to and from the file, moves/jobs, live feed, drain. `aspengine.*` the loop kept from the store (takes, placements, mix). `reader.*` the thread that reads the takes of running moves ahead of the loop. `sync.*` the FSK round-trip hunt. `gate.*`, `gatesim.*` when sound starts.

## The library

- `make lib` builds `build/libaspace.a` from `LIBOBJ` (every module above, no main, no sockets, no audio device). `include/aspace.h` is the one header and says how a host opens, ticks and closes; `examples/embed.c` is the smallest host (`bin/embed`), `tests/test_embed.sh` its test. `a5pace` is one host of the library, `a5sdl` another.

## Programs (all `a5` names; `aspstore`, `asptank`, `aspflac` are low-level debug tools)

- `aspace_main.c` -> `a5pace`: `new`, `run` (pipe mode or `-S LAT` simulated card), the control port (`ctlsrv.*`). `a5control` (+ `ctlclient.*`) one command to a running space.
- Shells: `a5hell` (+ `a5term`, `a5map`, `a5mixer`) terminal; `a5web` (+ `web/index.html`, `web/a5web.js`) browser; both parse the mixing language in `a5mixer.c`.
- Edges: `tools/a5card` ALSA (arecord | a5pace | aplay), `src/a5sdl.c` SDL2 (portable, docs/GUI.md), simulated card in `a5pace -S`. `tools/a5start` starts a space on the right edge.
- Live sound over the network: `tools/a5live` (this card's left input, live), `a5tream` (`src/a5tream.c`: packets, threads, clocks) on `a5chunk.*` (a tick <-> bytes), `a5rate.*` (the throttle), `a5jit.*` (the listener's buffer), `a5seal.*` (secrets), `a5show.*` (levels, clips, and the line on the terminal), `a5meet.*` (finding each other) and the page `cloud/a5meet.php`. For testing: `tools/a5line.c` (a bad line in a box), `tools/streamcheck.c` (a sound that can be checked).
- Making and moving audio: `a5create`, `a5click` (+ `clicklib`), `a5import`, `a5export`; repair: `a5recover` (dead run), `a5rebuild` (last resort tank rebuild), `a5peaks` (levels for old takes).
- Gate: `a5tune`, `tools/a5cal` + `share/calibration.script`, `tools/gateprobe.c`, `tools/gatetest.c`. `tools/tickbench.c` timing on small boards. `tools/a5doctor`, `tools/a5play`, `tools/store.py` helpers.

## Tests (`make test`, about a minute, `timeout 500`; `make check-san` for memory faults)

- C units: `test_helpers test_chip test_codec test_takefile test_store test_tank test_tick test_sync test_core test_job test_mix test_gate test_keeper test_mixparse test_faults test_golden test_stream` (golden: checksums of a fixed performance). `run.sh` runs them several at once. `tools/layout.sh` lays C files out and proves the compiled code is the same; `tools/mdlayout.py` lays Markdown files out. Shell end to end: `test_runner test_start test_web test_sdl test_import test_click test_tream test_export test_recover test_rebuild test_cal`, and `test_pure` (a5tick calls nothing and has no floating point). `gate_diff`, `sync_diff` compare with asp4's numbers.

## Docs

- **Start here:** `GUIDE.md` (musicians and producers), `PROGRAMMERS.md` (programmers), `SOUND.md` (latency and quality: the one place for the figures; change them there). `CONTROL.md`: `a5control`, the control port's protocol, and a5tream's commands and figures.
- a5tream by name: `a5tream-setup.sh NAME`, then `a5tream NAME` (`tools/a5tream-setup.sh`, `a5tream-run.sh`, `tests/test_launch.sh`, `A5TREAM-LAUNCH.md`).
- An echo to test a5tream against: `tools/a5tream-echo.sh`, in `A5TREAM-LAUNCH.md`.
- a5tream both ways, with a store on both sides: `A5TREAM-DUPLEX.md` (design), `src/a5both.c`, `a5say.*`, `a5ear.*`, `a5fill.*`, `tests/test_duplex.sh`, `include/a5keep.h` for the store, `a5pack.*` (blocks of sound <-> one packet, and the low bits sent later).
- Start: `DESIGN-NOTES.md` (firm design), `TODO.md`, `POLISH-PLAN.md` (the review's remaining work, one item per thread), `A5TREAM-PLAN.md` (several players, the a5muse experiment: the agreed design and its items, and ideas not decided yet), `SHELL.md`, `DATA.md`, `STORE-DESIGN.md`, `EDGE.md`, `GUI.md`.
- Users: `A5TREAM-START.md` (a new machine, from clone to sound), `A5TREAM.md` (live sound over the network), `A5HELL-GUIDE.md`, `A5WEB.md`, `CREATE.md`, `EXPORT.md`, `CALIBRATION.md`, `PROFILES.md`, `RECOVER.md`, `REBUILD.md`. Platforms: `PORTABILITY.md`, `CUBIE.md`. History: `LESSONS.md`, `A5HELL-PLAN.md`. `NAMING.md` the name rules. `COMPING.md` comping takes into solos and remainder tracks: the method and its prototype in `tools/comping/`.
- Sound card: `tools/ur22c` (UR22C DSP command), `tools/a5ur22c.a5p` its window with named presets, `UR22C.md` the guide.
- Notation: `NOTATION.md` the Transylvanian Lullaby score and score-video prototype (reportlab, no notation software) in `tools/notation/`.
