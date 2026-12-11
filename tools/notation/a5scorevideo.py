import math
import os
import subprocess
import sys

import mido
from PIL import Image, ImageDraw
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.pdfgen import canvas

import gen
import just

BASE_DIR = '/home/nut/Desktop/transylvanianLullabyBeds/'
WORK = os.path.expanduser('~/arb/asp5/scratch/notation/')
PREFIX = BASE_DIR + 'Transylvanian_Lullaby_Swing_just_soloEnding_'
AUDIO = BASE_DIR + 'transylvanianLullaby_bed14-just-soloEnding-trimmed.flac'

pdfmetrics.registerFont(TTFont('Music', '/usr/share/fonts/truetype/noto/NotoMusic-Regular.ttf'))
pdfmetrics.registerFont(TTFont('Text', '/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf'))
pdfmetrics.registerFont(TTFont('TextBold', '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf'))

WIDTH = 1920
HEIGHT = 1080
SPACE = 9.0
HALF = SPACE / 2
FPS = 30
FIRST_BAR = 28
LAST_BAR = 51
BARS_PER_SYSTEM = 4
SYSTEMS_PER_PAGE = 2
STAFF_X = 200
MARGIN_RIGHT = 50
BAR_W = (WIDTH - STAFF_X - MARGIN_RIGHT) / BARS_PER_SYSTEM
LEAD = 1.5

SPELL = {0: ('C', 0), 1: ('D', -1), 2: ('D', 0), 3: ('E', -1), 4: ('E', 0), 5: ('F', 0),
         6: ('G', -1), 7: ('G', 0), 8: ('A', -1), 9: ('A', 0), 10: ('B', -1), 11: ('B', 0)}
LETTER = {'C': 0, 'D': 1, 'E': 2, 'F': 3, 'G': 4, 'A': 5, 'B': 6}
KEY_FLATS = {'B': -1, 'E': -1, 'A': -1, 'D': -1}
VALUES = [(6.0, 4, 1), (4.0, 4, 0), (3.0, 2, 1), (2.0, 2, 0), (1.5, 1, 1), (1.0, 1, 0), (0.75, 0.5, 1), (0.5, 0.5, 0), (0.25, 0.25, 0)]

# name, clef, bottom-line diatonic number, written shift, key signature positions
STAVES = [
    ('Violin', 'treble', 30, 0, [34, 37, 33, 36]),
    ('Violin comp 1', 'treble', 30, 0, [34, 37, 33, 36]),
    ('Violin comp 2', 'treble', 30, 0, [34, 37, 33, 36]),
    ('Bass (written)', 'bass', 18, 12, [20, 23, 19, 22]),
]


# read the notes of a midi file as (beat, midi, length), plus the tempo changes
def load(name):
    mid = mido.MidiFile(PREFIX + name + '.mid')
    ppq = mid.ticks_per_beat
    open_notes = {}
    found = []
    tempos = []

    for track in mid.tracks:
        tick = 0

        for msg in track:
            tick += msg.time

            if msg.type == 'set_tempo':
                tempos.append((tick / ppq, 60e6 / msg.tempo))

            if msg.type == 'note_on' and msg.velocity > 0:
                open_notes.setdefault((msg.channel, msg.note), []).append(tick)
            elif msg.type in ('note_off', 'note_on') and open_notes.get((msg.channel, msg.note)):
                start = open_notes[(msg.channel, msg.note)].pop(0)
                found.append((start / ppq, msg.note, (tick - start) / ppq))

    return sorted(found), sorted(set(tempos))


TEMPOS = load('Violin_melody')[1]


# seconds at a beat, following the tempo changes
def beat_to_sec(beat):
    seconds = 0.0
    last_beat = 0.0
    bpm = 60.0

    for change_beat, change_bpm in TEMPOS:
        if change_beat >= beat:
            break

        seconds += (change_beat - last_beat) * 60 / bpm
        last_beat = change_beat
        bpm = change_bpm

    return seconds + (beat - last_beat) * 60 / bpm


# the beat at a time in seconds
def sec_to_beat(sec):
    low, high = 0.0, 400.0

    for step in range(60):
        mid = (low + high) / 2

        if beat_to_sec(mid) < sec:
            low = mid
        else:
            high = mid

    return low


# snap a beat position to the notation grid, reading swung offbeats as eighths
def snap(x):
    whole = math.floor(x + 1e-6)
    frac = x - whole

    if abs(frac - 2 / 3) < 0.06:
        return whole + 0.5

    return round(x * 4) / 4


