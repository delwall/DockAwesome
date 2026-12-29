#ifndef JPEG_THUMB_H
#define JPEG_THUMB_H

#include <stddef.h>

/* A JPEG decoder for thumbnails only: it decodes at 1, 2, 4 or 8 eighths of
   the picture's size, whichever is the first to cover the thumbnail, and
   reads no more of the file than that takes. Baseline, extended and
   progressive Huffman pictures, gray, YCbCr or RGB. CMYK, arithmetic coding,
   12 bits and lossless are refused.

   Nothing is allocated: ask how much work memory the picture needs, then
   decode into it. size is the thumbnail's side. */

/* Bytes of work memory; 0 when the picture is not one for this decoder. */
size_t dock_jpeg_thumb_work(const unsigned char *data, size_t length, int size);

/* The picture's centre square at the chosen scale (all of a very wide or
   tall one), as RGB rows inside work: 1 with *rgb and *side set, 0 when the
   data is bad. */
int dock_jpeg_thumb(const unsigned char *data, size_t length, int size, void *work,
    const unsigned char **rgb, int *side);

#endif
