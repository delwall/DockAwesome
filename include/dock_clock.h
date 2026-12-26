#ifndef DOCK_CLOCK_H
#define DOCK_CLOCK_H

#include "dock_core.h"

/* The clock pin's dials. No OS calls and only 32-bit integer math. */

/* One dial. A new one is an entry in dock_clock_faces and its drawing;
   preferences, Settings and the cache go through the table. The images are
   square; art is the extent of ordinary artwork in one (dock_art_extent). */
typedef struct {
    const char *key;  /* in the preferences: never change it */
    const char *name; /* in Settings */
    /* All that stands still: writes every pixel, and alone decides which
       have alpha 0. */
    void (*dial)(DockImage *dst, int art);
    /* Over that, the hour (0..23) and minute hands. */
    void (*hands)(DockImage *dst, int art, int hour, int minute);
    /* Over those, the second hand (second -1: none) and what covers all
       hands. Neither may touch a pixel of alpha 0 or lower an alpha. */
    void (*second)(DockImage *dst, int art, int second);
    int glass; /* the hands raise alpha: the runs change with them */
} DockClockFace;

extern const DockClockFace dock_clock_faces[]; /* the first is the default */
extern const int dock_clock_face_count;
/* The face with this key; 0, the default, for one this build lacks. */
int dock_clock_face_index(const char *key);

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
