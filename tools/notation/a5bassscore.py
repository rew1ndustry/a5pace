import math
import sys

from reportlab.lib.pagesizes import A4, landscape
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.pdfgen import canvas

import gen
import just

pdfmetrics.registerFont(TTFont('Music', '/usr/share/fonts/truetype/noto/NotoMusic-Regular.ttf'))
pdfmetrics.registerFont(TTFont('Text', '/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf'))
pdfmetrics.registerFont(TTFont('TextBold', '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf'))

PAGE_W, PAGE_H = landscape(A4)
MARGIN = 36
SPACE = 7.0
HALF = SPACE / 2
BARS_PER_SYSTEM = 5
SYSTEM_HEIGHT = 88
FIRST_BAR = 6
LAST_BAR = 86

SPELL = {0: ('C', 0), 1: ('D', -1), 2: ('D', 0), 3: ('E', -1), 4: ('E', 0), 5: ('F', 0),
         6: ('G', -1), 7: ('G', 0), 8: ('A', -1), 9: ('A', 0), 10: ('B', -1), 11: ('B', 0)}
LETTER = {'C': 0, 'D': 1, 'E': 2, 'F': 3, 'G': 4, 'A': 5, 'B': 6}
KEY_FLATS = {'B': -1, 'E': -1, 'A': -1, 'D': -1}
KEY_BASS = [20, 23, 19, 22]
KEY_TENOR = [27, 30, 26, 29]
BASE = {'d': 18}
WRITTEN = 12

# standard note values in beats: (length, base value, dots)
VALUES = [(6.0, 4, 1), (4.0, 4, 0), (3.0, 2, 1), (2.0, 2, 0), (1.5, 1, 1), (1.0, 1, 0), (0.75, 0.5, 1), (0.5, 0.5, 0), (0.25, 0.25, 0)]


# snap a beat position to the notation grid, reading swung offbeats as eighths
def snap(x):
    whole = math.floor(x + 1e-6)
    frac = x - whole

    if abs(frac - 2 / 3) < 0.06:
        return whole + 0.5

    return round(x * 4) / 4


# staff pitch: diatonic number, accidental
def spell(midi):
    letter, acc = SPELL[midi % 12]
    octave = (midi - acc) // 12 - 1
    return LETTER[letter] + octave * 7, letter, acc


# split a length in beats into standard note values
def split_length(length):
    parts = []
    left = length

    while left > 0.24:
        for value, base, dots in VALUES:
            if value <= left + 1e-6:
                parts.append((value, base, dots))
                left -= value
                break

    return parts


# build the list of events per bar: ('note', start, length, midi, tie_in, tie_out, tag) and ('rest', start, length)
def build_bars():
    bass, _ = gen.build()
    notes = sorted(bass, key=lambda item: item[0])
    onsets = [(snap(b), snap(b + d), n, c) for b, c, n, d, v in notes]
    fixed = []

    for index, (start, end, midi, channel) in enumerate(onsets):
        if index + 1 < len(onsets):
            end = min(end, onsets[index + 1][0])

        if end - start < 0.25:
            end = start + 0.25

        fixed.append((start, end, midi, channel))

    bars = {bar: [] for bar in range(FIRST_BAR, LAST_BAR + 1)}
    cursor = FIRST_BAR * 4 - 4
    previous_channel = None

    for start, end, midi, channel in fixed:
        if start > cursor:
            put_span(bars, 'rest', cursor, start, None, None)

        tag = None

        if channel != previous_channel:
            tag = 'arco' if channel == gen.ARCO else 'pizz.'
            previous_channel = channel

        put_span(bars, 'note', start, end, midi, tag)
        cursor = end

    return bars


