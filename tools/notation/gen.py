import random

import mido

from chords import piano_notes

BASE = '/home/nut/Desktop/transylvanianLullabyBeds/'
NAMES = ['C', 'Db', 'D', 'Eb', 'E', 'F', 'Gb', 'G', 'Ab', 'A', 'Bb', 'B']
PC = {name: index for index, name in enumerate(NAMES)}

PIZZ = 2
ARCO = 3
MANDO = 4

SHAPES = {
    '': (0, 4, 7),
    'm': (0, 3, 7),
    '7': (0, 4, 7, 10),
    'm7': (0, 3, 7, 10),
    'dim': (0, 3, 6),
    'dim7': (0, 3, 6, 9),
    'm7b5': (0, 3, 6, 10),
}

random.seed(7)
CALM = False
MELODY = False
JAZZ = False
JAZZ_RANDOM = random.Random(23)
CALM_RANDOM = random.Random(11)


# build a chord chart as {bar: (first half, second half)}
def make_chart():
    chart = {}

    def put(first, last, one, two=None):
        for bar in range(first, last + 1):
            chart[bar] = (one, two or one)

    verse = [
        ('Fm', 'Db'), ('Fm', 'F7'), ('Bbm', 'Bbm'), ('Bbm', 'Bbm'),
        ('Gdim', 'Gdim'), ('C7', 'C7'), ('Fm', 'G7'), ('C7', 'C7'),
        ('Fm', 'Db'), ('Fm', 'F7'), ('Bbm', 'Bbm'), ('Bbm', 'Bbm'),
        ('C7', 'C7'), ('Db', 'Eb7'), ('Fm', 'C7'), ('Bbm', 'Fm'),
    ]

    slow = [
        ('Fm', 'Fm'), ('Fm', 'Fm'), ('Fm', 'Db'), ('Fm', 'F7'),
        ('Bbm', 'Bbm'), ('Bbm', 'Bbm'), ('Gdim', 'Gdim'), ('C7', 'C7'),
        ('Fm', 'G7'), ('C7', 'C7'), ('Fm', 'Db'), ('Fm', 'F7'),
        ('Bbm', 'Bbm'), ('Bbm', 'Bbm'), ('Fm', 'C7'), ('Db', 'Bbm'),
    ]

    solo = [
        ('Fm', 'Db'), ('Fm', 'F7'), ('Bbm', 'Adim7'), ('Bbm', 'Bbm'),
        ('Gdim', 'Gdim'), ('C7', 'C7'), ('Fm', 'G7'), ('Gm7', 'C7'),
        ('Fm', 'Db'), ('Fm', 'F7'), ('Bbm', 'Adim7'), ('Bbm', 'Bbm'),
        ('C7', 'C7'), ('Db', 'Eb7'), ('Fm', 'C7'), ('Fm', 'C7'),
    ]

    for number, pair in enumerate(slow):
        chart[6 + number] = pair

    chart[22] = ('Fm', 'C7')
    chart[23] = ('Bbm', 'Fm')
    chart[24], chart[25], chart[26], chart[27] = ('Fm', 'Fm'), ('C7', 'C7'), ('Fm', 'Fm'), ('C7', 'C7')

    for number, pair in enumerate(verse):
        chart[28 + number] = pair
        chart[44 + number] = pair

    for number, pair in enumerate(solo):
        chart[60 + number] = pair

    put(76, 76, 'Fm')
    return chart


# split a chord name into (root pitch class, quality)
def parse(name):
    root = name[:2] if len(name) > 1 and name[1] == 'b' else name[:1]
    return PC[root], name[len(root):]


# the pitch classes of a chord
def tones(name):
    root, quality = parse(name)
    return [(root + step) % 12 for step in SHAPES[quality]]


# place a pitch class in the octave nearest a target note
def near(pc, target):
    best = None

    for octave in range(0, 10):
        note = pc + 12 * octave

        if best is None or abs(note - target) < abs(best - target):
            best = note

    return best


