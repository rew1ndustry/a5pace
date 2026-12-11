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

## a5scoremidi.py: a score overlay for any MIDI files

This is the general tool. It reads MIDI files named in a JSON config, engraves them as staves, and writes a video with one row of score in the bottom half of the frame. The score scrolls smoothly from right to left under a fixed red cursor at one eighth of the width from the left. The clefs, key signature and staff names stay put on the left. The top half of the frame is empty, so a video can go underneath later.

Run it from `tools/notation/`:

```
python3 a5scoremidi.py tl_soloEnding.json --sample 10 60 150
python3 a5scoremidi.py tl_soloEnding.json --out overlay.mp4 --alpha-out overlay_alpha.webm
```

- `--sample SEC ...` saves a still frame at each time to `scratch/notation/scoremidi/sample-N.png`, to check the look first.
- `--out` writes white notation on black with the audio. `--alpha-out` writes the same frames as VP9 with a transparent background and no audio, to lay over a video in an editor.
- `--color R,G,B` changes the notation colour (default white). `--px-per-beat N` changes the scroll scale (default 120). `--fps N` changes the frame rate (default 30).

The config file has these keys. Paths are relative to the config file, and `~` works.

- `title`, `audio` (optional, sets the video length and the sound), `tempo_from` (the MIDI file whose tempo map and time signature are used; default the first staff's first file).
- `key`: the number of flats as a negative number, or sharps as a positive one (F minor is -4, G major is 1).
- `swing`: true writes swung offbeats as straight eighths.
- `chords`: a text file of lines `bar: chord [chord]`. `tl_chords.txt` is an example.
- `cursor_x`, `color`, `cursor_color`, `px_per_beat`, `fps`, `ottava_above` (default 84; a treble part that goes above this is written an octave lower with an 8va sign, per four bars).
- `staves`: a list, one per staff, each with `name`, `files` (one or more MIDI files joined onto the staff), and optionally `clef` (`treble`, `bass` or `auto`), `transpose` (semitones written above the sound, for example 12 for double bass), `voice` (`all`, `upper` or `lower`, to split chords across two staves), `tremolo` (true joins rapid repeats into one slashed note), `shortest` (the shortest written note in beats; 0.5 for chops), `tags` (a label per file, such as `pizz.` and `arco`, shown when it changes), `ottava` (false turns the 8va off).

Limits: one time signature for the whole piece, no beams or tuplets, no key changes, and treble and bass clefs only. Rhythm is rounded to 16ths.

## Known limits

- No beams, no tuplets, and no tempo markings on the staff.
- The audio file path is fixed in the script (the trimmed bed14 render), and the bars shown stop at bar 84.
- The comp part is machine generated, so some bars look busy.
- Checked by looking at sample frames and pages only, not by watching the full video.

## Lessons from the same session

- REAPER renders can crash if the sound card is in use, so do not run them while audio is open.
- Items in a generated RPP must have `LOOP 0`. With `LOOP 1` and an item longer than its MIDI, the opening of the piece replays after the end.

## pdf2midi: MIDI from a LilyPond score PDF

`tools/notation/pdf2midi/` reads a vector score PDF made by LilyPond (the Emmentaler music font) and writes a MIDI file. It does not use a picture of the page. PyMuPDF gives the exact position of every notehead, rest, accidental, stem, beam, flag and barline, so pitch comes from the head's position against its five staff lines, and the note length from the head shape, flags and beams.

- `a5pdfstaves.py` finds the staves, glyphs, stems, beams and barlines on a page. `a5pdfrhythm.py` turns them into note and rest events. `a5pdfnotes.py` adds pitch, accidentals, ties, dynamics and staccato. `a5pdf2midi.py` writes the MIDI file.
- The check is that every bar of every staff adds up to its time signature. On the Bella Ciao conducteur they all do, apart from the one-beat pickup bar.
- The paths and the instrument list (ten staves, one system per page, 4/4, G minor) are written into the scripts for that one score. A different score needs those edited.
- Ignored: slurs, hairpins, lyrics, repeats and tempo words. The tempo is set by hand in `a5pdf2midi.py` (108 bpm, then slowing over the last five bars).
