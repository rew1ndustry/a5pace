import mido

NAMES = ['C', 'Db', 'D', 'Eb', 'E', 'F', 'Gb', 'G', 'Ab', 'A', 'Bb', 'B']
BASE = '/home/nut/Desktop/transylvanianLullabyBeds/'

QUALITIES = {
    '': (0, 4, 7),
    'm': (0, 3, 7),
    '7': (0, 4, 7, 10),
    'm7': (0, 3, 7, 10),
    'dim': (0, 3, 6),
    'dim7': (0, 3, 6, 9),
    'm7b5': (0, 3, 6, 10),
}


# read piano notes as (start beat, note, length in beats)
def piano_notes():
    mid = mido.MidiFile(BASE + 'Transylvanian_Lullaby_Swing_outroF_Piano.mid')
    tick = 0
    open_notes = {}
    notes = []

    for msg in mid.tracks[1]:
        tick += msg.time

        if msg.type == 'note_on' and msg.velocity:
            open_notes.setdefault(msg.note, []).append(tick)
        elif msg.type in ('note_off', 'note_on') and msg.note in open_notes:
            start = open_notes[msg.note].pop(0)
            notes.append((start / 480, msg.note, (tick - start) / 480))

    return sorted(notes)


# choose the best chord for the notes sounding in one window
def detect(notes, start, end):
    weight = [0.0] * 12
    here = [(b, n, d) for b, n, d in notes if b < end and b + d > start]

    if not here:
        return None

    lowest = min(n for b, n, d in here if b >= start - 0.01) if any(b >= start - 0.01 for b, n, d in here) else min(n for b, n, d in here)

    for b, n, d in here:
        overlap = min(b + d, end) - max(b, start)
        weight[n % 12] += max(overlap, 0.05)

    best = None

    for root in range(12):
        for quality, shape in QUALITIES.items():
            pcs = {(root + x) % 12 for x in shape}
            score = sum(w for pc, w in enumerate(weight) if pc in pcs)
            score -= 1.2 * sum(w for pc, w in enumerate(weight) if pc not in pcs)
            score -= 0.15 * len(shape)

            if lowest % 12 == root:
                score += 4.0
            elif lowest % 12 == (root + 7) % 12:
                score += 3.0

            if best is None or score > best[0]:
                best = (score, root, quality)

    return best[1], best[2]


if __name__ == '__main__':
    notes = piano_notes()

    for bar in range(6, 77):
        row = []

        for half in range(2):
            start = (bar - 1) * 4 + half * 2
            found = detect(notes, start, start + 2)
            row.append('-' if found is None else NAMES[found[0]] + found[1])

        print(bar, ' | '.join(row))
