#ifndef DOCK_CLOCK_H
#define DOCK_CLOCK_H

#include "dock_core.h"

/* The clock pin's dials. No OS calls and only 32-bit integer math. */

/* Marks: what tells the hours. The terminal has none but 24-hour digits,
   hours over minutes, on a square panel: no hands and no second hand. */
enum { DOCK_CLOCK_LINES, DOCK_CLOCK_DIGITS, DOCK_CLOCK_ROMAN, DOCK_CLOCK_STUDS, DOCK_CLOCK_TERMINAL };
/* Outlines. With a ring they have a lit bevel, else a thin frame. */
enum { DOCK_CLOCK_ROUND, DOCK_CLOCK_SQUARE, DOCK_CLOCK_OCTAGON, DOCK_CLOCK_TV, DOCK_CLOCK_PEBBLE, DOCK_CLOCK_TILE };
/* What is on the plate. The ball is a checkered one in the plate's two
   colours, and is the whole dial, without a ring. The last ones are four
   blocks of colour, one kind a palette. */
enum { DOCK_CLOCK_PLAIN, DOCK_CLOCK_BALL, DOCK_CLOCK_SUNRAY, DOCK_CLOCK_GUILLOCHE, DOCK_CLOCK_TRACK,
    DOCK_CLOCK_GLASS, DOCK_CLOCK_DUNES, DOCK_CLOCK_RINGS, DOCK_CLOCK_STRIPES, DOCK_CLOCK_NIGHT,
    DOCK_CLOCK_NORDIC, DOCK_CLOCK_SUNSET, DOCK_CLOCK_PASTEL, DOCK_CLOCK_FOREST, DOCK_CLOCK_TWO_TONE };

/* One dial, all of it data. A new one is an entry in dock_clock_faces;
   preferences, Settings, the cache and the painter go through the table. */
typedef struct {
    const char *key;            /* in the preferences: never change it; at most 31 characters */
    const char *name;           /* in Settings */
    unsigned char rim[2][3];    /* a ring's up left and down right, its inner half lit the
                                   other way; or a frame's top and bottom */
    unsigned char plate[2][3];  /* top and bottom; not used by blocks */
    unsigned char mark[3], hand[3], second[3]; /* with digits: hours, minutes, none; blocks choose their marks' */
    unsigned char ring;         /* its or the frame's width, 1/256 of the radius; 0: the ball, which has none */
    unsigned char marks;
    unsigned char shine;        /* alpha of the reflection at the top */
    unsigned char shape, picture;
    unsigned char inlay[3];     /* in raised marks */
} DockClockFace;

extern const DockClockFace dock_clock_faces[]; /* the first is the default */
extern const int dock_clock_face_count;
/* The face with this key; 0, the default, for one this build lacks. */
int dock_clock_face_index(const char *key);

/* The images are square, one zoom level of a dock with these settings. The dial is all that stands still: it writes every
   pixel, and alone decides which have alpha 0. The hands (hour 0..23), and
   the second hand (second -1: none) with the ball over all hands, are drawn
   over it: they paint only opaque pixels and change no alpha, so the
   dial's runs stay right. */
void dock_clock_dial(const DockClockFace *face, DockImage *dst, const DockSettings *s);
void dock_clock_hands(const DockClockFace *face, DockImage *dst, const DockSettings *s, int hour, int minute);
void dock_clock_second(const DockClockFace *face, DockImage *dst, const DockSettings *s, int second);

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
