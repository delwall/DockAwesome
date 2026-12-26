#ifndef DOCK_CLOCK_H
#define DOCK_CLOCK_H

#include "dock_core.h"

/* The clock pin's dials. No OS calls and only 32-bit integer math. */

enum { DOCK_CLOCK_LINES, DOCK_CLOCK_DOTS, DOCK_CLOCK_DIGITS, DOCK_CLOCK_ROMAN, DOCK_CLOCK_BALL,
    DOCK_CLOCK_MATRIX };

/* One dial, all of it data: a ring round a recessed plate under glass, with
   marks, two hands, a second hand and a ball over their axis. A new one is
   an entry in dock_clock_faces; preferences, Settings, the cache and the
   painter go through the table. DOCK_CLOCK_BALL is another dial: a
   checkered ball in the plate's two colours, no ring and no marks, flat
   hands outlined in the mark's colour. DOCK_CLOCK_MATRIX is a square panel
   of LEDs that shows 24-hour digits: rim is its frame, top and bottom, mark
   the hours' colour and hand the minutes'; it has no second hand. */
typedef struct {
    const char *key;            /* in the preferences: never change it; at most 31 characters */
    const char *name;           /* in Settings */
    unsigned char rim[2][3];    /* up left and down right; its inner half is lit the other way */
    unsigned char plate[2][3];  /* top and bottom */
    unsigned char mark[3], hand[3], second[3];
    unsigned char ring;         /* its width, 1/256 of the radius */
    unsigned char marks;        /* DOCK_CLOCK_... */
    unsigned char shine;        /* alpha of the reflection at the top */
} DockClockFace;

extern const DockClockFace dock_clock_faces[]; /* the first is the default */
extern const int dock_clock_face_count;
/* The face with this key; 0, the default, for one this build lacks. */
int dock_clock_face_index(const char *key);

/* The images are square; art is the extent of ordinary artwork in one
   (dock_art_extent). The dial is all that stands still: it writes every
   pixel, and alone decides which have alpha 0. The hands (hour 0..23), and
   the second hand (second -1: none) with the ball over all hands, are drawn
   over it: they paint only opaque pixels and change no alpha, so the
   dial's runs stay right. */
void dock_clock_dial(const DockClockFace *face, DockImage *dst, int art);
void dock_clock_hands(const DockClockFace *face, DockImage *dst, int art, int hour, int minute);
void dock_clock_second(const DockClockFace *face, DockImage *dst, int art, int second);

/* sin of an angle in half-degrees (any integer), Q14: 16384 is 1. */
int dock_clock_sin(int half_degrees);

/* A cache for s with the bare dial at every level, sized as
   dock_cache_build sizes levels. Each level's allocation holds three
   images: the one shown, the dial, and the dial with its hour and minute
   hands; dock_cache_free frees them all. 0 without memory or when
   dock_cache_bytes(s) exceeds s->cache_limit; out is then empty. */
int dock_clock_cache_build(DockCache *out, const DockClockFace *face, const DockSettings *s);
/* Draws the hour and minute layer of one level. The image shown does not
   change. 0 when level is out of range. */
int dock_clock_cache_hands(DockCache *cache, const DockClockFace *face, const DockSettings *s, int level,
    int hour, int minute);
/* Shows that layer with the second hand (-1: none). The caller restamps
   the cache. 0 when level is out of range. */
int dock_clock_cache_show(DockCache *cache, const DockClockFace *face, const DockSettings *s, int level,
    int second);

#endif
