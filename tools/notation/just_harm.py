import base64
import math
import random
import re
import uuid
from itertools import combinations, product

import mido

import gen
from gen import ARCO, PIZZ, near, parse, tones, JAZZ_POOLS

gen.MELODY = True
gen.JAZZ = True

BASE = '/home/nut/Desktop/transylvanianLullabyBeds/'
FOLDER = BASE + 'reaperBed/'
SOURCE = FOLDER + 'transylvanianLullabyReaperBed-outroF.RPP'
TARGET = FOLDER + 'transylvanianLullabyReaperBed-just-soloEnding.RPP'
PPQ = 480

# one MIDI channel per pitch class, so each can keep its own fixed bend
CHANNELS = [0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 11, 12, 13, 14, 15]

# just ratios to F, keyed by pitch class (C = 0)
RATIOS = {
    5: (1, 1), 6: (16, 15), 7: (9, 8), 8: (6, 5), 9: (5, 4), 10: (4, 3),
    11: (45, 32), 0: (3, 2), 1: (8, 5), 2: (27, 16), 3: (16, 9), 4: (15, 8),
}

JAZZ_RANDOM = random.Random(31)


# cents off equal temperament for a pitch class, with F fixed
def offset(pc):
    num, den = RATIOS[pc]
    return 1200 * math.log2(num / den) - 100 * ((pc - 5) % 12)


# turn (beat, note, length, velocity, extra) notes into tuned raw events
def tuned_events(notes, program, swell=False):
    events = []
    used = sorted({note % 12 for beat, note, length, velocity in notes})

    for pc in used:
        channel = CHANNELS[pc]
        bend = 8192 + round(offset(pc) / 200 * 8192)

        for control, value in ((101, 0), (100, 0), (6, 2), (38, 0)):
            events.append((0, 0, 0xB0 | channel, control, value))

        events.append((0, 0, 0xC0 | channel, program, 0))
        events.append((0, 0, 0xE0 | channel, bend & 127, bend >> 7))

    for beat, note, length, velocity in notes:
        channel = CHANNELS[note % 12]
        on = round(beat * PPQ)
        off = max(round((beat + length) * PPQ), on + 1)

        if swell:
            # a gentle ramp in small steps, so the volume never jumps
            steps = max(int(length * 4), 2)
            low = 100
            peak = 116 if length >= 1.5 else 108

            for step in range(steps + 1):
                where = step / steps
                shape = where / 0.7 if where < 0.7 else 1 - (where - 0.7) / 0.3 * 0.7
                value = round(low + (peak - low) * max(shape, 0))
                events.append((on + round(where * length * PPQ), 2, 0xB0 | channel, 11, value))

        events.append((on, 3, 0x90 | channel, note, int(velocity)))
        events.append((off, 1, 0x80 | channel, note, 0))

    end = max(item[0] for item in events) + 3

    for pc in used:
        events.append((end, 4, 0xB0 | CHANNELS[pc], 123, 0))

    events.sort(key=lambda item: (item[0], item[1]))
    return events


# write events as lines for a Reaper MIDI source
def reaper_lines(events):
    lines = []
    last = 0

    for tick, order, status, one, two in events:
        lines.append(f'        E {tick - last} {status:02x} {one:02x} {two:02x}\r\n')
        last = tick

    return lines


# write a standard MIDI file with the tempo map and these events
def write_midi(filename, events, name):
    old = mido.MidiFile(BASE + 'Transylvanian_Lullaby_Swing_Violin.mid')
    mid = mido.MidiFile(type=1, ticks_per_beat=PPQ)
    tempo = mido.MidiTrack()

    for message in old.tracks[0]:
        tempo.append(message.copy())

    mid.tracks.append(tempo)
    track = mido.MidiTrack()
    track.append(mido.MetaMessage('track_name', name=name, time=0))
    last = 0

    for tick, order, status, one, two in events:
        kind = status & 0xF0
        channel = status & 0x0F
        delta = tick - last
        last = tick

        if kind == 0xC0:
            track.append(mido.Message('program_change', channel=channel, program=one, time=delta))
        elif kind == 0xB0:
            track.append(mido.Message('control_change', channel=channel, control=one, value=two, time=delta))
        elif kind == 0xE0:
            track.append(mido.Message('pitchwheel', channel=channel, pitch=(one | (two << 7)) - 8192, time=delta))
        elif kind == 0x90:
            track.append(mido.Message('note_on', channel=channel, note=one, velocity=two, time=delta))
        else:
            track.append(mido.Message('note_off', channel=channel, note=one, velocity=0, time=delta))

    track.append(mido.MetaMessage('end_of_track', time=0))
    mid.tracks.append(track)
    mid.save(BASE + filename)


