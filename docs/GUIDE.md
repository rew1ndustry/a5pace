# For musicians and producers

This guide covers playing into a loop, sending live sound to someone else, and taking the audio out for a mix. You need Linux, a sound card, and headphones. It uses a terminal, and every command can be copied as it is.

There are two programs, and each works without the other:

- **a5pace** is a looper. Everything you play is kept as a take of its own, at its exact place in the loop.
- **a5tream** carries live sound between machines, and can keep a full-quality recording of both sides.

## What to expect

- **Timing in the loop is exact.** a5pace measures your sound card's delay at each start and takes it out, to about a sample.
- **You hear yourself through the sound card, not through a5pace.** Turn on direct monitoring on the card. A take comes back from the loop the next time round.
- **a5tream is one to two seconds behind.** You can listen, talk, and play in turn. You cannot play in time together.
- **Live sound over a slow line loses detail first, and has gaps only when that is not enough.** The recording that `both` keeps is completed afterwards, at full quality.
- **Nothing you record is thrown away when you mute, undo or wipe.** It only leaves the loop.

`SOUND.md` has the figures behind this.

## Playing into a loop

### Make a space

A space is a folder that holds one loop and all its takes. This one is four bars of 4/4 at 100, with a click:

```
a5create mysong mysong --sig 4/4 --bpm 100 --bars 4
```

Or give its length in seconds, without a click:

```
a5create mysong mysong --seconds 7.25
```

An audio file can also be the loop. See `CREATE.md`.

### Play

```
a5hell mysong --live
```

At the start you may hear a short coded tone: that is the delay being measured. The card needs a loopback for this, which a5pace switches by itself on a UR22C. After that the loop runs, and whatever you play opens the gate and is recorded.

The keys you need first:

- `l` records, `s` does not. The loop plays on either way.
- `u` takes the last take out of the loop.
- `m` mutes and `p` plays the take under the cursor, from its next start.
- `a` then `k` is keep mode: takes are stored, and go into the loop only when you say `p`.
- `h` goes back to how the loop was earlier.
- `q` leaves the window and the loop goes on. `Q` stops it.

`A5HELL-GUIDE.md` has all of them. `a5web mysong` shows the same in a browser.

### Set your levels

- Set the input on the card so that your loudest playing does not reach the top of the meter. Takes have 32 bits, so there is no need to record hot.
- In the loop, `+1.` makes a take one step louder and `-1.` one step quieter. A step is about 6 dB. The take itself is not changed.
- If the output has been brought down because the loop got loud, `z` brings it back up as far as it fits.

### If soft notes are missed, or bumps are recorded

The gate decides what becomes a take, and it can be tuned to your instrument and room. This takes a few minutes, once:

```
a5cal violin
```

See `CALIBRATION.md`. To be sure of keeping everything in the meantime, start the space with `a5start mysong --live --tape`, which also keeps the whole input in `mysong/tape`.

## Live sound to someone else

The person who invites you gives you a small settings file with a room and a password. `A5TREAM-START.md` goes from a new machine to the first sound.

### Set it up once

```
a5tream-setup.sh mylink
```

It lists your sound cards, shows your level, and asks how to reach the other side. Give `none` as a card to only send, or only hear.

### Use it

```
a5tream mylink
```

Ctrl-C stops it. From another terminal:

```
a5tream mylink --stop
```

Wear headphones, or the other side hears itself come back.

### Is it going well

While a link runs, one line on the terminal is written over twice a second:

```
0:12:05  in -18 dB  send 32 bit  hear 32 bit -21 dB  gaps 0.0 s
```

- `in` is your own level: the peak of the last second. 0 dB is the top.
- **`CLIP` means that your sound reached the top and was cut off.** Turn the input down at the card. Nothing later can repair it, and the recording has it too. It shows for 3 s, and after that `(clips 2)` keeps count.
- `send` is how many bits go out live. 32 is full quality. At 16, what is lost is 84 dB or more under the loudest moment; at 8, 36 dB or more. It says `idle` while you rest.
- `in ENDED` means that no sound comes from your card any more, or that it could not be opened. The other side hears nothing from you, but you still hear them.
- `hear` is the same for the other side, with its level. If `CLIP` is there, tell them: only they can turn it down.
- `gaps` is how much silence there has been because sound did not arrive. It should not keep rising.
- `to fill in` appears while your recording of the other side still lacks something.

