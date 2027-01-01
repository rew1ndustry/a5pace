# a5tream: several players, one loop

Agreed with nut on 2026-12-23. The bit rates were measured on copies of 8 real takes. Nothing has been tried over a network, and the server's limits are unknown until the stage 2 test page. Ask nut before anything is sent to the server.

## The idea

- Each player runs their own a5pace on their own sound card. Nobody's audio ever waits for the network.
- A take goes into everyone else's loop as soon as it gets there, and is heard the next time round.
- When the line is slow, fewer bits are sent. The rest follow later, until everyone has the full master.
- Nothing that was sent is ever deleted. Mixing runs on top.

**The test for the whole system:** once everything has arrived and no take is waiting for the producer, every loop is identical, bit for bit. Your additive, shift-only loop makes that possible, because arrival order does not matter.

## The server is a store

The server is PHP and SQL, with no program of ours left running. So it is a **store**: players post to it and ask it what is new.

- **Home routers stop being a problem.** Everyone dials out to a web address, so playing over the internet comes early instead of last.
- **Each player uploads once**, however many are listening.
- **Latecomers and dropped lines are the same case.** The server numbers everything it receives, and a player asks for all after the last number they have.
- **The cost is a few seconds of delay.** Sound goes in bundles of a second or two, not one request per tick. The loop is the buffer, so this only matters if someone's loop reaches that spot within those seconds.
- **We sign and encrypt everything ourselves**, from the first version, with a password the players share, and do not rely on the connection for it.

**Space:** the server keeps everything up to a limit that nut sets. An hour of continuous stereo playing is about 820 MB at 32 bits, or 500 MB at 24. When it is full, it drops the oldest sound that every player already has, and never anything a player still lacks. If that frees nothing, new sound waits on the player's machine and everyone is told.

SQL holds the players, events and index. The sound goes in files beside it, because large blobs do not suit SQL.

Direct p2p comes later as a shortcut, with the same messages.

## Dropping bits

I measured copies of 8 of your real stereo takes, coded with FLAC one tick at a time:

- All 32 bits: 1830 kbit/s
- Top 24 bits: 1110 kbit/s
- Top 20 bits: 740 kbit/s
- Top 16 bits: 380 kbit/s
- Top 12 bits: 220 kbit/s, with little more to gain below that

Sending the top bits first and the rest later costs about 2% more than sending all at once, so nothing is sent twice.

**Example:** with 1 Mbit/s of upload, others hear you at about 20 bits, and the full master is there about a minute after a one-minute take.

For these early versions, bits are counted down from each tick's own peak. Counted from full scale, the quietest of the 8 takes would be silent at 12 bits.

## Cutoff depth

Yes, it is easy, because it is the same masking of low bits. The lowest 8 bits of your takes do not compress at all, so they are almost certainly noise. Cutting at 24 bits saves 40%.

- `DEPTH 24`: what you send stops at 24 bits, and that is the master for everyone.
- `DEPTH 24 LOCAL`: your own files stop there too.
- Your loop always plays the cut version, or it would differ from everyone else's.
- The default is 32, with nothing cut.

## Who controls the mix

**Basic mode:** each player mixes their own takes, and every loop follows.

**Produce mode:** there is one producer, who may or may not play. The creator of the space or the current producer names the next one. If both do at once, the one that reaches the server last counts.

- Players still choose loop or keep, as in basic mode.
- When a player puts a take in the mix, that **submits** it. At first only that player and the producer hear it.
- If the producer mixes it in, everyone hears it. Only the producer can edit it from then on.
- If the producer drops it, it is muted in the player's own loop too. It is not deleted, so the producer can still bring it back.
- A player can ask to drop a submitted take. Nothing changes until the producer agrees, and the producer can veto.
- The producer's shell has a list of what is waiting: new takes, and requests to drop.
- Wipe, undo and automix follow the same rule: in produce mode, a player's own become requests.

**Now or next time:** every mix change says which, as today. "Now" acts on the chip being played when the change arrives. "Next" waits for the start of the take.