# a fresh Reaper style GUID
def guid():
    return '{' + str(uuid.uuid4()).upper() + '}'


# replace the MIDI events of one track block
def put_events(block, events):
    head, rest = block.split('        E ', 1)
    tail = rest[rest.index('        CCINTERP 32\r\n        CHASE_CC_TAKEOFFS'):]
    return head + ''.join(reaper_lines(events)) + tail


# copy a track block under a new name, identity and events
def make_track(block, old_name, name, events, item_id):
    track_guid = guid()
    block = re.sub(r'(<TRACK )\{[0-9A-F-]+\}', lambda m: m.group(1) + track_guid, block, count=1)
    block = re.sub(r'(TRACKID )\{[0-9A-F-]+\}', lambda m: m.group(1) + track_guid, block)

    for key in ('FXID', 'IGUID', 'POOLEDEVTS'):
        block = re.sub(r'(%s )\{[0-9A-F-]+\}' % key, lambda m: m.group(1) + guid(), block)

    block = re.sub(r'(\n\s+GUID )\{[0-9A-F-]+\}', lambda m: m.group(1) + guid(), block)
    block = block.replace('NAME ' + old_name, 'NAME ' + name)
    block = re.sub(r'IID \d+', f'IID {item_id}', block)
    old_text = base64.b64encode(b'\xff\x03' + old_name.encode()).decode()
    block = block.replace(old_text, base64.b64encode(b'\xff\x03' + name.encode()).decode())
    block = block.replace('<X 0 0 0 0 3 ' + old_name, '<X 0 0 0 0 3 ' + name)
    return put_events(block, events).replace('LENGTH 202.224026', 'LENGTH 212.224026')


# a bowed tremolo on a set of notes, as many short strokes
def tremolo(out, start, length, pitches, velocity, step=0.1):
    count = max(int(length / step), 1)

    for index in range(count):
        position = start + index * step
        edge = min(index / max(count - 1, 1), 1 - index / max(count - 1, 1))
        level = int(velocity * (0.8 + 0.4 * edge) + JAZZ_RANDOM.randint(-3, 3))

        for pitch in pitches:
            out.append((position, pitch, step * 0.96, max(min(level, 100), 25)))


# slow sections: violin takes the right hand, long notes as tremolo, at most two notes at once
def comp_slow(notes, first, last):
    out = []
    groups = {}

    for b, n, d in gen.upper_notes(notes, first, last):
        if n <= 91:
            groups.setdefault(round(b, 3), []).append((n, d))

    for start, found in sorted(groups.items()):
        found.sort()
        keep = found[-2:]

        for n, d in keep:
            pass

        longest = max(d for n, d in keep)
        longs = [n for n, d in keep if d >= 1.4]
        shorts = [(n, d) for n, d in keep if d < 1.4]

        if longs:
            tremolo(out, start, max(d for n, d in keep if d >= 1.4), longs, 58)

        for n, d in shorts:
            out.append((start, n, max(d * 0.95, 0.06), 64 + JAZZ_RANDOM.randint(-4, 4)))

    return out


# a two note double stop for a chord: third and seventh first, easy intervals, clear of the melody
def duo_grip(name, previous, start):
    root, quality = parse(name)
    pool = [(root + step) % 12 for step in JAZZ_POOLS[quality]]
    heard = gen.violin_pcs(start, start + 0.6)
    best = None

    for combo in combinations(pool, 2):
        for octaves in product((4, 5), repeat=2):
            chosen = sorted(pc + 12 * (octave + 1) for pc, octave in zip(combo, octaves))
            gap = chosen[1] - chosen[0]

            if chosen[0] < 60 or chosen[1] > 81 or not 3 <= gap <= 9:
                continue

            cost = 0.35 * abs(chosen[1] - 71)

            if previous:
                cost += sum(abs(a - b) for a, b in zip(chosen, previous))

            if pool[0] not in combo:
                cost += 6

            if pool[1] not in combo:
                cost += 5

            for pc in combo:
                for heard_pc in heard:
                    if (pc - heard_pc) % 12 in (1, 11):
                        cost += 7

            if best is None or cost < best[0]:
                best = (cost, chosen)

    return best[1]