# diatonic number, letter and accidental for a midi note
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


# the four parts as lists of (start, end, midi), within the excerpt
def parts():
    low = FIRST_BAR * 4 - 4
    high = LAST_BAR * 4

    melody = [(b, b + d, n) for b, n, d in load('Violin_melody')[0] if low <= b < high]
    comp = load('Violin_comp')[0]
    bass = [(b, b + d, n) for b, n, d in load('Bass_pizz')[0] if low <= b < high]

    groups = {}

    for b, n, d in comp:
        if low <= b < high:
            groups.setdefault(round(b, 2), []).append((b, b + d, n))

    upper = []
    lower = []

    for key in sorted(groups):
        chord = sorted(groups[key], key=lambda item: item[2])
        upper.append(chord[-1])

        if len(chord) > 1:
            lower.append(chord[0])

    return [melody, upper, lower, bass]


# turn one staff's notes into notation events per bar
def build_bars(notes, shift, shortest=0.25):
    onsets = []

    for start, end, midi in sorted(notes):
        s = snap(start)
        e = snap(end)

        if onsets and onsets[-1][0] == s:
            continue

        onsets.append([s, e, midi + shift, start, end])

    for index in range(len(onsets) - 1):
        onsets[index][1] = min(onsets[index][1], onsets[index + 1][0])

        longest = onsets[index + 1][0] - onsets[index][0]
        wanted = max(onsets[index][1] - onsets[index][0], min(shortest, longest))
        onsets[index][1] = onsets[index][0] + max(wanted, 0.25)

    onsets[-1][1] = max(onsets[-1][1], onsets[-1][0] + shortest)

    bars = {bar: [] for bar in range(FIRST_BAR, LAST_BAR + 1)}
    cursor = FIRST_BAR * 4 - 4

    for s, e, midi, start, end in onsets:
        if s > cursor:
            put_span(bars, 'rest', cursor, s, None)

        put_span(bars, 'note', s, e, midi)
        cursor = e

    end_of_excerpt = LAST_BAR * 4

    if cursor < end_of_excerpt:
        put_span(bars, 'rest', cursor, end_of_excerpt, None)

    return bars


