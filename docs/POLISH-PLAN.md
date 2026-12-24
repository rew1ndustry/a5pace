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

**3.1 Lay the code out to nut's rule.** Sonnet. `src/aspcore.c` is done, and is the example to follow.

For each file, run this. It lays the file out and proves that the compiled code is the same:

```
tools/layout.sh src/FILE.c
```

Then add by hand a short comment above each function that has none, and blank lines between the blocks inside long ones. Prove it again, against the commit you started from:

```
tools/layout.sh --prove HEAD
```

One group per thread, each with its headers:

- 3.1a: `aspace_main.c`, `ctlsrv.c`, `simedge.h` (done 2026-12-23, with `ctlsrv.h`)
- 3.1b: `aspstore.c`, `aspengine.c`, `asptank.c`, `aspchip.c`, `takefile.c`, `keeper.c`, both codecs, `flacio.c`, `sha256.c` (done 2026-12-23, with their headers and `plat.h`)
- 3.1c: `a5hell.c`, `a5map.c`, `a5term.c`, `a5mixer.c`, `a5web.c`, `ctlclient.c` (done 2026-12-23, with their headers)
- 3.1d: the other `a5*.c` tools, `clicklib.c`, `gate.c`, `gatesim.c`, `sync.c`, `settings.c`, `asppeaks.c`, and both `*_cli.c` (done 2026-12-23, with their headers and `aspflac.c`)
- 3.1e: `tests/*.c` and `tools/*.c` (done 2026-12-23)

Leave `a5droid.c` alone: it does not compile here, so it cannot be proved.

**3.2 Remove the second way of doing things.** Done and reviewed 2026-12-23, see the end of `DESIGN-NOTES.md`.

**3.3 One copy of each helper.** Sonnet.

- One small file for picking values out of our JSON. `jnum`, `jstr` or a `strstr` like them are in `aspace_main`, `aspcore`, `aspengine`, `a5hell`, `a5click`, `a5export`, `a5import` and `a5recover`.
- One `mkdir_p` (now in `aspstore`, `keeper` and `a5export`).
- One `running` (now in `a5click`, `a5import`, `a5recover` and `a5rebuild`).
- One function in `keeper.c` that queues a job (now written out three times).

What was found on 2026-12-23, so there is no need to look again:

- `running` is the same, word for word, in all four files.
- The whole-number reader is the same in five files: `json_num` in `a5click`, `a5export`, `a5import` and `aspace_main`, and `jnum` in `a5recover`.
- `jnum` in `aspace_main` is a different function: it returns a double. It needs a name of its own.
- `num_after` in `aspengine` is not the same either: it takes the key with its quotes and colon, and accepts a number in quotes. Compare before joining it to the others.
- `a5hell` and `aspcore` have 12 lines that look for a key with `strstr`.
- `mkdir_p` does the same in all three files, but `keeper` ignores the result, and the path buffers are 1024, 1200 and 1300 bytes. Keep the largest.
- In `keeper.c` the three are `asp_keeper_spare`, `asp_keeper_place` and `asp_keeper_settle`. From the lock to the unlock they are the same.

**3.4 Correct the docs.** Sonnet.

- `SHELL.md`, `EDGE.md` and `aspcore.h` still describe a dirty flag or a rebuild.
- `aspace.h` and `examples/embed.c` give `loop.d64` in the space, where a5pace keeps it in `cache/`.
- `aspchip.h` and `aspcore.c` point to the "Moves rule" in `CLAUDE.md`, which is now in `DESIGN-NOTES.md`.
- `a5recover` says the loop will be rebuilt at the next start. It has already done it. (`a5click` and `a5import` are corrected.)
- Lay every Markdown file out to the rules in nut's own `CLAUDE.md`, and look at how it renders.

**3.5** Done 2026-12-23: all branches merged into main, old local branches deleted.

## Phase 4: make it a clock

**4.1 Take the clock out of decisions.** Sonnet, reviewed by Opus.

- Remove the time budget: `budget_ms`, `cfg.budget`, `--budget`, and the clock in `mv_may_begin`. `MV_OPEN` (64 moves at once) becomes the fixed count, set by `--moves N`.
- Do not limit how many begin in one tick below that. A normal move only gets one chance a pass, so the ones left out would wait a whole pass.
- Time is still measured, but only reported.
- Change the budget rule in `CLAUDE.md` and `DESIGN-NOTES.md`.
- Test: the same input run twice, once with a delay added to every tick, gives the same loop and output.

**4.1b A quieter log.** Sonnet.

- Write `top` and `wrap` only for a pass with a take, a move or a slow tick. `test_core` counts `top` events, and a5web skips both; nothing else reads them.
- Test: ten empty passes add nothing to the log.

**4.2 Split the core in two.** Opus.

- `a5tick` holds the window, adds, shifts, peak and output: integers only, with no files, SQL, clock or allocation. The host keeps takes, moves, log and commands, and hands it a fixed-size list of adds each tick.
- The output fade becomes integer arithmetic here.

**4.2b The gate's fade in shifts.** Opus. See the decision above.

**4.3 Move slow work out of the loop.** Opus.

- A reader thread decodes chips ahead of time, and log rows go through a queue.
- Move progress must still be written after its chip, or a resume goes wrong.

**4.4 Answer shells outside the loop.** Opus.

- With 60,000 log events, `HISTORY 200` held the loop for about 0.7 s, over three ticks. The load meter does not show this.
- A shell that cannot keep up is dropped, not waited for. Now it can hold the loop for 200 ms.

**4.5 Bound the worst tick.** After 4.3, measure again. Before the limit of 64 moves, wiping 300 loop-long takes while draining reached 98% of a tick on nut's PC. A cubieboard would overrun.

**For an FPGA:** `a5tick` is the part that could move. The window is about 1.7 MB at a 0.63 s round trip and a 20 s loop is about 15 MB, so it needs external RAM. The gate and sync use floating point, and could stay on a small processor beside it.

## Several players

See `A5TREAM-PLAN.md`. Its stage 1 can start once 3.1 is done.

## Handing it to Sonnet

- One item, or one lettered part, per thread, each on its own branch from `main`.
- One thread at a time, because they touch the same files.
- Write the failing test first, then the change, then run the full suite and commit.
- Stop and ask nut if a firm rule, the golden test or a file format would have to change.
- "Reviewed by Opus" means: stop after the commit, and leave the merge to an Opus thread.