# walking bass: choose one note per beat by a cheapest-path search
def walk(chart, first, last, low=28, high=50):
    beats = []

    for bar in range(first, last + 1):
        one, two = chart[bar]
        following = chart.get(bar + 1, chart[bar])[0]
        root1 = parse(one)[0]
        root2 = parse(two)[0]
        root_next = parse(following)[0]
        notes1 = tones(one)
        notes2 = tones(two)
        second = notes1 if one == two else notes1
        third = [root2] if one != two else [notes1[2 % len(notes1)], root1]
        fourth = [(root_next + 1) % 12, (root_next - 1) % 12, (root_next + 7) % 12]
        allowed = [[root1], list(second), third, fourth]
        beats.append((bar, allowed))

    # cost table: each step is a candidate (note, cost, path)
    states = [(None, 0.0, [])]

    for bar, allowed in beats:
        for slot, options in enumerate(allowed):
            fresh = []

            for pc in options:
                for note in range(low, high + 1):
                    if note % 12 != pc:
                        continue

                    best = None

                    for previous, cost, path in states:
                        step = 0.0

                        if previous is not None:
                            leap = abs(note - previous)
                            step += 0.6 * max(leap - 4, 0)

                            if leap == 0:
                                step += 3.0

                            if leap > 9:
                                step += 4.0

                        step += 0.08 * abs(note - 40)

                        if slot == 0:
                            step += 0.0
                        elif slot == 1 and pc == options[0] and len(options) > 3:
                            step += 0.0

                        if best is None or cost + step < best[0]:
                            best = (cost + step, path)

                    fresh.append((note, best[0], best[1] + [note]))

            # keep the cheapest few per note to bound the search
            fresh.sort(key=lambda item: item[1])
            states = fresh[:60]

    return min(states, key=lambda item: item[1])[2]


# list the notes sounding in a half bar of the piano that sit at or above C4
def upper_notes(notes, first_beat, last_beat):
    return [(b, n, d) for b, n, d in notes if first_beat <= b < last_beat and n >= 60]


# make a mandolin tremolo on one set of notes
def tremolo(events, start, length, pitches, velocity, step=0.1):
    count = max(int(length / step), 1)

    if CALM:
        # draw the same random numbers as the busy version so nothing else moves
        for _ in range(count):
            random.randint(-4, 4)

        step = 0.25
        count = max(int(length / step), 1)

    for index in range(count):
        position = start + index * step
        shape = 0.75 + 0.25 * min(index / max(count - 1, 1), 1 - index / max(count - 1, 1)) * 2
        level = int(velocity * shape + (CALM_RANDOM.randint(-4, 4) if CALM else random.randint(-4, 4)))

        for pitch in pitches:
            events.append((position, MANDO, pitch, step * 0.95, max(min(level, 110), 20)))


# pick a three note mandolin grip for a chord, close to the previous grip
def grip(name, previous):
    root, quality = parse(name)
    members = tones(name)
    best = None

    from itertools import combinations, product

    wanted = list(combinations(members, 3)) if len(members) > 3 else [tuple(members)]

    for combo in wanted:
        for octaves in product((4, 5), repeat=3):
            chosen = sorted(pc + 12 * (octave + 1) for pc, octave in zip(combo, octaves))

            if len(set(chosen)) < 3 or chosen[0] < 57 or chosen[-1] > 77 or chosen[-1] - chosen[0] > 10:
                continue

            cost = 0.4 * abs(chosen[-1] - 70)

            if previous:
                cost += sum(abs(a - b) for a, b in zip(chosen, previous))

            third = (root + (3 if quality in ('m', 'm7', 'dim', 'dim7', 'm7b5') else 4)) % 12

            if third not in [n % 12 for n in chosen]:
                cost += 6

            if quality in ('7', 'm7', 'dim7', 'm7b5'):
                seventh = (root + (9 if quality == 'dim7' else 10)) % 12

                if seventh not in [n % 12 for n in chosen]:
                    cost += 3

            if best is None or cost < best[0]:
                best = (cost, chosen)

    return best[1]


