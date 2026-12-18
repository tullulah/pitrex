#!/usr/bin/env python3
"""logos_to_vec.py — the menu's system logos as .vec files (assets/logos/), once.

    python3 -I tools/logos_to_vec.py <VMMenu's vmmenu.c> <the baremetal tree's loader/icons.i> <out dir>

VMMenu draws a logo beside the game list for some of its groups: each is an array of segments
in vmmenu.c (make_sega and the rest), with a centre, a scale and a colour, and the code that
places it (the side, a quarter turn or not, how far from the edge). This takes all of that
into one .vec per logo — the segments joined into paths where they meet — and the PiTrex logo
of the baremetal tree's loader too, flat, for the PiTrex group. From here on the .vec files
are the logos: they can be redrawn in the editor, and the menu is built from them
(gen_logos.py), extruded into 3D.

What the menu needs beyond the drawing goes under "menu" in each file:
    group     the menu group it stands for (upper case, as the menu compares it)
    colour    VMMenu's colour name
    scale     its size on screen, per unit of the drawing
    turn      0, or 90: drawn on its side (then 270 on the right-hand side)
    edge      how far in from each side of the screen its centre is
    depth     how deep it is extruded, in units of the drawing
"""
import json
import os
import re
import sys

# The groups and how VMMenu places each (vmmenu.c, "Print manufacturer logos at side of
# screen"): (array, make_ function's object, extra scale there, turn, edge).
LOGOS = {
    'sega':          ('segalogo',          'sega',          1.0, 90, 80,  ['SEGA']),
    'vectrex':       ('vectrexlogo',       'vectrex',       1.0, 90, 80,  ['VECTREX']),
    'centuri':       ('centurilogo',       'centuri',       1.0, 90, 80,  ['CENTURI']),
    'cinematronics': ('cinematronicslogo', 'cinematronics', 1.0, 0,  130, ['CINEMATRONICS', 'CINEMU']),
    'midway':        ('midwaylogo',        'midway',        1.0, 0,  130, ['MIDWAY']),
    'atari':         ('atarilogo',         'atari',         1.0, 0,  130, ['ATARI']),
    'vectorbeam':    ('vbeamlogo',         'vbeam',         1.0, 90, 80,  ['VECTORBEAM']),
}
DEPTH_OF_HEIGHT = 0.18     # extruded this much of its own height: deep enough to read as solid
PITREX_SCALE = 1.2         # the PiTrex word, to about the height of the others on its side
COLOURS = {'vred', 'vmagenta', 'vcyan', 'vblue', 'vyellow', 'vgreen', 'vwhite'}


def array_of(src, name):
    m = re.search(r'static\s+int\s+%s\s*\[\s*\]\s*=\s*\{(.*?)\};' % re.escape(name), src, re.S)
    if not m:
        sys.exit('logos_to_vec: %s is not in vmmenu.c' % name)
    body = re.sub(r'//[^\n]*', '', m.group(1))
    nums = [int(n) for n in re.findall(r'-?\d+', body)]
    return [tuple(nums[i:i + 4]) for i in range(0, len(nums) - 3, 4)]


def field(src, obj, name):
    """A field as the make_ function sets it (the main loop sets some again, per frame)."""
    f = re.search(r'^vObject\s+make_%s\s*\(void\)\s*$' % re.escape(obj), src, re.M)   # not the prototype
    if not f:
        sys.exit('logos_to_vec: make_%s is not in vmmenu.c' % obj)
    nxt = re.search(r'^(vObject|void|int|char|float|point)\s+\w+\s*\(', src[f.end():], re.M)
    body = src[f.end():f.end() + nxt.start()] if nxt else src[f.end():]   # up to the next function
    m = re.search(r'\b%s\.%s\s*=\s*([^;]+);' % (re.escape(obj), re.escape(name)), body)
    if not m:
        sys.exit('logos_to_vec: %s.%s is not set in vmmenu.c' % (obj, name))
    return m.group(1).strip()


