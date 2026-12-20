/* vmm_logo.c — the menu's opening: the PiTrex logo of the baremetal tree's own menu, in place
 * of VMMenu's MAME logo (its intro() is renamed away, gen_vmmenu.sh).
 *
 * THE LOGO is the tree's (loader/icons.i, PiTrexHershey3d), taken at build time (gen_logo.sh):
 * a 3D wire word that its loader turns on all three axes at once. Here it does the same while
 * it comes in — growing from nothing, the turn slowing until it faces the screen — then
 * brightens, and leaves by growing past the edges as it fades: the timing and the steps of
 * VMMenu's own intro, which the rest of the menu expects (the stars; not the author's line).
 *
 * WHAT IT RETURNS is the menu's screensaver object (vmmenu.c bounces it around the screen
 * after 30 s idle): the same logo flat, facing the screen. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "vmmstddef.h"
#include "VMM-SDL.h"
#include "vmm_logo.h"
#include "uvm2_draw.h"                   /* UVM2_VIEW_REF_WIN_*: the tube's shape */
#include "../gen/vmm_version.h"         /* VMM_VERSION (the Makefile writes it) */

extern int  optz[];
void showstars(void);                    /* vmmenu.c */

#define LOGO_SEGS_MAX   256              /* the tree's has 100 */
#define LOGO_SCALE      2                /* its units to the menu's: about as wide as MAME's was */
#define DEG             (3.14159265f / 180.0f)
/* VMMenu's intro, step for step (vmmenu.c, intro()): frames, and the scale it zooms to */
#define IN_FRAMES       150
#define IN_SCALE        1.5f
#define IN_TURNS        2.0f             /* turns it is still to make as it starts coming in */
#define BRIGHT_FRAMES   60
#define OUT_FRAMES      31
#define OUT_GROW        0.75f
#define REST_FRAMES     30

static int s_flat[LOGO_SEGS_MAX * 4];    /* the screensaver's outline: x0,y0,x1,y1 per segment */

static int logo_segments(void)
{
    int n = 0;
    while (n < LOGO_SEGS_MAX && !(vmm_pitrex_logo[n].y0 == -1 && vmm_pitrex_logo[n].x0 == -1)) n++;
    return n;
}

/* A point of the logo turned by the three angles (degrees), seen straight on, at `scale`. */
static point turned(float x, float y, float z, float ax, float ay, float az, float scale)
{
    const float cx = cosf(ax * DEG), sx = sinf(ax * DEG);
    const float cy = cosf(ay * DEG), sy = sinf(ay * DEG);
    const float cz = cosf(az * DEG), sz = sinf(az * DEG);
    float y1 = y * cx - z * sx, z1 = y * sx + z * cx;           /* about X */
    float x2 = x * cy + z1 * sy;                                /* about Y */
    float x3 = x2 * cz - y1 * sz, y3 = x2 * sz + y1 * cz;       /* about Z */
    point p = { x3 * LOGO_SCALE * scale, y3 * LOGO_SCALE * scale };
    return p;
}

static const vmm_logo *logo_of(const char *group)
{
    for (int i = 0; i < vmm_logos_n; i++) if (strcmp(vmm_logos[i].group, group) == 0) return &vmm_logos[i];
    return 0;
}

/* WHAT IS PAST THE TUBE'S EDGE IS NOT DRAWN. The opening's logo leaves by growing to some
 * fifteen times the screen: drawn whole, a picture took 80 ms with the integrators far off the
 * screen, and filled the SDK's list before its end. The layout is upright, its height the
 * tube's; the tube is a little wider than the layout. */
#define TUBE_Y          ((float)X_MAX)
#define TUBE_X          (TUBE_Y * UVM2_VIEW_REF_WIN_X / UVM2_VIEW_REF_WIN_Y)
#define CUT_DEPTH       5                /* a curve that crosses the edge: halved this often */

