import collections
import sys

import a5pdfstaves as omr2
from a5pdfstaves import PC, LETTERS, KEY, decode, doc

BASE_D = {'G': 38, 'F': 26}


# the stems a head sits on, if any
def stem_of(head, stems):
    code, hx, hy = head

    for st in stems:
        sx, y0, y1 = st

        if not (y0 - 1.6 <= hy <= y1 + 1.6):
            continue

        if -1.2 <= sx - hx <= 1.4 or 4.3 <= sx - hx <= 6.4:
            return st

    return None


# the clef in force at x
def clef_at(clefs, x):
    current = 'G'

    for cx, name in clefs:
        if cx <= x + 0.5:
            current = 'G' if name == 'clefG' else 'F'

    return current


# durations in beats from the notation around one staff
def staff_events(staff, bars_start):
    s = staff['staff']
    half = s['space'] / 2
    stems = staff['stems']
    beams = staff['beams']
    flags = staff['flags']
    groups = collections.OrderedDict()
    events = []

    for head in sorted(staff['heads'], key=lambda h: (h[1], h[2])):
        code, hx, hy = head
        st = stem_of(head, stems)

        if st is None:
            near = [k for k in groups if k[0] == 'free' and abs(k[1] - hx) < 6.5]

            if near:
                groups[near[0]].append(head)
            else:
                groups[('free', round(hx, 1), round(hy, 1))] = [head]
        else:
            groups.setdefault(('stem', round(st[0], 2), round(st[1], 1)), []).append(head)

    for key, members in groups.items():
        code = members[0][0]
        top_y = min(m[2] for m in members)
        bot_y = max(m[2] for m in members)

        if key[0] == 'free':
            events.append({'kind': 'note', 'x': members[0][1], 'dur': 4.0, 'heads': members, 'stem': None, 'dir': 0})
            continue

        sx, y0, y1 = key[1], key[2], next(st[2] for st in stems if round(st[0], 2) == key[1] and round(st[1], 1) == key[2])
        up = y0 < top_y - 7
        end_y = y0 if up else y1
        x_first = min(m[1] for m in members)

        if code == 1:
            dur = 2.0
        else:
            ys = []

            for bx0, bx1, yl, yr in beams:
                if bx0 - 1.0 <= sx <= bx1 + 1.0:
                    t = (sx - bx0) / max(bx1 - bx0, 0.1)
                    yy = yl + (yr - yl) * min(max(t, 0), 1)

                    if abs(yy - end_y) < 6:
                        ys.append(yy)

            ys.sort()
            levels = 0
            last = None

            for yy in ys:
                if last is None or abs(yy - last) > 1.2:
                    levels += 1

                last = yy

            flag_count = sum(1 for c, fx, fy in flags if abs(fx - sx) < 3 and abs(fy - end_y) < 6)
            levels = max(levels, flag_count)
            dur = 1.0 / (2 ** levels)

        events.append({'kind': 'note', 'x': x_first, 'dur': dur, 'heads': members, 'stem': (sx, y0, y1), 'dir': 1 if up else -1})

    for code, rx, ry in staff['rests']:
        dur = {0: 1.0, 4: 0.5, 12: 2.0, 2: 4.0}[code]
        events.append({'kind': 'rest', 'x': rx, 'dur': dur, 'heads': [], 'stem': None, 'dir': 0})

    events.sort(key=lambda e: e['x'])
    return events


def bar_of(x, bars, x0):
    for k, b in enumerate(bars):
        if x < b:
            return k

    return len(bars) - 1


def main():
    for pn in range(len(doc)):
        data = decode(pn)

        for staff in data:
            events = staff_events(staff, 0)
            bars = staff['bars']
            sums = collections.defaultdict(float)

            for e in events:
                sums[bar_of(e['x'], bars, staff['staff']['x0'])] += e['dur']

            bad = {k: round(v, 3) for k, v in sums.items() if abs(v - 4.0) > 0.01}

            if bad:
                print('page', pn + 1, omr2.NAMES[staff['index']], 'bars off:', bad)


if __name__ == '__main__':
    main()
