#!/usr/bin/env python3
"""svg_to_vec.py — an SVG drawn in straight lines (polygon, polyline, rect, line) as a .vec for
the menu's logos, once.

    python3 -I tools/svg_to_vec.py IN.svg OUT.vec NAME GROUP COLOUR SCALE TURN EDGE

Only straight-line elements are read, in the coordinates they are written in (a translate on
an enclosing <g> is applied; nothing else is). SVG's y grows downwards and the .vec's upwards:
it is flipped, and the drawing centred on its own bounding box. The "menu" fields are the ones
logos_to_vec.py writes (see there); the depth is the same fraction of the height."""
import json
import re
import sys
import xml.etree.ElementTree as ET

DEPTH_OF_HEIGHT = 0.18     # as logos_to_vec.py


def nums(s):
    return [float(n) for n in re.findall(r'-?\d+(?:\.\d+)?', s)]


def walk(el, dx, dy, out):
    tag = el.tag.split('}')[-1]
    if tag == 'defs':
        return
    m = re.search(r'translate\(\s*([-\d.]+)[ ,]+([-\d.]+)\s*\)', el.get('transform', ''))
    if m:
        dx, dy = dx + float(m.group(1)), dy + float(m.group(2))
    if tag in ('polygon', 'polyline'):
        v = nums(el.get('points', ''))
        out.append(([(v[i] + dx, v[i + 1] + dy) for i in range(0, len(v) - 1, 2)], tag == 'polygon'))
    elif tag == 'rect' and el.get('fill', 'none') == 'none':        # an outline, not a background
        x, y = float(el.get('x', 0)) + dx, float(el.get('y', 0)) + dy
        w, h = float(el.get('width')), float(el.get('height'))
        out.append(([(x, y), (x + w, y), (x + w, y + h), (x, y + h)], True))
    elif tag == 'line':
        out.append(([(float(el.get('x1')) + dx, float(el.get('y1')) + dy),
                     (float(el.get('x2')) + dx, float(el.get('y2')) + dy)], False))
    for child in el:
        walk(child, dx, dy, out)


def main():
    src, dst, name, group, colour, scale, turn, edge = sys.argv[1:9]
    shapes = []
    walk(ET.parse(src).getroot(), 0.0, 0.0, shapes)
    if not shapes:
        sys.exit('svg_to_vec: no straight-line shapes in %s' % src)
    xs = [x for s, _ in shapes for x, _ in s]
    ys = [y for s, _ in shapes for _, y in s]
    cx, cy = (min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2
    height = max(ys) - min(ys)
    doc = {
        'version': '1.0', 'name': name,
        'canvas': {'width': 512, 'height': 512, 'origin': 'center'}, 'center_x': 0, 'center_y': 0,
        'source': {'tool': 'svg_to_vec.py', 'from': src.split('/projects/')[-1]},
        'menu': {'group': [group.upper()], 'colour': colour, 'scale': float(scale), 'turn': int(turn),
                 'edge': int(edge), 'depth': max(1, round(height * DEPTH_OF_HEIGHT))},
        'layers': [{'name': 'default', 'visible': True, 'paths': [
            {'name': '%s_%d' % (name, i), 'intensity': 127, 'closed': closed,
             'points': [{'x': round(x - cx), 'y': round(cy - y)} for x, y in s]}
            for i, (s, closed) in enumerate(shapes)]}],
    }
    with open(dst, 'w') as f:
        json.dump(doc, f, indent=1)
        f.write('\n')
    print('  %-14s %d shapes, %d points' % (name, len(shapes), sum(len(s) for s, _ in shapes)))


if __name__ == '__main__':
    main()
