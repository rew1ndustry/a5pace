"""Choose a base pass plus punch-in runs per octave, and render them."""
import csv
import os
import pickle
import subprocess
import sys

import numpy as np

from measure import FS, HOP, LOOP, SCORE, A, frames, read_audio

K = len(SCORE)

PATCH = 1.0          # cost per note taken from anywhere but the base pass
JOIN = 5.0           # cost per splice: this is what favours long connected runs
MISSING = 30.0       # cost of a note that is wrong or absent
LONG_PATCH = 2.0     # the same two costs for the alternative with longer runs
LONG_JOIN = 9.0
HARMONIC_WEIGHT = np.array([1.0, 1.0, 0.8, 0.6, 0.5, 0.4, 0.3, 0.2])

audio_cache = {}


# A short identity for a pass: take number as the space names it, and loop pass if the take is long.
def label(p):
    text = '%d.%d' % (p['iteration'], p['offset'])

    if p['iteration'] == 173:
        text += ' pass %d' % (p['number'] + 1)

    return text


# The audio, pitch and level of one pass, loaded once.
def load(p):
    key = (p['path'], p['number'])

    if key not in audio_cache:
        x = read_audio(p['path'])[p['number'] * LOOP:(p['number'] + 1) * LOOP]
        midi, level = frames(x)
        audio_cache[key] = (x, level, midi)

    return audio_cache[key][:2]


# Is this note recognisably the written one?
def playable(n):
    return n is not None and abs(n['cents']) < 50 and n['coverage'] >= 0.4 and abs(n['onset']) <= 350


# Typical tone, noise and level for each written pitch in one octave, from its decent renditions.
def references(passes):
    gathered = {}

    for p in passes:
        for k, n in enumerate(p['notes']):
            if playable(n) and abs(n['cents']) < 30:
                gathered.setdefault(SCORE[k][2], []).append(n)

    out = {}

    for pitch, notes in gathered.items():
        out[pitch] = dict(
            shape=np.median([n['shape'] for n in notes], axis=0),
            hnr=float(np.median([n['hnr'] for n in notes])),
            level=float(np.median([n['level'] for n in notes])),
        )

    return out


# The separate faults of one rendition; their sum is its cost.
def faults(n, ref):
    difference = np.clip(n['shape'], -35, 0) - np.clip(ref['shape'], -35, 0)
    distance = float(np.sum(np.abs(difference) * HARMONIC_WEIGHT) / HARMONIC_WEIGHT.sum())

    return dict(
        pitch=min(abs(n['cents']) / 12.0, 4.0),
        steady=min(n['wobble'] / 10.0, 2.0) + min(abs(n['drift']) / 30.0, 1.5),
        tone=min(distance / 4.0, 3.0),
        noise=min(max(ref['hnr'] - n['hnr'], 0) / 6.0, 2.0),
        level=min(abs(n['level'] - ref['level']) / 6.0, 2.0),
        timing=min(abs(n['onset']) / 100.0, 3.5),
        length=(1.0 - n['coverage']) * 2.5,
        distance=distance,
    )


# Add a cost to every note of every pass.
def score_notes(passes, refs):
    for p in passes:
        p['cost'] = []

        for k, n in enumerate(p['notes']):
            if not playable(n):
                p['cost'].append(None)
                continue

            f = faults(n, refs[SCORE[k][2]])
            n['faults'] = f
            p['cost'].append(sum(value for name, value in f.items() if name != 'distance'))


