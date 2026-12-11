import collections
import json
import sys

import fitz
import mido

import a5pdfstaves as omr2
import a5pdfrhythm as omr3
from a5pdfstaves import PC, LETTERS, KEY, decode, doc, NAMES, staff_of

BASE_D = {'G': 38, 'F': 26}
OUT = '/home/nut/Desktop/bella_ciao/Bella_Ciao_conducteur.mid'
PPQ = 480
CHANNEL = [0, 1, 2, 3, 4, 5, 6, 7, 8, 10]
PROGRAM = [24, 24, 24, 52, 52, 52, 0, 0, 40, 42]
DYNAMICS = {'pp': 40, 'p': 52, 'mp': 64, 'mf': 76, 'f': 92, 'ff': 108, 'fp': 92, 'sf': 100}


# midi pitch of a head, from the clef, the key signature and accidentals in the bar
def pitch_of(head, staff, clef, accs, state):
    code, hx, hy = head
    s = staff['staff']
    half = s['space'] / 2
    pos = round((hy - s['top']) / half)
    d = BASE_D[clef] - pos
    letter = LETTERS[d % 7]
    octave = d // 7
    acc = state.get((letter, octave), KEY.get(letter, 0))

    for ac, ax, ay in accs:
        if -15 < ax - hx < -1.5 and abs(ay - hy) < half * 0.9:
            acc = {3: 1, 6: -1, 20: 0}[ac]
            state[(letter, octave)] = acc

    return 12 * (octave + 1) + PC[letter] + acc


# the dynamic marks of a staff as (x, velocity), read from the f m p glyphs
def dynamics_of(page_glyphs, staves, index):
    s = staves[index]
    marks = [(x, c) for c, x, y in page_glyphs if c in (102, 109, 112) and s['bot'] < y < s['bot'] + 32 and staff_of(staves, y - 14) == index]
    marks.sort()
    found = []
    word = ''
    start = None
    last = None

    for x, c in marks:
        if last is not None and x - last > 11:
            found.append((start, word))
            word = ''
            start = None

        if start is None:
            start = x

        word += {102: 'f', 109: 'm', 112: 'p'}[c]
        last = x

    if word:
        found.append((start, word))

    return [(x, DYNAMICS.get(w, 80)) for x, w in found]


def main():
    notes = [[] for _ in NAMES]
    carry = {}
    bar_start = 0.0
    pickup = True
    bar_counter = 0
    labels = []

    for pn in range(len(doc)):
        data = decode(pn)
        page = doc[pn]
        raw = page.get_text("rawdict")
        glyphs = []

        for b in raw["blocks"]:
            for l in b.get("lines", []):
                for s in l["spans"]:
                    if "Emmentaler" in s["font"]:
                        for c in s["chars"]:
                            glyphs.append((ord(c["c"]), round(c["origin"][0], 1), round(c["origin"][1], 1)))

        glyphs = sorted(set(glyphs))
        staves = [d['staff'] for d in data]
        page_bars = len(data[0]['bars'])
        starts = []
        position = bar_start

        for k in range(page_bars):
            length = 1.0 if (pn == 0 and k == 0) else 4.0
            starts.append((position, length))
            position += length

        for staff in data:
            index = staff['index']
            events = omr3.staff_events(staff, 0)
            bars = staff['bars']
            clefs = staff['clefs']
            dyn = dynamics_of(glyphs, staves, index)
            sfz = [(x, y) for c, x, y in glyphs if c == 17]
            stacc = [(x, y) for c, x, y in glyphs if c == 15]
            curves = staff['curves']
            per_bar = collections.defaultdict(list)

            for e in events:
                per_bar[omr3.bar_of(e['x'], bars, staff['staff']['x0'])].append(e)

            for k in range(page_bars):
                state = {}
                at = 0.0

                for e in per_bar[k]:
                    if e['kind'] == 'rest':
                        at += e['dur']
                        continue

                    clef = omr3.clef_at(clefs, e['x'])
                    velocity = 80

                    for dx, dv in dyn:
                        if dx <= e['x'] + 1:
                            velocity = dv

                    accent = any(abs(ax - e['heads'][0][1]) < 8 for ax, ay in sfz if abs(ay - staff['staff']['top']) < 50 or True)
                    sx = e['stem'][0] if e['stem'] else e['heads'][0][1]
                    short = any(abs(ax - sx) < 4 and abs(ay - staff['staff']['top']) < 45 and staff_of(staves, ay) == index for ax, ay in stacc)

                    for head in sorted(e['heads'], key=lambda h: -h[2]):
                        midi = pitch_of(head, staff, clef, staff['accs'], state)
                        notes[index].append({'start': starts[k][0] + at, 'dur': e['dur'], 'midi': midi, 'vel': min(velocity + (14 if short and False else 0), 120),
                                             'short': short, 'x': head[1], 'y': head[2], 'page': pn, 'bar_x': k, 'staff': index})

                    at += e['dur']

        bar_start = position

        # ties: a curve that joins two heads on the same line and space, also across a page break
        for index, staff in enumerate(data):
            page_notes = [n for n in notes[index] if n['page'] == pn]
            first_note = min(page_notes, key=lambda n: (n['start'], n['midi'])) if page_notes else None
            line_end = staff['staff']['x1']

            for cx0, cy0, cx1, cy1 in staff['curves']:
                left = [n for n in page_notes if abs(n['x'] + 2.8 - cx0) < 5.5 and cy0 - 8 < n['y'] < cy1 + 8]
                right = [n for n in page_notes if abs(n['x'] + 2.8 - cx1) < 5.5 and cy0 - 8 < n['y'] < cy1 + 8]

                for a in left:
                    for b in right:
                        if b['start'] > a['start'] and abs(a['y'] - b['y']) < 0.8 and a['midi'] == b['midi']:
                            a['tie_to'] = b

                if not right and cx1 > line_end - 8:
                    carry.setdefault(index, [])
                    carry[index] += [a for a in left if a not in carry[index]]

                if first_note and cx0 < first_note['x'] - 2 and carry.get(index):
                    for a in list(carry[index]):
                        same = [n for n in page_notes if n['midi'] == a['midi'] and abs(n['x'] + 2.8 - cx1) < 5.5]

                        if same:
                            a['tie_to'] = same[0]
                            carry[index].remove(a)
                            print('page tie', pn + 1, index, a['midi'])

        labels.append(page_bars)

    # merge ties
    result = []

    for index, plist in enumerate(notes):
        plist.sort(key=lambda n: (n['start'], n['midi']))
        absorbed = set()

        for n in plist:
            if id(n) in absorbed:
                continue

            while 'tie_to' in n:
                nxt = n['tie_to']
                absorbed.add(id(nxt))
                n['dur'] = nxt['start'] + nxt['dur'] - n['start']
                n['short'] = False

                if 'tie_to' in nxt:
                    n['tie_to'] = nxt['tie_to']
                else:
                    del n['tie_to']

            result.append((index, n))

    # ties that cross a page: same pitch continuing at the start of the next page
    print('bars per page', labels, 'total', sum(labels) - 1)
    json.dump([(i, {k: v for k, v in n.items() if k != 'tie_to'}) for i, n in result], open('/tmp/claude-1000/s/995414991010/scratchpad/bella/notes.json', 'w'))
    return result


if __name__ == '__main__':
    result = main()
    print(len(result), 'notes')
    print(collections.Counter(i for i, n in result))
