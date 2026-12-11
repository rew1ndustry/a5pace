# Notation: Transylvanian Lullaby scores and score video

This is the prototype notation code made for the Transylvanian Lullaby arrangement. It lives in `tools/notation/`. It is not part of the a5pace build, and `make test` does not touch it.

There was no notation software on the machine (no LilyPond, no MuseScore), so these scripts draw the staves themselves with reportlab, using the Noto Music font for the clefs and accidentals.

## What is in tools/notation

- `a5bassscore.py`: writes the double bass part as a landscape A4 PDF.
- `a5scorevideo.py`: draws four staves with a moving cursor and writes an mp4 with the audio. The whole piece (bars 1 to 84) scrolls: the system holding the cursor is always the top line, the next system sits below it, and the area is blank after the last one.
- `gen.py`, `chords.py`, `just.py`, `just_harm.py`: the arrangement generators the two scripts import (chord detection and chart, bass line, just-intonation retuning, harmony line). `just_harm.py` builds the final version, with the harmony bass and the solo violin ending.

## Running them

The paths inside are still the ones from the original session (the beds folder is `~/Desktop/transylvanianLullabyBeds/`), so check them before reuse.

Bass PDF, written pitch an octave up, tenor clef where the part rises:

```
cd ~/arb/asp5/tools/notation
python3 a5bassscore.py ~/Desktop/transylvanianLullabyBeds/Transylvanian_Lullaby_bass_Fminor.pdf
```

Score video of the whole piece. First save sample frames at given seconds (to `scratch/notation/sample-N.png`), then make the video, which takes about a minute:

```
python3 a5scorevideo.py pages 10 45 150
python3 a5scorevideo.py ~/Desktop/transylvanianLullabyBeds/Transylvanian_Lullaby_full_score.mp4
```

The work files go to `~/arb/asp5/scratch/notation/`, which git ignores.

## What it does

- Reads the note data from the MIDI files (`Transylvanian_Lullaby_Swing_just_soloEnding_*.mid`) and the tempo map in them, so the cursor stays in step with the audio.
- Rounds the rhythm to 16ths and writes swung offbeats as eighths. Notes have flags, not beams.
- Four-flat F minor signature, accidentals following the bar, ties across bar lines.
- Rapid repeats of one pitch (the slow-section tremolo) become one note with three slashes. Staves that rise above A6 are written an octave lower with an 8va sign for that system. Arco and pizz. are marked on the bass.
- The comp part is split by onset into an upper and a lower staff, so double stops show on two staves.
- The cursor is a red line, and each sounding notehead is drawn red over the page image.

## Known limits

- No beams, no tuplets, no tremolo marks, and no tempo markings on the staff.
- The audio file path is fixed in the script (the trimmed bed14 render), and the bars shown stop at bar 84.
- The comp part is machine generated, so some bars look busy.
- Checked by looking at sample frames and pages only, not by watching the full video.

## Lessons from the same session

- REAPER renders can crash if the sound card is in use, so do not run them while audio is open.
- Items in a generated RPP must have `LOOP 0`. With `LOOP 1` and an item longer than its MIDI, the opening of the piece replays after the end.
