#ifndef PICTURE_THUMB_H
#define PICTURE_THUMB_H

#include <stddef.h>

/* Thumbnail decoders for PNG, GIF (its first frame), IFF ILBM/PBM and BMP.
   A picture is read row by row into its centre square, shrunk by a whole
   factor on the way, so it is never held whole. Refused (for another
   decoder): interlaced PNG, compressed BMP, deep ILBM other than 24 and
   32 bits.

   Nothing is allocated, as in jpeg_thumb. */

/* Bytes of work memory; 0 when the file is not one for these decoders. */
size_t dock_picture_thumb_work(const unsigned char *data, size_t length, int size);

/* The centre square as RGB rows inside work, at least size on a side unless
   the picture is smaller: 1 with *rgb and *side set, 0 when the data is
   bad. */
int dock_picture_thumb(const unsigned char *data, size_t length, int size, void *work,
    const unsigned char **rgb, int *side);

/* The centre square of an RGB picture as size*size (size 1..256): each
   output pixel is the mean of the area it covers, parts of source pixels
   too, so any ratio comes out even and a smaller picture is enlarged with
   smooth edges. */
void dock_picture_resample(const unsigned char *rgb, int width, int height, unsigned char *out,
    int size);

#endif
