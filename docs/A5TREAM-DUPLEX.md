# a5tream both ways, with a store

Agreed with James on 2026-12-31. Branch `a5tream-duplex`. `a5tream both` runs, and was tried on 2026-12-31 with test sound between two machines: 60 s both ways over the home network and over a satellite line with no gaps, and then on that line at 1000 kbit/s, with one side frozen for 4 s, killed and started again. Each time both stores ended the same. Then an hour with a real card at one end: a low-cost USB headset with its microphone tucked into the right earpiece, so that quiet chirps went there and came back.

- No gap and no missing block in the hour, in either direction.
- The round trip was 3.43 s, most of it buffers, and stayed in the same place to the sample.
- The headset's clock ran 17 millionths slow against the other machine's. That is one tick of 0.2 s in about three hours.
- Both stores were the same afterwards.

Not tried yet: cards at both ends, a full disk, and a far site.

```
a5tream both --store DIR [options] < sound > sound
```

With one other side. The settings file, `--peer`, `--meet` and the rest are as for `send` and `hear`.

## The parts

- `a5both.c`: threads, clock, packets, and what goes first.
- `a5say`: what goes into the next packet, and with how many bits.
- `a5ear`: the listener's buffer, in blocks.
- `a5fill`: asks for what the store lacks, and answers the other side.
- `a5keep`: the store. `a5pack`: blocks to packets. `a5net`: shared with `send` and `hear`.

## Limits

- Two machines to a room.
- One run is 31 hours at most. After that the sound is still sent, but not stored.
- After a kill, the other side may hold up to a second that the killed side has lost. It keeps that, at the bits it came with.
- After a power cut, a few blocks of the last second of one's own sound can be missing in the middle. If the other side has them it keeps them, but they are not sent back, so the two stores differ there.
- The store takes 1.4 GB an hour for each direction.

## What it must do

- Sound goes both ways at once, sample accurate. Every sample keeps its sender's own number, and nothing is stretched.
- Silence is played only where sound could not be there in time.
- Each packet has as many low bits masked as the line needs.
- Both sides keep everything in a store. The missing bits follow when there is room, until both sides have the master, bit for bit.

## Rules

- Live sound goes first. Filling in gets what is left of the line.
- **Idle:** when the input stays below a set level for a few seconds, live sound drops to the fewest bits, and filling in gets the rest. The quiet sound is stored in full and filled in like any other.
- Live sound never waits for the disk.
- The store survives a kill and a power cut, and loses about a second of one's own sound at most.
- a5pace is not touched. Finished runs can become takes later.

## Blocks and packets

A block is 160 frames (3.3 ms), 60 to a tick. Even with all 32 bits it fits in one packet, so a packet never needs another one to be decoded. With fewer bits, one packet carries several blocks. One packet has one mask.

Measured on 20 s of each of 8 real takes, in kbit/s, without packet heads:

| Frames coded together | 12 bits | 16 bits | 24 bits | 32 bits |
|---|---|---|---|---|
| 160 | 643 | 1017 | 1762 | 2059 |
| 480 | 591 | 966 | 1717 | 2032 |
| 1200 | 562 | 936 | 1690 | 2026 |
| 9600 (a tick, as today) | 480 | 846 | 1603 | 2038 |

Bits are counted down from the peak of what is coded together, so the rows of fewer bits are not exactly the same sound.

Low bits that are sent later go as they are, because they do not compress. Sending 12 bits first and the rest later took about 1% more than all at once, and 8 bits first about 5% more.

## Who does what

- Opus: packets, both ways in one program, the throttle, filling in. Review and merging.
- Sonnet: the store (`include/a5keep.h`), the two-way, cut and kill tests, `streamcheck`, and the user docs.

## The main test

Two programs send to each other over `bin/a5line`, which is slowed, cut, and one program is killed midway. Once idle, each store holds the other side's sound exactly as the other side's own store holds it. After a kill, the original is what the killed side's store holds when it is started again.
