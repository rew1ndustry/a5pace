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
FIRST_BAR = 1
LAST_BAR = 84
SYS_H = 420
HEADER = 100
SCROLL = 0.5
BARS_PER_SYSTEM = 4
STAFF_X = 200
MARGIN_RIGHT = 50
BAR_W = (WIDTH - STAFF_X - MARGIN_RIGHT) / BARS_PER_SYSTEM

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


# join rapid repeats of one pitch into a single tremolo note
def merge_tremolo(notes):
    merged = []

    for start, end, midi in sorted(notes):
        if merged and merged[-1][2] == midi and start - merged[-1][4] <= 0.15:
            merged[-1][1] = max(merged[-1][1], end)
            merged[-1][3] = True
            merged[-1][4] = start
        else:
            merged.append([start, end, midi, False, start])

    return [(a, b, m, None, trem) for a, b, m, trem, last in merged]


# the four parts as lists of (start, end, midi, tag, tremolo), over the whole piece
def parts():
    high = LAST_BAR * 4

    melody = [(b, b + d, n, None, False) for b, n, d in load('Violin_melody')[0] if b < high]
    groups = {}

    for b, n, d in load('Violin_comp')[0]:
        if b < high:
            groups.setdefault(round(b, 2), []).append((b, b + d, n))

    upper = []
    lower = []

    for key in sorted(groups):
        chord = sorted(groups[key], key=lambda item: item[2])
        upper.append(chord[-1])

        if len(chord) > 1:
            lower.append(chord[0])

    bass = []

    for name, tag in (('Bass_pizz', 'pizz.'), ('Bass_arco', 'arco')):
        bass += [(b, b + d, n, tag) for b, n, d in load(name)[0] if b < high]

    bass.sort()
    previous = None
    tagged = []

    for start, end, midi, tag in bass:
        tagged.append((start, end, midi, tag if tag != previous else None, False))
        previous = tag

    return [melody, merge_tremolo(upper), merge_tremolo(lower), tagged]


# turn one staff's notes (already at written pitch) into notation events per bar
def build_bars(notes, shortest=0.25):
    onsets = []

    for start, end, midi, tag, trem in sorted(notes, key=lambda item: item[0]):
        s = snap(start)
        e = snap(end)

        if onsets and onsets[-1][0] == s:
            continue

        onsets.append([s, e, midi, tag, trem])

    for index in range(len(onsets) - 1):
        onsets[index][1] = min(onsets[index][1], onsets[index + 1][0])
        longest = onsets[index + 1][0] - onsets[index][0]
        wanted = max(onsets[index][1] - onsets[index][0], min(shortest, longest))
        onsets[index][1] = onsets[index][0] + max(wanted, 0.25)

    onsets[-1][1] = max(onsets[-1][1], onsets[-1][0] + shortest)

    bars = {bar: [] for bar in range(FIRST_BAR, LAST_BAR + 1)}
    cursor = FIRST_BAR * 4 - 4

    for s, e, midi, tag, trem in onsets:
        if s > cursor:
            put_span(bars, 'rest', cursor, s, None)

        put_span(bars, 'note', s, e, midi, tag, trem)
        cursor = e

    end_of_piece = LAST_BAR * 4

    if cursor < end_of_piece:
        put_span(bars, 'rest', cursor, end_of_piece, None)

    return bars


# add a note or rest to the bars, splitting across bar lines with ties
def put_span(bars, kind, start, end, midi, tag=None, trem=False):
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
                bars[bar].append(('barrest', local, 4, None, False, False, position, None, False))
            else:
                at = local
                at_abs = position
                pieces = split_length(stop - position)

                for index, (value, base, dots) in enumerate(pieces):
                    last = index == len(pieces) - 1
                    bars[bar].append((kind, at, value, midi, tied_in or index > 0, tied_out or not last,
                                      at_abs, tag if first and index == 0 else None, trem))
                    at += value
                    at_abs += value

        position = stop
        first = False


