#ifndef DOCK_CAPTURE_H
#define DOCK_CAPTURE_H
/* The portable half of the screen capture: rectangle arithmetic and PNG. */
#include <stdio.h>
#include "dock_geometry.h"

/* The pixels a drag from (x0,y0) to (x1,y1) covers, inside width x height.
   0 when it covers none (a click). */
int dock_capture_rect(DockRect *out, int x0, int y0, int x1, int y1, int width, int height);
int dock_rect_intersect(DockRect *out, const DockRect *a, const DockRect *b);
/* a without b, as up to four rectangles; the count. */
int dock_rect_subtract(const DockRect *a, const DockRect *b, DockRect out[4]);
/* An 8-bit RGB PNG of rows stride bytes apart. 0 when memory or a write fails. */
int dock_png_write(FILE *file, const unsigned char *rgb, int width, int height, int stride);

#endif
