#ifndef AMIGA_PICTURE_H
#define AMIGA_PICTURE_H

#include "dock_core.h"

/* Picture thumbnails through datatypes.library. Decoding takes seconds (a
   JPEG of 200 KB about 2 s), so each runs in a process of its own. */
typedef struct AmigaPictureJob AmigaPictureJob;

/* Start on the picture in path: its centre square at size, with rounded
   corners. NULL when it cannot be started. */
AmigaPictureJob *amiga_picture_start(const char *path, int size);
int amiga_picture_done(const AmigaPictureJob *job);
/* Wait for the job, free it, and give the thumbnail (RGBA, straight alpha;
   the caller frees out->pixels). 0 when the file is no picture, or one too
   large to decode. */
int amiga_picture_finish(AmigaPictureJob *job, DockImage *out);

#endif
