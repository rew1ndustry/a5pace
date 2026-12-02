# Comping: the method, for later development

Written 2026-12-02, after the first comping run on an a5pace space (a violin, a 76 second loop, a 56 note tune in two octaves, takes recorded over two days). The player judged it the best comping effort so far. The scripts in `tools/comping/` are the working prototype, not a finished tool: they are not installed, not covered by `make test`, and hold constants for that one session.

## What the player asked for

These are the requirements, in their final form. The first two attempts at the remainder tracks got them wrong, so keep the wording exact.

- Tuning is just intonation, never 12 tone equal temperament.
- One solo comp for each octave, lower and upper.
- Start from the least bad complete take, chosen together with how good its punch-in candidates are.
- Select for consistency of pitch and tone in each note, and otherwise for connected runs rather than patches of single notes.
- No note in a solo comp is ever cut. If neighbouring notes must overlap, let them.
- Remainder tracks hold only the notes not used in the solos that are within 10 cents. Each note sits where it was played, and the rest of the track is silence.
- If more than one passing note falls at the same place, they go on separate tracks, as many as it takes.
- The player expects the remainder tracks to be nearly empty: only the notes consistently got right.

## Running it

Needs numpy, sox, `a5export`, the YIN tracker in `~/arb/asp4/prod/pitch.py` and the MIDI reader in `~/bin/acomper`.

```
a5export DIR all --to /tmp/tl-export
python3 measure.py /tmp/tl-export /tmp/tl-passes.pkl
python3 comp.py /tmp/tl-passes.pkl OUTFOLDER
python3 remainder.py /tmp/tl-passes.pkl OUTFOLDER
```

- `measure.py` aligns the score to every loop pass of every take and measures each note. It took about 25 seconds for 96 takes.
- `comp.py` writes the two solos, a "longruns" version of each, `notes.csv` and `octaves.md`.
- `remainder.py` adds the remainder tracks and their rows in `notes.csv`. It refuses to run if its solo choice differs from the one in the folder.

Output is mono 24 bit FLAC, one loop long, at unity gain. Nothing is tuned, time shifted or level matched, and no existing file is overwritten. The session is only read, through `a5export`.

## The score

The score is a MIDI file with the same notes as the tune, plus a pitch bend before each note giving its just target in cents (bend range of 2 semitones). Every cents figure is the distance from that target.

The pitched bed of the session was measured and matched the targets within 0.1 cent. Check this on any new session: if the bed and the score disagree, the player is being judged against something they cannot hear.

## Measuring

- Frames are 10 ms apart, with a 2048 sample window. Frame times are window centres.
- Each pass is tried in both octaves, and the better fit decides which it is.
- Alignment is a dynamic program over the start frame of each score note, within 400 ms of its beat. It rewards frames at the target pitch and rises in level, and penalises distance from the beat.
- A note's frames must be within 0.6 semitone of its target.
- A note is then followed out to where its sound really starts and ends, wherever the beat is. Next to a repeated pitch this counts only if there is a silence between the two.
- Per note: median cents, wobble, drift, onset against the beat, length covered, level, the strengths of the first eight harmonics, and the harmonic to noise ratio.

## Choosing the solo

A rendition is usable if it is within 50 cents, covers at least 40% of its written length and starts within 350 ms of the beat.

Its cost is the sum of these faults, each capped:

- pitch: cents / 12
- steadiness: wobble / 10, plus drift / 30
- tone: weighted harmonic difference in dB from the median for that written note, / 4
- noise: shortfall in harmonic to noise ratio, / 6
- level: difference from the median in dB, / 6
- timing: onset error in ms / 100
- length: the uncovered fraction times 2.5

A wrong or absent note costs 30. A note taken from anywhere but the base take costs 1 more. A splice costs 5, plus extra for a jump in level or pitch, an overlap, a long gap or a slurred entry.

A complete take starts by 8 s, ends after 71.5 s and has at least 30 usable notes. For each complete take as base, a dynamic program finds the exact cheapest choice of take for every note. The cheapest base wins. Passes that are not complete can still give punch-ins.

The longruns version uses a splice cost of 9 and a borrowed note cost of 2. It gives fewer joins and weaker notes.

## Cutting and joining

- A run is consecutive score notes from one pass, copied as one piece.
- A piece runs from the start of its first note's sound to the end of its last note's, stopping only for 100 ms of silence, 50 ms of a different pitch, or the pass's own next note.
- Pieces are added together, so overlaps simply sound together. Fades are 10 ms in and 20 ms out, placed outside the note.
- Where the player slurred one note into the next there is no silence, and the join is at the change of pitch.

## Remainder tracks

- Every note in every pass that the matching solo did not use.
- It passes if at least 95% of its held frames are within 10 cents. The first and last 60 ms are not counted.
- No timing, tone or length test.
- Each note is copied alone, with at most 150 ms before it and 200 ms after. Passing notes slurred together in one pass stay joined.
- First fit into tracks, steadiest first. Check the track count against the largest number of pieces sounding at once.

Testing only the median pitch let through notes that wandered. On this session, of about 2,200 measured notes, 448 had a median within 10 cents, but only 123 held it for 95% of the time (both counted before removing the notes the solos used).

## Mistakes made, so they are not made again

- Matching loose pitch segments to the score found no more than 43 of 56 notes in any pass, so complete takes could not be told apart. Aligning the whole score to each pass fixed that.
- Onsets were first measured only near the beat. A note started almost a second early was scored as on time and had its start clipped. Re-measuring the rendered audio did not show it, because it used the same method.
- The first fix for that skipped repeated pitches, and the second was defeated by the unpitched frames of a bow attack. Test early entries on repeated notes.
- The outgoing note was trimmed where the next run came in. The player wants overlap, not cuts.
- "Good spares" were filtered on timing, tone and length, and joined into longer runs. The player wanted pitch alone, isolated notes and silence.

## Checks worth keeping

- Re-measure every rendered track and compare each note with what was planned.
- No chosen note's frames fall outside its copied piece.
- Remainder tracks have no non-silent sample outside a listed note.
- Look at what the head and tail of each piece contain: another pitch there means the edge went too far.
- Look at any overlap that is much longer than the rest. That is how the onset fault was found.

None of these replaces listening. Tone is judged only by harmonic balance, noise and level.

## Constants to remove before this is a tool

- Loop length 3648000 samples (`LOOP`).
- First take iteration 153 (`FIRST_ITER`).
- The score path (`MIDI_PATH`).
- The export name prefix `transylvanianLullaby_`.
- The special label for iteration 173, a long take holding many passes (`label`).
- Bars of four beats at 60 bpm, and a 56 note score in places.
- The gate floor of -50 dB for "sounding", and the completeness times of 8 s and 71.5 s.

## Ideas for development

- An `a5comp` tool that reads the session and takes directly, with no export step, and imports its results as muted takes.
- Take the score, loop and tempo from the session or the command line.
- Bring the pitch tracker and MIDI reader into this project, with tests on synthetic takes (known pitch errors, early entries, repeated notes, slurs).
- The splice cost still penalises overlap, which the player now allows. Try without that, but ask first: it changes the picks.
- A listening screen: each splice and each weak note, with the other candidates one key away, so that the player's ear can overrule the numbers and the weights can be learnt from those choices.
- A punch-in list that feeds straight back into the next recording session.