**Late sound:** a mix change that arrives before its sound is kept, and applied as the sound comes in.

## Keep mode

- `KEEP SEND` (optimistic): the take is sent at the lowest priority, and arrives muted.
- `KEEP HOLD` (pessimistic): the take stays with you until you mix it in, then it is sent.
- Today, a take judged a bump or too quiet is thrown away when it ends. If part of it was already sent, it is kept, muted.

## How it works on your machine

**1. a5tream is a separate program beside a5pace.** Only a5tream touches the network, and a5pace's control port stays local.

**2. Sound travels in chips of one tick.** Each names the artist, take, tick and the bits it carries. Every full tick has a checksum.

**3. The sender adjusts itself.** If the queue grows, it drops bits at once. If the queue stays empty, it adds a step back. It sends mix changes first, then live sound, missing sound, the remaining bits, and muted takes last.

**4. Early sound is a draft.** a5pace adds the draft to the loop. When the rest arrives, it takes out the draft and adds the master, exactly. The take is filed only when complete, so takes stay immutable.

**5. No shared clock is needed.** Takes are placed by loop position, so differences between sound cards do not add up.

## Stages

Each stage is tested before the next one starts.

- **Stage 0, the clock.** Finish phase 3, then 4.1 to 4.4, in `POLISH-PLAN.md`. Arriving sound needs the reader thread from 4.3.
- **Stage 1, whose take is it.** Put the artist into every take reference: mix, undo, map, and both shells. Give each event an artist and that artist's own count. Test by merging two spaces on one machine.
- **Stage 1b, cutoff depth.** It is small and useful on its own.
- **Stage 2, the store.** First a small test page to learn the server's limits. Then the PHP and SQL, tested on this machine before it goes to the server. It gets its own folder and tables.
- **Stage 3, finished takes.** Two players through the server, both keep modes, and recovery after a cut line. This is the first version you could play with.
- **Stage 4, live and self-adjusting.** Takes are sent while being played, with bits dropped and filled in later.
- **Stage 5, produce mode.** Submitting, the producer's list, veto, and moving the role, in a5hell and a5web.
- **Stage 6, direct p2p.** A faster path for players who can reach each other, with the server as the fallback. The live line itself was built early, on 2026-12-28, as a program of its own (`A5TREAM.md`): direct sound to several listeners, the throttle, and a page that only introduces them. It does not touch the loop, the takes or the store.

**Envelopes later:** mix events carry a kind and a version, and unknown kinds are passed on. Envelopes must use integer arithmetic, or the loops would stop being identical.

**Who does what:** I would design the messages, the event format, the signing and stage 4 with Opus. Most of the rest can go to Sonnet, one item per thread.

## Ideas for a5muse, not decided (2026-12-31)

From a talk between James and Claude, after the two-way link (`a5tream both`) was built. Nothing here changes the stages above.

**No relay on the web server.** Live sound passed on by a server needs a program that stays running and handles UDP. Ordinary web hosting runs PHP only while it answers a request, and is unlikely to allow more. So what the server does must be possible in PHP and SQL alone. The terms of the account have not been checked.

**Several players, directly.** The meeting page could give each player the addresses of all the others, and the sound would go straight between them. For the server this is little work. `both` is made for two machines now, so the program needs more: an ear and a store for each of the others.

**The lines set the limit.** Live at full quality, each further player costs about 2.5 Mbit/s in each direction:

| players | each sends | each receives |
|---|---|---|
| 2 | 2.5 Mbit/s | 2.5 Mbit/s |
| 3 | 5 Mbit/s | 5 Mbit/s |
| 4 | 7.5 Mbit/s | 7.5 Mbit/s |

- A line of 5 Mbit/s is full with three players. After that the live sound has fewer bits, and the rest follows into the stores, as it does between two.
- Three or four players look possible. This is a calculation: more than two have not been tried.

**Where the store on the server helps.** With direct sound only, players must be there at the same time to get each other's recordings. The store of stage 2 removes that. Full quality is up to about 1.1 GB an hour for each player at that rate, so its space and traffic limits matter.