static void line_in_tube(point a, point b, float at_x)
{
    a.x += at_x; b.x += at_x;
    const float d[2] = { b.x - a.x, b.y - a.y }, from[2] = { a.x, a.y }, edge[2] = { TUBE_X, TUBE_Y };
    float t0 = 0.0f, t1 = 1.0f;
    for (int k = 0; k < 2; k++) {
        if (d[k] == 0.0f) { if (fabsf(from[k]) > edge[k]) return; continue; }
        const float u = (-edge[k] - from[k]) / d[k], v = (edge[k] - from[k]) / d[k];
        t0 = fmaxf(t0, fminf(u, v));
        t1 = fminf(t1, fmaxf(u, v));
    }
    if (t0 > t1) return;
    drawvector((point){ a.x + d[0] * t0, a.y + d[1] * t0 }, (point){ a.x + d[0] * t1, a.y + d[1] * t1 }, 0, 0);
}

static point halfway(point a, point b) { return (point){ (a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f }; }

/* One bezier, added to the path out[0..n) that goes to the tube; where it leaves the screen the
 * path so far is drawn and a new one starts. Returns the new n. */
#define CUT_MAX         769              /* vmm_draw_curve's most */
static point s_cut[CUT_MAX];
static int curve_in_tube(const point c[4], float at_x, int n, int depth)
{
    float x0 = c[0].x, x1 = x0, y0 = c[0].y, y1 = y0;
    for (int i = 1; i < 4; i++) {
        x0 = fminf(x0, c[i].x); x1 = fmaxf(x1, c[i].x);
        y0 = fminf(y0, c[i].y); y1 = fmaxf(y1, c[i].y);
    }
    x0 += at_x; x1 += at_x;
    const int out = x0 > TUBE_X || x1 < -TUBE_X || y0 > TUBE_Y || y1 < -TUBE_Y;
    const int in  = x1 <= TUBE_X && x0 >= -TUBE_X && y1 <= TUBE_Y && y0 >= -TUBE_Y;
    if (!in && !out && depth) {
        const point ab = halfway(c[0], c[1]), bc = halfway(c[1], c[2]), cd = halfway(c[2], c[3]);
        const point abc = halfway(ab, bc), bcd = halfway(bc, cd), mid = halfway(abc, bcd);
        const point l[4] = { c[0], ab, abc, mid }, r[4] = { mid, bcd, cd, c[3] };
        return curve_in_tube(r, at_x, curve_in_tube(l, at_x, n, depth - 1), depth - 1);
    }
    if (!in || n + 3 > CUT_MAX) { if (n > 1) vmm_draw_curve(s_cut, n, at_x, 0); n = 0; }
    if (!in) return 0;
    if (n == 0) s_cut[n++] = c[0];
    s_cut[n++] = c[1]; s_cut[n++] = c[2]; s_cut[n++] = c[3];
    return n;
}

/* A BEAM STROKE IN THE MAKING: beziers that follow one another, drawn as one when the path
 * turns a corner, or stops (stroke_end). Straight lines alone go out as the menu's lines. */
#define STROKE_MAX 256
static point s_stroke[3 * STROKE_MAX + 1];
static int   s_stroke_n, s_stroke_curved;
static void stroke_end(float at_x)
{
    if (s_stroke_n > 1) {
        if (s_stroke_curved) {
            int n = 0;
            for (int i = 0; i + 3 < s_stroke_n; i += 3) n = curve_in_tube(&s_stroke[i], at_x, n, CUT_DEPTH);
            if (n > 1) vmm_draw_curve(s_cut, n, at_x, 0);
        } else for (int i = 0; i + 3 < s_stroke_n; i += 3) line_in_tube(s_stroke[i], s_stroke[i + 3], at_x);
    }
    s_stroke_n = s_stroke_curved = 0;
}
static void stroke_add(point a, point c1, point c2, point b, int curved, float at_x)
{
    if (s_stroke_n + 3 > 3 * STROKE_MAX + 1) stroke_end(at_x);
    if (s_stroke_n == 0) s_stroke[s_stroke_n++] = a;
    s_stroke[s_stroke_n++] = c1;
    s_stroke[s_stroke_n++] = c2;
    s_stroke[s_stroke_n++] = b;
    s_stroke_curved |= curved;
}

/* One face of the PiTrex logo (assets/logos/pitrex.vec: the tree's front face, with its curves) */
#define LOGO_DEEP 14                     /* the tree's faces: z 0 and 14 */
static void draw_face(const vmm_logo *l, float z, float ax, float ay, float az, float scale)
{
#define AT(X, Y) turned((X), (Y), z, ax, ay, az, scale)
    for (int p = 0; p < l->npaths; p++) {
        const unsigned first = l->paths[p * 2], count = l->paths[p * 2 + 1];
        for (unsigned i = first; i + 1 < first + count; i++) {
            const vmm_stroke *k = &l->ctl[i];
            if (k->corner) stroke_end(0);
            stroke_add(AT(l->xy[i * 2], l->xy[i * 2 + 1]), AT(k->x1 / VMM_CTL_SCALE, k->y1 / VMM_CTL_SCALE),
                       AT(k->x2 / VMM_CTL_SCALE, k->y2 / VMM_CTL_SCALE), AT(l->xy[i * 2 + 2], l->xy[i * 2 + 3]), k->curved, 0);
        }
        stroke_end(0);
    }
#undef AT
}

static void draw_turned(int n, float ax, float ay, float az, float scale, int bright)
{
    const vmm_logo *l = logo_of("PITREX");
    setcolour(vcyan, bright);
    if (l) { draw_face(l, 0, ax, ay, az, scale); draw_face(l, LOGO_DEEP, ax, ay, az, scale); }
    for (int i = 0; i < n; i++) {
        const vmm_seg3d *s = &vmm_pitrex_logo[i];
        if (l && s->z0 == s->z1) continue;                /* a face's: drawn above */
        line_in_tube(turned(s->x0, s->y0, s->z0, ax, ay, az, scale),
                     turned(s->x1, s->y1, s->z1, ax, ay, az, scale), 0);
    }
}

/* No author's line under the intro: VMMenu's watermark (its name and address) is gone, and
 * the credits are the screen saver's (vmm_uvm2.c, author). */
static void frame_done(void)
{
    if (optz[o_stars]) showstars();
    sendframe();
}

/* THE SCREEN SAVER'S LOGO, which the menu draws as any object of its own, a list of lines
 * (drawshape; gen_vmmenu.sh renames it and puts this one in front): the PiTrex logo with its
 * curves, and everything else as the menu does. */
void vmm_lines_drawshape(vObject shape);
void drawshape(vObject shape)
{
    const vmm_logo *l = logo_of("PITREX");
    if (shape.outline.array != s_flat || !l) { vmm_lines_drawshape(shape); return; }
    const float a = shape.angle * DEG, ca = cosf(a), sa = sinf(a);
    setcolour(shape.colour, shape.bright);
#define AT(X, Y) (point){ ((X) * ca * shape.scale.x - (Y) * sa * shape.scale.y) * LOGO_SCALE + shape.pos.x, \
                          ((X) * sa * shape.scale.x + (Y) * ca * shape.scale.y) * LOGO_SCALE + shape.pos.y }
    for (int p = 0; p < l->npaths; p++) {
        const unsigned first = l->paths[p * 2], count = l->paths[p * 2 + 1];
        for (unsigned i = first; i + 1 < first + count; i++) {
            const vmm_stroke *k = &l->ctl[i];
            if (k->corner) stroke_end(0);
            stroke_add(AT(l->xy[i * 2], l->xy[i * 2 + 1]), AT(k->x1 / VMM_CTL_SCALE, k->y1 / VMM_CTL_SCALE),
                       AT(k->x2 / VMM_CTL_SCALE, k->y2 / VMM_CTL_SCALE), AT(l->xy[i * 2 + 2], l->xy[i * 2 + 3]), k->curved, 0);
        }
        stroke_end(0);
    }
#undef AT
}