A preamp can overload before the card's converter reaches its top. That sounds bad and shows no `CLIP`, so trust your ears too.

`-v` shows all the figures in lines instead, and `-q` shows none.

- If gaps keep coming, try `--buffer 3000`. You then hear the other side two seconds later, and the line has more time.
- If someone else needs your line, `--max 1000` keeps the sending under 1000 kbit/s.

While it runs, another terminal can ask for the same figures, or set the limit without stopping:

```
a5control mylink STATUS
a5control mylink MAX 1000
```

`CONTROL.md` has the rest.

Playing very quietly, under about -72 dB, is sent with little detail, though it is kept in full. `--idle 0` turns that off.

### The recording of both sides

With two cards chosen, a link keeps your sound and the other side's in `~/a5tream/mylink`, at full quality, and fills in afterwards what the line could not carry live.

- If you stop before both sides have everything, the link says `NOT COMPLETE`. Later, with the other side running, `a5tream mylink --finish` fills in the rest, without sound (`A5TREAM-LAUNCH.md`).
- Each side's recording begins when that side starts, not when the other joins. Start at 12:00, and someone who joins at 13:00 still gets your sound from 12:00, once the line has carried it.
- **So what you say or play while you are alone reaches whoever joins**, and so does everything from earlier times under the same name. Use a separate name, and so a separate store, for each person, and start only when you want to be recorded.
- It takes 2.8 GB an hour, and nothing is ever removed for you.
- After a crash or a power cut, start the same link again. It goes on filling in, and about the last second can be lost.

## For the producer

### Takes out of a loop

```
a5export mysong all
a5export mysong mix
a5export mysong loop
```

- `all` is every take as it was recorded, muted ones too, with no gain or pan.
- `mix` is the same for only the takes in the loop.
- `loop` is the loop as it sounds, in one file.

The files are 48 kHz FLAC, in `mysong/export`. Each take starts at the top of the loop and is a whole number of loops long, so they line up in any editor when placed at the same point. Gain and pan are not in the take files, so take the balance from `loop`, or make your own. See `EXPORT.md`.

### Takes into a loop

```
a5import mysong guide.wav --play
```

It must be wav or flac at 48 kHz, mono or stereo.

### What you can rely on

- A take is lossless, and is never changed after it is recorded.
- A take in which the card lost samples is marked damaged in the space's log. Nothing is patched over.
- Muting or removing a take takes out exactly what was added. Nothing builds up in the loop.

### From an a5tream recording

- Use the store, not what was heard live: the store is completed and checked, and the live sound may have gaps and fewer bits.
- Wait for `full=1`, or run `a5tream NAME --finish` until it says that both stores have everything.
- Each run in the store is a `.s32` file: raw 32 bit stereo at 48 kHz. With `sox` installed, this makes a wav of one:

```
sox -t raw -e signed -b 32 -L -r 48000 -c 2 RUN.s32 RUN.wav
```

- The two sides are separate files, each timed by its own sound card. They begin when each side was started. The owner's own `.map` file holds the computer's time of that, to the second (`include/a5keep.h`), which brings them close. Then line them up by ear, on a clap for example. Over a long recording they drift apart slightly: with the one headset we measured, about 60 ms an hour.

## If something is wrong

- **The start hangs on the tone:** the card's loopback is off, or another program has the card. `a5doctor` collects what is needed to find out.
- **"cannot open" a card:** another program has it. Close it, and start again.
- **Nothing from the other side:** check the room and password at both ends, to the letter.
- **The run died:** `RECOVER.md`. Takes up to that moment are normally still there.

## What has not been tried

- Cards other than the UR22C, a USB headset and a mainboard's own, and systems other than Linux.
- a5tream with a sound card started by name at both ends at once.
- Several players in one loop. That is planned, and is not built.