# add a note or rest to bars, splitting across bar lines with ties
def put_span(bars, kind, start, end, midi, tag):
    position = start
    first = True

    while position < end - 1e-6:
        bar = int(position // 4) + 1
        bar_end = bar * 4
        stop = min(end, bar_end)
        tied_in = not first
        tied_out = stop < end - 1e-6
        local = position - (bar - 1) * 4

        if bar in bars:
            if kind == 'rest' and local == 0 and stop - position == 4:
                bars[bar].append(('barrest', local, 4, None, False, False, None))
            else:
                parts = split_length(stop - position)
                at = local

                for index, (value, base, dots) in enumerate(parts):
                    last = index == len(parts) - 1
                    bars[bar].append((kind, at, value, midi,
                                      tied_in or index > 0, tied_out or not last,
                                      tag if first and index == 0 else None))
                    at += value

        position = stop
        first = False


def draw_note(c, x, staff_bottom, midi, length, tie_out, state, tag):
    diatonic, letter, acc = spell(midi + WRITTEN)
    base_d = BASE['d']
    y = staff_bottom + (diatonic - base_d) * HALF

    # ledger lines
    if diatonic < base_d:
        for d in range(base_d - 2, diatonic - 1, -2):
            yy = staff_bottom + (d - base_d) * HALF
            c.line(x - 6, yy, x + 6, yy)

    if diatonic > base_d + 8:
        for d in range(base_d + 10, diatonic + 1, 2):
            yy = staff_bottom + (d - base_d) * HALF
            c.line(x - 6, yy, x + 6, yy)

    # accidental, following the key signature and earlier notes in the bar
    key = (letter, diatonic // 7)
    current = state.get(key, KEY_FLATS.get(letter, 0))

    if acc != current:
        sign = '♭' if acc == -1 else ('♮' if acc == 0 else '♯')
        c.setFont('Music', 20)
        c.drawString(x - 14, y - 3.8, sign)
        state[key] = acc

    base = None

    for value, b, dots in VALUES:
        if abs(value - length) < 1e-6:
            base, dotted = b, dots

    # notehead
    c.saveState()
    c.translate(x, y)
    c.rotate(20)

    if base >= 2:
        c.setLineWidth(1.0)
        c.ellipse(-4.2, -3, 4.2, 3, stroke=1, fill=0)
    else:
        c.ellipse(-4.2, -3, 4.2, 3, stroke=0, fill=1)

    c.restoreState()

    if dotted:
        c.circle(x + 7, y + (1.5 if (diatonic - base_d) % 2 == 0 else 0), 1, stroke=0, fill=1)

    # stem and flags
    if base < 4:
        up = diatonic < base_d + 4

        if up:
            top = y + 24
            c.line(x + 4, y, x + 4, top)
            sx, sy, direction = x + 4, top, -1
        else:
            bottom = y - 24
            c.line(x - 4, y, x - 4, bottom)
            sx, sy, direction = x - 4, bottom, 1

        flags = 0 if base >= 1 else (1 if base == 0.5 else 2)

        for flag in range(flags):
            offset = flag * 4 * direction * -1
            p = c.beginPath()
            p.moveTo(sx, sy + offset)
            p.curveTo(sx + 8, sy + offset + direction * 6, sx + 8, sy + offset + direction * 10, sx + 3, sy + offset + direction * 14)
            c.drawPath(p, stroke=1, fill=0)

    if tag:
        c.setFont('Text', 7)
        c.drawString(x - 6, staff_bottom + 5 * SPACE + 14, tag)

    return y


def draw_rest(c, x, staff_bottom, length):
    mid = staff_bottom + 2 * SPACE

    if length >= 4:
        c.rect(x - 4, mid + SPACE - 3, 8, 3, stroke=0, fill=1)
        return

    if length >= 2:
        c.rect(x - 4, mid, 8, 3, stroke=0, fill=1)
        return

    c.setFont('Music', 14)

    if length >= 1:
        c.drawString(x - 3, mid - 4, '\U0001D13D')
    elif length >= 0.5:
        c.drawString(x - 3, mid - 4, '\U0001D13E')
    else:
        c.drawString(x - 3, mid - 4, '\U0001D13F')


def main(out):
    bars = build_bars()
    chart = gen.make_chart()
    c = canvas.Canvas(out, pagesize=landscape(A4))
    c.setTitle('Transylvanian Lullaby: double bass, F minor')

    def header():
        c.setFont('TextBold', 15)
        c.drawString(MARGIN, PAGE_H - 36, 'Transylvanian Lullaby: double bass')
        c.setFont('Text', 8.5)
        c.drawString(MARGIN, PAGE_H - 50, 'Key: F minor (four flats), 4/4 throughout, no key change.  Written pitch, an octave above the sound, as bass parts are normally written.  Bass clef, with tenor clef where the part rises.')
        c.drawString(MARGIN, PAGE_H - 61, 'Tuning: just intonation, F fixed (F4 = 349.2282 Hz).  Cents from equal temperament: Gb +11.7, G +3.9, Ab +15.6, A -13.7, Bb -2.0, B -9.8, C +2.0, Db +13.7, D +5.9, Eb -3.9, E -11.7.')
        c.drawString(MARGIN, PAGE_H - 72, 'Bars 1 to 5 tacet.  60 bpm, then swing 160 bpm from bar 24 (swung eighths), rit. through bar 75, then 60 bpm from bar 76.  Bars 60 to 75: bass carries the melody, arco.')

    header()
    top = PAGE_H - 100
    system = 0
    bar = FIRST_BAR
    staff_x = MARGIN + 42
    bar_w = (PAGE_W - MARGIN - staff_x) / BARS_PER_SYSTEM
    ties = {}

    while bar <= LAST_BAR:
        row_top = top - system * SYSTEM_HEIGHT

        if row_top - SYSTEM_HEIGHT < MARGIN:
            c.showPage()
            header()
            system = 0
            row_top = top

        staff_bottom = row_top - 52 - 5 * SPACE
        highest = 0

        for column in range(BARS_PER_SYSTEM):
            for item in bars.get(bar + column, []):
                if item[0] == 'note':
                    highest = max(highest, spell(item[3] + WRITTEN)[0])

        tenor = highest > 30
        BASE['d'] = 22 if tenor else 18
        c.setLineWidth(0.5)

        for line in range(5):
            y = staff_bottom + line * SPACE
            c.line(staff_x - 38, y, PAGE_W - MARGIN, y)

        c.line(staff_x - 38, staff_bottom, staff_x - 38, staff_bottom + 4 * SPACE)
        c.setFont('Music', 28)

        if tenor:
            c.setFont('Music', 22)
            c.drawString(staff_x - 36, staff_bottom + SPACE + 2, '\U0001D121')
            c.setFont('Music', 28)
        else:
            c.drawString(staff_x - 36, staff_bottom + 2 * SPACE - 3, '\U0001D122')
        c.setFont('Music', 20)

        for index, d in enumerate(KEY_TENOR if tenor else KEY_BASS):
            c.drawString(staff_x - 10 + index * 6, staff_bottom + (d - BASE['d']) * HALF - 4.5, '♭')

        for column in range(BARS_PER_SYSTEM):
            current_bar = bar + column

            if current_bar > LAST_BAR:
                break

            x0 = staff_x + column * bar_w
            c.setLineWidth(0.6)
            c.line(x0 + bar_w, staff_bottom, x0 + bar_w, staff_bottom + 4 * SPACE)
            c.setFont('Text', 7)
            c.drawString(x0 + 2, staff_bottom + 5 * SPACE + 26, str(current_bar))

            if current_bar in chart:
                first, second = chart[current_bar]
                c.setFont('TextBold', 9)
                c.drawString(x0 + 20, staff_bottom + 5 * SPACE + 14 + 12, first)

                if second != first:
                    c.drawString(x0 + 20 + bar_w / 2, staff_bottom + 5 * SPACE + 14 + 12, second)

            state = {}
            usable = bar_w - 36

            for kind, start, length, midi, tied_in, tied_out, tag in bars[current_bar]:
                x = x0 + 24 + start / 4 * usable

                if kind == 'barrest':
                    draw_rest(c, x0 + bar_w / 2, staff_bottom, 4)
                elif kind == 'rest':
                    draw_rest(c, x, staff_bottom, length)
                else:
                    c.setLineWidth(0.8)
                    c.setFillColorRGB(0, 0, 0)
                    y = draw_note(c, x, staff_bottom, midi, length, tied_out, state, tag)

                    if tied_out:
                        ties[midi] = (x, y)

                    if tied_in and midi in ties:
                        px, py = ties.pop(midi)

                        if px < x:
                            c.setLineWidth(0.6)
                            p = c.beginPath()
                            p.moveTo(px + 4, py - 4)
                            p.curveTo(px + 12, py - 9, x - 12, y - 9, x - 4, y - 4)
                            c.drawPath(p, stroke=1, fill=0)
                        else:
                            ties[midi] = (px, py)

        bar += BARS_PER_SYSTEM
        system += 1

    c.save()


if __name__ == '__main__':
    main(sys.argv[1])
