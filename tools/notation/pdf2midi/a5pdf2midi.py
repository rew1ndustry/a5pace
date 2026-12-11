import collections
import json

import fitz
import mido

import a5pdfstaves as omr2
from a5pdfstaves import doc, NAMES, staff_of
import a5pdfnotes as omr4

OUT = '/home/nut/Desktop/bella_ciao/Bella_Ciao_conducteur.mid'
PPQ = 480
CHANNEL = [0, 1, 2, 3, 4, 5, 6, 7, 8, 10]
PROGRAM = [24, 24, 24, 52, 52, 52, 0, 0, 40, 42]
TRACK_NAMES = ['Guitar 1', 'Guitar 2', 'Guitar 3', 'Soprano (choir)', 'Alto (choir)', 'Baritone (choir)', 'Piano RH', 'Piano LH', 'Violins 1', 'Cellos']
BPM = 108


# pizz. and arco marks as (staff index, page, x) in italic text above a staff
def string_marks():
    marks = []

    for pn, page in enumerate(doc):
        staves = omr2.find_staves(page, page.get_drawings())
        raw = page.get_text("dict")

        for b in raw["blocks"]:
            for l in b.get("lines", []):
                for s in l["spans"]:
                    text = s["text"].strip()

                    if text in ('pizz.', 'arco') and 'Italic' in s["font"]:
                        y = (s["bbox"][1] + s["bbox"][3]) / 2
                        below = [i for i, st in enumerate(staves) if -3 < st['top'] - y < 34]
                        index = min(below, key=lambda i: staves[i]['top'] - y) if below else None

                        if index is not None:
                            marks.append((index, pn, s["bbox"][0], text))

    return marks


# the tempo, slowing down over the last bars (rall. molto)
def tempo_track(total_beats, last_bar_start):
    track = mido.MidiTrack()
    track.append(mido.MetaMessage('track_name', name='Tempo', time=0))
    track.append(mido.MetaMessage('time_signature', numerator=4, denominator=4, time=0))
    events = [(0.0, BPM)]
    slow = [100, 92, 82, 72, 62]

    for k, bpm in enumerate(slow):
        events.append((last_bar_start + 4 * k, bpm))

    last = 0

    for beat, bpm in events:
        tick = round(beat * PPQ)
        track.append(mido.MetaMessage('set_tempo', tempo=mido.bpm2tempo(bpm), time=tick - last))
        last = tick

    return track


def main():
    result = omr4.main()
    marks = string_marks()
    by_staff = collections.defaultdict(list)

    for index, n in result:
        by_staff[index].append(n)

    mid = mido.MidiFile(type=1, ticks_per_beat=PPQ)
    last_start = max(n['start'] for i, n in result)
    final_bar = 1.0 + 4 * 67
    mid.tracks.append(tempo_track(last_start + 4, final_bar))

    for index in range(len(NAMES)):
        notes = sorted(by_staff[index], key=lambda n: (n['start'], n['midi']))
        channel = CHANNEL[index]
        events = []
        events.append((0, 0, mido.Message('program_change', channel=channel, program=PROGRAM[index])))

        # bowing changes for the strings
        for staff_index, pn, x, text in marks:
            if staff_index != index:
                continue

            page_notes = [n for n in notes if n['page'] == pn and n['x'] >= x - 4]

            if not page_notes:
                continue

            when = min(page_notes, key=lambda n: n['start'])['start']
            program = 45 if text == 'pizz.' else (40 if index == 8 else 42)
            events.append((round(when * PPQ) - 1, 0, mido.Message('program_change', channel=channel, program=program)))

        for n in notes:
            start = round(n['start'] * PPQ)
            length = n['dur'] * (0.5 if n['short'] else 0.96)
            end = max(round((n['start'] + length) * PPQ), start + 1)
            velocity = n['vel']
            events.append((start, 2, mido.Message('note_on', channel=channel, note=n['midi'], velocity=velocity)))
            events.append((end, 1, mido.Message('note_off', channel=channel, note=n['midi'], velocity=0)))

        events.sort(key=lambda e: (e[0], e[1]))
        track = mido.MidiTrack()
        track.append(mido.MetaMessage('track_name', name=TRACK_NAMES[index], time=0))
        last = 0

        for tick, order, msg in events:
            msg.time = tick - last
            track.append(msg)
            last = tick

        mid.tracks.append(track)

    mid.save(OUT)
    print('wrote', OUT, 'marks', [(m[0], m[1] + 1, m[3]) for m in marks])


if __name__ == '__main__':
    main()
