# Latency and quality: the figures

What happens to the sound in a5pace and a5tream: how late it is, what it can lose, and where. Measured figures say how they were measured. All sound is 48 kHz, 32 bit, stereo.

## In short

| | a5pace (the loop) | a5tream (the network) |
|---|---|---|
| Delay | 0.63 s round trip on a UR22C, measured and taken out | 1.4 s one way, plus cards and line |
| Place of a take or sample | right to about a sample | exact, counted from the sender's first sample |
| What can be lost | sound under the gate; samples, if the card's buffers run dry | low bits, or short stretches, when the line is too slow |
| Is a loss reported | yes, and the take is marked damaged | yes, in the figures |
| What is kept | every take, lossless | with `both`, everything from both sides, lossless |

## Latency in a5pace

The delay from a5pace's output, through the card and back to its input, is the round trip. It is long, and it does not matter to the timing of a take:

- At each start, a5pace plays a coded tone, hears it come back, and counts the samples between. This needs a loopback in the card, the driver or a cable.
- The loop is played ahead by that count, so what you play against it is stored where you heard it.
- On a UR22C, six runs gave 30118 to 30137 samples: 0.63 s, and 0.4 ms between the shortest and the longest. Each run measures its own. One measurement is right to about a sample.
- The number that the driver itself reports moved by about 600 samples in the same runs, so it is not used.

What a5pace does not do is play your own live sound back to you without delay. Listen to yourself through the card's direct monitoring, or in the room. A take is heard from the loop from its next time round.

With a microphone and a loudspeaker, the path through the air adds about 3 ms a metre. The loopback does not measure that.

Smaller card buffers shorten the round trip, and do not make the timing better. They do make it easier for a busy machine to lose samples, so the default is ALSA's own 500 ms.

## Latency in a5tream

a5tream plays what comes over a network, so it waits on purpose. The delay one way is the sum of these:

| part | how long |
|---|---|
| The recording card's buffer | up to 0.5 s as set, usually much less |
| Collecting a tick of sound | 0.2 s |
| The line | half of `rtt`: about 0.04 s on the satellite line we tried |
| The listener's buffer, `--buffer` | 1 s |
| Waiting for the listener's next tick | 0 to 0.2 s |
| The playing card's buffer | up to 0.5 s |

Measured for the program alone, with a pulse between two copies on one machine and no sound card. The delay stayed the same to the millisecond within a run:

| `--buffer` | `send` and `hear` | `both` |
|---|---|---|
| 1000 | 1.35 s | 1.44 s |
| 400 | 0.75 s | 0.84 s |

With `both` and a USB headset at one end, there and back was 3.43 s, and it did not move by a sample in an hour.

So a5tream is for listening to each other, talking, recording each other, and playing in turn. It is not for playing in time together.

### Choosing a buffer

- The buffer moves in steps of 200 ms. The least is 200, the most 10000.
- A short buffer leaves less time to ask for a lost packet again. 1000 was enough over a satellite line with a round trip of 86 ms.
- When sound comes too late, the buffer grows by itself, up to `--most` (5000). You then hear everything later than before, until a new stream begins.
- With `--most` the same as `--buffer` it never grows, and the sound keeps its place whatever is lost.

### Two clocks

Two sound cards never run at exactly the same speed. a5tream does not stretch sound to hide that. After some hours it puts in, or leaves out, a whole tick of 0.2 s, and counts it as `shifts`. In the test with the headset the clocks differed by 17 millionths, which is one tick in about three hours. The store is not affected: it is counted in the sender's own samples.

## Quality in a5pace

- **A take is what the card gave**, at 32 bits, in FLAC, which is lossless. It is never written over, and gain, pan and mute do not touch it.
- **Gain and pan are bit shifts.** One step is about 6 dB. A shift to the right drops the lowest bits of that take in the loop, and a shift to the left can clip, in the loop only.
- **The loop is a sum in 64 bits**, so it does not clip however many takes are in it, and removing a take removes exactly what was added.
- **The output is brought down in steps of 6 dB** when the sum would not fit in 32 bits, with a fade over 0.2 s. It stays down until you reset it (`z` in a5hell).
- **The gate decides what is recorded.** Sound that does not open it is not kept. Tune it with `a5cal` for your instrument, or keep the whole input as well with `a5pace run --tape`.
- **Lost samples are not hidden.** If the card's buffer overflows or runs dry, it is logged, the take in progress is ended and marked damaged, and the round trip is measured again.

## Quality in a5tream

### When the line is fast enough

All 32 bits arrive, and every sample is the one that was sent. This is checked in the tests, sample by sample.

### When it is not

The sender drops low bits first. Bits are counted down from the loudest moment of each short stretch, so quiet playing keeps its detail. What is dropped is at least this far under that moment:

| bits sent | the loss is at least this far down | line needed for live sound |
|---|---|---|
| 8 | 36 dB | not measured |
| 12 | 60 dB | 640 kbit/s |
| 16 | 84 dB | 1020 kbit/s |
| 24 | 132 dB | 1760 kbit/s |
| 32 | nothing is lost | 2060 kbit/s |

The speeds are the average of 20 s from each of 8 real takes, coded as `both` does it. Add up to 10% for the packets themselves, and an eighth that the sender keeps free for sending lost pieces again. Other music needs other speeds: noise and dense sound need more.

When not even 8 bits can be there in time, that stretch is silence. A gap has the length of what it replaces, so the sound after it is in its right place. The shortest gap is 200 ms with `send` and `hear`, and 3.3 ms with `both`.

### Quiet passages with `both`

When your input stays under about -72 dB for 3 s, `both` sends it live with the fewest bits, and uses the line to complete the store. The store gets the quiet passage in full. If you play very quietly and want it heard in full too, turn this off with `--idle 0`.

### Live sound and the store

With `both`, what you hear is what came in time. What is kept is completed afterwards, until both sides hold all 32 bits of both sides' sound, each block checked by its sum. **Judge a performance by the store, not by what you heard live.** A link stopped too soon says `NOT COMPLETE`, and `--finish` fills in the rest (`A5TREAM-LAUNCH.md`).

The exceptions are in "Limits" in `A5TREAM-DUPLEX.md`. The main one: after a crash or a power cut, about the last second can be missing.

## Reading the figures

On a terminal, a5tream shows the main ones in one line (see `GUIDE.md`). `-v` prints all of them every second instead:

- `bits`: how many bits the last sound had. 32 is all.
- `gaps`: ticks of 0.2 s that were silence because nothing came. `missing`, with `both`: blocks of 3.3 ms that were silence inside the others.
- `buffer` and `ahead`: how long the buffer is, and how much is in it, in ticks of 0.2 s. `ahead` near 0 means it is about to run dry.
- `shifts`: how often the sound was moved by whole ticks.
- `rtt`: there and back on the line, in ms. It is not the delay of the sound.
- `held`: how long packets wait on the way because the line is full, in ms. `lost`: packets lost in a thousand.
- `whole`, `part`, `none`: the other side's blocks in your store that are complete, lack low bits, or are not there. `full=1`: you lack nothing that the other side has.

In a5pace, `a5control DIR LINE` shows the measured round trip as `lat`, and `a5control DIR STATE` shows it in samples.
