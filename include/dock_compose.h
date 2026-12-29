#ifndef DOCK_COMPOSE_H
#define DOCK_COMPOSE_H
/* The compositor: plate, glass and icon blending onto a canvas. */
#include "dock_core.h"
#include "dock_geometry.h"

#define DOCK_PANEL_MAX_RADIUS 80
/* Zero-initialize before use. Reuse corner masks while the radius stays fixed. */
typedef struct {
    int radius;
    unsigned char outer[DOCK_PANEL_MAX_RADIUS * DOCK_PANEL_MAX_RADIUS];
    unsigned char inner[DOCK_PANEL_MAX_RADIUS * DOCK_PANEL_MAX_RADIUS];
} DockPanelShape;

/* Blend RGBA into an opaque destination and clip to its bounds. */
void dock_blend(DockImage *dst, const DockImage *src, int x, int y);
void dock_blend_masked(DockImage *dst, const DockImage *src, int x, int y, unsigned char *coverage);

/* Canvas and backdrop use matching dimensions and opaque RGBA. The backdrop,
   mix_half and shape cache are optional. Optional coverage holds one byte
   per canvas pixel: the plate and visible artwork mark 255, all others 0.
   A one-based pressed item darkens its artwork only; zero is normal.
   edge is a DOCK_EDGE_* value; artwork remains upright. panel_include: see
   dock_render_panel. glass, when given
   with the backdrop's size, keeps plate rows (the plate color mixed 50% with
   the backdrop) between frames: a row is mixed once, then copied, until the
   caller clears ready[] because the backdrop changed. */
typedef struct { DockImage image; unsigned char *ready; } DockGlass;
void dock_render_oriented_mask(DockImage *canvas, const DockImage *backdrop,
                 const DockCache *const *icons, const DockPlacement *p, int count,
                 const DockSettings *s, DockMixHalf mix_half, DockPanelShape *shape,
                 unsigned char *coverage, int pressed_item, int edge, const DockRect *panel_include,
                 DockGlass *glass);

/* An image blended over the frame after the icons, with coverage: running
   dots and the dragged icon. */
/* stamp: changes when the image's pixels do while its address may not
   (a rebuilt picture can land where the freed one was); 0 for images that
   never change in place. */
typedef struct { const DockImage *image; int x, y; unsigned long stamp; } DockOverlay;

/* What the screen shows where the dock's overlay lies over a capture of
   the screen bitmap (which never holds the overlay). The capture's pixel
   (0,0) is the screen's (capture_left,capture_top), the canvas's is
   (canvas_left,canvas_top). Where the canvas is covered (coverage nonzero;
   NULL counts as covered) in its first visible columns, its pixel replaces
   the capture's: the canvas is opaque, already blended over the backdrop,
   so this is the dock blended over the desktop. Returns the pixels
   replaced. */
unsigned long dock_overlay_onto_capture(DockImage *capture, int capture_left, int capture_top,
    const DockImage *canvas, const unsigned char *coverage, int visible,
    int canvas_left, int canvas_top);

/* The plate as drawn (dock_edge_panel_reach over include) and its corner
   radius. An empty plate is {0,0,0,0} with radius 0. Returns 0 when nothing
   is drawn. */
int dock_render_panel(const DockSettings *s, int edge, const DockPlacement *p, int count,
                      int width, int height, const DockRect *include, DockRect *rect, int *radius);
/* dock_render_oriented_mask plus overlays, writing canvas and coverage only
   inside clip, with the bytes a full render gives there. Glass rows are
   still mixed whole (into the glass cache only). */
void dock_render_oriented_clip(DockImage *canvas, const DockImage *backdrop,
                 const DockCache *const *icons, const DockPlacement *p, int count,
                 const DockSettings *s, DockMixHalf mix_half, DockPanelShape *shape,
                 unsigned char *coverage, int pressed_item, int edge, const DockRect *panel_include,
                 DockGlass *glass, const DockOverlay *overlays, int overlay_count,
                 const DockRect *clip);
/* A rounded outline thickness px wide along the inside of the rectangle,
   antialiased, in an opaque colour 0xRRGGBB. Clipped to the image. */
void dock_ring(DockImage *image, int x, int y, int width, int height,
    int radius, int thickness, unsigned long rgb);
#endif
