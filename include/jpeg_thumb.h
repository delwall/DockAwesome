#ifndef JPEG_THUMB_H
#define JPEG_THUMB_H

#include <stddef.h>

/* A JPEG decoder for thumbnails only: it reads the few coefficients a
   picture at 1/8 or 2/8 of its size is made of and steps over the rest.
   Baseline pictures, and the first (DC) scan of progressive ones. Anything
   else is refused, for a full decoder to take.

   Nothing is allocated: ask how much work memory the picture needs, then
   decode into it. size is the thumbnail's side. */

/* Bytes of work memory; 0 when the picture is not one for this decoder. */
size_t dock_jpeg_thumb_work(const unsigned char *data, size_t length, int size);

/* The picture's centre square at the chosen scale, as RGB rows inside work:
   1 with *rgb and *side set, 0 when the data is bad. */
int dock_jpeg_thumb(const unsigned char *data, size_t length, int size, void *work,
    const unsigned char **rgb, int *side);

#endif
