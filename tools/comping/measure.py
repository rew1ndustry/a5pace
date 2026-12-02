"""Align the score to every pass of every recent take and measure each note."""
import glob
import multiprocessing
import os
import pickle
import subprocess
import sys
from importlib.machinery import SourceFileLoader

import numpy as np

sys.path.insert(0, os.path.expanduser('~/arb/asp4/prod'))

from pitch import track

A = SourceFileLoader('acomper', os.path.expanduser('~/bin/acomper')).load_module()

FS = 48000
HOP = 480
WIN = 2048
LOOP = 3648000
FIRST_ITER = 153
MIDI_PATH = os.path.expanduser('~/Desktop/transylvanianLullaby_asp4/tlj/tljust.mid')
SCORE = A.read_midi(MIDI_PATH)
SEARCH = 40          # frames each side of the beat in which a note may start


# Read one exported take as mono floating point.
def read_audio(path):
    command = ['sox', path, '-t', 'raw', '-e', 'signed', '-b', '32', '-c', '1', '-']
    raw = subprocess.run(command, check=True, capture_output=True).stdout
    return np.frombuffer(raw, dtype='<i4').astype(np.float64) / 2 ** 31


# Per-frame pitch (MIDI number, nan if unvoiced) and level (dB), timed at frame centres.
def frames(x):
    padded = np.r_[np.zeros(WIN // 2), x, np.zeros(WIN)]
    p = track(padded, hop=HOP, win=WIN)
    count = len(x) // HOP
    p = p[:count]

    hz = p[:, 1]
    midi = np.where(hz > 0, 69 + 12 * np.log2(np.maximum(hz, 1) / 440.0), np.nan)

    squares = np.r_[0, np.cumsum(padded ** 2)]
    centres = np.arange(count) * HOP + WIN // 2
    power = (squares[centres + HOP] - squares[centres - HOP]) / (2 * HOP)
    level = 10 * np.log10(np.maximum(power, 1e-12))

    return midi, level


# How well each frame fits a target pitch: positive for the note, negative for another.
def emission(midi, level, target):
    distance = np.abs(midi - target)
    score = np.where(distance < 0.6, 1.0, -0.5)
    score[np.isnan(midi)] = 0.0
    score[level < -50] = 0.0
    return score


# Find the best start frame of every note, in order, each near its beat.
def align(midi, level, octave):
    count = len(midi)

    # evidence that something new starts here: the level rises or the pitch jumps
    rise = np.zeros(count)
    rise[3:-3] = np.clip((level[6:] - level[:-6]) / 12.0, 0, 1)

    values = []
    backs = []
    choices = []
    sums = []

    for k, (start, end, note, bend) in enumerate(SCORE):
        beat = int(round(start * FS / HOP))
        here = np.arange(max(beat - SEARCH, 0), min(beat + SEARCH + 1, count - 2))
        choices.append(here)

        fit = emission(midi, level, note + octave + bend / 100.0)
        sums.append(np.r_[0, np.cumsum(fit)])

        bonus = 6.0 * rise[here] - 0.08 * np.abs(here - beat)

        if k == 0:
            values.append(bonus)
            backs.append(None)
            continue

        before = choices[k - 1]
        total = sums[k - 1][here][:, None] - sums[k - 1][before][None, :] + values[k - 1][None, :]
        total[here[:, None] - before[None, :] < 8] = -1e18

        backs.append(np.argmax(total, axis=1))
        values.append(total[np.arange(len(here)), backs[k]] + bonus)

    last_end = min(int(SCORE[-1][1] * FS / HOP), count)
    final = values[-1] + sums[-1][last_end] - sums[-1][choices[-1]]
    pick = int(np.argmax(final))

    bounds = [0] * len(SCORE)

    for k in range(len(SCORE) - 1, -1, -1):
        bounds[k] = int(choices[k][pick])

        if k:
            pick = int(backs[k][pick])

    bounds.append(last_end)
    return bounds


# Harmonic levels (dB, relative to their sum) and harmonic-to-noise ratio of a steady stretch.
def tone(x, f0):
    size = 4096

    if len(x) < size:
        x = np.r_[x, np.zeros(size - len(x))]

    window = np.hanning(size)
    spectrum = np.zeros(size * 2 + 1)
    used = 0

    for i in range(0, len(x) - size + 1, size // 4):
        spectrum += np.abs(np.fft.rfft(x[i:i + size] * window, size * 4)) ** 2
        used += 1

    spectrum /= max(used, 1)
    bin_hz = FS / (size * 4)
    harmonics = []
    inside = 0.0

    for h in range(1, 9):
        low = int((h * f0 - max(h * f0 * 0.015, 25)) / bin_hz)
        high = int((h * f0 + max(h * f0 * 0.015, 25)) / bin_hz) + 1
        power = float(spectrum[low:high].sum())
        harmonics.append(power)
        inside += power

    top = int(min(8.5 * f0, 12000) / bin_hz)
    bottom = int(0.5 * f0 / bin_hz)
    whole = float(spectrum[bottom:top].sum())

    shape = 10 * np.log10(np.array(harmonics) / max(inside, 1e-20) + 1e-5)
    hnr = 10 * np.log10(inside / max(whole - inside, 1e-20))

    return shape, float(hnr)


# Extend a note's edge over matching frames. Next to a repeated pitch the extension counts only
# if it ends in a break and leaves the neighbour at least 200 ms; otherwise the alignment decides.
def reach(match, level, edge, step, repeated, limit):
    start = edge
    i = edge + step
    missed = 0

    while 0 <= i < len(match) and level[i] > -50 and missed <= 3:
        if match[i]:
            edge = i
            missed = 0
        else:
            missed += 1

        i += step

    if repeated:
        # an attack has no pitch for a few frames, so look a little further for the silence
        beyond = range(edge + step, edge + 16 * step, step)
        broke = any(0 <= j < len(match) and level[j] <= -50 for j in beyond)

        if not broke or (edge - limit) * step > 0:
            return start

    return edge


# Measure one note between its boundary and the next; None if it was not played.
def measure_note(x, midi, level, bounds, k, octave):
    start, end, note, bend = SCORE[k]
    target = note + octave + bend / 100.0
    lo = bounds[k]
    hi = bounds[k + 1]

    match = (np.abs(midi - target) < 0.6) & (level > -50)

    # the sounding part: from the first three matching frames, allowing short gaps
    first = None

    for i in range(max(lo - 6, 0), min(hi, len(midi) - 3)):
        if match[i] and match[i + 1] and match[i + 2]:
            first = i
            break

    if first is None:
        return None

    last = first
    gap = 0

    for i in range(first, min(hi + 3, len(midi))):
        if match[i]:
            last = i
            gap = 0
        else:
            gap += 1

            if gap > 8:
                break

    # follow the note out to its true start and end, wherever the beat is; only a
    # repeated pitch with no break between is divided where the alignment put it
    before = bounds[k - 1] + 20 if k > 0 else 0
    after = bounds[k + 2] - 20 if k + 2 < len(bounds) else len(midi)
    first = reach(match, level, first, -1, k > 0 and SCORE[k - 1][2] == note, before)
    last = reach(match, level, last, 1, k + 1 < len(SCORE) and SCORE[k + 1][2] == note, after)

    inside = np.arange(first, last + 1)
    good = inside[match[inside]]

    if len(good) < 8:
        return None

    trim = min(6, len(good) // 5)
    core = good[trim:len(good) - trim]
    cents = 100 * (midi[core] - target)
    middle = float(np.median(cents))

    nominal = (end - start) * FS / HOP
    coverage = min(len(good) / nominal, 1.0)

    f0 = 440.0 * 2 ** ((target + middle / 100.0 - 69) / 12.0)
    shape, hnr = tone(x[core[0] * HOP:(core[-1] + 1) * HOP], f0)

    third = max(len(cents) // 3, 1)
    drift = float(np.median(cents[-third:]) - np.median(cents[:third]))

    return dict(
        first=int(first),
        last=int(last),
        bound=int(lo),
        next_bound=int(hi),
        cents=middle,
        wobble=float(np.percentile(np.abs(cents - middle), 75)),
        drift=drift,
        onset=float((first * HOP / FS - start) * 1000),
        coverage=float(coverage),
        level=float(10 * np.log10(np.mean(10 ** (level[core] / 10)))),
        level_wobble=float(np.std(level[core])),
        shape=shape,
        hnr=hnr,
    )


# All passes of one exported take, each read in whichever octave fits it better.
def measure_take(path):
    name = os.path.basename(path)[:-5].split('_')
    iteration = int(name[-2])
    offset = int(name[-1])
    x = read_audio(path)
    out = []

    for number in range(len(x) // LOOP):
        part = x[number * LOOP:(number + 1) * LOOP]

        if np.abs(part).max() < 0.002:
            continue

        midi, level = frames(part)
        best = None

        for octave in (0, 12):
            bounds = align(midi, level, octave)
            notes = [measure_note(part, midi, level, bounds, k, octave) for k in range(len(SCORE))]
            weight = sum(n['coverage'] for n in notes if n and abs(n['cents']) < 50)

            if best is None or weight > best['weight']:
                best = dict(weight=weight, octave=octave, notes=notes)

        if best['weight'] < 1.0:
            continue

        sounding = np.nonzero(level > -45)[0]
        best.update(
            iteration=iteration,
            offset=offset,
            number=number,
            path=path,
            from_s=float(sounding[0] * HOP / FS),
            to_s=float(sounding[-1] * HOP / FS),
        )
        out.append(best)

    return out


# Measure every take from FIRST_ITER on and keep the result in one pickle.
def main(export_dir, out_path):
    paths = []

    for path in sorted(glob.glob(export_dir + '/transylvanianLullaby_*.flac')):
        iteration = int(os.path.basename(path).split('_')[1])

        if FIRST_ITER <= iteration < 90000:
            paths.append(path)

    with multiprocessing.Pool(10) as pool:
        results = pool.map(measure_take, paths, chunksize=1)

    passes = [p for group in results for p in group]

    with open(out_path, 'wb') as f:
        pickle.dump(passes, f)

    print('%d takes, %d passes with notes' % (len(paths), len(passes)))


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