# swing comping for the violin: double stop chops and slurred arpeggio runs
def comp_swing(chart, run_bars):
    out = []
    previous = None

    patterns = [
        [(1, 'c'), (3, 'c'), (1.67, 'g'), (3.67, 'g')],
        [(1, 'c'), (1.67, 'a'), (3, 'c')],
        [(1, 'c'), (3, 'c'), (3.67, 'a')],
        [(0, 's'), (1.67, 'a'), (3, 'c')],
        [(1, 'c'), (3, 'c'), (1.67, 'g'), (3.67, 'g')],
        [(1, 'c'), (2.67, 'a'), (3, 'c')],
        [(1, 'c'), (1.67, 'a'), (3, 'c'), (3.67, 'a')],
        [(1, 'c'), (3, 'c'), (3.67, 'a')],
    ]
    kinds = ['scale', 'arp', 'enclose', 'arp', 'scale', 'enclose']
    counter = 0

    for bar in range(24, 76):
        one, two = chart[bar]
        start = (bar - 1) * 4
        hits = list(patterns[(bar - 24) % 8])

        if bar in run_bars:
            offset_beats, count = run_bars[bar]
            next_chord = chart.get(bar + 1, chart[bar])[0]
            target = near(tones(next_chord)[1], 72)
            kind = kinds[counter % len(kinds)]
            counter += 1
            direction = 1 if kind != 'scale' else (1 if bar % 8 in (1, 3, 7) else -1)
            span = 2.0 if offset_beats < 3 else 1.0
            pitches = gen.jazz_run(two, count, target, kind, direction)

            for index, pitch in enumerate(pitches):
                position = start + offset_beats + index * span / count
                out.append((position, max(min(pitch, 88), 55), span / count * 0.98, 62 + 3 * index))

            window = (start + offset_beats - 0.01, start + offset_beats + span)
            hits = [(b, k) for b, k in hits if not (window[0] <= start + b < window[1])]

            if not any(k == 'c' for b, k in hits):
                hits = [(1 if offset_beats > 1 else 3, 'c')]

        for beat, kind in hits:
            chord = one if beat < 2 else two
            shape = duo_grip(chord, previous, start + beat)

            if kind in ('c', 'a', 's'):
                previous = shape

            if kind == 'g':
                out.append((start + beat, shape[1], 0.1, 34 + JAZZ_RANDOM.randint(-3, 3)))
                continue

            level = {'c': 74, 'a': 62, 's': 52}[kind] + JAZZ_RANDOM.randint(-4, 4)
            length = {'c': 0.16, 'a': 0.14, 's': 0.12}[kind]

            for pitch in shape:
                out.append((start + beat, pitch, length, level))

    return out


# the bass in two parts, with the melody smoothed so it is not bitten off
def bass_parts(bass):
    pizz = [(b, n, d, v) for b, c, n, d, v in sorted(bass) if c == PIZZ]
    arco = [(b, n, d, v) for b, c, n, d, v in sorted(bass) if c == ARCO]
    melody = [item for item in arco if 235 <= item[0] < 300]
    rest = [item for item in arco if not 235 <= item[0] < 300]
    smooth = []

    for index, (b, n, d, v) in enumerate(melody):
        length = d

        if index + 1 < len(melody):
            following = melody[index + 1]
            gap = following[0] - (b + d - 0.03)

            if gap < 0.08:
                length = following[0] - b + (0.14 if following[1] != n else -0.03)

        smooth.append((b, n, length, 100 if d < 1.5 else 96))

    return pizz, sorted(rest + smooth)


# GM contrabass will not sound above A3, so the audio render drops those notes an octave
def fold_down(notes):
    return [(b, n - 12 if n > 57 else n, d, v) for b, n, d, v in notes]


# the melody the violin plays low in the last swing verse (same pitches as swing verse one)
def low_melody():
    gen.load_violin()
    source = [(a + 128, b + 128, n) for a, b, n in gen.VIOLIN_NOTES if 107 <= a < 171]
    kept = [item for item in gen.VIOLIN_NOTES if not 235 <= item[0] < 299]
    gen.VIOLIN_NOTES[:] = sorted(kept + source)
    return source


# how well a bass note sits under a melody note: low cost for thirds and sixths
def clash(bass_note, melody_note):
    cost = {0: 2.5, 1: 8, 2: 6, 3: 0, 4: 0, 5: 1, 6: 7, 7: 1, 8: 0, 9: 0, 10: 2, 11: 8}
    return cost[(melody_note - bass_note) % 12]


