#ifndef AMIGA_PICTURE_H
#define AMIGA_PICTURE_H

#include <dos/dos.h>
#include "dock_core.h"

/* Picture thumbnails: the centre square of a picture at size, with rounded
   corners (RGBA, straight alpha; the caller frees out->pixels). JPEG, PNG,
   GIF, ILBM and BMP have decoders of their own, the rest go to datatypes.
   Each is kept on disk, so a picture is decoded once. */
/* Sent to the task that started a job when it is done. */
#define AMIGA_PICTURE_SIGNAL SIGBREAKF_CTRL_F
/* The side of a Folder Stack picture tile. */
enum { AMIGA_PICTURE_TILE = 96 };

typedef struct AmigaPictureJob AmigaPictureJob;

/* Whether the file starts as a JPEG, PNG, GIF, ILBM or BMP picture. */
int amiga_picture_file(const char *path);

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

/* The dock's drawers (other paths are passed over). A low priority process
   of its own keeps their pictures' thumbnails on disk: it makes the missing
   ones, again when a drawer changes, and drops those whose picture is gone.
   Call whenever the pins may have changed: it starts the process. */
void amiga_thumbs_set(const char *const *paths, int count);
/* Before the program is unloaded: waits for the picture being decoded. */
void amiga_thumbs_stop(void);

/* Drop the kept thumbnail of a picture that is gone. */
void amiga_picture_forget(const char *path);
#endif