# The extra cost of splicing from note k-1 of pass a into note k of pass b.
def splice_cost(a, b, k):
    left = a['notes'][k - 1]
    right = b['notes'][k]
    cost = JOIN

    if left is None or right is None:
        return cost

    cost += min(abs(left['level'] - right['level']) / 8.0, 1.5)
    cost += min(abs(left['cents'] - right['cents']) / 40.0, 1.0)

    # the incoming note starts while the outgoing one is still sounding
    overlap = (left['last'] - right['first']) * HOP / FS
    cost += min(max(overlap - 0.03, 0) / 0.1, 3.0)

    # a hole between them
    cost += min(max(-overlap - 0.30, 0) / 0.2, 2.0)

    # the incoming note is slurred from the one before it, so there is no clean place to cut
    previous = b['notes'][k - 1]

    if previous is not None and right['first'] - previous['last'] <= 2:
        cost += 1.0

    return cost


# Exact best choice of a pass for every note, with the given pass as the base.
def solve(base, passes):
    count = len(passes)
    node = np.full((K, count), MISSING)

    for i, p in enumerate(passes):
        for k in range(K):
            if p['cost'][k] is not None:
                node[k, i] = p['cost'][k]
            elif p is not base:
                node[k, i] = 1e9

            if p is not base:
                node[k, i] += PATCH

    total = node[0].copy()
    back = np.zeros((K, count), dtype=int)

    for k in range(1, K):
        step = np.array([[0.0 if i == j else splice_cost(passes[i], passes[j], k) for j in range(count)] for i in range(count)])
        through = total[:, None] + step
        back[k] = np.argmin(through, axis=0)
        total = through[back[k], np.arange(count)] + node[k]

    pick = int(np.argmin(total))
    value = float(total[pick])
    chosen = [None] * K

    for k in range(K - 1, -1, -1):
        chosen[k] = passes[pick]
        pick = int(back[k, pick])

    return value, chosen


# Did the pass play from the pickup to the last note?
def complete(p):
    played = sum(playable(n) for n in p['notes'])
    return p['from_s'] <= 8.0 and p['to_s'] >= 71.5 and played >= 30


# Cost of a pass taken whole, with no fixes.
def alone(p):
    return sum(MISSING if c is None else c for c in p['cost'])


# Group consecutive notes from the same pass into runs of (first note, last note, pass).
def runs_of(chosen):
    runs = []

    for k, p in enumerate(chosen):
        if runs and runs[-1][2] is p and runs[-1][1] == k - 1:
            runs[-1][1] = k
        else:
            runs.append([k, k, p])

    return runs


# Walk from a frame towards a limit and return the last frame that still sounds before 100 ms of silence.
def sound_edge(level, other, origin, limit, step):
    edge = origin
    quiet = 0
    foreign = 0

    for i in range(origin + step, limit + step, step):
        if i < 0 or i >= len(level):
            break

        if level[i] > -50 and other[i]:
            # another pitch: after 50 ms of it this is a neighbouring note, not ours
            foreign += 1

            if foreign >= 5:
                break
        elif level[i] > -50:
            edge = i
            quiet = 0
            foreign = 0
        else:
            quiet += 1

            if quiet >= 10:
                break

    return edge


# The sample range that holds a run with every note whole: all its sound, up to the pass's own neighbouring notes.
def extent(p, i, j):
    x, level = load(p)

    # a note that is wrong or absent has no measured start, so the beat stands in
    def start_frame(k):
        n = p['notes'][k]
        return n['first'] if n else int(SCORE[k][0] * FS / HOP)

    # frames holding a pitch that is not note k's, in any octave (the tracker can slip one)
    def other_than(k):
        distance = np.abs(audio_cache[(p['path'], p['number'])][2] - (SCORE[k][2] + SCORE[k][3] / 100.0))
        distance = np.abs((distance + 6) % 12 - 6)
        return np.nan_to_num(distance, nan=0.0) > 0.8

    first = start_frame(i)
    floor = max(first - 30, 0)

    if i > 0 and p['notes'][i - 1]:
        floor = min(p['notes'][i - 1]['last'] + 1, first)

    start = sound_edge(level, other_than(i), first, floor, -1) - 2

    n = p['notes'][j]
    last = n['last'] if n else int(SCORE[j][1] * FS / HOP)

    if j + 1 >= K:
        ceiling = len(level) - 1
    elif p['notes'][j + 1]:
        ceiling = max(p['notes'][j + 1]['first'] - 1, last)
    else:
        ceiling = max(start_frame(j + 1), last + 30)

    end = sound_edge(level, other_than(j), last, ceiling, 1) + 4

    return max(start * HOP, 0), min(end * HOP, len(x))


