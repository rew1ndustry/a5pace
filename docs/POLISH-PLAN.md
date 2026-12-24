# Polishing plan: what is left

From the review of December 2026. Phase 1 (faults) and phase 2 (tests and build) are done: see git log, and the end of `DESIGN-NOTES.md`. Take one numbered item per thread.

## Decided by nut (2026-12-23)

- Moves start by a fixed count per tick, not a time budget (4.1). This replaces the `--budget` rule in `CLAUDE.md`; change that text when 4.1 is done.
- The output fade in `asp_mix_out` may become integer arithmetic if it sounds the same (4.2).
- The gate's 20 ms fade after a switch thump is to be done in shift arithmetic (shifts and adds, no multiply). If that cannot be made free of clicks, leave the fade as it is and tell nut.
- The log keeps a pass only if it had a take, a move or a slow tick (4.3). Check first what reads the `top` and `wrap` events.

## Before you call an item done

- `make test` passes (about a minute), and `make check-san` if you touched C code in the library.
- `test_golden` still gives the same sums. Only the output fade may change the output sum, and the commit must say so. The loop's sum must never change.

## Phase 3: tidy, with no change in behaviour

- **3.1** Lay the code out to your rule. `aspcore.c` alone has 48 lines over 140 characters. Proof for each file: the compiled code is identical before and after.
- **3.2** Remove the second way of doing things. Move `a5rebuild`, `a5create` and `clicklib` to the chip path, then delete the random tank access, the stale flag, header restamping and `asp_job_step`.
- **3.3** Keep one copy of each helper: JSON picking (10 files), `mkdir_p`, `running`, PCM loading and the keeper's queue code.
- **3.4** Correct the docs. `SHELL.md`, `EDGE.md` and `aspcore.h` still describe a dirty flag or a rebuild, and `aspace.h` gives the wrong loop path. Re-lay the Markdown to your Okular rules.
- **3.5** Done 2026-12-23: all branches merged into main, old local branches deleted.

## Phase 4: make it a clock

- **4.1 Take the clock out of decisions.** Replace the 80% time budget with a fixed number of move starts per tick, so the same input always gives the same output. Time is still measured, but only reported.
- **4.2 Split the core in two.** `a5tick` holds the window, adds, shifts, peak and output: integers only, with no files, SQL, clock or allocation. The host keeps takes, moves, log and commands, and hands it a fixed-size list of adds each tick.
- **4.3 Move slow work out of the loop.** A reader thread decodes chips ahead of time, and log rows go through a queue. Move progress must still be written after its chip, or a resume goes wrong.
- **4.4 Answer shells outside the loop.** With 60,000 log events (about 52 hours of a 6.25 s loop), `HISTORY 200` held the loop for about 0.7 s, over three ticks. The load meter does not show this.
- **4.5 Bound the worst tick.** Wiping 300 loop-long takes while draining reached 98% of a tick on this PC. A cubieboard would overrun.

**For an FPGA:** `a5tick` is the part that could move. The window is about 1.7 MB at your 0.63 s round trip and a 20 s loop is about 15 MB, so it needs external RAM. The gate and sync use floating point; I would leave them on a small processor beside it.

## Phase 5: ready for several players (design waits for your idea)

These stand in the way whatever shape you choose:

- Mix and undo name a take by iteration and second, with no artist, so two players' takes collide.
- The store refuses to adopt a take recorded by another artist.
- Take ids and log numbers are local counters, so two logs cannot be merged. Each event needs an artist and that artist's own count.
- Commands carry no identity, and any program on the machine can send them.

Your notes already favour each player having their own space and exchanging takes. The code supports that choice: takes are placed by loop position, so players' sound cards need not share a clock.

## Handing it to Sonnet

- One numbered item per thread, on its own branch, given that item's text and the design rules in `CLAUDE.md`.
- Write the failing test first, then the fix, then run the full suite and commit.
- Stop and ask if a firm rule, the golden test or a file format would have to change.
- Suitable for Sonnet: 1.1, 1.2, 1.5, and all of phases 2 and 3.
- Keep with Opus, or have Opus review: 1.3, 1.4, and phases 4 and 5.
- Order: phase 1, then 2, then 3, then 4. Multi-user design can be discussed at any time.
