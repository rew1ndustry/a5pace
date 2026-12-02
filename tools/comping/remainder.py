"""Remainder tracks: only the unused notes held within 10 cents of just intonation, silence elsewhere."""
import csv
import os
import pickle
import sys

import numpy as np

import comp
from measure import FS, HOP, LOOP, SCORE

LIMIT = 10.0     # cents from the just target
SHARE = 0.95     # of the held part of the note that must be inside the limit (the rest allows tracker slips)


# Fraction of the held part of a note (attack and release trimmed) that is within the limit.
def held_share(p, k, octave):
    n = p['notes'][k]

    if n is None:
        return 0.0

    comp.load(p)
    x, level, midi = comp.audio_cache[(p['path'], p['number'])]
    target = SCORE[k][2] + octave + SCORE[k][3] / 100.0

    a = n['first'] + 6
    b = n['last'] - 5
    held = 100 * (midi[a:b] - target)
    held = held[~np.isnan(held) & (level[a:b] > -45)]

    if len(held) < 8:
        return 0.0

    return float(np.mean(np.abs(held) <= LIMIT))


# The samples of one note alone: its own attack and a short release, nothing of its neighbours.
def alone(p, k):
    n = p['notes'][k]
    start, end = comp.extent(p, k, k)
    start = max(start, (n['first'] - 15) * HOP)
    end = min(end, (n['last'] + 20) * HOP)

    return start, end


# Every passing note not used in the main solo; slurred neighbours from one pass stay as one piece.
def passing_units(passes, chosen, octave):
    units = []

    for p in passes:
        previous = None

        for k in range(len(SCORE)):
            if chosen[k] is p:
                continue

            share = held_share(p, k, octave)

            if share < SHARE:
                continue

            start, end = alone(p, k)

            if previous and previous['notes'][-1] == k - 1 and start < previous['end']:
                previous['notes'].append(k)
                previous['shares'].append(share)
                previous['end'] = end
            else:
                previous = dict(p=p, notes=[k], shares=[share], start=start, end=end)
                units.append(previous)

    return units


# First fit, steadiest notes first, so that no two pieces in a track overlap.
def pack(units):
    tracks = []

    def quality(unit):
        errors = [abs(unit['p']['notes'][k]['cents']) for k in unit['notes']]
        return (-np.mean(unit['shares']), np.mean(errors))

    for unit in sorted(units, key=quality):
        for track in tracks:
            if all(unit['end'] <= other['start'] or unit['start'] >= other['end'] for other in track):
                track.append(unit)
                break
        else:
            tracks.append([unit])

    return tracks


# Render both octaves and rewrite the table: solo rows are kept, remainder rows replaced.
def main(pickle_path, out):
    passes = pickle.load(open(pickle_path, 'rb'))
    os.makedirs(out + '/remainder', exist_ok=True)

    with open(out + '/notes.csv') as f:
        table = list(csv.reader(f))

    rows = [table[0]] + [r for r in table[1:] if 'solo' in r[0]]

    for name, octave in (('lower', 0), ('upper', 12)):
        group = [p for p in passes if p['octave'] == octave]
        comp.score_notes(group, comp.references(group))
        candidates = [p for p in group if comp.complete(p)]
        chosen = sorted(((comp.solve(b, group), b) for b in candidates), key=lambda r: r[0][0])[0][0][1]

        # make sure this is the same solo as the one already on disk
        on_disk = [r[3] for r in table if r[0] == name + '-solo']
        assert on_disk == [comp.label(p) for p in chosen]

        units = passing_units(group, chosen, octave)
        tracks = pack(units)

        for number, track in enumerate(tracks, 1):
            title = '%s-remainder-%02d' % (name, number)
            audio = np.zeros(LOOP)

            for unit in sorted(track, key=lambda u: u['start']):
                x = comp.load(unit['p'])[0]
                start = unit['start']
                end = unit['end']
                audio[start:end] += comp.faded(x[start:end], int(0.010 * FS), int(0.020 * FS))

                for k in unit['notes']:
                    rows.append(comp.row(title, k, unit['p'], octave))

            comp.write_flac('%s/remainder/%s.flac' % (out, title), audio)
            notes = sum(len(u['notes']) for u in track)
            sounding = sum(u['end'] - u['start'] for u in track) / FS
            print('%s: %d notes, %.1f s of sound in 76 s' % (title, notes, sounding))

        depth = max(sum(v['start'] <= u['start'] < v['end'] for v in units) for u in units)
        count = sum(len(u['notes']) for u in units)
        positions = {k for u in units for k in u['notes']}
        print('%s: %d notes, %d tracks (minimum possible %d), %d of 56 positions covered' % (
            name, count, len(tracks), depth, len(positions)))

    with open(out + '/notes.csv', 'w', newline='') as f:
        csv.writer(f).writerows(rows)


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
