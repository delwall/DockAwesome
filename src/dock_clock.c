#include "dock_clock.h"
#include <stdlib.h>
#include <string.h>

/* 0 to 90 degrees in half-degree steps, Q14. */
static const uint16_t sine[181] = {
    0, 143, 286, 429, 572, 715, 857, 1000, 1143, 1285, 1428, 1570,
    1713, 1855, 1997, 2139, 2280, 2422, 2563, 2704, 2845, 2986, 3126, 3266,
    3406, 3546, 3686, 3825, 3964, 4102, 4240, 4378, 4516, 4653, 4790, 4927,
    5063, 5199, 5334, 5469, 5604, 5738, 5872, 6005, 6138, 6270, 6402, 6533,
    6664, 6794, 6924, 7053, 7182, 7311, 7438, 7565, 7692, 7818, 7943, 8068,
    8192, 8316, 8438, 8561, 8682, 8803, 8923, 9043, 9162, 9280, 9397, 9514,
    9630, 9746, 9860, 9974, 10087, 10199, 10311, 10422, 10531, 10641, 10749, 10856,
    10963, 11069, 11174, 11278, 11381, 11484, 11585, 11686, 11786, 11885, 11982, 12080,
    12176, 12271, 12365, 12458, 12551, 12642, 12733, 12822, 12911, 12998, 13085, 13170,
    13255, 13338, 13421, 13502, 13583, 13662, 13741, 13818, 13894, 13970, 14044, 14117,
    14189, 14260, 14330, 14399, 14466, 14533, 14598, 14663, 14726, 14788, 14849, 14909,
    14968, 15025, 15082, 15137, 15191, 15244, 15296, 15346, 15396, 15444, 15491, 15537,
    15582, 15626, 15668, 15709, 15749, 15788, 15826, 15862, 15897, 15931, 15964, 15996,
    16026, 16055, 16083, 16110, 16135, 16159, 16182, 16204, 16225, 16244, 16262, 16279,
    16294, 16309, 16322, 16333, 16344, 16353, 16362, 16368, 16374, 16378, 16382, 16383,
    16384
};

int dock_clock_sin(int half_degrees)
{
    int a = half_degrees%720;
    if (a < 0) a += 720;
    if (a >= 360) return -dock_clock_sin(a-360);
    return sine[a > 180 ? 360-a : a];
}

/* The look. Lengths are in 1/256 of the disc's radius with a least width in
   1/256 px; angles in half-degrees clockwise from 12. The glass and rim are
   the Folder Stack close button's (stack_button_build), the hands the
   control tone. */
enum { GLASS_ALPHA = 176, RIM_TONE = 132, RIM_ALPHA = 220 };
static const unsigned char glass[4] = {44,44,48,GLASS_ALPHA};
static const unsigned char tone[3] = {222,226,233}, accent[3] = {255,159,10};
/* A stroke from..to along its angle, round ends included. */
typedef struct { short from, to, half, least; } Stroke;
static const Stroke quarter_tick = {190,220,9,192}, minor_tick = {204,220,6,128};
static const Stroke hour_hand = {0,128,14,282}, minute_hand = {0,184,10,230}, second_hand = {-41,205,5,179};
static const Stroke cap = {0,0,19,320}, cap_dot = {0,0,10,192};
enum { MINOR_ALPHA = 140 };

/* The disc: its square in the image and its radius in 1/16 px. */
typedef struct { DockImage *image; int origin, art, radius; } Dial;

/* Coverage (0..256) of a pixel at squared distance d2 from the centre by a
   disc of radius r, both in 1/16 px: (r*r-d2)/2r is the distance to the
   edge; scale is 2^19/r, so no pixel needs a square root or a division. */
static int disc_coverage(int d2, int r, int scale)
{
    int v = r*r-d2;
    if (v >= 16*r) return 256;
    if (v <= -16*r) return 0;
    return 128+v*scale/65536;
}