# draw one note, returning the notehead position
def draw_note(c, x, staff_bottom, base_d, midi, length, state, trem=False):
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

    if trem:
        c.setLineWidth(2.2)

        if base < 4:
            stem_x = x + 5.2 if diatonic < base_d + 4 else x - 5.2
            stem_y = y + 17 if diatonic < base_d + 4 else y - 17

            for k in (-5, 0, 5):
                c.line(stem_x - 6, stem_y + k - 3, stem_x + 6, stem_y + k + 3)
        else:
            for k in (-4, 0, 4):
                c.line(x - 6, y + 16 + k - 3, x + 6, y + 16 + k + 3)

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


SYSTEM_TOP = 36


# bottom of a staff in system-page coordinates (reportlab y goes up)
def staff_bottom(index):
    return SYS_H - (SYSTEM_TOP + 60 + index * 88 + 4 * SPACE)


# draw one system (four bars, four staves) onto a page, collecting notehead positions
def draw_system(c, system, staff_bars, ottava, heads, chart):
    first_bar = FIRST_BAR + system * BARS_PER_SYSTEM

    for index, (name, clef, base_d, shift, key_positions) in enumerate(STAVES):
        bottom = staff_bottom(index)
        c.setLineWidth(0.8)
        c.setFillColorRGB(0, 0, 0)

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

        if (index, system) in ottava:
            c.setFont('Text', 13)
            c.drawString(STAFF_X - 30, bottom + 5 * SPACE + 6, '8va')
            c.setDash(4, 3)
            c.setLineWidth(0.8)
            c.line(STAFF_X + 2, bottom + 5 * SPACE + 10, WIDTH - MARGIN_RIGHT, bottom + 5 * SPACE + 10)
            c.setDash()

        for column in range(BARS_PER_SYSTEM):
            bar = first_bar + column

            if bar > LAST_BAR:
                break

            x0 = STAFF_X + column * BAR_W
            c.setLineWidth(0.8)
            c.line(x0 + BAR_W, bottom, x0 + BAR_W, bottom + 4 * SPACE)
            state = {}

            for kind, local, length, midi, tied_in, tied_out, at_abs, tag, trem in staff_bars[index][bar]:
                x = bar_x(bar, local)

                if kind == 'barrest':
                    draw_rest(c, x0 + BAR_W / 2, bottom, 4)
                elif kind == 'rest':
                    draw_rest(c, x, bottom, length)
                else:
                    c.setFillColorRGB(0, 0, 0)
                    c.setLineWidth(1.0)
                    y = draw_note(c, x, bottom, base_d, midi, length, state, trem)
                    heads.append((system, index, x, SYS_H - y, at_abs, at_abs + max(length, 0.5)))

                    if tag:
                        c.setFont('Text', 12)
                        c.drawString(x - 8, bottom + 5 * SPACE + 12, tag)

    for column in range(BARS_PER_SYSTEM):
        bar = first_bar + column

        if bar > LAST_BAR:
            break

        x0 = STAFF_X + column * BAR_W
        top_y = SYS_H - SYSTEM_TOP
        c.setFillColorRGB(0, 0, 0)
        c.setFont('Text', 11)
        c.drawString(x0 + 4, top_y - 2, str(bar))

        if bar in chart:
            first, second = chart[bar]
            c.setFont('TextBold', 17)
            c.drawString(x0 + 46, top_y - 24, first)

            if second != first:
                c.drawString(x0 + 46 + (BAR_W - 80) / 2, top_y - 24, second)


