#!/usr/bin/env python3
# a5scoremidi.py: a scrolling score overlay video made from MIDI files.
#
# One row of staves fills the bottom half of the frame, drawn in a chosen colour on black
# (or on transparency), and scrolls smoothly under a fixed red cursor. The top half is left
# empty so a video can be placed underneath later.
#
# Usage: a5scoremidi.py CONFIG.json [--out FILE.mp4] [--alpha-out FILE.webm]
#                        [--sample SEC ...] [--fps N] [--px-per-beat N] [--color R,G,B]
# See docs/NOTATION.md for the config file.

import bisect
import json
import math
import os
import subprocess
import sys

import mido
import numpy as np
from PIL import Image, ImageDraw
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.pdfgen import canvas

pdfmetrics.registerFont(TTFont('Music', '/usr/share/fonts/truetype/noto/NotoMusic-Regular.ttf'))
pdfmetrics.registerFont(TTFont('Text', '/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf'))
pdfmetrics.registerFont(TTFont('TextBold', '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf'))

WIDTH = 1920
HEIGHT = 1080
ROW_H = 540
SPACE = 9.0
HALF = SPACE / 2
LEFT_W = 220
TOP = 84
CHUNK = 4096

LETTER = {'C': 0, 'D': 1, 'E': 2, 'F': 3, 'G': 4, 'A': 5, 'B': 6}
FLAT_SPELL = {0: ('C', 0), 1: ('D', -1), 2: ('D', 0), 3: ('E', -1), 4: ('E', 0), 5: ('F', 0),
              6: ('G', -1), 7: ('G', 0), 8: ('A', -1), 9: ('A', 0), 10: ('B', -1), 11: ('B', 0)}
SHARP_SPELL = {0: ('C', 0), 1: ('C', 1), 2: ('D', 0), 3: ('D', 1), 4: ('E', 0), 5: ('F', 0),
               6: ('F', 1), 7: ('G', 0), 8: ('G', 1), 9: ('A', 0), 10: ('A', 1), 11: ('B', 0)}
FLAT_ORDER = ['B', 'E', 'A', 'D', 'G', 'C', 'F']
SHARP_ORDER = ['F', 'C', 'G', 'D', 'A', 'E', 'B']
TREBLE_FLATS = [34, 37, 33, 36, 32, 35, 31]
TREBLE_SHARPS = [38, 35, 39, 36, 33, 37, 34]
VALUES = [(6.0, 4, 1), (4.0, 4, 0), (3.0, 2, 1), (2.0, 2, 0), (1.5, 1, 1), (1.0, 1, 0), (0.75, 0.5, 1), (0.5, 0.5, 0), (0.25, 0.25, 0)]
CLEF_BASE = {'treble': 30, 'bass': 18}


