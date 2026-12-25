#ifndef DOCK_CLOCK_H
#define DOCK_CLOCK_H

#include "dock_core.h"

/* The clock pin's dial: smoked glass with ticks and hands, drawn straight
   into straight-alpha RGBA with 32-bit integers. */

/* sin of an angle in half-degrees (any integer), Q14: 16384 is 1. */
int dock_clock_sin(int half_degrees);
/* Draws the dial into dst (square; every pixel is written): a disc of
   diameter art, (dst->width-art)/2 from the left and top, with the hands
   for hour 0..23, minute 0..59 and second 0..59. second -1: no second
   hand. hour -1: the bare dial, no hands or cap. A pixel's alpha is 0
   exactly outside the disc, for every time, and no pixel inside it is
   ever written with alpha 0 on the way: the input handler reads the
   pixels while the main task redraws them. */
void dock_clock_draw(DockImage *dst, int art, int hour, int minute, int second);
/* A cache for s with the bare dial at every level, sized as
   dock_cache_build sizes levels and artwork. 0 without memory or when
   dock_cache_bytes(s) exceeds s->cache_limit; out is then empty. */
int dock_clock_cache_build(DockCache *out, const DockSettings *s);
/* Redraws one level of such a cache for a time and replaces its runs
   (NULL without memory, which the compositor allows). The caller
   restamps the cache. 0 when level is out of range. */
int dock_clock_cache_show(DockCache *cache, const DockSettings *s, int level,
    int hour, int minute, int second);

#endif