# bars of each staff at written pitch, with an octave down and an 8va sign where the part goes very high
def prepare():
    staff_parts = parts()
    ottava = set()
    staff_bars = []

    for index, notes in enumerate(staff_parts):
        top = {}

        for start, end, midi, tag, trem in notes:
            system = int(start // 16)
            top[system] = max(top.get(system, 0), midi + STAVES[index][3])

        moved = []

        for start, end, midi, tag, trem in notes:
            system = int(start // 16)
            written = midi + STAVES[index][3]

            if index < 3 and top[system] > 84:
                written -= 12
                ottava.add((index, system))

            moved.append((start, end, written, tag, trem))

        staff_bars.append(build_bars(moved, 0.5 if index in (1, 2) else 0.25))

    return staff_bars, ottava


def main():
    os.makedirs(WORK, exist_ok=True)
    chart = gen.make_chart()
    staff_bars, ottava = prepare()
    systems = math.ceil((LAST_BAR - FIRST_BAR + 1) / BARS_PER_SYSTEM)
    heads = []

    c = canvas.Canvas(WORK + 'systems.pdf', pagesize=(WIDTH, SYS_H))

    for system in range(systems):
        draw_system(c, system, staff_bars, ottava, heads, chart)
        c.showPage()

    c.save()

    for old in os.listdir(WORK):
        if old.startswith('sys-') and old.endswith('.png'):
            os.remove(WORK + old)

    subprocess.run(['pdftoppm', '-r', '72', '-png', WORK + 'systems.pdf', WORK + 'sys'], check=True)
    files = sorted(f for f in os.listdir(WORK) if f.startswith('sys-') and f.endswith('.png'))
    strip = Image.new('RGB', (WIDTH, SYS_H * (systems + 2)), (255, 255, 255))

    for number, name in enumerate(files):
        strip.paste(Image.open(WORK + name).convert('RGB'), (0, number * SYS_H))

    from PIL import ImageFont
    title_font = ImageFont.truetype('/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf', 30)
    small_font = ImageFont.truetype('/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf', 17)
    big_font = ImageFont.truetype('/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf', 34)

    by_system = {}

    for head in heads:
        by_system.setdefault(head[0], []).append(head)

    def window(sec):
        beat = min(sec_to_beat(sec), LAST_BAR * 4 - 0.001)
        system = int(beat // 16)
        start = beat_to_sec(system * 16)
        offset = system * SYS_H

        if system > 0 and sec - start < SCROLL:
            t = (sec - start) / SCROLL
            ease = t * t * (3 - 2 * t)
            offset = (system - 1) * SYS_H + ease * SYS_H

        image = Image.new('RGB', (WIDTH, HEIGHT), (255, 255, 255))
        offset = int(round(offset))
        image.paste(strip.crop((0, offset, WIDTH, offset + 2 * SYS_H)), (0, HEADER))
        draw = ImageDraw.Draw(image)
        draw.text((60, 22), 'Transylvanian Lullaby', fill=(0, 0, 0), font=title_font)
        draw.text((470, 34), 'F minor, just intonation.  Written pitch: violins as written (8va where marked), bass an octave above the sound.', fill=(60, 60, 60), font=small_font)

        bar = int(beat // 4) + 1
        draw.text((60, HEIGHT - 110), f'bar {bar}', fill=(0, 0, 0), font=big_font)
        draw.rectangle([60, HEIGHT - 50, WIDTH - 60, HEIGHT - 40], outline=(150, 150, 150))
        draw.rectangle([60, HEIGHT - 50, 60 + (WIDTH - 120) * beat / (LAST_BAR * 4), HEIGHT - 40], fill=(150, 150, 150))

        local = beat - (bar - 1) * 4
        x = bar_x(bar, local)
        top = HEADER + system * SYS_H - offset + SYSTEM_TOP + 30
        bottom = HEADER + (system + 1) * SYS_H - offset - 12
        draw.line([(x, top), (x, bottom)], fill=(200, 30, 30), width=3)

        for sys_no, index, hx, hy, h_start, h_end in by_system.get(system, []):
            if h_start <= beat < h_end:
                y = HEADER + system * SYS_H - offset + hy
                draw.ellipse([hx - 7, y - 5.5, hx + 7, y + 5.5], fill=(220, 20, 20))

        return image

    if sys.argv[1] == 'pages':
        for number, sec in enumerate([float(v) for v in sys.argv[2:]]):
            window(sec).save(WORK + f'sample-{number}.png')

        return

    duration = float(subprocess.run(['soxi', '-D', AUDIO], capture_output=True, text=True).stdout)
    frames = int(duration * FPS)
    out = sys.argv[1]
    player = subprocess.Popen([
        'ffmpeg', '-y', '-loglevel', 'error', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-s', f'{WIDTH}x{HEIGHT}',
        '-r', str(FPS), '-i', '-', '-i', AUDIO, '-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-crf', '20',
        '-c:a', 'aac', '-b:a', '192k', '-shortest', out,
    ], stdin=subprocess.PIPE)

    for frame in range(frames):
        player.stdin.write(window(frame / FPS).tobytes())

    player.stdin.close()
    player.wait()
    print('frames', frames, 'systems', systems)


if __name__ == '__main__':
    main()