/* The glass and its rim, over whatever the image held. The top left
   quarter is computed from the edge in to the clear glass; the rest are
   its mirror images. */
static void draw_disc(const Dial *d)
{
    DockImage *im = d->image;
    int n = im->width, r = d->radius, rim = r/16 > 16 ? r/16 : 16, inner = r-rim;
    int outer_scale = (8<<16)/r, inner_scale = (8<<16)/inner;
    int x, y, half = (d->art+1)/2;
    uint32_t clear; /* a pixel of glass */
    size_t stride = (size_t)n*4;
    memcpy(&clear,glass,4);
    memset(im->pixels,0,(size_t)d->origin*stride);
    for (y = 0; y < half; ++y) {
        unsigned char *row = im->pixels+(size_t)(d->origin+y)*stride;
        unsigned char *left = row+d->origin*4, *right = left+(d->art-1)*4;
        int dy = r-(y*16+8), in = 0;
        memset(row,0,(size_t)d->origin*4);
        memset(right+4,0,(size_t)(n-d->origin-d->art)*4);
        for (x = 0; x < half && in < 256; ++x, left += 4, right -= 4) {
            unsigned char pixel[4] = {0,0,0,0};
            int dx = r-(x*16+8), d2 = dx*dx+dy*dy;
            int all = disc_coverage(d2,r,outer_scale), glass_part, rim_part, alpha;
            in = disc_coverage(d2,inner,inner_scale);
            if (in > all) in = all;
            glass_part = GLASS_ALPHA*in; rim_part = RIM_ALPHA*(all-in);
            alpha = glass_part+rim_part;
            if (alpha >= 128) {
                int c;
                for (c = 0; c < 3; ++c)
                    pixel[c] = (unsigned char)((glass[c]*glass_part+RIM_TONE*rim_part+alpha/2)/alpha);
                pixel[3] = (unsigned char)((alpha+128)/256);
            }
            memcpy(left,pixel,4); memcpy(right,pixel,4);
        }
        /* The clear glass between the two edges is one span. */
        for (; left <= right; left += 4) memcpy(left,&clear,4);
        memcpy(im->pixels+(size_t)(d->origin+d->art-1-y)*stride,row,stride);
    }
    memset(im->pixels+(size_t)(d->origin+d->art)*stride,0,(size_t)(n-d->origin-d->art)*stride);
}

static int square_root(int v)
{
    int root = 0, bit = 1<<24;
    while (bit > v) bit >>= 2;
    for (; bit; bit >>= 2) {
        if (v >= root+bit) { v -= root+bit; root = (root>>1)+bit; }
        else root >>= 1;
    }
    return root;
}

/* Paint a stroke at an angle: opacity (0..256) of colour over the dial.
   Mixing the colour and raising alpha by the same coverage keeps every
   nonzero alpha nonzero, and pixels outside the disc are left alone. */
