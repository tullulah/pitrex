"""curves.py — a drawing given as points, read back as lines and cubic beziers.

The logos are polylines: an arc of theirs is three to ten short strokes. Here every vertex is a
corner or a point of a curve, every stroke a straight line or a piece of one, and each piece
gets the two control points of the bezier that leaves and arrives along the curve:

  - a vertex that turns more than `corner` degrees is a corner, and one that hardly turns
    (FLAT_DEG) joins two parts of one line;
  - a stroke much longer than the neighbours it bends into (LONG) is a straight line that runs
    into the curve: it stays straight, and the curve leaves along it;
  - one bend alone between two strokes is an angle, not a curve (the A of a lettered name);
  - between two strokes of a curve the tangent is that of the circle through the three points.
"""
import math

CORNER_DEG = 50.0      # an eighth of a turn, the coarsest a round shape is drawn with here, is 45
FLAT_DEG = 2.0
LONG = 1.9


def _unit(x, y):
    d = math.hypot(x, y)
    return (x / d, y / d) if d else (1.0, 0.0)


def _turn(a, b):
    return abs(math.degrees(math.atan2(a[0] * b[1] - a[1] * b[0], a[0] * b[0] + a[1] * b[1])))


def fit(pts, closed, corner=CORNER_DEG, long_=LONG):
    """pts without the closing point repeated. Returns one (c1, c2, curved) per stroke, and one
    flag per vertex: 1 where the path has a corner (or ends)."""
    n = len(pts)
    m = n if closed else n - 1
    seg = [(pts[(i + 1) % n][0] - pts[i][0], pts[(i + 1) % n][1] - pts[i][1]) for i in range(m)]
    length = [math.hypot(*s) for s in seg]
    unit = [_unit(*s) for s in seg]
    prev = lambda i: (i - 1) % m if closed or i > 0 else None      # the stroke before vertex i
    smooth, turn = [False] * n, [0.0] * n
    for i in range(n):
        a, b = prev(i), (i if i < m else None)
        if a is None or b is None or not length[a] or not length[b]:
            continue
        turn[i] = _turn(unit[a], unit[b])
        smooth[i] = turn[i] <= corner
    # a bend with no other bend beside it, along the path, is a corner
    bend = [smooth[i] and turn[i] > FLAT_DEG for i in range(n)]
    for i in range(n):
        beside = [(i + k) % n if closed else i + k for k in (-1, 1)]
        if bend[i] and not any(0 <= j < n and bend[j] for j in beside):
            smooth[i] = False
    # the straight strokes: a corner or a flat joint at both ends, or much longer than the curve they meet
    straight = []
    for s in range(m):
        i, j = s, (s + 1) % n
        bends = [(v, o) for v, o in ((i, prev(i)), (j, j if j < m else None))
                 if smooth[v] and turn[v] > FLAT_DEG and o is not None]
        straight.append(not bends or all(length[s] > long_ * length[o] for v, o in bends))
    # two straight strokes that meet at an angle meet at a corner
    for i in range(n):
        a, b = prev(i), (i if i < m else None)
        if smooth[i] and turn[i] > FLAT_DEG and straight[a] and straight[b]:
            smooth[i] = False
    tangent = [None] * n
    for i in range(n):
        if not smooth[i]:
            continue
        a, b = prev(i), i
        if straight[a]:
            tangent[i] = unit[a]
        elif straight[b]:
            tangent[i] = unit[b]
        else:
            tangent[i] = _unit(unit[a][0] * length[b] + unit[b][0] * length[a],
                               unit[a][1] * length[b] + unit[b][1] * length[a])
    out = []
    for s in range(m):
        i, j = s, (s + 1) % n
        p, q, u, d = pts[i], pts[j], unit[s], length[s]
        if straight[s] or (tangent[i] is None and tangent[j] is None):
            out.append(((p[0] + (q[0] - p[0]) / 3, p[1] + (q[1] - p[1]) / 3),
                        (p[0] + (q[0] - p[0]) * 2 / 3, p[1] + (q[1] - p[1]) * 2 / 3), 0))
            continue
        # the end with no tangent of its own: the circle that the other end starts
        mirror = lambda t: (2 * (t[0] * u[0] + t[1] * u[1]) * u[0] - t[0], 2 * (t[0] * u[0] + t[1] * u[1]) * u[1] - t[1])
        t0 = tangent[i] or mirror(tangent[j])
        t1 = tangent[j] or mirror(tangent[i])
        k0 = 2 * d / (3 * (1 + max(0.0, t0[0] * u[0] + t0[1] * u[1])))      # a circle's arc, exactly enough
        k1 = 2 * d / (3 * (1 + max(0.0, t1[0] * u[0] + t1[1] * u[1])))
        out.append(((p[0] + t0[0] * k0, p[1] + t0[1] * k0), (q[0] - t1[0] * k1, q[1] - t1[1] * k1), 1))
    corners = [0 if smooth[i] else 1 for i in range(n)]
    return out, corners