# add a note or rest to the bars, splitting across bar lines with ties
def put_span(bars, kind, start, end, midi):
    position = start
    first = True

    while position < end - 1e-6:
        bar = int(position // 4 + 1e-9) + 1
        stop = min(end, bar * 4)
        tied_in = not first
        tied_out = stop < end - 1e-6
        local = position - (bar - 1) * 4

        if bar in bars:
            if kind == 'rest' and local == 0 and stop - position == 4:
                bars[bar].append(('barrest', local, 4, None, False, False, position))
            else:
                at = local
                at_abs = position
                pieces = split_length(stop - position)

                for index, (value, base, dots) in enumerate(pieces):
                    last = index == len(pieces) - 1
                    bars[bar].append((kind, at, value, midi, tied_in or index > 0, tied_out or not last, at_abs))
                    at += value
                    at_abs += value

        position = stop
        first = False


# draw one note, returning the notehead position
def draw_note(c, x, staff_bottom, base_d, midi, length, state):
    diatonic, letter, acc = spell(midi)
    y = staff_bottom + (diatonic - base_d) * HALF

    if diatonic < base_d:
        for d in range(base_d - 2, diatonic - 1, -2):
            yy = staff_bottom + (d - base_d) * HALF
            c.line(x - 8, yy, x + 8, yy)

    if diatonic > base_d + 8:
        for d in range(base_d + 10, diatonic + 1, 2):
            yy = staff_bottom + (d - base_d) * HALF
            c.line(x - 8, yy, x + 8, yy)

    key = (letter, diatonic // 7)
    current = state.get(key, KEY_FLATS.get(letter, 0))

    if acc != current:
        sign = '♭' if acc == -1 else ('♮' if acc == 0 else '♯')
        c.setFont('Music', 24)
        c.drawString(x - 18, y - 4.6, sign)
        state[key] = acc

    base = 1
    dotted = 0

    for value, b, dots in VALUES:
        if abs(value - length) < 1e-6:
            base, dotted = b, dots

    c.saveState()
    c.translate(x, y)
    c.rotate(20)

    if base >= 2:
        c.setLineWidth(1.3)
        c.ellipse(-5.4, -3.9, 5.4, 3.9, stroke=1, fill=0)
    else:
        c.ellipse(-5.4, -3.9, 5.4, 3.9, stroke=0, fill=1)

    c.restoreState()

    if dotted:
        c.circle(x + 9, y + (2 if (diatonic - base_d) % 2 == 0 else 0), 1.4, stroke=0, fill=1)

    if base < 4:
        up = diatonic < base_d + 4
        c.setLineWidth(1.0)

        if up:
            top = y + 31
            c.line(x + 5.2, y, x + 5.2, top)
            sx, sy, direction = x + 5.2, top, -1
        else:
            bottom = y - 31
            c.line(x - 5.2, y, x - 5.2, bottom)
            sx, sy, direction = x - 5.2, bottom, 1

        flags = 0 if base >= 1 else (1 if base == 0.5 else 2)

        for flag in range(flags):
            offset = flag * 5 * direction * -1
            p = c.beginPath()
            p.moveTo(sx, sy + offset)
            p.curveTo(sx + 10, sy + offset + direction * 8, sx + 10, sy + offset + direction * 13, sx + 4, sy + offset + direction * 18)
            c.drawPath(p, stroke=1, fill=0)

    return y


# draw a rest
def draw_rest(c, x, staff_bottom, length):
    mid = staff_bottom + 2 * SPACE

    if length >= 4:
        c.rect(x - 5, mid + SPACE - 4, 10, 4, stroke=0, fill=1)
        return

    if length >= 2:
        c.rect(x - 5, mid, 10, 4, stroke=0, fill=1)
        return

    c.setFont('Music', 18)

    if length >= 1:
        c.drawString(x - 4, mid - 5, '\U0001D13D')
    elif length >= 0.5:
        c.drawString(x - 4, mid - 5, '\U0001D13E')
    else:
        c.drawString(x - 4, mid - 5, '\U0001D13F')


# where a beat sits across a system
def bar_x(bar, local):
    column = (bar - FIRST_BAR) % BARS_PER_SYSTEM
    return STAFF_X + column * BAR_W + 46 + local / 4 * (BAR_W - 80)


# the top of each system on a page, measured from the top of the page
def system_top(row):
    return 120 + row * 470


# bottom of a staff in page coordinates (reportlab y goes up)
def staff_bottom(row, index):
    top = system_top(row)
    return HEIGHT - (top + 60 + index * 88 + 4 * SPACE)


def main():
    os.makedirs(WORK, exist_ok=True)
    chart = gen.make_chart()
    staff_parts = parts()
    staff_bars = [build_bars(notes, STAVES[i][3], 0.5 if i in (1, 2) else 0.25) for i, notes in enumerate(staff_parts)]
    bars_per_page = BARS_PER_SYSTEM * SYSTEMS_PER_PAGE
    total_bars = LAST_BAR - FIRST_BAR + 1
    pages = math.ceil(total_bars / bars_per_page)
    c = canvas.Canvas(WORK + 'score.pdf', pagesize=(WIDTH, HEIGHT))
    heads = []

    for page in range(pages):
        c.setFont('TextBold', 24)
        c.drawString(STAFF_X - 70, HEIGHT - 52, 'Transylvanian Lullaby (swing verses)')
        c.setFont('Text', 14)
        c.drawString(STAFF_X - 70, HEIGHT - 76, 'F minor, just intonation.  Written pitch: violins as written, bass an octave above the sound.')

        for row in range(SYSTEMS_PER_PAGE):
            first_bar = FIRST_BAR + page * bars_per_page + row * BARS_PER_SYSTEM

            if first_bar > LAST_BAR:
                break

            for index, (name, clef, base_d, shift, key_positions) in enumerate(STAVES):
                bottom = staff_bottom(row, index)
                c.setLineWidth(0.8)

                for line in range(5):
                    yy = bottom + line * SPACE
                    c.line(STAFF_X - 66, yy, WIDTH - MARGIN_RIGHT, yy)

                c.line(STAFF_X - 66, bottom, STAFF_X - 66, bottom + 4 * SPACE)
                c.setFont('TextBold', 13)
                c.drawString(14, bottom + 2 * SPACE - 4, name)

                if clef == 'treble':
                    c.setFont('Music', 44)
                    c.drawString(STAFF_X - 62, bottom + SPACE - 3, '\U0001D11E')
                else:
                    c.setFont('Music', 36)
                    c.drawString(STAFF_X - 62, bottom + 2 * SPACE - 4, '\U0001D122')

                c.setFont('Music', 24)

                for k, d in enumerate(key_positions):
                    c.drawString(STAFF_X - 26 + k * 8, bottom + (d - base_d) * HALF - 4.8, '♭')

                for column in range(BARS_PER_SYSTEM):
                    bar = first_bar + column

                    if bar > LAST_BAR:
                        break

                    x0 = STAFF_X + column * BAR_W
                    c.setLineWidth(0.8)
                    c.line(x0 + BAR_W, bottom, x0 + BAR_W, bottom + 4 * SPACE)
                    state = {}
                    ties = {}

                    for kind, local, length, midi, tied_in, tied_out, at_abs in staff_bars[index][bar]:
                        x = bar_x(bar, local)

                        if kind == 'barrest':
                            draw_rest(c, x0 + BAR_W / 2, bottom, 4)
                        elif kind == 'rest':
                            draw_rest(c, x, bottom, length)
                        else:
                            c.setFillColorRGB(0, 0, 0)
                            c.setLineWidth(1.0)
                            y = draw_note(c, x, bottom, base_d, midi, length, state)
                            heads.append((page, row, index, x, HEIGHT - y, at_abs, at_abs + max(length, 0.5)))

            for column in range(BARS_PER_SYSTEM):
                bar = first_bar + column

                if bar > LAST_BAR:
                    break

                x0 = STAFF_X + column * BAR_W
                top_y = HEIGHT - (system_top(row) + 20)
                c.setFont('Text', 11)
                c.drawString(x0 + 4, top_y + 14, str(bar))

                if bar in chart:
                    first, second = chart[bar]
                    c.setFont('TextBold', 17)
                    c.drawString(x0 + 46, top_y - 8, first)

                    if second != first:
                        c.drawString(x0 + 46 + (BAR_W - 80) / 2, top_y - 8, second)

        c.showPage()

    c.save()
    subprocess.run(['pdftoppm', '-r', '72', '-png', WORK + 'score.pdf', WORK + 'page'], check=True)

    if sys.argv[1] == 'pages':
        return

    low_beat = FIRST_BAR * 4 - 4
    high_beat = LAST_BAR * 4
    start_sec = beat_to_sec(low_beat)
    end_sec = beat_to_sec(high_beat) + 1.0
    audio = WORK + 'excerpt.wav'
    subprocess.run(['sox', AUDIO, audio, 'trim', f'{start_sec:.3f}', f'{end_sec - start_sec:.3f}'], check=True)

    images = {}

    for page in range(pages):
        images[page] = Image.open(WORK + f'page-{page + 1}.png').convert('RGB')

    page_of = lambda beat: min(int((beat // 4 + 1 - FIRST_BAR) // bars_per_page), pages - 1)
    frames = int((end_sec - start_sec) * FPS)

    out = sys.argv[1]
    player = subprocess.Popen([
        'ffmpeg', '-y', '-loglevel', 'error', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-s', f'{WIDTH}x{HEIGHT}',
        '-r', str(FPS), '-i', '-', '-i', audio, '-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-crf', '20',
        '-c:a', 'aac', '-b:a', '192k', '-shortest', out,
    ], stdin=subprocess.PIPE)

    for frame in range(frames):
        sec = start_sec + frame / FPS
        beat = min(sec_to_beat(sec), high_beat - 0.001)
        show = page_of(min(beat + LEAD, high_beat - 0.001))
        image = images[show].copy()
        draw = ImageDraw.Draw(image)

        if page_of(beat) == show:
            bar = int(beat // 4) + 1
            local = beat - (bar - 1) * 4
            row = ((bar - FIRST_BAR) % bars_per_page) // BARS_PER_SYSTEM
            x = bar_x(bar, local)
            top = system_top(row) + 40
            bottom = system_top(row) + 60 + 3 * 88 + 4 * SPACE + 20
            draw.line([(x, top), (x, bottom)], fill=(200, 30, 30), width=3)

            for page, head_row, index, hx, hy, start, end in heads:
                if page == show and start <= beat < end:
                    draw.ellipse([hx - 7, hy - 5.5, hx + 7, hy + 5.5], fill=(220, 20, 20))

        player.stdin.write(image.tobytes())

    player.stdin.close()
    player.wait()
    print('frames', frames, 'pages', pages)


if __name__ == '__main__':
    main()