vObject intro(void)
{
    const int n = logo_segments();
    int count;

    /* in: from nothing to IN_SCALE, the turn on all three axes running down to facing front */
    for (count = 0; count < IN_FRAMES; count++) {
        const float left = 1.0f - (float)count / IN_FRAMES;          /* 1 .. 0 */
        const float turn = IN_TURNS * 360.0f * left * left;          /* slows as it arrives */
        draw_turned(n, turn, turn * 0.5f, turn * 0.25f, IN_SCALE * (1.0f - left), EDGE_NRM);
        frame_done();
    }
    /* brighter, facing the screen */
    for (count = 0; count < BRIGHT_FRAMES; count++) {
        draw_turned(n, 0, 0, 0, IN_SCALE, EDGE_NRM + (EDGE_BRI - EDGE_NRM) * count / BRIGHT_FRAMES);
        frame_done();
    }
    /* out: growing past the edges as it fades */
    for (count = 0; count < OUT_FRAMES; count++) {
        const int bright = EDGE_BRI - EDGE_BRI * count / OUT_FRAMES;
        draw_turned(n, 0, 0, 0, IN_SCALE + OUT_GROW * (count + 1), bright);
        frame_done();
    }
    for (count = 0; count < REST_FRAMES; count++) frame_done();

    /* the screensaver's logo: flat, its centre at 0,0 */
    for (int i = 0; i < n; i++) {
        s_flat[i * 4 + 0] = vmm_pitrex_logo[i].x0 * LOGO_SCALE;
        s_flat[i * 4 + 1] = vmm_pitrex_logo[i].y0 * LOGO_SCALE;
        s_flat[i * 4 + 2] = vmm_pitrex_logo[i].x1 * LOGO_SCALE;
        s_flat[i * 4 + 3] = vmm_pitrex_logo[i].y1 * LOGO_SCALE;
    }
    vObject logo;
    logo.outline.array = s_flat;
    logo.outline.size = n * 4;
    logo.pos.x = 0;
    logo.pos.y = 0;
    /* a slow drift in a random direction, as VMMenu's own: 0.25 .. 2.75 a frame each way */
    logo.inc.x = ((rand() % 11) / 4.0f + 0.25f) * ((rand() & 1) ? 1 : -1);
    logo.inc.y = ((rand() % 11) / 4.0f + 0.25f) * ((rand() & 1) ? 1 : -1);
    logo.scale.x = logo.scale.y = 1.0f;
    logo.angle = 0;
    logo.theta = 0;
    logo.cent.x = 0;
    logo.cent.y = 0;
    logo.colour = vcyan;
    logo.bright = EDGE_BRI;
    logo.edge = -1;                       /* bounce on the edges */
    return logo;
}

