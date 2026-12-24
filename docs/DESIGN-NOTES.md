# Design notes (moved verbatim out of CLAUDE.md, 2026-11-12)

The moves rule and chip model (nut, firm), and the project status notes as they stood on 2026-11-11. CLAUDE.md keeps a short summary of what must never be broken; this file keeps the reasoning. Read it before touching the core's tick, moves, jobs or the tank.

## Moves rule (nut, firm, fundamental)

- A gain/pan change is a **move**: an additive job on a looping tape (tank += to - from), like a head adding, and inverting to subtract. The sum is right in the end whatever the order.
- **NOW (`!`)** differs from a normal insert in one way only: it starts at the take's start and does not wait for the playback head. `from` is the existing placement, so it cancels the old insert and adds the new. It simply runs over queued jobs; it never cancels them (they must complete) and need not wait for them. Wrong-sounding in between is accepted.
- **Quit = drain.** A drain flag turns the wait logic off (every move runs like NOW); the core keeps ticking until nothing is queued, then closes. Never drop moves at close.
- **No dirty tank, no rebuild, ever** in aspace or its core. Only a catastrophic crash leaves a tank unclean. Keep an SQL list of moves in progress (take, from, to, last tick written); empty once drained; after a kill, resume from it. A last-resort `a5rebuild` utility is allowed, outside the core.
- Safe mode must never touch queued moves.
- **Chip model (design agreed 2026-11-08, branch `moves-drain`, not built yet).** The tank is chips of one tick, each with its own full header (iteration, pass, output gain/peak, seq, session): no tank header, never seek in the loop, read it as a stream. Iterations on disk either all match or drop by exactly 1 at one edge (the restart point; all equal = start at the top); anything else is a corrupt loop (`a5rebuild`, outside the core, also converts old tanks). Each tick: read the next chip, check it against the output gain (clip: slope the gain down over the chip being played, reusing the `asp_mix_out` fade; add a `GAINRESET` call; gain starts from the last-written chip), play, apply every queued job in any order to the chip under the record head, stamp the header, write that chip in one call. (Superseded 2026-11-09, see Status: jobs edit the front chip and are heard within a tick; only the live feed edits behind the playback head.) **The window supersedes "play chip k then edit chip k" (nut, firm, 2026-11-09):** the core keeps a window of chips in memory, the front one read ahead (for the gain slope), the back one under the record head, which is `latency` behind the playback head. One read at the front and one write at the back per tick, on separate forward-only handles (`rf`, `wf`): no seeks but each handle's own wrap. All jobs and the live feed of the open take edit the chip under the record head, in memory, so there is no other tank access (no random get/put in the tick, no live-feed buffer). A chip is written one tick after the record head leaves it, so a pre-roll can still reach back into it. Latency is not a whole number of ticks: the output tick straddles two chips, so the gain lookahead checks the peak of every chip the next output tick touches (it may start the slope up to one chip early: safe). The window is about `latency/TICK + 3` chips (~1 MB for a 1 s round trip). (Partly superseded: a normal job still waits for the take's start chip, but it is the *output* that must reach it; NOW at the chip being played.) A kill loses edits in chips not yet written: the SQL progress row is the last chip *written*, and the resume redoes the rest. Resync or an edge drop flushes and rebuilds the window; the sync phase does not touch it. Takes/moves in progress are rows in SQL (take, from, to, position and pass of the last chip written); empty when drained; compare with the edge after a kill, allowing that the last chip may have been written before its row was updated.
- **Jobs and flac.** Take files are stream-encoded and read forward only. A job stacks the file offset of each tick as it streams (tell callback, no SQL offsets), then seeks (lseek + `FLAC__stream_decoder_flush`) to the stacked offsets on later laps; N decoders if that fails. (Superseded: neither waits for the take's start.) Normal jobs run first; only one immediate job runs at a time, the other immediates queue. **Budget (corrected 2026-11-09, supersedes the earlier "a job out of time carries on next tick"):** a job that has started is on the SQL list as in progress and every chip it covers must get it, so a running job is never cut short or skipped; all overlapping insertions that apply to the chip complete. (The time limit is superseded 2026-12-23, POLISH-PLAN 4.1: a fixed count, `--moves N`, decides whether a *not yet started* job may begin, see "No decision looks at the clock" below.) If the running jobs take longer than a tick the tick overruns, which is accepted. Write this model into the comments at the top of `aspace_main.c` when it is built.
- **One read, one write per tick (nut, firm).** Each tick reads the tank once and writes it once, in whatever order of read / update / write is tidy; no seeks, no other tank access, no loop file header at all. On drain the core just stops waiting for the audio I/O and reads/writes as fast as the system allows.
- **Only started jobs are listed.** A pending job (never wrote a chip) is not in SQL and is forgotten after a kill; the row is created when the first chip is written, deleted when done. **A take's stored state is its state before the job began (nut, firm, settled 2026-11-09):** the change in progress lives in the jobs list (from/to); the stored state becomes `to` only when the job completes. A forgotten pending job therefore leaves state and tank both at the old values. The current `change()` in `aspcore.c` writes the new state at queue time: old-model code, to be changed to write at completion (to-do 1).
- **Load.** The event message (log) should carry the tick load (time used, in percent of a tick) so overruns can be watched; when the chip model is done a5hell shows the load and the current gain.
- **Progress on `moves-drain` (2026-11-09):** done and committed: reader tell/seek in a take; SQL `moves` table with full placements (`l r flip gsh pan mixed` from/to, `osrc`/`nsrc`) (9df8e07 + 6699d8e); core lists each queued move, updates progress, deletes on done, clears on revert; quit drains (`asp_core_drain`, `asp_core_moves`; a second signal gives up). Items (1) and (2) done (2026-11-09): a move is listed when its first step runs, except a new take's correction (already in the tank by the live feed: listed when queued); the take's state is stored when the move completes, and a new take or import has no state until then (`asp_take_adopt` with state `""`); the `moves` row carries the state json, so a resumed move brings it back. `asp_core_open` resumes the listed moves as NOW from the stored cursor (`lo` of the job); the tank dirty flag is gone from the core; `asp_core_revert` no longer rebuilds: it diffs the in-memory takes against the reverted state and queues a move per difference, leaving queued moves alone. Still outside the core: `aspace_main.c` rebuilds if the tank is missing, the wrong size or legacy, and `asp_tank_set_head/seq` are still written at close (the chip model drops them). **Step 3 progress (2026-11-09):** sub-step 1 done: `include/aspchip.h` + `src/aspchip.c` (128-byte `AspChipHead` union, magic `a5chip\xA5` + `0xA0|version` at offset 0, crc32 head and data, pack/unpack by field so endian-safe), `tests/test_chip.c`, `etc/a5.magic` for file(1). Sub-step 2 done: the tank file is now chips (no file header; old tanks are refused and aspace rebuilds from the store); `asp_tank_chip_read/write` stream with separate unbuffered handles (no seeks but the lap wrap); random `asp_tank_get/put` still work and mark a chip `FSTALE` (its data crc is checked only when not stale); `asp_tank_set_head/seq/bind` restamp every chip (transitional); dirty and legacy are gone. **Sub-step 3 done (2026-11-09):** the core tick runs on the window (`aspcore.c`, section "level moves and the window"): `win_advance` (write the back, read the front), `win_enter` (stamp iter, visit moves per chip entered by the record head; a started move keeps the head's order, `nk`; normal begins on `fc`, NOW on the chip under the head, one NOW at a time unless draining; unstarted moves begin only while the tick is under `BUDGET`), live feed through `win_level`, output through `win_play`/`win_stamp`; a flush at resync, edge drop and close; `asp_core_flush` for tests. A move is finished when its last chip is *written*; the `moves` row is `pos` = first chip visited, `pass` = chips written (no schema change), a resume replays them (`asp_job_replay`) and waits for chip `pos+pass`. Chips are counted `lap * chips + k` from the tick the loop began; the loop must be at least latency + 4 ticks. The tank header restamps (`set_head/seq`) are gone from the core. Tests: moves take a lap to begin, so `test_mix` settles before it looks. Drain with a move pending is tested in the real `aspace` in pipe mode (2026-11-09): QUIT with one NOW move queued and stdin fed at real pace exits in under half a second with the `moves` table empty and the take's gain stored; pipe mode stops reading stdin and writing stdout once draining (silence in), and an edge that closes first starts the drain too. **Step 4 done (2026-11-09):** the budget is time (`--budget PCT` of a tick, default 80; gates only moves not yet begun), the `top` event carries `load` (worst tick of the pass) and `moves`, `METER` adds load % and output gain bits, a5hell shows both after the meters. **Status (2026-11-09 late): the moves-drain plan is complete, and the move timing was changed after nut's first real test (tabcreek).** Clip lookahead and `GAINRESET` (77b17db), `a5rebuild`, aspace without rebuild, steps 3 and 4 are in. **Moves visit the front, not the record head (nut, firm, 2026-11-09, supersedes "jobs edit the chip under the record head" and "a normal job waits for the record head to reach the take's start chip"):** each tick reads head+1 (the front chip), applies every job to it, takes the gain, writes the gain slope over head+0 and plays; the live feed still adds at the record head, the record head stamps the iteration, and the stream still writes one chip (the one the record head left) a tick. An insert is heard within a tick, not a lap later. **A normal move waits for the output to reach its take's first chip (the next pass: it must not appear mid-song, nut 2026-11-09) and is heard at once from there; NOW (`!`) begins at the chip being played. A catch-up/begin-anywhere version was tried and removed.** Flush writes the whole window. Test: `tests/test_mix.c` (a normal move waits, then its first change is on the take's first chip as the output reaches it). `a5start` keeps the previous log as `run.log.1`. Remaining: nut tries it on a real space, then merge `moves-drain` to main.

## State of the project (written 2026-11-07, end of the a5hell upgrade; everything below is built, merged to main, pushed)

- **Read first when resuming**: `docs/A5HELL-PLAN.md` (step notes, facts, what was tried and reverted), `docs/A5HELL-GUIDE.md` (user), `docs/SHELL.md` (how it works). Do not scan the repo; the plan names the files.
- **a5hell** (`src/a5hell.c`, `a5term.c`, `a5map.c`, `a5mixer.c`): fills the terminal, map of the loop (row = iteration, `=` in the loop, `-` out), levels green/yellow/red from `~/.local/etc/a5hell.cfg`, meters, cursor (left/right = take to take, then the iteration number = whole iteration; up/down = nearest row with a take), affected takes lit, block cursor, keys `l s g a u h x w r f T`, mixing language on the cursor. All pending keys are applied, then one redraw. Rows under a blank line are the pinned high iterations (90000 series), fully editable.
- **a5pace**: per-tick level byte in `peaks` table (schema v3, source `tools/schema.sql`, `src/schema_sql.h` is generated and git-ignored); `MAP [from [to]]`, `MAP HIGH n above`, `METER` control commands; `a5peaks DIR` backfills old takes (the user runs it themself on `~/Desktop/transylvanianLullaby`; I only ever used copies in `scratch/`). Live/safe is remembered from the log (`--live`/`--safe` override). The iteration count moves only at a pass top when a take was in the iteration; a run starts at newest take + 1 from the store, never from the loop file header.
- **Installed** with `make install PREFIX=$HOME/.local` (bin, `etc/a5hell.cfg` only if absent). Reinstall after every change to a5 tools. The user removed old copies from `~/bin`.
- **Testing**: `make test` (run with `timeout 500`; a hang means a test is waiting for a take at an iteration that changed). No tmux: use `screen -dmS x bash -c ...` and `screen -X hardcopy`, or `script -qc` for raw escapes (hardcopy shows no colour). Simulated space: `A5START_EDGE=sim a5start DIR [--live]`, `a5control DIR SIM BURST 2 0.3 1`. Stop spaces you started with `a5control DIR QUIT`; never `pkill a5pace` (the user may have real ones running).
- **Later (2026-11-06)**: a5hell shows gain/pan of the take under the cursor above the meters; `mono_lev` default is 0 (see end of `docs/A5HELL-PLAN.md`).
- **Not done / ideas**: Windows port of `a5term`; 256-colour ramp; `a5recover` making peaks itself; unit tests for `asp_pk_add`, the iteration rule and live/safe memory; the colour/block cursor look is unchecked on the user's terminal; `HANG` (2 s of quiet ends a take) is the user's call if takes feel cut short.
- **Working habits that worked**: do one step, test it, commit with the Co-Authored-By line, say plainly what was and was not tested; run `make test` before every commit (a commit once went in with a failing test); ask before outward or destructive actions; talk first.

## a5web (merged to main 2026-11-11)

- Browser shell: `a5web DIR` (C, `src/a5web.c`, page in `web/`, docs in `docs/A5WEB.md`, test `tests/test_web.sh`). Starts the space via a5start if needed, `--quiet`, `--no-start`. Map on a canvas, keys as a5hell, mixing language parsed by `a5mixer.c` in a5web (the page has no grammar). Writes are a closed POST list behind an Origin check. No Python. Not done: `x` export, `f` profile, a Firefox look at live data (only Chrome headless was seen), restart of a dead space after launch.

## Moves: what the faults of December 2026 settled

- A move opens its take's file when it begins and closes it after its last chip. No move begins while 64 are open (`--moves N` changes the number); the rest wait their turn, so a big wipe takes more than one pass. A move resumed after a kill is never held back.
- A file that will not open is tried again. The take's state is not changed until its move is done, so the store always says what the loop holds.
- While draining, a move whose file still will not open when nothing else is running is left in the `moves` table for the next run, and logged. This is the one case where a move that never began is listed.
- A listed move that is changed before it begins (a new take's correction, then a gain change) has its row changed with it.
- Draining during a sync hunt ends the hunt: the loop runs on from its top at the last known round trip, nothing is recorded, and the moves finish.
- `a5rebuild` and `a5recover` finish the listed moves when they make the loop anew: each take gets the state its move was bringing, and the list is emptied.
- Tests: `tests/test_faults.c`, and the "reused" case in `tests/test_recover.sh`.

## One way to change a tank (POLISH-PLAN 3.2, 2026-12-23)

- A job is only ever done to a whole chip, by `asp_job_chip`. The core gives it chips as they come round. On a tank nobody is playing, `asp_jobs_run` walks the chips and gives them to all its jobs. `asp_move_take` is one job of that kind, and `asp_rebuild` does up to 32 takes in a walk.
- The walk goes round again only for takes that wrap past the end of the loop, or are longer than it. Each job begins at the chip its take starts on, so its file is read forward.
- The step path (`asp_job_step`, `asp_job_goto` and the rest) is gone. So are the random write to the tank, and the stale flag that went with it: a chip on disk always matches its crc.
- A tank with a flag we do not know is refused when it is opened, and a5pace says to run `a5rebuild`. This is for spaces made or changed by the older `a5create`, `a5click` or `a5import`. The core plays a chip with a bad crc as silence and writes the silence back, so such a tank must never be opened.
- A walk that meets a damaged chip stops with the loop part changed. So `a5click` and `a5import` read every chip first (`asp_tank_check`), and if one is bad they store nothing, change nothing, and say to run `a5rebuild`.

## No decision looks at the clock (POLISH-PLAN 4.1, 2026-12-23)

- Whether a move begins depends only on the tick and on how many moves have their file open: fewer than `--moves N` (`cfg.moves`, default 64). The time budget (`--budget`) is gone.
- How many begin in one tick is not limited below that. A normal move has one chance a pass, so one left out waits a whole pass.
- So a small N makes a big wipe take many passes, and a large N can make one tick long on a slow board.
- Two kinds can take the number open above N: a move resumed after a kill, and the removal of a take that was thrown away, whose file is opened at once.
- Time is still measured, for the tick load, the meters and the `slow_phase` events.
- Tests: `test_golden` plays its performance a second time with a clock that makes every tick look late, and the sums must be the same. `test_faults` wipes 40 takes, 4 at a time.

## A quieter log (POLISH-PLAN 4.1b, 2026-12-23)

- `top` and `wrap` are written only for a pass with a take, a move or a slow tick. Each looks back to where the last one was due.
- A slow tick is one with a `slow_phase` event: a phase of over 20 ms.
- So the log no longer counts passes: the `pass` number in `wrap` can jump.
- The test is the last part of `tests/test_core.c`: ten empty passes add no `top` or `wrap`.

## The core is in two parts (POLISH-PLAN 4.2, 2026-12-23)

- `a5tick.h/.c` is what happens to the sound of the loop in a tick: the window of chips, the adds, the peak, the output and its fade. Whole numbers only, with no files, store, clock, allocation or floating point. `tests/test_pure.sh` holds it to that.
- `aspcore.c` is the host. It keeps the takes, moves, log and commands, reads and writes the chips, and owns the window's memory.
- The host tells `a5tick` what to add in lists of at most 8 (`A5T_ADDS`). An add is some frames of a take, how they were heard and how they are to be heard. If a tick has more, the list is done and begun again, so no move waits because of it.
- `asp_job_cell` reads a job's next share of a chip and describes it as an add. `asp_job_chip`, for tanks nobody is playing, is built on it, so both use the same arithmetic (`asp_mix_add`).
- The live feed is an add too. One chosen input channel no longer goes through a buffer of its own.
- The output fade is a straight line between the sample at the old shift and at the new one: `a + ( b - a ) * i / n`. It has one multiply and one divide, only in a tick where the shift changes. It is within 2 in 2147483648 of the floating point fade it replaced, and ends exactly on the new shift.
- The fade changed the output sum of `test_golden`. The split changed no sum.
- Tests: `tests/test_tick.c` checks the fade against the old one, and the window against a loop kept the plain way.

## The gate's fade in shifts (POLISH-PLAN 4.2b, 2026-12-23)

- After a switch thump the channel is muted, then faded back in. That fade is now shifts and adds only, in `switchFade` in `gate.c`.
- At step `i` of 1024, each bit set in `i` adds the sample shifted up by that bit. The sum is then shifted down by 10. That is an exact straight line, so there are no steps in it to click.
- The fade is 1024 samples (21.3 ms) where it was 960 (20 ms), so that the divide is a shift. The gate stays deaf 64 samples longer to match.
- Only the fade changed. The rest of the gate still measures in floating point.
- Tests: `tests/test_gate.c` checks every sample of a full scale fade. `tests/gate_diff.sh` gives asp4's own code the new length, and then the two agree to the bit.

## Rows go through a queue (POLISH-PLAN 4.3a, 2026-12-23)

- `scribe.h/.c` is a thread that writes every row of the store: events, states, moves, levels, takes. The loop hands a row over and goes on. The rows keep their order, and those that have gathered are written in one transaction.
- It starts with the keeper (`asp_store_keeper`). The offline tools have neither, and write as they always did.
- The seq of an event and the id of a move are given out by the store before the row is written.
- A call that reads the store waits until all queued rows are in, so it never misses one. Looking up a take, `asp_log_last` and `asp_log_new` do not wait. a5pace follows the log with `asp_log_new`, so an event can reach a shell a tick later.
- A kill loses the rows still queued.
- So a row can be well behind its chips. A resume that believed it would add to the same chips twice. The core now numbers every chip it writes: the `stamp` in the chip header, in bytes that were spare. A move's row also has a `stamp`: every chip written after that number is one more of the move's. The resume counts from the loop file, and the row only has to say where to count from.
- Two rows must be in the store before a chip is written, and the loop waits for them if they are not. One is the row that says a move begins, or goes on, before its first chip from there. The other is the row that says the chips to come are no move's (after a resync or an edge drop), before any chip.
- A tool that changes a closed loop keeps each chip's stamp.
- A take's file goes to the keeper only when the rows that say where it is are in.
- `ASP_SCRIBE_PAUSE_MS` makes the scribe slow, for tests.
- Tests: `test_faults` kills a run with `kill -9` at five moments while the scribe is behind, and compares the loop with one made anew. `test_golden` plays its second performance through the queue.

## Takes are read ahead (POLISH-PLAN 4.3b, 2026-12-23)

- `reader.h/.c` is a thread that reads and decodes the takes of the moves that have begun, up to 3 chips ahead of the loop (`ASP_AHEAD`, 77 kB each).
- It decides nothing. When a move begins, and which chips it visits, is settled as before. A chip that is not ready is waited for, so a started move is never cut short and what comes out is the same to the sample.
- The first chip of a move is still read in the loop, and its file opened there.
- It rests during a tick, except for what the loop is waiting for: on a board with one processor the tick comes first.
- If the thread cannot start, the moves read for themselves.
- Measured on nut's PC, 64 loop-long takes of noise put in and then taken out, an 8 second loop, one run each:

| | mean tick in | worst tick in | mean tick out | worst tick out |
| --- | --- | --- | --- | --- |
| before 4.3 | 19.1 ms | 67 ms | 16.3 ms | 99 ms |
| with the queue | 14.4 ms | 48 ms | 13.6 ms | 42 ms |
| and read ahead | 8.8 ms | 62 ms | 8.8 ms | 35 ms |

- The worst tick is a single reading and varies from run to run. It is the tick in which all 64 moves begin.
- Not measured on a cubieboard.
- Tests: `test_job` compares the two ways of reading, visit by visit. `test_golden` gives the same sums.