# a swung run of triplet eighths from one note toward a target note, inside a scale
def run(chord, start, count, target, direction):
    scale = sorted({(pc) % 12 for pc in tones(chord)} | {(parse(chord)[0] + 2) % 12, (parse(chord)[0] + 5) % 12, (parse(chord)[0] + 8) % 12})
    pitches = []
    note = target

    for _ in range(count):
        pitches.append(note)
        note += -direction

        while note % 12 not in scale:
            note += -direction

    pitches.reverse()
    return pitches


# the first swing verse from the violin, moved to bars 60-75 for the bass
def verse_melody():
    mid = mido.MidiFile(BASE + 'Transylvanian_Lullaby_Swing_outroF_Violin.mid')
    tick = 0
    open_notes = {}
    found = []

    for msg in mid.tracks[1]:
        tick += msg.time

        if msg.type == 'note_on' and msg.velocity:
            open_notes[msg.note] = tick
        elif msg.type in ('note_off', 'note_on') and msg.note in open_notes:
            start = open_notes.pop(msg.note) / 480
            found.append((start, msg.note, tick / 480 - start))

    result = []
    switch = (68 - 1) * 4 - 1

    for start, note, length in sorted(found):
        if not 107 <= start < 171:
            continue

        moved = start + 128
        shift = 12 if moved >= switch else 24
        velocity = 120 if length < 1.5 else 114
        result.append((moved, ARCO, note - shift, length + 0.03, velocity))

    # a low C to lead into the outro
    result.append((299, ARCO, 36, 0.95, 80))
    return result


JAZZ_POOLS = {
    'm': [3, 10, 7, 2],
    'm7': [3, 10, 7, 2],
    '7': [4, 10, 2, 9, 7],
    '': [4, 11, 7, 2],
    'dim': [3, 6, 10, 0],
    'dim7': [3, 6, 9, 0],
    'm7b5': [3, 6, 10, 0],
}

VIOLIN_NOTES = []


# load the violin notes once, so the comping can steer clear of them
def load_violin():
    if VIOLIN_NOTES:
        return

    mid = mido.MidiFile(BASE + 'Transylvanian_Lullaby_Swing_outroF_Violin.mid')
    tick = 0
    open_notes = {}

    for msg in mid.tracks[1]:
        tick += msg.time

        if msg.type == 'note_on' and msg.velocity:
            open_notes[msg.note] = tick
        elif msg.type in ('note_off', 'note_on') and msg.note in open_notes:
            VIOLIN_NOTES.append((open_notes.pop(msg.note) / 480, tick / 480, msg.note))


# the violin pitch classes sounding in a short window
def violin_pcs(start, end):
    load_violin()
    return {note % 12 for a, b, note in VIOLIN_NOTES if a < end and b > start}


# a jazz grip: rootless, third and seventh first, extensions, no clash with the violin
def jazz_grip(name, previous, start):
    from itertools import combinations, product

    root, quality = parse(name)
    pool = [(root + step) % 12 for step in JAZZ_POOLS[quality]]
    heard = violin_pcs(start, start + 0.6)
    best = None

    for combo in combinations(pool, 3):
        for octaves in product((4, 5), repeat=3):
            chosen = sorted(pc + 12 * (octave + 1) for pc, octave in zip(combo, octaves))

            if len(set(chosen)) < 3 or chosen[0] < 58 or chosen[-1] > 79 or chosen[-1] - chosen[0] > 11:
                continue

            cost = 0.35 * abs(chosen[-1] - 70)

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


# a jazz run: arpeggio, scale with a passing tone, or an enclosure into the target
def jazz_run(chord, count, target, kind, direction):
    root, quality = parse(chord)

    if kind == 'arp':
        pool = [(root + step) % 12 for step in (0, SHAPES[quality][1], 7, 10 if quality != 'dim7' else 9, 14)]
        pool = sorted(set(pc % 12 for pc in pool))
        notes = []
        note = target - 11

        while len(notes) < count - 1:
            note += 1

            if note % 12 in pool:
                notes.append(note)

        notes.append(target)
        return notes

    if kind == 'enclose':
        lead = run(chord, 0, count - 3, target + 2, direction)
        return lead + [target + 1, target - 1, target]

    return run(chord, 0, count, target, direction)


