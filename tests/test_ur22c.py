#!/usr/bin/env python3
"""a5ur22c presets against the pretend card: save, change, load.  No window, no hardware."""
import importlib.machinery
import importlib.util
import os
import sys
import tempfile

os.environ['A5UR22C_FAKE'] = '1'
sys.dont_write_bytecode = True


# Load the window program as a module without starting it.
def load():
    path = os.path.join(os.path.dirname(__file__), '..', 'tools', 'a5ur22c.a5p')
    loader = importlib.machinery.SourceFileLoader('a5ur22c', path)
    module = importlib.util.module_from_spec(importlib.util.spec_from_loader('a5ur22c', loader))
    loader.exec_module(module)
    return module


g = load()
card = g.open_card()

# The amp knobs are card-wide, so they are always written to input 1's copy.
assert g.channel_of('lead-gain', 1) == 0
assert g.channel_of('comp-drive', 1) == 1

# Every named setting is somewhere in the window, once.
shown = g.PER_INPUT + g.DEVICE_WIDE + g.UNKNOWN_NAMES
assert sorted(shown) == sorted(g.PARAMS), set(shown) ^ set(g.PARAMS)

with tempfile.TemporaryDirectory() as folder:
    path = os.path.join(folder, 'sub', 'presets.json')
    presets = g.Presets(path)

    # An effect preset saved from input 1 loads onto input 2.
    card.set(g.PARAMS['eq-mid-gain'][0], 222, 0)
    presets.put('eq', 'bright', g.read_effect(card, 'eq', 0))
    again = g.Presets(path)
    assert again.names('eq') == ['bright']
    assert g.apply_writes(card, g.effect_writes(again.get('eq', 'bright'), 1)) == []
    assert card.get(g.PARAMS['eq-mid-gain'][0], 1) == 222

    # A global preset puts back both inputs, the shared settings and the amp numbers.
    card.set(g.PARAMS['main-volume'][0], 90, 0)
    card.set(110, 7, 1)
    card.set(g.PARAMS['lead-gain'][0], 77, 0)
    presets.put('global', 'mine', g.read_global(card))
    card.set(g.PARAMS['main-volume'][0], 10, 0)
    card.set(110, 8, 1)
    card.set(g.PARAMS['lead-gain'][0], 5, 0)
    assert g.apply_writes(card, g.global_writes(g.Presets(path).get('global', 'mine'))) == []
    assert card.get(g.PARAMS['main-volume'][0], 0) == 90
    assert card.get(110, 1) == 7
    assert card.get(g.PARAMS['lead-gain'][0], 0) == 77

    presets.delete('eq', 'bright')
    assert g.Presets(path).names('eq') == []

print('test_ur22c: ok')
