#!/usr/bin/env python3
"""Lay Markdown files out to the project's rule, for viewers (Okular, Evolution) that are fussier than most.

    tools/mdlayout.py FILE...           lay the files out in place
    tools/mdlayout.py --check FILE...   change nothing; say which files are not laid out (exit 1)

What it does: a paragraph or a list item is one line; a heading, a list, a table and a fence each have a blank line
before and after.  It never changes a word.

What it cannot decide is printed as FILE:LINE, to be put right by hand: a fence inside a list, code that is only
indented, a line straight after a list that is not indented, and a list nested more than one level."""

import re
import sys

FENCE = re.compile(r'^(\s*)(```|~~~)')
ITEM = re.compile(r'^(\s*)([-*+]|\d+[.)])\s+(.*)$')
HEADING = re.compile(r'^#{1,6} ')


def lay_out(text, warn):
    """Return the text laid out; warn(line number, message) is called for what needs a person."""
    blocks = []         # [kind, text]: kinds are head, para, item, table, code
    fence = None        # the marker of the fence we are in
    blank = True        # the line before was blank

    for n, line in enumerate(text.split('\n'), 1):
        line = line.rstrip('\r')

        if fence:
            blocks[-1][1] += '\n' + line
            if line.strip() == fence:
                fence = None
                blank = True
            continue

        if not line.strip():
            blank = True
            continue

        if line.endswith('  '):
            warn(n, 'a hard line break (two spaces at the end)')
        line = line.rstrip()
        kind = blocks[-1][0] if blocks else None

        m = FENCE.match(line)
        if m:
            if m.group(1):
                warn(n, 'a fence that is not at the left margin')
            fence = m.group(2)
            blocks.append(['code', line])
            continue

        item = ITEM.match(line)
        if HEADING.match(line):
            blocks.append(['head', line])
        elif line.startswith('|'):
            if kind == 'table' and not blank:
                blocks[-1][1] += '\n' + line
            else:
                blocks.append(['table', line])
        elif item:
            if len(item.group(1)) > 3:
                warn(n, 'a list nested more than one level, or indented text')
            blocks.append(['item', line])
        elif kind in ('para', 'item') and not blank:
            if kind == 'item' and not line.startswith(' '):
                warn(n, 'a line straight after a list, not indented: part of the item, or a new paragraph?')
            blocks[-1][1] += ' ' + line.strip()
        else:
            if line.startswith('  '):
                warn(n, 'indented text: code, or a second paragraph of an item?')
            blocks.append(['para', line])
        blank = False

    if fence:
        warn(n, 'a fence that is never closed')

    # items stay together; everything else is set apart by a blank line
    out = ''
    before = None
    for kind, body in blocks:
        if before:
            out += '\n' if kind == before == 'item' else '\n\n'
        out += body
        before = kind
    return out + '\n'


def main(args):
    """Lay out or check each file named."""
    check = '--check' in args
    files = [a for a in args if a != '--check']
    if not files:
        print(__doc__)
        return 2

    bad = 0
    for name in files:
        with open(name, encoding='utf-8') as f:
            old = f.read()

        def warn(n, message):
            nonlocal bad
            bad = 1
            print(f'{name}:{n}: {message}')

        new = lay_out(old, warn)
        if new == old:
            continue

        if check:
            bad = 1
            print(f'{name}: not laid out: run tools/mdlayout.py {name}')
        else:
            with open(name, 'w', encoding='utf-8') as f:
                f.write(new)
            print(f'{name}: laid out')
    return bad


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