**If direct sound fails.** Some pairs of routers let nothing through, and there is no fallback for live sound. A small rented server of our own could run a relay, at some cost in money and delay. Wait for more trials between real homes first.

## Stage 1 design: whose take is it

These are settled, so that the items below fit together.

- **Players in a space** get a small number, kept in a new table `artists(n, id, name)`. Number 1 is always the owner of this copy. The numbers are local to one machine and are never sent; the 32-digit id is.
- **A take is named** `ITER@N OFF` in commands, and `ITER@N.TAKE` in the a5hell map language. Without `@N` it is one's own, so nothing changes for a single player.
- **Take ids and log numbers stay local.** They are never sent.
- **What players share is a new table** `events(artist, n, epoch, kind, v, take_artist, take_iter, take_off, now, body, PRIMARY KEY(artist, n))`. `n` counts that artist's own events from 1 without gaps. `epoch` is 0 until produce mode exists.
- **Kinds so far** are `take` (a finished take and the facts in its header) and `mix` (a take's new state, as the JSON the store already keeps). A kind or version we do not know is kept and passed on, never applied.
- **An event is made when a change is decided**, in the same transaction as its log row, not when the move is done.
- **Which mix event counts** for a take: the one with the highest `epoch`, then the highest `n`. In basic mode only events from the take's own artist count.
- **The log stays** as this machine's own journal. Undo, revert and history go on using it.

## Stage 1 items

One item per thread, in this order. The rules in `POLISH-PLAN.md` ("Before you call an item done") apply to these too.

**S1.1 The artists table.** Sonnet.

- Schema version 4, in `tools/schema.sql` and `asp_open`: add `artists`, and make a version 3 space version 4 the first time a writer opens it.
- `asp_take_find` and `asp_take_path` work for any artist in the table.
- Test: a version 3 space still opens, plays and keeps its takes. Work on a copy, never on a real space.

**S1.2 The core knows whose take it is.** Sonnet, reviewed by Opus.

- `LoopTake` gets the artist's number. `asp_core_mix`, the take list and the map carry it.
- Only one's own takes count for the starting iteration, undo, wipe, automix and the 90000 series.
- Test: two takes with the same iteration and second but different artists are mixed separately, and undo leaves the other player's take alone.

**S1.3 Commands and shells.** Sonnet.

- `ITER@N` in `MIX`, `TAKES`, `MAP` and `HISTORY`, in `a5mixer.c`, and in a5hell and a5web. Show the player's name or number only when a space has more than one.
- Test: `test_mixparse` gets the new forms, and every old form still gives what it gave.

**S1.4 Accept another player's take.** Sonnet.

- `asp_take_adopt` takes the artist as an argument. It still refuses a file whose header names someone else.
- `a5recover`, `a5export`, `a5peaks` and `a5rebuild` handle takes of several artists without mixing them up.
- Test: adopt a file made by a second artist, then recover, rebuild and export it.

**S1.5 The events table.** Opus.

- Write events for one's own takes and mix changes, and apply an event from someone else through the ordinary moves, now or next time.
- Applying the same event twice, or two in the wrong order, ends in the same loop.
- Test: events applied in several shuffled orders give the same loop checksum.

**S1.6 a5merge.** Sonnet, after S1.5.

- `a5merge DIR FROM` copies the takes and events that DIR lacks from another copy of the same space, by the calls that a5tream will use. It refuses a different space, and a space that is running.
- Test: two copies of one new space, each opened by its own artist, record different takes and mix them. After a merge each way, the loops are the same, sample for sample.

**S1b Cutoff depth, local part.** Sonnet, any time after 4.1.

- `DEPTH n LOCAL`, 16 to 32, default 32. The low bits are masked off each tick of input before it is recorded or put in the loop.
- The depth goes into the reserved part of the take header, 0 meaning 32, so old takes stay valid.
- `DEPTH n` without `LOCAL` is about sending, and is built with a5tream in stage 3.
- Test: with `DEPTH 24 LOCAL`, no stored sample has any of its lowest 8 bits set. With 32, `test_golden` gives the same sums.
