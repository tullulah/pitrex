#!/usr/bin/env python3
"""text_to_vec.py — a group's name as a .vec logo, in the menu's own vector font, once.

    python3 -I tools/text_to_vec.py VCHARS_C OUT.vec NAME "TEXT" GROUP COLOUR

For a group the menu has no drawn logo for: its maker's name set in VMMenu's character set
(VMMSrc/vchars.c, compiled here on the host and asked for each letter's strokes), laid out
like the drawn logos that go on their side (turn 90, as Sega's and Vectrex's). The strokes
are lines, not outlines: extruded, each is a ribbon, as the PiTrex logo's are. The .vec is the
logo from then on: a real one can be traced over it in the editor.

The font has no '&': this draws one, in the same 2 x 4 cell."""
import json
import os
import subprocess
import sys
import tempfile

CELL_W, CELL_H = 2, 4          # vchars.c's cell
ADVANCE = CELL_W + 1           # a letter and a space
UNIT = 15                      # font units to the logo's: letters as tall as Vectrex's (44 x 1.5)
DEPTH_OF_HEIGHT = 0.18         # as logos_to_vec.py
EXTRA = {'&': [(2, 0, 0, 3), (0, 3, 1, 4), (1, 4, 2, 3), (2, 3, 0, 1), (0, 1, 1, 0), (1, 0, 2, 1)]}

HARNESS = r'''
#include <stdio.h>
#include "vchars.h"
int main(int argc, char **argv)
{
    for (const char *c = argv[1]; *c; c++) {
        vShape s = fnGetChar(*c);
        printf("%d", s.size);
        for (int i = 0; i < s.size; i++) printf(" %d", s.array[i]);
        printf("\n");
    }
    return 0;
}
'''


def glyphs(vchars_c, text):
    with tempfile.TemporaryDirectory() as d:
        src, exe = os.path.join(d, 'h.c'), os.path.join(d, 'h')
        open(src, 'w').write(HARNESS)
        subprocess.run(['cc', '-w', '-I', os.path.dirname(vchars_c), src, vchars_c, '-o', exe], check=True)
        out = subprocess.run([exe, text], capture_output=True, text=True, check=True).stdout.splitlines()
    res = []
    for ch, line in zip(text, out):
        v = [int(n) for n in line.split()[1:]]
        segs = [tuple(v[i:i + 4]) for i in range(0, len(v) - 3, 4)]
        if not segs and ch in EXTRA:
            segs = EXTRA[ch]
        if not segs and ch != ' ':
            sys.exit('text_to_vec: the font has no %r' % ch)
        res.append(segs)
    return res


def paths_of(segments):
    paths = []
    for x0, y0, x1, y1 in segments:
        if paths and paths[-1][-1] == (x0, y0):
            paths[-1].append((x1, y1))
        else:
            paths.append([(x0, y0), (x1, y1)])
    return paths


def main():
    vchars_c, dst, name, text, group, colour = sys.argv[1:7]
    segs = []
    for i, g in enumerate(glyphs(vchars_c, text)):
        segs += [(x0 + i * ADVANCE, y0, x1 + i * ADVANCE, y1) for x0, y0, x1, y1 in g]
    width = len(text) * ADVANCE - 1
    cx, cy = width / 2, CELL_H / 2
    paths = paths_of(segs)
    doc = {
        'version': '1.0', 'name': name,
        'canvas': {'width': 512, 'height': 256, 'origin': 'center'}, 'center_x': 0, 'center_y': 0,
        'source': {'tool': 'text_to_vec.py', 'from': 'VMMenu vchars.c', 'text': text},
        'menu': {'group': [group.upper()], 'colour': colour, 'scale': 1.0, 'turn': 90, 'edge': 80,
                 'depth': max(1, round(CELL_H * UNIT * DEPTH_OF_HEIGHT))},
        'layers': [{'name': 'default', 'visible': True, 'paths': [
            {'name': '%s_%d' % (name, i), 'intensity': 127, 'closed': False,
             'points': [{'x': round((x - cx) * UNIT), 'y': round((y - cy) * UNIT)} for x, y in p]}
            for i, p in enumerate(paths)]}],
    }
    with open(dst, 'w') as f:
        json.dump(doc, f, indent=1)
        f.write('\n')
    print('  %-10s "%s": %d strokes in %d paths' % (name, text, len(segs), len(paths)))


if __name__ == '__main__':
    main()
