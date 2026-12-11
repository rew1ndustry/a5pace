import fitz, collections, math, json, sys

PDF = "/home/nut/Desktop/bella_ciao/IMSLP588926-PMLP947525-Bella_Ciao-Conducteur.pdf"
NAMES = ["Guitar 1", "Guitar 2", "Guitar 3", "Soprano", "Alto", "Baritone", "Piano RH", "Piano LH", "Violins 1", "Cellos"]
GLYPH = {0: 'rest1', 1: 'head2', 2: 'rest4', 3: 'sharp', 4: 'rest05', 5: 'comma', 6: 'flat', 7: 'timeC', 8: 'br', 9: 'br',
         10: 'clefF', 11: 'clefG', 12: 'rest2', 13: 'flagD', 14: 'head4', 15: 'stacc', 16: 'flagU', 17: 'sfz',
         18: 'clefG', 19: 'clefF', 20: 'natural', 102: 'f', 109: 'm', 112: 'p', 152: 'head1'}
PC = {'C': 0, 'D': 2, 'E': 4, 'F': 5, 'G': 7, 'A': 9, 'B': 11}
LETTERS = 'CDEFGAB'
KEY = {'B': -1, 'E': -1}


# staves of a page: lists of five line y's with the x extent
def find_staves(page, dr):
    lines = set()

    for x in dr:
        r = x["rect"]

        if r.height < 1 and r.width > 120 and x["items"][0][0] in ('re', 'l'):
            lines.add((round((r.y0 + r.y1) / 2, 2), round(r.x0, 1), round(r.x1, 1)))

    lines = sorted(lines)
    staves = []
    cur = []

    for ln in lines:
        if cur and abs(ln[0] - cur[-1][0]) < 0.3:
            continue

        if cur and abs((ln[0] - cur[-1][0]) - 4.48) > 0.5:
            staves.append(cur)
            cur = []

        cur.append(ln)

    if cur:
        staves.append(cur)

    result = []

    for s in staves:
        if len(s) == 5:
            result.append({'top': s[0][0], 'bot': s[4][0], 'x0': s[0][1], 'x1': s[0][2], 'space': (s[4][0] - s[0][0]) / 4})

    return result


def extract(page_no):
    page = doc[page_no]
    dr = page.get_drawings()
    staves = find_staves(page, dr)
    raw = page.get_text("rawdict")
    glyphs = []

    for b in raw["blocks"]:
        for l in b.get("lines", []):
            for s in l["spans"]:
                if "Emmentaler" in s["font"]:
                    for c in s["chars"]:
                        glyphs.append((ord(c["c"]), c["origin"][0], c["origin"][1]))

    glyphs = sorted(set((c, round(x, 1), round(y, 1)) for c, x, y in glyphs))
    stems = []
    beams = []
    bars = []
    curves = []

    for x in dr:
        r = x["rect"]
        first = x["items"][0][0]

        if first == 're' and x.get("fill") and r.width < 0.6 and r.height > 8:
            stems.append((r.x0 + r.width / 2, r.y0, r.y1))
        elif first == 're' and x.get("fill") and r.width > 3 and 1.0 < r.height < 3.5:
            beams.append((r.x0, r.x1, (r.y0 + r.y1) / 2, (r.y0 + r.y1) / 2))
        elif first == 'l' and x.get("fill") and len(x["items"]) == 3 and r.width > 3:
            it = x["items"]
            ya, yb = it[0][1].y, it[0][2].y
            yc, yd = it[2][1].y, it[2][2].y
            left = (min(it[0][1].x, it[0][2].x))
            right = (max(it[2][1].x, it[2][2].x))
            beams.append((left, right, (ya + yb) / 2, (yc + yd) / 2))
        elif first == 'l' and not x.get("fill") and r.width < 0.2 and (x.get("width") or 0) > 0.8 and r.height > 5:
            bars.append((r.x0, r.y0, r.y1))
        elif first == 'c' and x.get("color") and not x.get("fill"):
            curves.append((r.x0, r.y0, r.x1, r.y1))

    return staves, glyphs, stems, beams, bars, curves


def staff_of(staves, y):
    best = None

    for i, s in enumerate(staves):
        mid = (s['top'] + s['bot']) / 2
        dist = abs(y - mid)

        if best is None or dist < best[0]:
            best = (dist, i)

    return best[1]


def decode(page_no):
    staves, glyphs, stems, beams, bars, curves = extract(page_no)
    out = []

    for index, s in enumerate(staves):
        half = s['space'] / 2
        clef = 'G'
        mine = [(c, x, y) for c, x, y in glyphs if staff_of(staves, y) == index and abs(y - (s['top'] + s['bot']) / 2) < 40]
        mine.sort(key=lambda g: g[1])
        clefs = [(x, GLYPH[c]) for c, x, y in mine if c in (10, 11, 18, 19)]
        heads = [(c, x, y) for c, x, y in mine if c in (1, 14, 152)]
        rests = [(c, x, y) for c, x, y in mine if c in (0, 2, 4, 12)]
        accs = [(c, x, y) for c, x, y in mine if c in (3, 6, 20)]
        flags = [(c, x, y) for c, x, y in mine if c in (13, 16)]
        flats_before = 0

        first_x = min([h[1] for h in heads] + [r[1] for r in rests] + [9999])
        keysig = [a for a in accs if a[1] < first_x - 3]
        sbars = sorted({round(bx, 1) for bx, y0, y1 in bars if y0 <= s['top'] + 1 and y1 >= s['bot'] - 1 and bx > s['x0'] + 20})
        # merge close barlines
        merged = []

        for b in sbars:
            if not merged or b - merged[-1] > 3:
                merged.append(b)

        out.append({'staff': s, 'index': index, 'clefs': clefs, 'heads': heads, 'rests': rests, 'accs': accs, 'flags': flags,
                    'keysig': len(keysig), 'bars': merged, 'stems': [st for st in stems if st[1] < s['bot'] + 12 and st[2] > s['top'] - 12 and staff_of(staves, (st[1] + st[2]) / 2) == index],
                    'beams': [b for b in beams if staff_of(staves, (b[2] + b[3]) / 2) == index],
                    'curves': [c for c in curves if staff_of(staves, (c[1] + c[3]) / 2) == index]})

    return out


doc = fitz.open(PDF)

if __name__ == '__main__':
    for pn in range(len(doc)):
        data = decode(pn)
        print('page', pn + 1, [(d['index'], d['keysig'], len(d['bars']), len(d['heads']), len(d['rests'])) for d in data])
