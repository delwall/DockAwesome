#ifndef AMIGA_PICTURE_H
#define AMIGA_PICTURE_H

#include <dos/dos.h>
#include "dock_core.h"

/* Picture thumbnails: the centre square of a picture at size, with rounded
   corners (RGBA, straight alpha; the caller frees out->pixels). JPEG is
   decoded by libjpeg at a reduced scale, other formats by datatypes. Each
   is kept on disk, so a picture is decoded once. */
/* Sent to the task that started a job when it is done. */
#define AMIGA_PICTURE_SIGNAL SIGBREAKF_CTRL_F

typedef struct AmigaPictureJob AmigaPictureJob;

/* The thumbnail kept on disk for the file as it is now; 0 without one. */
/* Whether a thumbnail of the file as it is now is kept on disk. */
int amiga_picture_kept(const char *path, int size);
int amiga_picture_cached(const char *path, int size, DockImage *out);
/* Decode in a process of its own (it takes from a quarter of a second to
   many seconds). NULL when it cannot be started. */
AmigaPictureJob *amiga_picture_start(const char *path, int size);
int amiga_picture_done(const AmigaPictureJob *job);
/* Wait for the job, free it, and give the thumbnail. 0 when the file is no
   picture, or one too large to decode. */
int amiga_picture_finish(AmigaPictureJob *job, DockImage *out);

/* Drop the kept thumbnail of a picture that is gone. */
void amiga_picture_forget(const char *path);
#endif
