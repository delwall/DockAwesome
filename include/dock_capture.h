#ifndef DOCK_CAPTURE_H
#define DOCK_CAPTURE_H
/* The portable half of the screen capture: rectangle arithmetic and PNG. */
#include <stddef.h>
#include "dock_geometry.h"

/* The pixels a drag from (x0,y0) to (x1,y1) covers, inside width x height.
   0 when it covers none (a click). */
int dock_capture_rect(DockRect *out, int x0, int y0, int x1, int y1, int width, int height);
int dock_rect_intersect(DockRect *out, const DockRect *a, const DockRect *b);
/* a without b, as up to four rectangles; the count. */
int dock_rect_subtract(const DockRect *a, const DockRect *b, DockRect out[4]);
/* Takes the next bytes of the file; 0 when they cannot be written. */
typedef int (*DockPngSink)(void *context, const unsigned char *data, size_t length);
/* What dock_png_write needs; 0 for a size it does not write. */
size_t dock_png_work(int width, int height);
/* An 8-bit RGB PNG of rows stride bytes apart, into sink. Nothing is
   allocated and stdio is not used: any process may run it. work is aligned
   for longwords. 0 when a write fails. */
int dock_png_write(DockPngSink sink, void *context, const unsigned char *rgb,
    int width, int height, int stride, void *work);

#endif