/* ── THE SYSTEM LOGOS BESIDE THE LIST, IN 3D ─────────────────────────────────
 *
 * VMMenu draws a flat logo on each side of the list and, four seconds after a group is
 * chosen, squashes it to a line and back (scale by cos) to look as if it turned. Here each
 * logo is a solid: its drawing (assets/logos/<name>.vec) is the front face, the same again
 * `depth` behind it is the back, and an edge joins the two at every point. It turns for real
 * about the screen's vertical axis, at VMMenu's pace (a turn every two seconds once four have
 * gone by), seen with a little perspective so the near face is bigger than the far one — and
 * brighter, which is what makes it read as solid on a vector screen with no hidden lines. */
#define TURN_AFTER_TICKS   240           /* vmmenu.c: still for four seconds after a choice */
#define TURN_DEG_PER_TICK  3             /* then a turn every 120 frames */
#define EYE_DISTANCE       700.0f        /* the perspective: a point this far away is at scale 1 */
#define BRIGHT_NEAR        EDGE_BRI
#define BRIGHT_FAR         (EDGE_BRI - 12)
#define BRIGHT_SIDES       (EDGE_BRI - 8)

void PrintString(char *text, int xpos, int ypos, int charangle, float xScale, float yScale, int lineangle);

typedef struct { float x, y, z; } p3;

/* A point of the logo, with its depth, turned in the plane (its side) and then about the
 * vertical axis by `spin`. */
static p3 place(const vmm_logo *l, float x, float y, float z, int turn, float cs, float sn)
{
    x *= l->scale; y *= l->scale; z *= l->scale;
    if (turn == 90)  { const float t = x; x = -y; y = t; }
    if (turn == 270) { const float t = x; x = y;  y = -t; }
    const p3 p = { x * cs + z * sn, y, -x * sn + z * cs };
    return p;
}

static point seen(p3 p)
{
    const float k = EYE_DISTANCE / (EYE_DISTANCE + p.z);
    const point q = { p.x * k, p.y * k };
    return q;
}

/* ── HIDDEN LINES ──────────────────────────────────────────────────────────────
 *
 * The near face is drawn whole. Everything else — the far face and the edges that join the
 * two — is cut where something solid is in front of it, and only what is left is drawn:
 *
 *   the near face's closed outlines, filled (even-odd, so a letter's counter stays open);
 *   the walls of the extrusion: every segment, swept back, is a rectangle, and seen in
 *   perspective a convex quadrilateral — the open strokes of a logo (a ribbon once extruded)
 *   hide what is behind them too.
 *
 * Anything behind the near plane and inside one of those is behind it: the far face is the
 * deepest thing there is, so no depth test is needed for it. An edge joining the faces runs
 * through the walls' depth; it is tested against the near face only, which is what hides it
 * in practice (a wall can only stand in front of it from the side, edge-on, where it is thin).
 *
 * A line is split where it crosses an occluder's edge, and each piece is in or out as a
 * whole: its midpoint decides. All of it in floats on the projected points, a few thousand
 * crossings a frame per logo. */