# Equal-power fade over the two ends of a copied segment.
def faded(segment, fade_in, fade_out):
    out = segment.copy()
    a = min(fade_in, len(out))
    b = min(fade_out, len(out))
    out[:a] *= np.sin(np.linspace(0, np.pi / 2, a))
    out[len(out) - b:] *= np.cos(np.linspace(0, np.pi / 2, b))
    return out


# Add the given (pass, start, end) pieces into one loop-length track.
def mix_pieces(pieces):
    track = np.zeros(LOOP)

    for p, start, end in pieces:
        x, level = load(p)
        track[start:end] += faded(x[start:end], int(0.010 * FS), int(0.020 * FS))

    return track


# Piece boundaries for a comp: every run is kept whole, so neighbours may overlap.
def comp_pieces(runs):
    return [[p, *extent(p, i, j)] for i, j, p in runs]


# Write mono 24 bit FLAC at unity gain, never over an existing file.
def write_flac(path, track):
    if os.path.exists(path):
        sys.exit('%s exists: not overwritten' % path)

    pcm = np.clip(np.rint(track * 2 ** 31), -2 ** 31, 2 ** 31 - 1).astype('<i4')
    command = ['sox', '-D', '-t', 'raw', '-r', str(FS), '-e', 'signed', '-b', '32', '-c', '1', '-', '-b', '24', path]
    subprocess.run(command, input=pcm.tobytes(), check=True)


# Note number, bar and name as text.
def where(k, octave):
    start, end, note, bend = SCORE[k]
    return '%s %s' % (A.barbeat(start), A.name(note + octave))


# One CSV row describing a chosen rendition.
def row(track, k, p, octave):
    n = p['notes'][k]
    values = [track, k + 1, where(k, octave), label(p)]

    if n is None:
        return values + ['wrong or absent']

    return values + ['%+.0f' % n['cents'], '%+.0f' % n['onset'], '%.0f' % (100 * n['coverage']),
                     '%.1f' % n['faults']['distance'] if 'faults' in n else '', '%.1f' % n['level']]


# A note that still wants attention, with the reason.
def weakness(k, p, octave):
    n = p['notes'][k]

    if not playable(n):
        return '%s: wrong or absent in every usable take' % where(k, octave)

    reasons = []

    if abs(n['cents']) > 20:
        reasons.append('%+.0f cents' % n['cents'])

    if abs(n['onset']) > 150:
        reasons.append('%+.0f ms' % n['onset'])

    if n['coverage'] < 0.5:
        reasons.append('only %.0f%% of its length' % (100 * n['coverage']))

    if n['faults']['distance'] > 7:
        reasons.append('tone unlike the other renditions')

    if not reasons:
        return None

    return '%s (take %s): %s' % (where(k, octave), label(p), ', '.join(reasons))


# The alternative comp that accepts weaker notes in exchange for fewer splices.
def long_version(name, octave, candidates, passes, out):
    global JOIN, PATCH

    usual = JOIN, PATCH
    JOIN, PATCH = LONG_JOIN, LONG_PATCH
    (value, chosen), base = sorted(((solve(b, passes), b) for b in candidates), key=lambda r: r[0][0])[0]
    JOIN, PATCH = usual

    runs = runs_of(chosen)
    write_flac('%s/%s-solo-longruns.flac' % (out, name), mix_pieces(comp_pieces(runs)))
    notes = [chosen[k]['notes'][k] for k in range(K) if playable(chosen[k]['notes'][k])]

    text = 'Longer-runs alternative: base take %s, %d runs, %d notes usable, median pitch error %.0f cents, %d within 20 cents.' % (
        label(base), len(runs), len(notes), np.median([abs(n['cents']) for n in notes]), sum(abs(n['cents']) <= 20 for n in notes))

    return chosen, text