# the settings, with defaults for anything the config leaves out
def load_config(path):
    with open(path) as handle:
        config = json.load(handle)

    base = os.path.dirname(os.path.abspath(path))
    config['_base'] = base
    config.setdefault('title', '')
    config.setdefault('key', 0)
    config.setdefault('swing', False)
    config.setdefault('px_per_beat', 120)
    config.setdefault('fps', 30)
    config.setdefault('color', [255, 255, 255])
    config.setdefault('cursor_color', [255, 50, 50])
    config.setdefault('cursor_x', WIDTH // 8)
    config.setdefault('ottava_above', 84)
    return config


# a path in the config, relative to the config file, with ~ expanded
def where(config, name):
    return os.path.join(config['_base'], os.path.expanduser(name))


# the notes of a midi file as (beat, midi, length), the tempo changes and the time signature
def load_midi(path):
    mid = mido.MidiFile(path)
    ppq = mid.ticks_per_beat
    open_notes = {}
    found = []
    tempos = []
    signature = None

    for track in mid.tracks:
        tick = 0

        for msg in track:
            tick += msg.time

            if msg.type == 'set_tempo':
                tempos.append((tick / ppq, 60e6 / msg.tempo))

            if msg.type == 'time_signature' and signature is None:
                signature = (msg.numerator, msg.denominator)

            if msg.type == 'note_on' and msg.velocity > 0:
                open_notes.setdefault((msg.channel, msg.note), []).append(tick)
            elif msg.type in ('note_off', 'note_on') and open_notes.get((msg.channel, msg.note)):
                start = open_notes[(msg.channel, msg.note)].pop(0)
                found.append((start / ppq, msg.note, (tick - start) / ppq))

    return sorted(found), sorted(set(tempos)), signature


class Tempo:
    # beats and seconds, following the tempo changes
    def __init__(self, changes):
        changes = list(changes)

        if not changes or changes[0][0] > 0:
            changes.insert(0, (0.0, 120.0))

        self.beats = []
        self.seconds = []
        self.bpm = []
        seconds = 0.0
        last_beat = 0.0
        last_bpm = changes[0][1]

        for beat, bpm in changes:
            seconds += (beat - last_beat) * 60 / last_bpm
            self.beats.append(beat)
            self.seconds.append(seconds)
            self.bpm.append(bpm)
            last_beat = beat
            last_bpm = bpm

    def to_sec(self, beat):
        index = max(bisect.bisect_right(self.beats, beat) - 1, 0)
        return self.seconds[index] + (beat - self.beats[index]) * 60 / self.bpm[index]

    def to_beat(self, sec):
        index = max(bisect.bisect_right(self.seconds, sec) - 1, 0)
        return self.beats[index] + (sec - self.seconds[index]) * self.bpm[index] / 60


# snap a beat position to the notation grid, reading swung offbeats as eighths when asked
def snap(x, swing):
    whole = math.floor(x + 1e-6)

    if swing and abs(x - whole - 2 / 3) < 0.06:
        return whole + 0.5

    return round(x * 4) / 4


# diatonic number, letter and accidental for a midi note, spelled for the key
def spell(midi, key):
    letter, acc = (FLAT_SPELL if key < 0 else SHARP_SPELL)[midi % 12]
    octave = (midi - acc) // 12 - 1
    return LETTER[letter] + octave * 7, letter, acc


# the accidental each letter carries in the key signature
def key_letters(key):
    table = {}

    if key < 0:
        for letter in FLAT_ORDER[:-key]:
            table[letter] = -1
    else:
        for letter in SHARP_ORDER[:key]:
            table[letter] = 1

    return table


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

    for start, end, midi, tag in sorted(notes, key=lambda item: item[0]):
        if merged and merged[-1][2] == midi and start - merged[-1][5] <= 0.15:
            merged[-1][1] = max(merged[-1][1], end)
            merged[-1][4] = True
            merged[-1][5] = start
        else:
            merged.append([start, end, midi, tag, False, start])

    return [(a, b, m, t, trem) for a, b, m, t, trem, last in merged]


# the notes of one staff as (start, end, midi, tag, tremolo), from its config entry
def staff_notes(config, entry):
    notes = []

    for number, name in enumerate(entry['files']):
        found, tempos, signature = load_midi(where(config, name))
        tag = entry.get('tags', [None] * len(entry['files']))[number]
        notes += [(b, b + d, n, tag) for b, n, d in found]

    voice = entry.get('voice', 'all')

    if voice in ('upper', 'lower'):
        groups = {}

        for start, end, midi, tag in notes:
            groups.setdefault(round(start, 2), []).append((start, end, midi, tag))

        notes = []

        for key in sorted(groups):
            chord = sorted(groups[key], key=lambda item: item[2])
            notes.append(chord[-1] if voice == 'upper' else chord[0])

            if voice == 'lower' and len(chord) == 1:
                notes.pop()

    notes.sort(key=lambda item: item[0])
    previous = None
    shown = []

    for start, end, midi, tag in notes:
        shown.append((start, end, midi, tag if tag != previous else None))
        previous = tag

    if entry.get('tremolo', False):
        return merge_tremolo(shown)

    return [(a, b, m, t, False) for a, b, m, t in shown]


# turn one staff's notes (already at written pitch) into notation events per bar
def build_bars(notes, bar_len, bars_total, swing, shortest):
    onsets = []

    for start, end, midi, tag, trem in notes:
        s = snap(start, swing)
        e = snap(end, swing)

        if onsets and onsets[-1][0] == s:
            continue

        onsets.append([s, e, midi, tag, trem])

    for index in range(len(onsets) - 1):
        onsets[index][1] = min(onsets[index][1], onsets[index + 1][0])
        longest = onsets[index + 1][0] - onsets[index][0]
        wanted = max(onsets[index][1] - onsets[index][0], min(shortest, longest))
        onsets[index][1] = onsets[index][0] + max(wanted, 0.25)

    if onsets:
        onsets[-1][1] = max(onsets[-1][1], onsets[-1][0] + shortest)

    bars = {bar: [] for bar in range(1, bars_total + 1)}
    cursor = 0.0

    for s, e, midi, tag, trem in onsets:
        if s > cursor:
            put_span(bars, bar_len, 'rest', cursor, s, None)

        put_span(bars, bar_len, 'note', s, e, midi, tag, trem)
        cursor = e

    if cursor < bars_total * bar_len:
        put_span(bars, bar_len, 'rest', cursor, bars_total * bar_len, None)

    return bars


# add a note or rest to the bars, splitting across bar lines with ties
def put_span(bars, bar_len, kind, start, end, midi, tag=None, trem=False):
    position = start
    first = True

    while position < end - 1e-6:
        bar = int(position // bar_len + 1e-9) + 1
        stop = min(end, bar * bar_len)
        tied_in = not first
        tied_out = stop < end - 1e-6
        local = position - (bar - 1) * bar_len

        if bar in bars:
            if kind == 'rest' and local == 0 and abs(stop - position - bar_len) < 1e-6:
                bars[bar].append(('barrest', local, bar_len, None, False, False, position, None, False))
            else:
                at = local
                at_abs = position

                for index, (value, base, dots) in enumerate(split_length(stop - position)):
                    last = index == len(split_length(stop - position)) - 1
                    bars[bar].append((kind, at, value, midi, tied_in or index > 0, tied_out or not last,
                                      at_abs, tag if first and index == 0 else None, trem))
                    at += value
                    at_abs += value

        position = stop
        first = False


# the clef for a staff, chosen from its range when set to auto
def choose_clef(entry, written):
    clef = entry.get('clef', 'auto')

    if clef != 'auto':
        return clef

    pitches = sorted(n for s, e, n, t, trem in written)
    median = pitches[len(pitches) // 2] if pitches else 60
    return 'treble' if median >= 60 else 'bass'


# draw one notehead with its stem, flags, dot, ledger lines, accidental and tremolo marks
def draw_note(c, x, bottom, base_d, diatonic, sign, length, trem):
    y = bottom + (diatonic - base_d) * HALF

    if diatonic < base_d:
        for d in range(base_d - 2, diatonic - 1, -2):
            yy = bottom + (d - base_d) * HALF
            c.line(x - 8, yy, x + 8, yy)

    if diatonic > base_d + 8:
        for d in range(base_d + 10, diatonic + 1, 2):
            yy = bottom + (d - base_d) * HALF
            c.line(x - 8, yy, x + 8, yy)

    if sign:
        c.setFont('Music', 24)
        c.drawString(x - 18, y - 4.6, sign)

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

    up = diatonic < base_d + 4
    c.setLineWidth(1.0)

    if base < 4:
        if up:
            top = y + 31
            c.line(x + 5.2, y, x + 5.2, top)
            sx, sy, direction = x + 5.2, top, -1
        else:
            bottom_y = y - 31
            c.line(x - 5.2, y, x - 5.2, bottom_y)
            sx, sy, direction = x - 5.2, bottom_y, 1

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
            stem_x = x + 5.2 if up else x - 5.2
            stem_y = y + 17 if up else y - 17

            for k in (-5, 0, 5):
                c.line(stem_x - 6, stem_y + k - 3, stem_x + 6, stem_y + k + 3)
        else:
            for k in (-4, 0, 4):
                c.line(x - 6, y + 16 + k - 3, x + 6, y + 16 + k + 3)


# draw a rest
def draw_rest(c, x, bottom, length):
    mid = bottom + 2 * SPACE

    if length >= 3.5:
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


# read the chord file: lines of "bar: chord [chord]"
def load_chords(config):
    chords = {}
    name = config.get('chords')

    if not name:
        return chords

    for line in open(where(config, name)):
        line = line.split('#')[0].strip()

        if ':' in line:
            bar, rest = line.split(':', 1)
            chords[int(bar)] = rest.split()

    return chords


# everything laid out in strip coordinates, ready to draw in chunks
class Layout:
    def __init__(self, config):
        self.config = config
        self.px = float(config['px_per_beat'])
        self.pad = config['cursor_x'] + 80
        self.key = config['key']
        self.swing = config['swing']
        entries = config['staves']
        first = load_midi(where(config, entries[0]['files'][0]))
        tempo_file = config.get('tempo_from', entries[0]['files'][0])
        tempos = load_midi(where(config, tempo_file))
        self.tempo = Tempo(tempos[1])
        signature = tempos[2] or first[2] or (4, 4)
        self.bar_len = signature[0] * 4 / signature[1]
        self.chords = load_chords(config)

        raw = [staff_notes(config, entry) for entry in entries]
        last = max(end for notes in raw for start, end, m, t, trem in notes)
        self.bars_total = int(math.ceil(last / self.bar_len)) + 1
        self.end_beat = last
        stride = min(88, (ROW_H - TOP - 40) // len(entries))
        self.stride = stride
        self.staves = []
        self.ottava = []
        seg = self.bar_len * 4

        for index, entry in enumerate(entries):
            transpose = entry.get('transpose', 0)
            tops = {}

            for start, end, midi, tag, trem in raw[index]:
                tops[int(start // seg)] = max(tops.get(int(start // seg), 0), midi + transpose)

            moved = []
            clef_probe = [(s, e, m + transpose, t, tr) for s, e, m, t, tr in raw[index]]
            clef = choose_clef(entry, clef_probe)
            use_ottava = clef == 'treble' and entry.get('ottava', True)

            for start, end, midi, tag, trem in raw[index]:
                written = midi + transpose
                segment = int(start // seg)

                if use_ottava and tops[segment] > config['ottava_above']:
                    written -= 12

                    if (index, segment) not in self.ottava:
                        self.ottava.append((index, segment))

                moved.append((start, end, written, tag, trem))

            bars = build_bars(moved, self.bar_len, self.bars_total, self.swing, entry.get('shortest', 0.25))
            self.staves.append({'entry': entry, 'clef': clef, 'bars': bars, 'base_d': CLEF_BASE[clef],
                                'bottom': ROW_H - (TOP + index * stride + 4 * SPACE)})

        self.items = []
        self.ties = []
        self.heads = []
        self.plan()

    def x_of(self, beat):
        return self.pad + beat * self.px

    # work out the position, spelling and accidentals of every note, and the tie arcs
    def plan(self):
        table = key_letters(self.key)

        for index, staff in enumerate(self.staves):
            items = []
            pending = None

            for bar in range(1, self.bars_total + 1):
                state = {}

                for kind, local, length, midi, tied_in, tied_out, at_abs, tag, trem in staff['bars'][bar]:
                    x = self.x_of((bar - 1) * self.bar_len + local)

                    if kind == 'barrest':
                        items.append(('barrest', self.x_of((bar - 1) * self.bar_len + self.bar_len / 2), None, length, None, None, False))
                    elif kind == 'rest':
                        items.append(('rest', x, None, length, None, None, False))
                    else:
                        diatonic, letter, acc = spell(midi, self.key)
                        octave_key = (letter, diatonic // 7)
                        current = state.get(octave_key, table.get(letter, 0))
                        sign = None

                        if acc != current:
                            sign = '♭' if acc == -1 else ('♮' if acc == 0 else '♯')
                            state[octave_key] = acc

                        y = staff['bottom'] + (diatonic - staff['base_d']) * HALF
                        items.append(('note', x, diatonic, length, sign, tag, trem))
                        self.heads.append((at_abs, at_abs + max(length, 0.5), x, ROW_H - y))

                        if tied_in and pending and pending[2] == midi:
                            self.ties.append((index, pending[0], x, pending[1]))

                        pending = (x, y, midi) if tied_out else None

            staff['items'] = items

        self.heads.sort()

    # draw the scrolling strip of staves as a grey mask (white where ink is)
    def strip(self):
        total_w = int(self.x_of(self.bars_total * self.bar_len)) + WIDTH + 200
        pieces = math.ceil(total_w / CHUNK)
        image = Image.new('L', (pieces * CHUNK, ROW_H), 0)
        os.makedirs(self.config['_work'], exist_ok=True)

        for piece in range(pieces):
            x0 = piece * CHUNK
            path = os.path.join(self.config['_work'], f'chunk-{piece}.pdf')
            c = canvas.Canvas(path, pagesize=(CHUNK, ROW_H))
            c.translate(-x0, 0)
            self.draw_chunk(c, x0, x0 + CHUNK)
            c.showPage()
            c.save()
            subprocess.run(['pdftoppm', '-r', '72', '-png', '-singlefile', path, path[:-4]], check=True)
            part = Image.open(path[:-4] + '.png').convert('L')
            image.paste(ImageOpsInvert(part), (x0, 0))

        return image

    def draw_chunk(self, c, lo, hi):
        c.setFillColorRGB(0, 0, 0)
        c.setStrokeColorRGB(0, 0, 0)
        seg_px = self.bar_len * 4 * self.px

        for index, staff in enumerate(self.staves):
            bottom = staff['bottom']
            c.setLineWidth(0.8)

            for line in range(5):
                c.line(lo, bottom + line * SPACE, hi, bottom + line * SPACE)

            for bar in range(1, self.bars_total + 2):
                x = self.x_of((bar - 1) * self.bar_len)

                if lo - 5 <= x <= hi + 5:
                    c.line(x, bottom, x, bottom + 4 * SPACE)

            for kind, x, diatonic, length, sign, tag, trem in staff['items']:
                if not lo - 90 <= x <= hi + 90:
                    continue

                c.setFillColorRGB(0, 0, 0)
                c.setLineWidth(1.0)

                if kind == 'barrest':
                    draw_rest(c, x, bottom, 4)
                elif kind == 'rest':
                    draw_rest(c, x, bottom, length)
                else:
                    draw_note(c, x, bottom, staff['base_d'], diatonic, sign, length, trem)

                    if tag:
                        c.setFont('Text', 12)
                        c.drawString(x - 8, bottom + 5 * SPACE + 12, tag)

        for index, x1, x2, y in self.ties:
            if x2 < lo - 90 or x1 > hi + 90:
                continue

            c.setLineWidth(0.9)
            p = c.beginPath()
            p.moveTo(x1 + 4, y - 5)
            p.curveTo(x1 + 12, y - 11, x2 - 12, y - 11, x2 - 4, y - 5)
            c.drawPath(p, stroke=1, fill=0)

        for index, segment in self.ottava:
            x1 = self.x_of(segment * self.bar_len * 4)
            x2 = x1 + seg_px

            if x2 < lo or x1 > hi:
                continue

            bottom = self.staves[index]['bottom']
            c.setFont('Text', 13)
            c.drawString(x1 + 6, bottom + 5 * SPACE + 6, '8va')
            c.setDash(4, 3)
            c.setLineWidth(0.8)
            c.line(x1 + 34, bottom + 5 * SPACE + 10, x2 - 6, bottom + 5 * SPACE + 10)
            c.setDash()

        top_y = ROW_H - 26

        for bar in range(1, self.bars_total + 1):
            x = self.x_of((bar - 1) * self.bar_len)

            if not lo - 120 <= x <= hi + 40:
                continue

            c.setFont('Text', 11)
            c.drawString(x + 4, top_y, str(bar))
            names = self.chords.get(bar, [])

            for number, name in enumerate(names):
                c.setFont('TextBold', 17)
                c.drawString(x + 8 + number * self.bar_len / max(len(names), 1) * self.px, top_y - 24, name)

    # the fixed left side: staff lines, names, clefs and the key signature
    def left(self):
        image = Image.new('L', (LEFT_W, ROW_H), 0)
        path = os.path.join(self.config['_work'], 'left.pdf')
        c = canvas.Canvas(path, pagesize=(LEFT_W, ROW_H))
        positions = TREBLE_FLATS if self.key < 0 else TREBLE_SHARPS

        for staff in self.staves:
            bottom = staff['bottom']
            clef = staff['clef']
            c.setFillColorRGB(0, 0, 0)
            c.setLineWidth(0.8)

            for line in range(5):
                c.line(0, bottom + line * SPACE, LEFT_W, bottom + line * SPACE)

            c.setFont('TextBold', 13)
            c.drawString(10, bottom + 2 * SPACE - 4, staff['entry']['name'])

            if clef == 'treble':
                c.setFont('Music', 44)
                c.drawString(122, bottom + SPACE - 3, '\U0001D11E')
            else:
                c.setFont('Music', 36)
                c.drawString(122, bottom + 2 * SPACE - 4, '\U0001D122')

            c.setFont('Music', 24)
            sign = '♭' if self.key < 0 else '♯'
            shift = 0 if clef == 'treble' else 14

            for k in range(abs(self.key)):
                d = positions[k] - shift
                c.drawString(164 + k * 8, bottom + (d - staff['base_d']) * HALF - 4.8, sign)

        c.showPage()
        c.save()
        subprocess.run(['pdftoppm', '-r', '72', '-png', '-singlefile', path, path[:-4]], check=True)
        return ImageOpsInvert(Image.open(path[:-4] + '.png').convert('L'))


# white ink on black from black ink on white
def ImageOpsInvert(image):
    from PIL import ImageOps
    return ImageOps.invert(image)


def parse_colour(text):
    return [int(v) for v in text.split(',')]


def main():
    args = sys.argv[1:]

    if not args:
        print(__doc__)
        return

    config = load_config(args[0])
    config['_work'] = os.path.expanduser('~/arb/asp5/scratch/notation/scoremidi/')
    out = alpha_out = None
    samples = []
    index = 1

    while index < len(args):
        arg = args[index]

        if arg == '--out':
            out = args[index + 1]
            index += 2
        elif arg == '--alpha-out':
            alpha_out = args[index + 1]
            index += 2
        elif arg == '--fps':
            config['fps'] = int(args[index + 1])
            index += 2
        elif arg == '--px-per-beat':
            config['px_per_beat'] = float(args[index + 1])
            index += 2
        elif arg == '--color':
            config['color'] = parse_colour(args[index + 1])
            index += 2
        elif arg == '--sample':
            index += 1

            while index < len(args) and not args[index].startswith('--'):
                samples.append(float(args[index]))
                index += 1
        else:
            sys.exit('unknown option ' + arg)

    layout = Layout(config)
    strip = layout.strip()
    left = layout.left()
    black = Image.new('RGB', (WIDTH, ROW_H), (0, 0, 0))
    ink = Image.new('RGB', (WIDTH, ROW_H), tuple(config['color']))
    cursor_x = config['cursor_x']
    cursor_colour = tuple(config['cursor_color'])
    first_staff = layout.staves[0]
    last_staff = layout.staves[-1]
    cursor_top = ROW_H - (first_staff['bottom'] + 4 * SPACE) - 22
    cursor_bottom = ROW_H - last_staff['bottom'] + 14
    heads_start = [head[0] for head in layout.heads]

    def frame_rgb(sec):
        beat = layout.tempo.to_beat(sec)
        offset = int(round(layout.x_of(beat) - cursor_x))
        mask = strip.crop((offset, 0, offset + WIDTH, ROW_H))
        mask.paste(left, (0, 0))
        image = Image.composite(ink, black, mask)
        draw = ImageDraw.Draw(image)
        low = bisect.bisect_left(heads_start, beat - 12)

        for start, end, hx, hy in layout.heads[low:]:
            if start > beat:
                break

            if beat < end:
                sx = hx - offset

                if LEFT_W < sx < WIDTH:
                    draw.ellipse([sx - 7, hy - 5.5, sx + 7, hy + 5.5], fill=cursor_colour)

        draw.line([(cursor_x, cursor_top), (cursor_x, cursor_bottom)], fill=cursor_colour, width=3)
        return image

    if samples:
        for number, sec in enumerate(samples):
            frame = Image.new('RGB', (WIDTH, HEIGHT), (0, 0, 0))
            frame.paste(frame_rgb(sec), (0, HEIGHT - ROW_H))
            frame.save(config['_work'] + f'sample-{number}.png')

        return

    audio = where(config, config['audio']) if config.get('audio') else None
    fps = config['fps']
    duration = layout.tempo.to_sec(layout.end_beat) + 2.0

    if audio:
        duration = float(subprocess.run(['soxi', '-D', audio], capture_output=True, text=True).stdout)

    frames = int(duration * fps)
    writers = []

    if out:
        command = ['ffmpeg', '-y', '-loglevel', 'error', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-s', f'{WIDTH}x{HEIGHT}', '-r', str(fps), '-i', '-']

        if audio:
            command += ['-i', audio, '-c:a', 'aac', '-b:a', '192k', '-shortest']

        command += ['-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-crf', '20', out]
        writers.append(('rgb', subprocess.Popen(command, stdin=subprocess.PIPE)))

    if alpha_out:
        command = ['ffmpeg', '-y', '-loglevel', 'error', '-f', 'rawvideo', '-pix_fmt', 'rgba', '-s', f'{WIDTH}x{HEIGHT}', '-r', str(fps), '-i', '-',
                   '-c:v', 'libvpx-vp9', '-pix_fmt', 'yuva420p', '-auto-alt-ref', '0', '-deadline', 'realtime', '-cpu-used', '8', '-row-mt', '1', '-b:v', '4M', alpha_out]
        writers.append(('rgba', subprocess.Popen(command, stdin=subprocess.PIPE)))

    top_rgb = bytes(WIDTH * (HEIGHT - ROW_H) * 3)
    top_rgba = bytes(WIDTH * (HEIGHT - ROW_H) * 4)

    for frame in range(frames):
        image = frame_rgb(frame / fps)

        for kind, writer in writers:
            if kind == 'rgb':
                writer.stdin.write(top_rgb + image.tobytes())
            else:
                pixels = np.asarray(image).astype(np.float32)
                alpha = pixels.max(axis=2)
                safe = np.maximum(alpha, 1.0)
                straight = np.clip(pixels * 255.0 / safe[:, :, None], 0, 255)
                rgba = np.dstack([straight, alpha]).astype(np.uint8)
                writer.stdin.write(top_rgba + rgba.tobytes())

    for kind, writer in writers:
        writer.stdin.close()
        writer.wait()

    print('frames', frames, 'bars', layout.bars_total)


if __name__ == '__main__':
    main()