#define LOGO_PTS_MAX   512
#define CUTS_MAX       48
#define EPS            1e-4f

typedef struct { point near, far; } edge2;
static point s_near[LOGO_PTS_MAX], s_far[LOGO_PTS_MAX];

static int closed_path(const vmm_logo *l, int p)
{
    const unsigned first = l->paths[p * 2], count = l->paths[p * 2 + 1];
    return count > 3 && l->xy[first * 2] == l->xy[(first + count - 1) * 2]
                     && l->xy[first * 2 + 1] == l->xy[(first + count - 1) * 2 + 1];
}

static float cross(point o, point a, point b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); }

/* inside the near face's filled outlines (even-odd) */
static int in_face(const vmm_logo *l, point q)
{
    int in = 0;
    for (int p = 0; p < l->npaths; p++) {
        if (!closed_path(l, p)) continue;
        const unsigned first = l->paths[p * 2], count = l->paths[p * 2 + 1];
        for (unsigned i = 1; i < count; i++) {
            const point a = s_near[first + i - 1], b = s_near[first + i];
            if ((a.y > q.y) != (b.y > q.y) && q.x < a.x + (q.y - a.y) * (b.x - a.x) / (b.y - a.y)) in = !in;
        }
    }
    return in;
}

/* inside the wall of segment k (points k and k+1 of a path), skipping the wall `own` */
static int in_wall(point q, point a0, point b0, point b1, point a1)
{
    const float c0 = cross(a0, b0, q), c1 = cross(b0, b1, q), c2 = cross(b1, a1, q), c3 = cross(a1, a0, q);
    return (c0 > EPS && c1 > EPS && c2 > EPS && c3 > EPS) || (c0 < -EPS && c1 < -EPS && c2 < -EPS && c3 < -EPS);
}

static int hidden(const vmm_logo *l, point q, int walls, int own)
{
    if (in_face(l, q)) return 1;
    if (!walls) return 0;
    for (int p = 0; p < l->npaths; p++) {
        const unsigned first = l->paths[p * 2], count = l->paths[p * 2 + 1];
        for (unsigned i = first; i + 1 < first + count; i++)
            if ((int)i != own && in_wall(q, s_near[i], s_near[i + 1], s_far[i + 1], s_far[i])) return 1;
    }
    return 0;
}

/* where a-b crosses c-d, as a fraction of a-b; 0 if it does not */
static int crossing(point a, point b, point c, point d, float *t)
{
    const float den = (b.x - a.x) * (d.y - c.y) - (b.y - a.y) * (d.x - c.x);
    if (den > -EPS && den < EPS) return 0;
    const float u = ((c.x - a.x) * (d.y - c.y) - (c.y - a.y) * (d.x - c.x)) / den;
    const float v = ((c.x - a.x) * (b.y - a.y) - (c.y - a.y) * (b.x - a.x)) / den;
    if (u <= EPS || u >= 1.0f - EPS || v < 0.0f || v > 1.0f) return 0;
    *t = u;
    return 1;
}

static void add_cut(float *cut, int *n, float t) { if (*n < CUTS_MAX) cut[(*n)++] = t; }

/* THE PIECE OF A BEZIER between t0 and t1 (de Casteljau, twice), added to the beam's stroke */
static point mix(point a, point b, float t) { const point p = { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t }; return p; }
static void add_piece(const point c[4], float t0, float t1, int curved, float at_x)
{
    point q[4] = { c[0], c[1], c[2], c[3] };
    if (t1 < 1.0f) {
        const point ab = mix(q[0], q[1], t1), bc = mix(q[1], q[2], t1), cd = mix(q[2], q[3], t1);
        const point abc = mix(ab, bc, t1), bcd = mix(bc, cd, t1);
        q[1] = ab; q[2] = abc; q[3] = mix(abc, bcd, t1);
        t0 /= t1;
    }
    if (t0 > 0.0f) {
        const point ab = mix(q[0], q[1], t0), bc = mix(q[1], q[2], t0), cd = mix(q[2], q[3], t0);
        const point abc = mix(ab, bc, t0), bcd = mix(bc, cd, t0);
        q[0] = mix(abc, bcd, t0); q[1] = bcd; q[2] = cd;
    }
    stroke_add(q[0], q[1], q[2], q[3], curved, at_x);
}