# the harmony part: chord tones from C2 to G3, smooth, thirds and sixths under the melody
def harmony_line(chart, melody, low=36, high=55):
    points = [float(b) for b in range(236, 299, 2)]

    def chord_at(beat):
        bar = int(beat // 4) + 1
        pair = chart.get(bar, chart.get(bar - 1, ('Fm', 'Fm')))
        return pair[0] if beat % 4 < 2 else pair[1]

    choices = []

    for index, beat in enumerate(points):
        stop = points[index + 1] if index + 1 < len(points) else 299
        under = [n for a, b, n in melody if a < stop and b > beat]
        pcs = gen.tones(chord_at(beat))
        options = [p for p in range(low, high + 1) if p % 12 in pcs]
        choices.append((beat, stop, under, options))

    best = [{p: (0.3 * abs(p - (choices[0][2][0] - 15)) + sum(clash(p, m) for m in choices[0][2]), None) for p in choices[0][3]}]

    for index in range(1, len(choices)):
        row = {}
        beat, stop, under, options = choices[index]

        for p in options:
            own = 0.3 * abs(p - (under[0] - 15)) + sum(clash(p, m) for m in under) / len(under)
            move = min((cost + abs(p - q) * 1.0 + (9 if p == q else 0), q) for q, (cost, back) in best[-1].items())
            row[p] = (own + move[0], move[1])

        best.append(row)

    pitch = min(best[-1], key=lambda p: best[-1][p][0])
    path = []

    for index in range(len(choices) - 1, -1, -1):
        path.append(pitch)
        pitch = best[index][pitch][1]

    path.reverse()
    notes = []

    for (beat, stop, under, options), p in zip(choices, path):
        if False:
            first = notes[-1]
            notes[-1] = (first[0], p, stop - first[0] + 0.12, 100)
        else:
            notes.append((beat, p, stop - beat + 0.1, 100))

    return notes


def main():
    chart = gen.make_chart()
    bass, mando = gen.build()
    notes = gen.piano_notes()

    source = low_melody()
    harmony = harmony_line(chart, source)

    run_bars = {25: (2, 6), 27: (2, 6)}

    for bar in (31, 35, 39, 43, 47, 51, 55, 59):
        run_bars[bar] = (1, 6)

    for bar in (62, 66, 70, 74):
        run_bars[bar] = (3, 6)

    comp = comp_slow(notes, 0, 92) + comp_slow(notes, 300, 352) + comp_swing(chart, run_bars)
    pizz = [(b, n, d, v) for b, c, n, d, v in sorted(bass) if c == PIZZ]
    arco = [(b, n, d, v) for b, c, n, d, v in sorted(bass) if c == ARCO and not 235 <= b < 300]
    arco = sorted(arco + harmony + [(299, 36, 0.95, 80)])

    melody = [(a, note, b - a, 80) for a, b, note in gen.VIOLIN_NOTES]

    # the violin ends alone on its last high note: everything else stops at beat 328
    def stop_at(items, limit=328.0):
        kept = []

        for b, n, d, v in items:
            if b < limit:
                kept.append((b, n, min(d, limit - b), v))

        return kept

    comp = stop_at(comp)
    pizz = stop_at(pizz)
    arco = stop_at(arco)

    tracks = {
        'Violin': tuned_events(melody, 40),
        'Violin comp': tuned_events(comp, 40),
        'Double bass pizz': tuned_events(pizz, 32),
        'Double bass arco': tuned_events(arco, 43, swell=True),
    }

    names = {
        'Violin': 'soloEnding_Violin_melody',
        'Violin comp': 'soloEnding_Violin_comp',
        'Double bass pizz': 'soloEnding_Bass_pizz',
        'Double bass arco': 'soloEnding_Bass_arco',
    }

    for name, events in tracks.items():
        write_midi(f'Transylvanian_Lullaby_Swing_just_{names[name]}.mid', events, name)

    text = open(SOURCE, newline='').read()
    violin_start = text.index('  <TRACK {5D67FC2E-F706-C065-15AD-0C4A131A7ACD}')
    piano_start = text.index('  <TRACK {C3E25151-6CC2-B091-9931-24BDA1DE3363}')
    drums_start = text.index('  <TRACK {40433BC9-6D3C-C8A1-AEA5-CAC04B715034}')
    violin = text[violin_start:piano_start]

    new = put_events(violin, tracks['Violin']).replace('LENGTH 202.224026', 'LENGTH 212.224026')
    new += make_track(violin, 'Violin', 'Violin comp', tracks['Violin comp'], 40)
    new += make_track(violin, 'Violin', 'Double bass pizz', tracks['Double bass pizz'], 41)
    new += make_track(violin, 'Violin', 'Double bass arco', tracks['Double bass arco'], 42)

    result = text[:violin_start] + new + text[drums_start:]
    result = result.replace('transylvanianLullaby_bed04-outroF.flac', 'transylvanianLullaby_bed14-just-soloEnding.flac')
    marker = '    NAME Double bass arco\r\n'
    spot = result.index(marker)
    volume = result.index('    VOLPAN 1 0', spot)
    result = result[:volume] + '    VOLPAN 1.584893 0' + result[volume + len('    VOLPAN 1 0'):]

    with open(TARGET, 'w', newline='') as handle:
        handle.write(result)

    for name, events in tracks.items():
        print(name, len(events), 'events')

    print('harmony notes', len(harmony), 'range', min(n for b, n, d, v in harmony), max(n for b, n, d, v in harmony))
    print([n for b, n, d, v in harmony])


if __name__ == '__main__':
    main()
