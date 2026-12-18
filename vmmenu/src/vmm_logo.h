/* vmm_logo.h — the PiTrex logo the menu opens with (vmm_logo.c). */
#ifndef VMM_LOGO_H
#define VMM_LOGO_H
#include "vmmstddef.h"
#include "VMM-SDL.h"

/* A segment in 3D, in the field order of the baremetal tree's Vector3d (mathSupport.h): y
 * before x. The list ends with a segment whose first y and x are both -1. */
typedef struct { signed char y0, x0, z0, y1, x1, z1; } vmm_seg3d;
extern const vmm_seg3d vmm_pitrex_logo[];   /* gen/pitrex_logo.c, from the tree (gen_logo.sh) */

/* What joins a logo's point to the next (gen_logos.py, curves.py): the two control points of a
 * cubic bezier, in sixteenths of the drawing's units, straight line or curve. And the point's
 * own corner flag: between two corners a path is one stroke of the beam. */
#define VMM_CTL_SCALE 16.0f
typedef struct { short x1, y1, x2, y2; unsigned char curved, corner; } vmm_stroke;

/* A system logo beside the game list (assets/logos/*.vec, through gen_logos.py): paths of
 * points, centred, and how the menu shows it. */
typedef struct {
    const char           *group;        /* the menu group, upper case */
    const short          *xy;           /* x, y per point */
    const vmm_stroke     *ctl;          /* one per point: the stroke from it to the next */
    const unsigned short *paths;        /* first point, count, per path */
    int                   npaths;
    int                   colour;       /* VMMenu's v* colour */
    float                 scale;
    int                   turn;         /* 0, or 90: on its side */
    int                   edge;         /* its centre this far in from each side */
    int                   depth;        /* extruded this deep, in its own units */
} vmm_logo;
extern const vmm_logo vmm_logos[];
extern const int      vmm_logos_n;

/* A path of cubic beziers (control points A C C A C C A..., n = 3k + 1) in the menu's layout,
 * moved by (x_trans, y_trans), at the colour last set: the curve of drawvector (vmm_uvm2.c). */
void vmm_draw_curve(const point *c, int n, float x_trans, float y_trans);

/* The logo of the group `name` on both sides of the list, turning in 3D; the group's name in
 * text where there is no logo. Called by the menu every frame (gen_vmmenu.sh puts the call
 * where VMMenu drew its flat logos). */
void vmm_side_logos(const char *name, int ticks, int xmax);

#endif