/* The stroke c (its ends c[0], c[3]), drawn where nothing is in front of it. A curve is cut as
 * its chord is: the two are a unit or two apart. The last piece is left in the making if it
 * reaches the end, for the next stroke to carry on from. */
static void draw_visible(const vmm_logo *l, const point c[4], int curved, int walls, int own, float at_x)
{
    const point a = c[0], b = c[3];
    float cut[CUTS_MAX + 2];
    int n = 0;
    float t;
    for (int p = 0; p < l->npaths; p++) {
        const unsigned first = l->paths[p * 2], count = l->paths[p * 2 + 1];
        const int closed = closed_path(l, p);
        for (unsigned i = first; i + 1 < first + count; i++) {
            if (closed && crossing(a, b, s_near[i], s_near[i + 1], &t)) add_cut(cut, &n, t);
            if (walls && (int)i != own) {
                if (crossing(a, b, s_near[i], s_near[i + 1], &t)) add_cut(cut, &n, t);
                if (crossing(a, b, s_far[i], s_far[i + 1], &t)) add_cut(cut, &n, t);
                if (crossing(a, b, s_near[i], s_far[i], &t)) add_cut(cut, &n, t);
                if (crossing(a, b, s_near[i + 1], s_far[i + 1], &t)) add_cut(cut, &n, t);
            }
        }
    }
    for (int i = 1; i < n; i++)                         /* in order along a-b */
        for (int k = i; k > 0 && cut[k - 1] > cut[k]; k--) { const float x = cut[k]; cut[k] = cut[k - 1]; cut[k - 1] = x; }
    float from = 0.0f;
    for (int i = 0; i <= n; i++) {
        const float to = i < n ? cut[i] : 1.0f;
        if (to - from > EPS) {
            const float m = (from + to) * 0.5f;
            const point mid = { a.x + (b.x - a.x) * m, a.y + (b.y - a.y) * m };
            if (!hidden(l, mid, walls, own)) add_piece(c, from, to, curved, at_x);
            else stroke_end(at_x);
        }
        from = to;
    }
}

/* 1: the logos with their edges and their far face. OFF: the first Zero works out a picture and
 * draws it with one core, and all of it has to fit in 20 ms or the menu flickers. Measured there
 * (2026-12-19): 21 to 46 ms in nine groups of twelve. With the SDK on a computer, both logos,
 * whole and front only: Vectrex 12.7 and 2.8 ms of beam, Centuri 21.0 and 6.8, Atari 9.3 and 4.4;
 * and the hidden lines are not worked out either. The front still turns, in perspective. */
volatile int vmm_logo_solid;