static void draw_stroke(const Dial *d, const Stroke *s, int angle, const unsigned char *colour, int opacity)
{
    int sine_a = dock_clock_sin(angle), cosine_a = dock_clock_sin(angle+180);
    /* 1/256 px from here on: radius/16*256/256 is radius/16. */
    int half = s->half*d->radius/16, from, to, reach, x, y, x0, x1, y0, y1, ax, ay, bx, by;
    if (half < s->least) half = s->least;
    from = s->from*d->radius/16; to = s->to*d->radius/16;
    /* The round ends lie inside from..to; a stroke as short as it is wide
       is a dot in its middle. */
    if (to-from > 2*half) { from += half; to -= half; }
    else from = to = (from+to)/2;
    reach = half+128;
    /* The bounding box in pixels of the disc's square: the pixels whose
       centre is within reach. */
    ax = d->radius*16+from*sine_a/16384; bx = d->radius*16+to*sine_a/16384;
    ay = d->radius*16-from*cosine_a/16384; by = d->radius*16-to*cosine_a/16384;
    x0 = ((ax < bx ? ax : bx)-reach)/256; x1 = ((ax > bx ? ax : bx)+reach)/256;
    y0 = ((ay < by ? ay : by)-reach)/256; y1 = ((ay > by ? ay : by)+reach)/256;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= d->art) x1 = d->art-1;
    if (y1 >= d->art) y1 = d->art-1;
    for (y = y0; y <= y1; ++y) {
        unsigned char *p = d->image->pixels+((size_t)(d->origin+y)*d->image->width+d->origin+x0)*4;
        int px = x0*16+8-d->radius, py = y*16+8-d->radius;
        /* Along the stroke and across it, Q14 of 1/16 px. */
        int along = px*sine_a-py*cosine_a, across = px*cosine_a+py*sine_a;
        for (x = x0; x <= x1; ++x, p += 4, along += 16*sine_a, across += 16*cosine_a) {
            int distance = (across < 0 ? -across : across)/1024, end, cover, c;
            if (distance >= reach || !p[3]) continue;
            end = along/1024;
            end = end < from ? from-end : end > to ? end-to : 0;
            if (end >= reach) continue;
            if (end) distance = square_root(end*end+distance*distance);
            cover = half-distance+128;
            if (cover <= 0) continue;
            if (cover > 256) cover = 256;
            if (opacity < 256) cover = cover*opacity/256;
            for (c = 0; c < 3; ++c)
                p[c] = (unsigned char)((p[c]*(256-cover)+colour[c]*cover+128)/256);
            p[3] = (unsigned char)((p[3]*(256-cover)+255*cover+128)/256);
        }
    }
}

void dock_clock_draw(DockImage *dst, int art, int hour, int minute, int second)
{
    Dial d = {dst,(dst->width-art)/2,art,art*8};
    /* Eight more ticks would only blur a small dial. */
    int i, fade = dock_clamp((art-32)*16,0,256), opacity = (MINOR_ALPHA*fade+127)/255;
    draw_disc(&d);
    for (i = 0; i < 12; ++i) {
        if (i%3 == 0) draw_stroke(&d,&quarter_tick,i*60,tone,256);
        else if (opacity) draw_stroke(&d,&minor_tick,i*60,tone,opacity);
    }
    if (hour < 0) return;
    draw_stroke(&d,&hour_hand,(hour%12)*60+minute,tone,256);
    draw_stroke(&d,&minute_hand,minute*12,tone,256);
    draw_stroke(&d,&cap,0,tone,256);
    if (second < 0) return;
    draw_stroke(&d,&second_hand,second*12,accent,256);
    draw_stroke(&d,&cap_dot,0,accent,256);
}

int dock_clock_cache_build(DockCache *out, const DockSettings *s)
{
    size_t bytes = dock_cache_bytes(s);
    int l;
    memset(out,0,sizeof(*out));
    if (!bytes || bytes > s->cache_limit) return 0;
    for (l = 0; l < s->levels; ++l) {
        DockImage *im = &out->image[l];
        int n = dock_level_size(s,l);
        im->width = im->height = n;
        if (!(im->pixels = malloc((size_t)n*n*4))) goto fail;
        dock_clock_draw(im,dock_art_extent(s,n),-1,0,-1);
        if (!(out->runs[l] = dock_image_runs(im))) goto fail;
    }
    out->levels = s->levels;
    out->bytes = bytes;
    dock_cache_restamp(out);
    return 1;
fail:
    dock_cache_free(out);
    return 0;
}

int dock_clock_cache_show(DockCache *cache, const DockSettings *s, int level,
    int hour, int minute, int second)
{
    DockImage *im;
    if (level < 0 || level >= cache->levels) return 0;
    im = &cache->image[level];
    dock_clock_draw(im,dock_art_extent(s,im->width),hour,minute,second);
    free(cache->runs[level]);
    cache->runs[level] = dock_image_runs(im);
    return 1;
}