# comping for the swing bars: varied rhythms, jazz grips, richer runs
def jazz_comping(chart, run_bars):
    events = []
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
            offset, count = run_bars[bar]
            next_chord = chart.get(bar + 1, chart[bar])[0]
            target = near(tones(next_chord)[1], 72)
            kind = kinds[counter % len(kinds)]
            counter += 1
            direction = 1 if kind != 'scale' else (1 if bar % 8 in (1, 3, 7) else -1)
            span = 2.0 if offset < 3 else 1.0
            pitches = jazz_run(two, count, target, kind, direction)

            for index, pitch in enumerate(pitches):
                position = start + offset + index * span / count
                events.append((position, MANDO, max(min(pitch, 88), 55), span / count * 0.9, 84 + 3 * index))

            window = (start + offset, start + offset + span)
            hits = [(b, k) for b, k in hits if not (window[0] - 0.01 <= start + b < window[1] and k != 'c') and not (window[0] - 0.01 <= start + b < window[1])]

            if not any(k == 'c' for b, k in hits):
                hits = [(1 if offset > 1 else 3, 'c')]

        for beat, kind in hits:
            chord = one if beat < 2 else two
            shape = jazz_grip(chord, previous, start + beat)

            if kind in ('c', 'a', 's'):
                previous = shape

            if kind == 'g':
                for pitch in shape[1:]:
                    events.append((start + beat, MANDO, pitch, 0.1, 40 + JAZZ_RANDOM.randint(-3, 3)))
                continue

            level = {'c': 98, 'a': 84, 's': 68}[kind] + JAZZ_RANDOM.randint(-4, 4)
            length = {'c': 0.18, 'a': 0.14, 's': 0.1}[kind]

            if kind == 'c' and beat == 3 and bar % 2 == 1 and bar not in run_bars:
                events.append((start + beat - 0.09, MANDO, shape[-1] - 1, 0.08, 66))

            for pitch in shape:
                events.append((start + beat, MANDO, pitch, length, level))

    return events