static void solid(const vmm_logo *l, float at_x, int turn, float spin_deg)
{
    const float cs = cosf(spin_deg * DEG), sn = sinf(spin_deg * DEG);
    const float half = l->depth * 0.5f;
    const float z_near = cs >= 0.0f ? -half : half;  /* the eye is at -z: this face is nearer */
    int npts = 0;
    for (int p = 0; p < l->npaths; p++) npts += l->paths[p * 2 + 1];
    if (npts > LOGO_PTS_MAX) return;
    for (int i = 0; i < npts; i++) {
        s_near[i] = seen(place(l, l->xy[i * 2], l->xy[i * 2 + 1], z_near, turn, cs, sn));
        s_far[i]  = seen(place(l, l->xy[i * 2], l->xy[i * 2 + 1], -z_near, turn, cs, sn));
    }
#define CTL(Z, I) { (Z) == z_near ? s_near[I] : s_far[I],                                                              \
        seen(place(l, l->ctl[I].x1 / VMM_CTL_SCALE, l->ctl[I].y1 / VMM_CTL_SCALE, (Z), turn, cs, sn)),                 \
        seen(place(l, l->ctl[I].x2 / VMM_CTL_SCALE, l->ctl[I].y2 / VMM_CTL_SCALE, (Z), turn, cs, sn)),                 \
        (Z) == z_near ? s_near[(I) + 1] : s_far[(I) + 1] }
    /* the near face, whole */
    setcolour(l->colour, BRIGHT_NEAR);
    for (int p = 0; p < l->npaths; p++) {
        const unsigned first = l->paths[p * 2], count = l->paths[p * 2 + 1];
        for (unsigned i = first; i + 1 < first + count; i++) {
            const point c[4] = CTL(z_near, i);
            if (l->ctl[i].corner) stroke_end(at_x);
            stroke_add(c[0], c[1], c[2], c[3], l->ctl[i].curved, at_x);
        }
        stroke_end(at_x);
    }
    if (!vmm_logo_solid) return;
    /* the edges between the faces, where the near face does not cover them */
    setcolour(l->colour, BRIGHT_SIDES);
    for (int p = 0; p < l->npaths; p++) {
        const unsigned first = l->paths[p * 2], count = l->paths[p * 2 + 1];
        const unsigned last = first + count - (closed_path(l, p) ? 1u : 0u);
        for (unsigned i = first; i < last; i++) {
            if (!l->ctl[i].corner) continue;              /* along a curve there is no edge to see */
            const point c[4] = { s_near[i], mix(s_near[i], s_far[i], 1.0f / 3), mix(s_near[i], s_far[i], 2.0f / 3), s_far[i] };
            draw_visible(l, c, 0, 0, -1, at_x);
            stroke_end(at_x);
        }
    }
    /* the far face, where neither the near face nor a wall covers it */
    setcolour(l->colour, BRIGHT_FAR);
    for (int p = 0; p < l->npaths; p++) {
        const unsigned first = l->paths[p * 2], count = l->paths[p * 2 + 1];
        for (unsigned i = first; i + 1 < first + count; i++) {
            const point c[4] = CTL(-z_near, i);
            if (l->ctl[i].corner) stroke_end(at_x);
            draw_visible(l, c, l->ctl[i].curved, 1, (int)i, at_x);
        }
        stroke_end(at_x);
    }
}

/* THE CARD'S VERSION, at the foot of the game list: which release a console runs, for a report
 * or a question. Under the down arrow (y -330), dim, in the list's letters. */
#define VERSION_Y      (-365)
#define VERSION_SCALE  4
#define VERSION_BRIGHT 12                 /* setcolour's 0..31 */
void PrintString(char *, int, int, int, float, float, int);
static void vmm_version_mark(void)
{
    char v[sizeof "PITREX " + sizeof VMM_VERSION];
    int n = 0;
    for (const char *s = "PITREX " VMM_VERSION; *s; s++) v[n++] = (char)(*s >= 'a' && *s <= 'z' ? *s - 32 : *s);
    v[n] = 0;
    setcolour(1, VERSION_BRIGHT);
    PrintString(v, 0, VERSION_Y, 0, VERSION_SCALE, VERSION_SCALE, 0);
}

void vmm_side_logos(const char *name, int ticks, int xmax)
{
    vmm_version_mark();                   /* (called once a frame, and only by the list) */
    char up[64];
    int n = 0;
    for (; name[n] && n < (int)sizeof up - 1; n++) up[n] = (char)((name[n] >= 'a' && name[n] <= 'z') ? name[n] - 32 : name[n]);
    up[n] = 0;
    const float spin = ticks > TURN_AFTER_TICKS ? (float)((ticks - TURN_AFTER_TICKS) * TURN_DEG_PER_TICK % 360) : 0.0f;
    const vmm_logo *l = logo_of(up);
    if (l) {
        solid(l, (float)-(xmax - l->edge), l->turn ? 90 : 0, spin);
        solid(l, (float)(xmax - l->edge), l->turn ? 270 : 0, spin);
        return;
    }
    /* no logo for this group: its name, on its side, turning the same way. ONCE: VMMenu wrote it
     * three times, fainter each, as a shadow, and that alone was 5 ms of the first Zero's 20. */
    const float width = cosf(spin * DEG);
    setcolour(vcyan, EDGE_BRI - 4);
    PrintString(up, -(xmax - 80), 0, 90, 14, width * 14, 90);
    PrintString(up, xmax - 80, 0, 270, 14, width * 14, 270);
}
