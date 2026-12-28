#ifndef AMIGA_CAPTURE_H
#define AMIGA_CAPTURE_H
#include <exec/types.h>
#include "dock_geometry.h"

struct Screen;
struct Window;

/* The dock is a PiP overlay, not part of the screen: its frame, to put into
   the capture. */
typedef struct {
    const unsigned char *pixels; /* big-endian RGB565, 0xF81F clear; NULL: none */
    int stride, left, top, width, height;
    DockRect panel; /* on the screen; offered in window mode */
    void (*hide)(void *context); /* once the capture shows its copy */
    void (*show)(void *context); /* before the copy goes: nothing blinks */
    void *context;
} AmigaCaptureDock;

/* Wait for a file still being written: before the program goes. */
void amiga_capture_finish(void);

/* The path of a capture that could not be saved, once; else NULL. Its
   process sends AMIGA_PICTURE_SIGNAL. */
const char *amiga_capture_failed(void);

/* As macOS does it: the screen freezes, a drag selects a rectangle, Space
   switches to picking a window, Esc or the right button cancels. The result
   is a PNG in drawer. skip is a window not to offer. 1 saved, 0 cancelled,
   -1 failed with *error. */
int amiga_capture_run(struct Screen *screen, const AmigaCaptureDock *dock,
    const struct Window *skip, const char *drawer, const char **error);

#endif
