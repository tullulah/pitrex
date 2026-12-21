#!/usr/bin/env python3
"""gen_coast.py - the world's coastlines as a C table for the globe (src/coast.h).

The source is Natural Earth's 1:110m coastline (public domain, naturalearthdata.com), as GeoJSON:

    curl -L -o ne_110m_coastline.geojson \
      https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/ne_110m_coastline.geojson
    python3 tools/gen_coast.py ne_110m_coastline.geojson src/coast.h

Each line is thinned (Douglas-Peucker, TOL degrees on the sphere's surface) and the short ones
(islands under MIN_LEN degrees of coast) are dropped: the beam draws every coast as one curve, and a
curve costs a jump and a re-zero whatever its length (uvmc2-sdk docs/curves.md).
Points are hundredths of a degree, latitude then longitude.
"""
import json, math, sys

TOL = 3.0       # degrees a thinned coast may leave the original by: the beam stops at every turn of
                # a curve, so its turns are what a coast costs, more than its length (measured on a Zero 2)
MIN_LEN = 45.0  # degrees of coast below which an island is not drawn
# exceptions, by where a coast's points average (latitude, longitude), within 3 degrees:
KEEP = [(-38, 175), (-44, 171),     # New Zealand's two islands: among Santa's first stops
        (37, 136), (54, -3)]            # Japan's Honshu, Great Britain
DROP = [(42, 51)]                   # the Caspian Sea: a lake, and a curve the beam can spare


def dist_deg(a, b):
    """great-circle distance between two (lon, lat), degrees"""
    lo1, la1, lo2, la2 = map(math.radians, (a[0], a[1], b[0], b[1]))
    c = math.sin(la1) * math.sin(la2) + math.cos(la1) * math.cos(la2) * math.cos(lo2 - lo1)
    return math.degrees(math.acos(max(-1.0, min(1.0, c))))


def seg_dist(p, a, b):
    """distance from p to the segment a-b, in a local flat frame (degrees, x scaled by cos lat)"""
    k = math.cos(math.radians((a[1] + b[1]) / 2))
    def d(u, v):
        dx = (u[0] - v[0]) * k
        if dx > 180: dx -= 360
        if dx < -180: dx += 360
        return dx, u[1] - v[1]
    bx, by = d(b, a)
    px, py = d(p, a)
    l2 = bx * bx + by * by
    t = 0 if l2 == 0 else max(0.0, min(1.0, (px * bx + py * by) / l2))
    return math.hypot(px - t * bx, py - t * by)


def thin(pts):
    if len(pts) < 3:
        return pts
    keep = [False] * len(pts)
    keep[0] = keep[-1] = True
    stack = [(0, len(pts) - 1)]
    while stack:
        i, j = stack.pop()
        best, at = 0.0, -1
        for k in range(i + 1, j):
            dd = seg_dist(pts[k], pts[i], pts[j])
            if dd > best:
                best, at = dd, k
        if best > TOL:
            keep[at] = True
            stack += [(i, at), (at, j)]
    return [p for p, k in zip(pts, keep) if k]


def main(src, dst):
    lines = []
    for f in json.load(open(src))['features']:
        g = f['geometry']
        parts = g['coordinates'] if g['type'] == 'MultiLineString' else [g['coordinates']]
        for part in parts:
            length = sum(dist_deg(part[i], part[i + 1]) for i in range(len(part) - 1))
            la = sum(p[1] for p in part) / len(part)
            lo = sum(p[0] for p in part) / len(part)
            near = lambda places: any(abs(la - a) < 3 and abs(lo - b) < 3 for a, b in places)
            if near(DROP) or (length < MIN_LEN and not near(KEEP)):
                continue
            t = thin(part)
            if len(t) >= 2:
                lines.append(t)
    lines.sort(key=lambda l: -len(l))
    pts = sum(len(l) for l in lines)
    with open(dst, 'w') as o:
        o.write('/* coast.h - WRITTEN BY tools/gen_coast.py from Natural Earth\'s 1:110m coastline (public\n')
        o.write(' * domain): %d coasts, %d points, thinned to %.1f degrees, islands under %.0f degrees dropped.\n' % (len(lines), pts, TOL, MIN_LEN))
        o.write(' * COAST_PTS: hundredths of a degree, latitude then longitude; COAST_START[i]..COAST_START[i+1] is coast i. */\n')
        o.write('#define COAST_LINES %d\n#define COAST_POINTS %d\n' % (len(lines), pts))
        o.write('static const int16_t COAST_PTS[COAST_POINTS][2] = {\n')
        for l in lines:
            o.write('    ' + ' '.join('{%d,%d},' % (round(p[1] * 100), round(p[0] * 100)) for p in l) + '\n')
        o.write('};\nstatic const uint16_t COAST_START[COAST_LINES + 1] = {')
        at = 0
        for l in lines:
            o.write('%d,' % at)
            at += len(l)
        o.write('%d};\n' % at)
    print('%d coasts, %d points' % (len(lines), pts))


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