def paths_of(segments):
    """Segments joined into paths where one ends where the next begins."""
    paths = []
    for x0, y0, x1, y1 in segments:
        if paths and paths[-1][-1] == (x0, y0):
            paths[-1].append((x1, y1))
        else:
            paths.append([(x0, y0), (x1, y1)])
    return paths


def write(out_dir, name, paths, cx, cy, menu, source):
    pts = [p for path in paths for p in path]
    height = max(y for _, y in pts) - min(y for _, y in pts)
    menu = dict(menu, depth=max(1, round(height * DEPTH_OF_HEIGHT)))
    doc = {
        'version': '1.0', 'name': name,
        'canvas': {'width': 512, 'height': 256, 'origin': 'center'},
        'center_x': 0, 'center_y': 0,
        'source': source,
        'menu': menu,
        'layers': [{'name': 'default', 'visible': True, 'paths': [
            {'name': '%s_%d' % (name, i), 'intensity': 127,
             'closed': len(path) > 2 and path[0] == path[-1],
             'points': [{'x': x - cx, 'y': y - cy} for x, y in (path[:-1] if len(path) > 2 and path[0] == path[-1] else path)]}
            for i, path in enumerate(paths)]}],
    }
    with open(os.path.join(out_dir, name + '.vec'), 'w') as f:
        json.dump(doc, f, indent=1)
        f.write('\n')
    return sum(len(p) - 1 for p in paths), len(paths)


def main():
    vmmenu_c, icons_i, out_dir = sys.argv[1:4]
    src = open(vmmenu_c, encoding='latin-1').read()
    os.makedirs(out_dir, exist_ok=True)
    for name, (array, obj, extra, turn, edge, groups) in LOGOS.items():
        colour = field(src, obj, 'colour')
        if colour not in COLOURS:
            sys.exit('logos_to_vec: %s.colour is %s' % (obj, colour))
        menu = {'group': groups, 'colour': colour[1:], 'scale': float(field(src, obj, 'scale.x')) * extra,
                'turn': turn, 'edge': edge}
        segs, paths = write(out_dir, name, paths_of(array_of(src, array)),
                            float(field(src, obj, 'cent.x')), float(field(src, obj, 'cent.y')), menu,
                            {'tool': 'logos_to_vec.py', 'from': 'VMMenu vmmenu.c, %s' % array})
        print('  %-14s %3d segments in %2d paths' % (name, segs, paths))

    # the PiTrex logo: the loader's 3D word, flat (its y, x, z fields; z dropped)
    ico = open(icons_i, encoding='latin-1').read()
    m = re.search(r'Vector3d\s+PiTrexHershey3d\s*\[\s*\]\s*=\s*(?://[^\n]*)?\s*\{(.*?)\};', ico, re.S)
    if not m:
        sys.exit('logos_to_vec: PiTrexHershey3d is not in icons.i')
    nums = [int(n) for n in re.findall(r'-?\d+', re.sub(r'//[^\n]*', '', m.group(1)))]
    rows = [nums[i:i + 6] for i in range(0, len(nums) - 5, 6)]
    segs = []
    for y0, x0, z0, y1, x1, z1 in rows:
        if y0 == -1 and x0 == -1:
            break
        if z0 == 0 and z1 == 0:                       # its front face only
            segs.append((x0, y0, x1, y1))
    menu = {'group': ['PITREX'], 'colour': 'cyan', 'scale': PITREX_SCALE, 'turn': 90, 'edge': 80}
    n, p = write(out_dir, 'pitrex', paths_of(segs), 0.0, 0.0, menu,
                 {'tool': 'logos_to_vec.py', 'from': 'pitrex-baremetal loader/icons.i, PiTrexHershey3d (front face)'})
    print('  %-14s %3d segments in %2d paths' % ('pitrex', n, p))


if __name__ == '__main__':
    main()