def build():
    chart = make_chart()
    notes = piano_notes()
    bass = []
    mando = []

    # ---------- slow sections: arco bass, mandolin takes the right hand
    def arco_bars(first, last):
        for bar in range(first, last + 1):
            one, two = chart[bar]
            start = (bar - 1) * 4
            root1 = near(parse(one)[0], 36)
            root2 = near(parse(two)[0], 36)

            root1 = root1 if root1 >= 31 else root1 + 12
            root2 = root2 if root2 >= 31 else root2 + 12

            if one == two:
                bass.append((start, ARCO, root1, 3.9, 62))
            else:
                bass.append((start, ARCO, root1, 1.95, 62))
                bass.append((start + 2, ARCO, root2, 1.95, 58))

    arco_bars(6, 23)
    arco_bars(76, 76)

    # intro: pedal C with bowed trills, then the crash chords of bar 5
    bass.append((0, ARCO, 36, 5.95, 38))
    bass.append((8, ARCO, 36, 1.95, 46))

    for first in (6, 10):
        for index in range(8):
            bass.append((first + index * 0.25, ARCO, 48 + (index % 2), 0.24, 50))

    bass.append((12, ARCO, 36, 1.95, 52))
    bass.append((14, ARCO, 36, 1.95, 66))
    bass.append((16, ARCO, 34, 0.45, 108))
    bass.append((16.5, ARCO, 38, 0.45, 104))
    bass.append((17, ARCO, 41, 2.95, 100))

    # outro: pedal C that swells, the crash chords again, then a hanging C
    for index, first in enumerate((304, 312, 320, 328)):
        bass.append((first, ARCO, 36, 7.95 if first < 328 else 3.95, 40 + 5 * index))

    bass.append((332, ARCO, 34, 0.45, 108))
    bass.append((332.5, ARCO, 38, 0.45, 104))
    bass.append((333, ARCO, 41, 2.95, 100))
    bass.append((336, ARCO, 36, 6.0, 56))

    # mandolin: copy every upper piano note outside the swing section
    def mando_slow(first_beat, last_beat):
        for b, n, d in sorted(upper_notes(notes, first_beat, last_beat)):
            if n > 93:
                continue

            velocity = 66

            if d >= (2.0 if CALM else 1.4):
                tremolo(mando, b, d, [n], 70)
            elif CALM and d >= 1.4:
                for _ in range(max(int(d / 0.1), 1)):
                    random.randint(-4, 4)

                mando.append((b, MANDO, n, d * 0.95, 72))
            else:
                mando.append((b, MANDO, n, max(d * 0.9, 0.06), velocity + random.randint(-5, 5)))

    mando_slow(0, 92)
    mando_slow(300, 352)

    # ---------- swing: pizzicato bass and mandolin chops
    for bar in (24, 25, 26, 27):
        one, two = chart[bar]
        start = (bar - 1) * 4
        bass.append((start, PIZZ, near(parse(one)[0], 40) if near(parse(one)[0], 40) >= 28 else 40, 1.9, 92))
        fifth = near((parse(two)[0] + 7) % 12, 36)
        bass.append((start + 2, PIZZ, fifth if fifth >= 28 else fifth + 12, 1.8, 84))

    walking = walk(chart, 28, 59 if MELODY else 75)

    if MELODY:
        walking = walking[:-1]

    for index, note in enumerate(walking):
        beat = (28 - 1) * 4 + index
        strong = index % 4 in (0, 2)
        bass.append((beat, PIZZ, note, 0.92, (96 if index % 4 == 0 else 86 if strong else 78) + random.randint(-5, 5)))

    if MELODY:
        bass.extend(verse_melody())

    previous = None
    run_bars = {25: (2, 6), 27: (2, 6)}

    for bar in (31, 35, 39, 43, 47, 51, 55, 59):
        run_bars[bar] = (1, 6)

    for bar in (62, 66, 70, 74):
        run_bars[bar] = (3, 6)

    for bar in range(24, 76):
        if JAZZ:
            break

        one, two = chart[bar]
        start = (bar - 1) * 4

        if bar in run_bars:
            offset, count = run_bars[bar]
            next_chord = chart.get(bar + 1, chart[bar])[0]
            target = near(tones(next_chord)[1], 74)
            direction = 1 if bar % 8 in (1, 3, 7) else -1
            span = 2.0 if offset < 3 else 1.0
            step = span / count
            pitches = run(two, start + offset, count, target, direction)

            for index, pitch in enumerate(pitches):
                position = start + offset + index * step
                mando.append((position, MANDO, max(min(pitch, 88), 55), step * 0.9, 84 + 3 * index))

            # a chop beside the run where there is room
            chop_beat = 3 if offset == 1 else 1
            shape = grip(two if offset == 1 else one, previous)
            previous = shape

            for pitch in shape:
                mando.append((start + chop_beat, MANDO, pitch, 0.18, 92))

            continue

        for beat_in_bar, name in ((1, one), (3, two)):
            shape = grip(name, previous)
            previous = shape

            for pitch in shape:
                mando.append((start + beat_in_bar, MANDO, pitch, 0.18, 96 + random.randint(-4, 4)))

        # light upbeat chucks on the swung offbeats
        if bar >= 28:
            for ghost in (1.67, 3.67):
                for pitch in previous[1:]:
                    mando.append((start + ghost, MANDO, pitch, 0.1, 40 + random.randint(-3, 3)))

    if JAZZ:
        mando.extend(jazz_comping(chart, run_bars))

    return bass, mando


if __name__ == '__main__':
    bass, mando = build()
    print(len(bass), 'bass notes;', len(mando), 'mandolin notes')
    print('bass range', min(n for _, _, n, _, _ in bass), max(n for _, _, n, _, _ in bass))
    print('mando range', min(n for _, _, n, _, _ in mando), max(n for _, _, n, _, _ in mando))