# Build one octave: comps, report text and CSV rows.
def build(name, octave, passes, out, rows):
    refs = references(passes)
    score_notes(passes, refs)

    candidates = [p for p in passes if complete(p)]
    results = sorted(((solve(base, passes), base) for base in candidates), key=lambda r: r[0][0])
    (value, chosen), base = results[0]
    runs = runs_of(chosen)

    write_flac('%s/%s-solo.flac' % (out, name), mix_pieces(comp_pieces(runs)))

    for k in range(K):
        rows.append(row('%s-solo' % name, k, chosen[k], octave))

    long_chosen, long_text = long_version(name, octave, candidates, passes, out)

    for k in range(K):
        rows.append(row('%s-solo-longruns' % name, k, long_chosen[k], octave))

    chosen_notes = [chosen[k]['notes'][k] for k in range(K) if playable(chosen[k]['notes'][k])]
    base_notes = [n for n in base['notes'] if playable(n)]
    from_base = sum(p is base for p in chosen)

    text = ['## %s octave' % name.capitalize(), '']
    text.append('Base take: **%s**. %d of the %d notes come from it; %d punch-in runs cover the other %d.' % (
        label(base), from_base, K, sum(p is not base for i, j, p in runs), K - from_base))
    text.append('')

    for title, notes in (('Base take alone', base_notes), ('Finished solo', chosen_notes)):
        text.append('- %s: %d notes usable, median pitch error %.0f cents, %d within 20 cents, median timing error %.0f ms.' % (
            title, len(notes), np.median([abs(n['cents']) for n in notes]),
            sum(abs(n['cents']) <= 20 for n in notes), np.median([abs(n['onset']) for n in notes])))

    others = ['%s (cost %.0f alone, %.0f fixed)' % (label(b), alone(b), r[0]) for r, b in results[1:4]]
    text.append('- Chosen base cost: %.0f alone, %.0f fixed (lower is better). Next best of %d complete takes: %s.' % (
        alone(base), value, len(candidates), '; '.join(others)))
    text.append('')
    text.append(long_text)
    text.append('')
    text.append('Runs, in order (time in the track where each starts):')
    text.append('')

    for i, j, p in runs:
        span = 'note %d' % (i + 1) if i == j else 'notes %d to %d' % (i + 1, j + 1)
        tail = ' (base)' if p is base else ''
        seconds = extent(p, i, j)[0] / FS
        text.append('- %d:%04.1f, %s, from %s: take %s%s' % (seconds // 60, seconds % 60, span, where(i, octave), label(p), tail))

    weak = [w for w in (weakness(k, chosen[k], octave) for k in range(K)) if w]
    text.append('')
    text.append('Still weak, worth a new punch-in (%d):' % len(weak))
    text.append('')
    text += ['- %s' % w for w in weak]

    return text, runs, chosen


# Build both octaves and write the report and the per-note table.
def main(pickle_path, out):
    passes = pickle.load(open(pickle_path, 'rb'))
    os.makedirs(out, exist_ok=True)

    rows = []
    text = []

    for name, octave in (('lower', 0), ('upper', 12)):
        part, runs, chosen = build(name, octave, [p for p in passes if p['octave'] == octave], out, rows)
        text += part

    with open(out + '/octaves.md', 'w') as f:
        f.write('\n'.join(text))

    with open(out + '/notes.csv', 'w', newline='') as f:
        writer = csv.writer(f)
        writer.writerow(['track', 'note', 'position', 'take', 'cents', 'onset ms', 'length %', 'tone distance dB', 'level dB'])
        writer.writerows(rows)

    print('\n'.join(text))


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
