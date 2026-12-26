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

/* A round dial centred on its image: lengths in 1/16 px. The reflection is
   the part of the face above a large circle: white, fading downwards. */
typedef struct {
    DockImage *image;
    int centre, radius;
    int shine_x, shine_y, shine_radius, shine; /* shine: its alpha at the top */
    int shape;  /* not round: radius is half a side */
    int frame;  /* its width, when not round */
    int slim, off_x, off_y; /* the terminal's: narrower to each side, and moved */
} Dial;

/* How far a point is inside a circle, in 1/256 px (negative: outside).
   Close to the edge that is (r*r-d*d)/2r, without a square root. */
static int inside(int x, int y, int r)
{
    return (r*r-x*x-y*y)*8/r;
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

/* The same for a square with round corners and half this side. */
static int inside_square(int x, int y, int half, int corner)
{
    x = abs(x)-half+corner; y = abs(y)-half+corner;
    if (x > 0 && y > 0) return corner*16-square_root((x*x+y*y)*64)*2;
    return (corner-(x > y ? x : y))*16;
}

/* Coverage (0..256) of a pixel centre this far inside an edge. */
static int cover(int distance)
{
    return dock_clamp(distance+128,0,256);
}

/* The same for an edge blurred over soft to each side. */
static int soft_cover(int distance, int soft)
{
    int t = distance <= -soft ? 0 : distance >= soft ? 256 : (distance+soft)*128/soft;
    return t*t*(768-2*t)/65536;
}

static int mix(int from, int to, int part)
{
    return (from*(256-part)+to*part+128)/256;
}

/* The reflection's strength in a row (py from the centre), and at a pixel
   of it: 0..256 towards white. */
static int shine_row(const Dial *d, int py)
{
    int fade = 256-(py+d->centre)*371/(d->centre*2);
    return fade > 0 ? d->shine*fade/255 : 0;
}
/* Not split or inlined: far from the loop that calls it for every pixel, it
   can evict that loop from the 68080's instruction cache (hands +40 %). */
static __attribute__((noinline)) int shine_at(const Dial *d, int row, int px, int py)
{
    return row ? row*(256-cover(inside(px-d->shine_x,py-d->shine_y,d->shine_radius)))/256 : 0;
}

/* A stroke along an angle between two distances from the centre, with round
   ends beyond them, in 1/256 of the radius; least is the least half-width
   in 1/256 px. */
typedef struct { short from, to, half, least; } Stroke;

/* Paint a colour under the reflection on an opaque pixel. white: shine_at
   there. */
static void dab(unsigned char *p, const unsigned char *colour, int part, int white)
{
    int c;
    for (c = 0; c < 3; ++c) p[c] = (unsigned char)mix(p[c],mix(colour[c],255,white),part);
}

/* Paint a stroke moved by (move_x, move_y) (1/16 px) in a colour under the
   reflection: opacity 0..256, edges soft over soft (1/256 px; 128 is plain
   antialiasing). Only the opaque disc is painted. A blade has a narrower tip,
   narrow (1/256 px) less to each side, from knee (1/100 of its length) on, and its right half (seen from the
   centre) in another colour: other is NULL and narrow 0 for a plain stroke. */
static void paint_blade(const Dial *d, const Stroke *s, int angle, int move_x, int move_y,
    const unsigned char *colour, const unsigned char *other, int narrow, int knee, int opacity, int soft)
{
    int sine_a = dock_clock_sin(angle), cosine_a = dock_clock_sin(angle+180);
    int n = d->image->width, centre_x = d->centre+move_x, centre_y = d->centre+move_y;
    int half = s->half*d->radius/16, from = s->from*d->radius/16, to = s->to*d->radius/16;
    int reach, most, steep, across_half, ax, ay, bx, by, left, right, top, bottom, y;
    if (half < s->least) half = s->least;
    reach = half+soft;
    knee = to*knee/100;
    /* A stroke thinner than its edges never covers a whole pixel. */
    most = half >= soft ? 256 : 256*half/soft;
    ax = centre_x*16+from*sine_a/16384; bx = centre_x*16+to*sine_a/16384;
    ay = centre_y*16-from*cosine_a/16384; by = centre_y*16-to*cosine_a/16384;
    left = dock_clamp(((ax < bx ? ax : bx)-reach)/256,0,n-1);
    right = dock_clamp(((ax > bx ? ax : bx)+reach)/256,0,n-1);
    top = dock_clamp(((ay < by ? ay : by)-reach)/256,0,n-1);
    bottom = dock_clamp(((ay > by ? ay : by)+reach)/256,0,n-1);
    /* A slanted stroke crosses each row in a short span: half of it, in
       1/16 px. */
    steep = cosine_a > 2048 || cosine_a < -2048;
    across_half = steep ? reach*1024/abs(cosine_a)+16 : 0;
    for (y = top; y <= bottom; ++y) {
        int py = y*16+8-centre_y, x = left, last = right, px, along, across, row;
        unsigned char *p;
        if (steep) {
            int middle = centre_x-py*sine_a/cosine_a, a = (middle-across_half)/16, b = (middle+across_half)/16;
            if (a > x) x = a;
            if (b < last) last = b;
        }
        px = x*16+8-centre_x;
        /* Along the stroke and across it, Q14 of 1/16 px. */
        along = px*sine_a-py*cosine_a; across = px*cosine_a+py*sine_a;
        row = shine_row(d,y*16+8-d->centre);
        p = d->image->pixels+((size_t)y*n+x)*4;
        for (; x <= last; ++x, p += 4, along += 16*sine_a, across += 16*cosine_a) {
            int distance = abs(across)/1024, end, part;
            unsigned char facet[3];
            if (distance >= reach || p[3] != 255) continue;
            end = along/1024;
            end = end < from ? from-end : end > to ? end-to : 0;
            if (end >= reach) continue;
            if (end) distance = square_root(end*end+distance*distance);
            if (narrow && along/1024 > knee) distance += ((along/1024 < to ? along/1024 : to)-knee)*(narrow/4)/((to-knee)/4+1);
            if (distance >= reach) continue;
            part = (reach-distance)*128/soft;
            if (part > most) part = most;
            if (other) {
                int right = cover(across/1024), c;
                for (c = 0; c < 3; ++c) facet[c] = (unsigned char)mix(colour[c],other[c],right);
            }
            dab(p,other ? facet : colour,part*opacity/256,shine_at(d,row,x*16+8-d->centre,y*16+8-d->centre));
        }
    }
}

static void paint(const Dial *d, const Stroke *s, int angle, int move_x, int move_y,
    const unsigned char *colour, int opacity, int soft)
{
    paint_blade(d,s,angle,move_x,move_y,colour,NULL,0,0,opacity,soft);
}

/* The dial's parts. Fractions of the image's side are out of 1000, of the
   radius out of 256. */
static const unsigned char rim_dark[3] = {8,8,16}, rim_light[3] = {222,225,232};
static const unsigned char black[3] = {0,0,0}, white[3] = {255,255,255};

/* How far inside the dial's outline a point is, in 1/256 px; inset: the same
   for the outline that much (1/16 px) farther in, the frame's inner edge. */
static int inside_dial(const Dial *d, int x, int y, int inset)
{
    int half = d->radius-inset, corner;
    switch (d->shape) {
    case DOCK_CLOCK_SQUARE:
        x = abs(x-d->off_x)+d->slim; y -= d->off_y;
        corner = d->radius*44/100-inset;
        return inside_square(x,y,half,!inset || corner > 16 ? corner : 16);
    case DOCK_CLOCK_TILE:
        return inside_square(x,y,half,d->radius*44/100-inset);
    }
    return inside(x,y,half);
}

/* A radius not rounded to a pixel of artwork: long straight sides show every
   step in a zoom. */
static int even_radius(const DockSettings *s, int n)
{
    return n*8*(s->base_size-2*DOCK_ICON_INSET)/s->base_size*983/1000;
}

static int terminal_frame(int radius)
{
    return radius/13 > 24 ? radius/13 : 24;
}

static void fit_case(Dial *d, const DockSettings *s);

static Dial make_dial(const DockClockFace *face, DockImage *image, const DockSettings *s)
{
    Dial d = {image,image->width*8,even_radius(s,image->width),0,0,0,face->shine,0,0,0,0,0};
    int plate;
    /* Balanced for the eye: a disc looks smaller than a square as wide. */
    if (face->shape == DOCK_CLOCK_ROUND) d.radius = d.radius*1038/1000;
    plate = d.radius*(256-face->ring)/256;
    d.shine_x = plate*15/100; d.shine_y = plate*78/100; d.shine_radius = plate*5/4;
    if (face->shape != DOCK_CLOCK_ROUND) {
        /* The terminal gets a larger panel with a thinner frame. */
        int large = face->marks == DOCK_CLOCK_TERMINAL;
        if (!large) d.radius = d.radius*934/1000;
        d.shape = face->shape;
        d.frame = large ? terminal_frame(d.radius) : d.radius*face->ring/256;
        if (large) fit_case(&d,s);
    }
    return d;
}

/* A detail's opacity, 0..256: none on a dial of this radius in px, all of it
   4 px later. Icons of 36, 68 and 128 px have radii of about 15, 29 and 55.
   So details are added where they can be seen, and none pops up in a zoom. */
static int detail(const Dial *d, int from)
{
    return dock_clamp((d->radius-from*16)*4,0,256);
}

static int is_light(const unsigned char *colour, int least)
{
    return colour[0]+colour[1]*2+colour[2] > least;
}

/* Blocks: up left, up right, down right, down left. */
static const unsigned char block[4][3] = {{25,195,201}, {255,61,139}, {255,210,31}, {59,91,219}};

static int has_blocks(const DockClockFace *face)
{
    return face->picture == DOCK_CLOCK_BLOCKS;
}

/* The softness of a shadow close to the plate, in 1/256 px. */
static int shadow_soft(const Dial *d)
{
    int soft = d->image->width*256*24/1000;
    return soft > 128 ? soft : 128;
}

/* The black shadow of a stroke lying down/1000 of the image above the plate. */
static void shadow(const Dial *d, const Stroke *s, int angle, int down, int alpha)
{
    int n = d->image->width;
    paint(d,s,angle,n*16*down*6/10000,n*16*down/1000,black,alpha*256/255,shadow_soft(d));
}

/* Numerals, as polylines in a cap height of 100 with y down: for each line
   its half-width and its number of points (0: the end), then the points. */
static const unsigned char glyph_1[] = {10,3, 22,31, 45,12, 45,90, 0,0};
static const unsigned char glyph_2[] = {10,11, 13,33, 16,20, 25,12, 38,10, 51,12, 60,21, 61,34, 55,46, 41,60,
    15,90, 62,90, 0,0};
static const unsigned char glyph_3[] = {10,8, 14,27, 22,14, 36,10, 51,13, 59,24, 57,37, 48,45, 34,47,
    10,8, 34,47, 51,50, 61,60, 62,73, 54,85, 38,90, 22,86, 13,73, 0,0};
static const unsigned char glyph_6[] = {10,17, 60,25, 52,13, 39,10, 25,15, 16,30, 13,50, 15,70, 23,84, 37,90, 51,87,
    61,77, 63,65, 57,53, 45,46, 32,47, 21,54, 15,65, 0,0};
static const unsigned char glyph_9[] = {10,17, 16,75, 24,87, 37,90, 51,85, 60,70, 63,50, 61,30, 53,16, 39,10, 25,13,
    15,23, 13,35, 19,47, 31,54, 44,53, 55,46, 61,35, 0,0};
static const unsigned char glyph_0[] = {10,15, 38,10, 25,13, 17,24, 13,40, 13,60, 17,76, 25,87, 38,90, 51,87, 59,76,
    63,60, 63,40, 59,24, 51,13, 38,10, 0,0};
static const unsigned char glyph_4[] = {10,4, 48,90, 48,10, 11,67, 66,67, 0,0};
static const unsigned char glyph_5[] = {10,12, 59,10, 22,10, 17,47, 27,39, 40,37, 53,42, 62,54, 62,70, 54,84, 40,90, 26,88,
    14,77, 0,0};
static const unsigned char glyph_7[] = {10,5, 13,10, 62,10, 45,38, 35,64, 30,90, 0,0};
static const unsigned char glyph_8[] = {10,11, 38,10, 24,13, 16,22, 16,33, 24,43, 38,47, 52,43, 60,33, 60,22, 52,13, 38,10,
    10,11, 38,47, 22,52, 13,62, 13,74, 22,86, 38,90, 54,86, 63,74, 63,62, 54,52, 38,47, 0,0};
/* The Roman ones have serifs, and thick and thin strokes. */
static const unsigned char glyph_i[] = {10,2, 25,8, 25,92, 4,2, 8,4, 42,4, 4,2, 8,96, 42,96, 0,0};
static const unsigned char glyph_v[] = {10,2, 20,8, 50,90, 5,2, 79,6, 51,92, 4,2, 4,4, 37,4, 4,2, 65,4, 94,4, 0,0};
static const unsigned char glyph_x[] = {10,2, 21,8, 77,92, 5,2, 77,6, 21,94, 4,2, 5,4, 38,4, 4,2, 62,4, 93,4,
    4,2, 5,96, 36,96, 4,2, 61,96, 95,96, 0,0};

typedef struct { char letter; unsigned char advance; const unsigned char *lines; } Glyph;
static const Glyph glyphs[] = {
    {'0',76,glyph_0}, {'1',66,glyph_1}, {'2',76,glyph_2}, {'3',76,glyph_3}, {'4',76,glyph_4}, {'5',76,glyph_5},
    {'6',76,glyph_6}, {'7',76,glyph_7}, {'8',76,glyph_8}, {'9',76,glyph_9},
    {'I',50,glyph_i}, {'V',98,glyph_v}, {'X',98,glyph_x}
};

/* A segment of a numeral, in 1/32 px from the numeral's centre. */
typedef struct { int x, y, dx, dy, length2, half; } Segment;
enum { SEGMENT_MAX = 24 }; /* 8 has 20, the most */

/* The segments of a text cap high (1/32 px), centred by its bounding box, its
   lines weight/100 as thick as the glyphs say. */
static int numeral_segments(Segment *out, const char *text, int cap, int weight)
{
    int count = 0, pen = 0, low = 1<<20, high = 0, i;
    for (; *text; ++text) {
        const Glyph *g = glyphs;
        const unsigned char *p;
        while (g->letter != *text) ++g;
        for (p = g->lines; p[1]; p += 2+2*p[1]) {
            int half = p[0]*cap/100*weight/100;
            for (i = 0; i < p[1]; ++i) {
                int x = (pen+p[2+2*i])*cap/100, y = (p[3+2*i]-50)*cap/100;
                if (x-half < low) low = x-half;
                if (x+half > high) high = x+half;
                if (i && count < SEGMENT_MAX) {
                    Segment *s = &out[count++];
                    s->x = (pen+p[2*i])*cap/100; s->y = (p[1+2*i]-50)*cap/100;
                    s->dx = x-s->x; s->dy = y-s->y; s->half = half < 14 ? 14 : half;
                    s->length2 = s->dx*s->dx+s->dy*s->dy;
                }
            }
        }
        pen += g->advance;
    }
    for (i = 0; i < count; ++i) out[i].x -= (low+high)/2;
    return count;
}

/* A numeral centred at (x, y) from the dial's centre, 1/16 px, as one shape:
   the nearest segment counts. opacity and soft as in paint. */
static void paint_numeral(const Dial *d, const Segment *s, int count, int x, int y,
    const unsigned char *colour, int opacity, int soft)
{
    int n = d->image->width, wide = 0, tall = 0, left, right, top, bottom, i, col, line, reach2[SEGMENT_MAX];
    x += d->centre; y += d->centre;
    for (i = 0; i < count; ++i) {
        int a = abs(s[i].x), b = abs(s[i].x+s[i].dx);
        if ((a > b ? a : b)+s[i].half > wide) wide = (a > b ? a : b)+s[i].half;
        a = abs(s[i].y); b = abs(s[i].y+s[i].dy);
        if ((a > b ? a : b)+s[i].half > tall) tall = (a > b ? a : b)+s[i].half;
    }
    /* Farther from a segment than this, nothing of it shows. */
    for (i = 0; i < count; ++i) reach2[i] = (s[i].half+soft/8+1)*(s[i].half+soft/8+1);
    wide = wide/2+soft/16; tall = tall/2+soft/16;
    left = dock_clamp((x-wide)/16,0,n-1); right = dock_clamp((x+wide)/16,0,n-1);
    top = dock_clamp((y-tall)/16,0,n-1); bottom = dock_clamp((y+tall)/16,0,n-1);
    for (line = top; line <= bottom; ++line) {
        int py = (line*16+8-y)*2, row = shine_row(d,line*16+8-d->centre);
        unsigned char *p = d->image->pixels+((size_t)line*n+left)*4;
        for (col = left; col <= right; ++col, p += 4) {
            int px = (col*16+8-x)*2, best = 0;
            for (i = 0; i < count; ++i) {
                int along = (px-s[i].x)*s[i].dx+(py-s[i].y)*s[i].dy, fx, fy, part;
                along = along <= 0 ? 0 : along >= s[i].length2 ? 256 : along/(s[i].length2/256+1);
                fx = px-s[i].x-s[i].dx*along/256; fy = py-s[i].y-s[i].dy*along/256;
                if (fx*fx+fy*fy >= reach2[i]) continue;
                part = ((s[i].half-square_root(fx*fx+fy*fy))*8+soft)*128/soft;
                if (part > best) best = part;
            }
            if (best > 256) best = 256;
            if (best && p[3] == 255) dab(p,colour,best*opacity/256,shine_at(d,row,col*16+8-d->centre,line*16+8-d->centre));
        }
    }
}

/* The marks. Quarters and hours are bold; the minutes come with the size.
   Round plates: as if the plate ended at 218. */
static const Stroke round_quarter = {164,199,13,300}, round_hour = {182,200,8,230}, round_minute = {207,213,2,110};
static const Stroke hour_stud = {203,203,9,250};
/* In a frame the marks follow its inner edge all the way round: as if their
   ends were at 0, a narrow gap from it. */
static const Stroke square_quarter = {-46,0,11,280}, square_hour = {-26,0,6,190}, square_minute = {0,0,3,140};
/* On blocks: a circle of batons. */
static const Stroke block_quarter = {154,200,12,250}, block_hour = {174,200,8,190}, block_minute = {197,201,3,110};

/* How far out along an angle the plate goes, in 1/256 of the radius. */
static int plate_reach(const Dial *d, int angle)
{
    int low = 128, high = 384, frame = d->frame;
    while (high-low > 1) {
        int middle = (low+high)/2, away = middle*d->radius/256;
        if (inside_dial(d,away*dock_clock_sin(angle)/16384,-away*dock_clock_sin(angle+180)/16384,frame) >= 0) low = middle;
        else high = middle;
    }
    return low;
}

/* Makes a baton stand up: one side lit, the other in shade, and on the
   quarters an inlay of the accent. Each comes with the size, from nothing. */
static void raise_baton(const Dial *d, const Stroke *s, int angle, const unsigned char *colour,
    const unsigned char *inlay, int opacity)
{
    int sine_a = dock_clock_sin(angle), cosine_a = dock_clock_sin(angle+180), raised = detail(d,21)*opacity/256;
    int half = s->half*d->radius/256, side = cosine_a+sine_a < 0 ? half/2+1 : -half/2-1, c;
    int x = side*cosine_a/16384, y = side*sine_a/16384;
    Stroke edge = *s;
    unsigned char lit[3], shade[3];
    if (!raised) return;
    for (c = 0; c < 3; ++c) {
        lit[c] = (unsigned char)mix(colour[c],255,150); shade[c] = (unsigned char)mix(colour[c],0,120);
    }
    edge.half = (short)(s->half*2/5); edge.least = 60;
    paint(d,&edge,angle,x,y,lit,raised,128);
    paint(d,&edge,angle,-x,-y,shade,raised,128);
    if (!inlay) return;
    if (edge.to-edge.from > 40) { edge.from += 12; edge.to -= 12; }
    edge.half = (short)(s->half/3); edge.least = 100;
    paint(d,&edge,angle,0,0,inlay,detail(d,23)*opacity/256,128);
}

static const unsigned char numeral_light[3] = {255,246,214};

static void paint_marks(const Dial *d, const DockClockFace *face)
{
    static const char *const text[4] = {"XII","III","VI","IX"};
    int roman = face->marks == DOCK_CLOCK_ROMAN, n = d->image->width, i, pass;
    int blocks = has_blocks(face);
    /* A small roman dial has bars for its numerals; the ones turn into the
       others, so that no size is without. */
    int shown = roman ? dock_clamp(detail(d,19)*2-128,0,256) : 0, bars = 256-shown;
    /* A round dial has all its hours at rest, the night sky no marks at all. */
    int quarters = face->picture == DOCK_CLOCK_NIGHT ? detail(d,20) : 256;
    int hours = d->shape ? detail(d,20) : 256, minutes = detail(d,23)*160/256;
    const Stroke *quarter = blocks ? &block_quarter : d->shape ? &square_quarter : &round_quarter;
    const Stroke *hour = blocks ? &block_hour : d->shape ? &square_hour : roman ? &hour_stud : &round_hour;
    const Stroke *minute = blocks ? &block_minute : d->shape ? &square_minute : &round_minute;
    /* All shadows first: none falls on a mark. */
    for (pass = 0; pass < 2; ++pass) {
        for (i = 0; i < 60; ++i) {
            Stroke s = i%5 ? *minute : i%15 ? *hour : *quarter;
            int opacity = i%5 ? minutes : i%15 ? hours : !roman ? quarters : bars;
            const unsigned char *mark = blocks && i%5 ? rim_dark : face->mark;
            if (!opacity) continue;
            if (!d->shape) { s.from += 38-face->ring; s.to += 38-face->ring; }
            else if (!blocks) {
                /* The minutes keep a little farther from the frame: small and
                   gold too, they would merge with it. */
                int end = plate_reach(d,i*12)-(i%5 ? 17 : 9)-s.half;
                s.from += (short)end; s.to += (short)end;
            }
            if (pass) {
                paint(d,&s,i*12,0,0,mark,opacity,128);
                if (!(i%5))
                    raise_baton(d,&s,i*12,mark,!blocks && i%15 == 0 ? face->inlay : NULL,opacity);
            } else {
                if (!(i%5)) shadow(d,&s,i*12,14,120*opacity/256);
                if (blocks && !(i%5)) {
                    /* White reads on all four colours with a dark outline;
                       the minutes, too small for one, are dark dots. */
                    s.half += 5; s.least += 110;
                    paint(d,&s,i*12,0,0,rim_dark,opacity*200/256,128);
                }
            }
        }
        for (i = 0; i < 4 && shown; ++i) {
            Segment segments[SEGMENT_MAX];
            int cap = 140+d->radius*16/100, count; /* 1/32 px */
            int away = d->radius*61/100;
            int x = away*dock_clock_sin(i*180)/16384, y = -away*dock_clock_sin(i*180+180)/16384;
            count = numeral_segments(segments,text[i],cap,100);
            if (pass) {
                /* Applied: a lit edge up left, a shaded one down right. */
                int edge = d->radius/64+2, relief = detail(d,23)*shown/256;
                paint_numeral(d,segments,count,x+edge,y+edge,black,relief*150/256,128);
                if (!is_light(face->mark,512)) paint_numeral(d,segments,count,x-edge,y-edge,numeral_light,relief,128);
                paint_numeral(d,segments,count,x,y,face->mark,shown,128);
            }
            else paint_numeral(d,segments,count,x+n*16*48/10000,y+n*16*8/1000,black,80*detail(d,18)/256*shown/256,shadow_soft(d));
        }
    }
}

/* The hands have a rim that parts them from anything behind: dark round light
   hands, light round dark ones. On dark and coloured grounds they are blades
   with a ridge, one side of it lit and the other in shade, a dark one's only
   faintly lit: it would turn grey. On the light dials, and the ball's checks,
   where a blade gets lost, they stay flat. */
enum { HAND_RIM = 8 };
/* Blades narrow from here on, 1/100 of their length. */
enum { KNEE = 55 };

static int has_blades(const DockClockFace *face)
{
    return face->picture == DOCK_CLOCK_NIGHT || face->picture == DOCK_CLOCK_BLOCKS;
}


static const unsigned char *rim_colour(const DockClockFace *face)
{
    return is_light(face->hand,512) ? rim_dark : rim_light;
}

static Stroke rim_of(const Stroke *s)
{
    Stroke rim = *s;
    rim.half += HAND_RIM; rim.least += 130;
    return rim;
}

/* A ring this far along an angle, between two radii: in 1/256 px, the place
   in 1/16 px. What it goes round shows through. */
static void paint_ring(const Dial *d, int angle, int along, int move_x, int move_y, int outer, int hole,
    const unsigned char *colour, int opacity, int soft)
{
    int n = d->image->width, reach = (outer+soft)/16+1, x, y;
    int centre_x = d->centre+move_x+along*dock_clock_sin(angle)/16384;
    int centre_y = d->centre+move_y-along*dock_clock_sin(angle+180)/16384;
    int left = dock_clamp((centre_x-reach)/16,0,n-1), right = dock_clamp((centre_x+reach)/16,0,n-1);
    int top = dock_clamp((centre_y-reach)/16,0,n-1), bottom = dock_clamp((centre_y+reach)/16,0,n-1);
    for (y = top; y <= bottom; ++y) {
        int py = y*16+8-centre_y, row = shine_row(d,y*16+8-d->centre);
        unsigned char *p = d->image->pixels+((size_t)y*n+left)*4;
        for (x = left; x <= right; ++x, p += 4) {
            int px = x*16+8-centre_x, away, part, open;
            if (p[3] != 255) continue;
            away = square_root((px*px+py*py)*256);
            part = dock_clamp((outer-away+soft)*128/soft,0,256); open = dock_clamp((away-hole+soft)*128/soft,0,256);
            if (open < part) part = open;
            if (part) dab(p,colour,part*opacity/256,shine_at(d,row,x*16+8-d->centre,y*16+8-d->centre));
        }
    }
}

/* A pocket watch's hand, its tip reach/256 of the radius out: a round
   counterweight, a slim shaft, a ring and a short point beyond it. On a small
   dial it is a plain pointed hand; the ring opens as the dial grows. */
typedef struct { short half, least, ring, outer, hole; } WatchHand;

static void paint_watch_hand(const Dial *d, const WatchHand *h, int angle, int reach, int move_x, int move_y,
    const unsigned char *colour, int opacity, int soft)
{
    int grown = detail(d,18), at = reach-h->ring, middle = (h->outer+h->hole)/2*grown/256;
    int half = h->half*d->radius/16, outer = h->outer*d->radius/16, hole = h->hole*d->radius/16;
    int tail = -20-grown*16/256;
    Stroke weight = {0,0,13,240}, shaft, tip;
    if (half < h->least) half = h->least;
    weight.from = weight.to = shaft.from = (short)tail;
    shaft.half = tip.half = h->half; shaft.least = tip.least = h->least;
    shaft.to = (short)(at-middle); tip.from = (short)(at+middle); tip.to = (short)(reach-3);
    paint(d,&weight,angle,move_x,move_y,colour,opacity,soft);
    paint(d,&shaft,angle,move_x,move_y,colour,opacity,soft);
    paint_blade(d,&tip,angle,move_x,move_y,colour,NULL,half-60,tip.from*100/tip.to,opacity,soft);
    if (grown) paint_ring(d,angle,at*d->radius/256,move_x,move_y,mix(half,outer,grown),mix(-soft,hole,grown),colour,opacity,soft);
}

static void paint_watch_hands(const Dial *d, const DockClockFace *face, int hour, int minute)
{
    static const WatchHand hand[2] = {{12,270,46,29,16}, {9,215,50,24,13}};
    int n = d->image->width, reach = 256-face->ring-HAND_RIM, i;
    for (i = 0; i < 2; ++i) {
        int angle = i ? minute*12 : (hour%12)*60+minute, to = i ? reach : reach*62/100;
        paint_watch_hand(d,&hand[i],angle,to,n*16*22*6/10000,n*16*22/1000,black,84,shadow_soft(d));
        paint_watch_hand(d,&hand[i],angle,to,0,0,face->hand,256,128);
    }
}

/* Its thin second hand, with a counterweight too, and the gold hub. */
static void paint_watch_second(const Dial *d, const DockClockFace *face, int second)
{
    static const unsigned char gold[3] = {226,188,100}, bronze[3] = {120,86,30};
    static const Stroke weight = {-50,-50,10,230}, edge = {0,0,25,400}, cap = {0,0,21,340}, eye = {0,0,9,150};
    if (second >= 0) {
        Stroke hand = {-50,0,4,150};
        hand.to = (short)(256-face->ring-HAND_RIM-hand.half);
        shadow(d,&hand,second*12,30,80);
        paint(d,&weight,second*12,0,0,face->second,256,128);
        paint(d,&hand,second*12,0,0,face->second,256,128);
    }
    paint(d,&edge,0,0,0,bronze,256,128);
    paint(d,&cap,0,0,0,gold,256,128);
    paint(d,&eye,0,0,0,face->hand,256,128);
}

/* Terminal digits of 7 by 7 cells, the zero slashed. A row's leftmost cell
   is bit 6. */
static const unsigned char terminal_digit[10][7] = {
    {62,103,111,123,115,99,62}, {28,60,12,12,12,12,127}, {62,99,3,14,56,96,127}, {126,3,3,30,3,3,126},
    {14,30,54,102,127,6,6}, {127,96,126,3,3,99,62}, {30,48,96,126,99,99,62}, {127,3,6,12,24,24,24},
    {62,99,99,62,99,99,62}, {62,99,99,63,3,6,60}
};

/* Cut size pixels into seven cells of whole ones. What seven do not share
   goes to the cells that are listed first, in pairs, so that strokes of one
   kind stay equally thick. edge[7]: the pixels used. */
static void cut_cells(int size, const unsigned char *order, int edge[8])
{
    int wide[7], spare = size%7, i;
    for (i = 0; i < 7; ++i) wide[i] = size/7;
    for (i = 0; order[i] < 7; i += order[i] == 3 ? 1 : 2) {
        int need = order[i] == 3 ? 1 : 2;
        if (spare < need) continue;
        spare -= need;
        ++wide[order[i]];
        if (need == 2) ++wide[order[i+1]];
    }
    for (edge[0] = i = 0; i < 7; ++i) edge[i+1] = edge[i]+wide[i];
}

/* Where the terminal's strokes begin and end, across and down, for the left
   or upper digit and the other: 1/256 px from the dial's centre. Strokes are
   thinner than their cells, so cell i is [2i]..[2i+1] and the part that needs
   its neighbour too goes on to [2i+2]. */
typedef struct { int x[2][14], y[2][14], one[2][14], slim; } Terminal; /* one: x for a 1; slim: see fit_case */

static void place_cells(int n, int size, int gap, int thin, const int edge[8], int out[2][14])
{
    /* In the middle; when that is not between two pixels, half a pixel before
       it, and the case with them. */
    int total = 2*size+gap-thin, start = -total*128-(n-total)%2*128, digit, i;
    for (digit = 0; digit < 2; ++digit) for (i = 0; i < 7; ++i) {
        int at = digit*(size+gap)*256+start;
        out[digit][2*i] = at+edge[i]*256;
        out[digit][2*i+1] = at+(edge[i+1]-thin)*256;
    }
}

/* A 1 is as wide as the others: a foot from edge to edge, and in the middle of
   it, which no cell is, the stem. Its flag goes out in two steps. */
static void place_one(const int x[14], int one[14])
{
    int stroke = x[3]-x[0], stem = x[0]+(x[13]-x[0]-stroke)/512*256, step = (stroke*2/3+255)/256*256, i;
    if (step*2 > stem-x[0]) step = (stem-x[0])/512*256;
    one[0] = x[0]; one[2] = stem-2*step; one[4] = stem-step;
    for (i = 0; i < 4; ++i) one[6+i] = stem+stroke*i/3;
    for (i = 1; i <= 4; ++i) one[9+i] = one[9]+(x[13]-one[9])*i/4;
    for (i = 1; i < 6; i += 2) one[i] = (one[i-1]+one[i+1])/2;
}

/* All of it on whole pixels, for a dial of n px. */
static Terminal whole_terminal(const DockSettings *s, int n)
{
    /* Spare columns widen the counters, spare rows the space between bars. */
    static const unsigned char columns[] = {2,4, 3, 1,5, 7}, rows[] = {1,5, 2,4, 7};
    Terminal t;
    int radius = even_radius(s,n), first = (n*8-radius+terminal_frame(radius)+15)/16;
    int room = n-2*first-2-n/48*2, cell = room*10/156, gap = cell > 1 ? cell*7/5 : 2, size = (room-gap)/2;
    int tall = size*4/5 > 7 ? size*4/5 : 7, narrow = (tall*85+50)/100 > 7 ? (tall*85+50)/100 : 7, edge[8], wide, thin, close, i;
    /* As a classic terminal's: a digit is about 0.8 as wide as tall. Strokes,
       two cells wide or one high, lose about a third. */
    cut_cells(narrow,columns,edge);
    wide = edge[1];
    thin = wide < 3 ? 1 : (wide+1)/3;
    /* 3 px of 36 between the digits, 5 of 68. A square case goes with half a
       digit between them: it loses what they do. */
    close = (n*79+500)/1000-thin;
    t.slim = gap*3/2; t.slim -= (n-t.slim+thin)%2; t.slim = t.slim > close ? (t.slim-close)*128 : 0;
    place_cells(n,edge[7],close,thin,edge,t.x);
    for (i = 0; i < 2; ++i) place_one(t.x[i],t.one[i]);
    /* Hours and minutes stand apart by what a square digit would have more, and
       1 px of 36. */
    cut_cells(tall,rows,edge);
    gap += (size-tall)/2; gap -= (n-gap+wide/3)%2;
    place_cells(n,edge[7],gap+(n+18)/36,wide/3,edge,t.y);
    return t;
}

/* Whole pixels at rest and at full zoom. Every edge moves evenly from the
   one to the other: snapped at each level, the digits would jump in a zoom. */
static Terminal place_terminal(const DockSettings *s, int n)
{
    int rest = dock_level_size(s,0), full = dock_level_size(s,s->levels-1), i;
    Terminal t = whole_terminal(s,rest), end;
    if (full == rest) return t;
    end = whole_terminal(s,full);
    t.slim += (end.slim-t.slim)*(n-rest)/(full-rest);
    for (i = 0; i < 28; ++i) {
        int *x = &t.x[i/14][i%14], *y = &t.y[i/14][i%14], *one = &t.one[i/14][i%14];
        *x += (end.x[i/14][i%14]-*x)*(n-rest)/(full-rest);
        *y += (end.y[i/14][i%14]-*y)*(n-rest)/(full-rest);
        *one += (end.one[i/14][i%14]-*one)*(n-rest)/(full-rest);
    }
    return t;
}

/* The case is slim/256 px narrower to each side than high, so that digits close
   together have no more room beside them, and has them in its middle. */
static void fit_case(Dial *d, const DockSettings *s)
{
    Terminal t = place_terminal(s,d->image->width);
    d->slim = t.slim/16;
    d->off_x = (t.x[0][0]+t.x[1][13])/32; d->off_y = (t.y[0][0]+t.y[1][13])/32;
}

/* How much of pixel i of n is between two places, 0..256. */
static int overlap(int n, int i, int from, int to)
{
    int start = i*256-n*128;
    from = from > start ? from : start; to = to < start+256 ? to : start+256;
    return to > from ? to-from : 0;
}

static void paint_digit(const Dial *d, const unsigned char *cells, const int xs[14], const int ys[14],
    const unsigned char *colour)
{
    int n = d->image->width, middle = n*128, x, y, i, j;
    for (y = (ys[0]+middle)/256; y*256 < ys[13]+middle; ++y) {
        int part[13] = {0}, from = 0;
        unsigned char *p = d->image->pixels+((size_t)y*n+(xs[0]+middle)/256)*4;
        for (j = 0; j < 13; ++j) {
            int high = overlap(n,y,ys[j],ys[j+1]), row = cells[j/2]&cells[(j+1)/2];
            if (high) for (i = 0; i < 13; ++i) if (row>>(6-i/2)&row>>(6-(i+1)/2)&1) part[i] += high;
        }
        for (x = (xs[0]+middle)/256; x*256 < xs[13]+middle; ++x, p += 4) {
            int sum = 0;
            while (from < 12 && xs[from+1] <= x*256-middle) ++from;
            for (i = from; i < 13 && xs[i] < x*256+256-middle; ++i) sum += overlap(n,x,xs[i],xs[i+1])*part[i];
            if (sum) dab(p,colour,(sum+128)/256,0);
        }
    }
}

static int lit(const unsigned char *cells, int x, int y)
{
    return x >= 0 && x < 7 && y >= 0 && y < 7 ? cells[y]>>(6-x)&1 : 0;
}

/* The centre of cell i's stroke; i runs from -2 to 8, outside too. */
static int cell_centre(const int at[14], int i)
{
    int in = dock_clamp(i,0,6), wide = at[2]-at[0];
    if (wide < 64) wide = (at[13]-at[0])/7; /* a small 1 */
    return (at[2*in]+at[2*in+1])/2+(i-in)*wide;
}

/* How much of column or row i is inside the frame, 0..256. */
static int in_frame(const Dial *d, int i, int across)
{
    int half = d->radius-(across ? d->slim : 0)-d->frame, middle = d->centre+(across ? d->off_x : d->off_y);
    return cover(half*16-abs(i*256+128-middle*16));
}

/* The light round a digit: the cells blurred by 1 2 1 both ways, with even
   slopes between their centres. One touch a pixel. */
static void paint_glow(const Dial *d, const unsigned char *cells, const int xs[14], const int ys[14],
    const unsigned char *colour)
{
    int n = d->image->width, middle = n*128, light[11][11], i, j, x, y;
    for (j = -2; j < 9; ++j) for (i = -2; i < 9; ++i) {
        int sum = 0;
        for (y = -1; y < 2; ++y) for (x = -1; x < 2; ++x) sum += lit(cells,i+x,j+y)<<(2-abs(x)-abs(y));
        light[j+2][i+2] = sum*8; /* at most half */
    }
    for (j = 0; j < 10; ++j) for (i = 0; i < 10; ++i) {
        int left = cell_centre(xs,i-2), wide = cell_centre(xs,i-1)-left;
        int top = cell_centre(ys,j-2), high = cell_centre(ys,j-1)-top;
        const int *up = &light[j][i], *down = &light[j+1][i];
        if (!(up[0]|up[1]|down[0]|down[1])) continue;
        /* Pixels whose centre is from this cell's to the next. */
        for (y = dock_clamp((top+middle+127)/256,0,n); y < n && y*256+128-middle < top+high; ++y) {
            int part = y*256+128-middle-top, inner = in_frame(d,y,0), from, to, step, now;
            unsigned char *p;
            if (part < 0 || !inner) continue;
            from = (up[0]+(down[0]-up[0])*part/high)*inner/256; to = (up[1]+(down[1]-up[1])*part/high)*inner/256;
            x = dock_clamp((left+middle+127)/256,0,n);
            /* The light at x and its change a pixel, 1/4096. */
            step = (to-from)*4096*256/wide;
            now = from*4096+(x*256+128-middle-left)*step/256;
            p = d->image->pixels+((size_t)y*n+x)*4;
            for (; x < n && x*256+128-middle < left+wide; ++x, p += 4, now += step)
                if (now >= 4096 && p[3] == 255) dab(p,colour,now/4096*in_frame(d,x,1)/256,0);
        }
    }
}

/* Faint lines, on whole pixels at full zoom; smaller dials have as many. */
static void paint_scanlines(const Dial *d, const DockSettings *s, int ring, int opacity)
{
    int n = d->image->width, full = dock_level_size(s,s->levels-1), step = full < 100 ? 3 : 4, x, y, k, end;
    for (y = 0; y < n && opacity; ++y) {
        int inner = in_frame(d,y,0), line = 0, near = (y*256-n*128)*full/n/(step*256);
        if (!inner) continue;
        for (k = near-2; k <= near+2; ++k) {
            int top = k*step*256+full%2*128;
            line += overlap(n,y,top*n/full,(top+256)*n/full);
        }
        line = line*inner/256*70/256*opacity/256;
        if (!line) continue;
        /* Only on pixels that have nothing of the frame, round corners too. */
        for (x = 0, k = y*16+8-d->centre; x < n && cover(inside_dial(d,x*16+8-d->centre,k,ring)) < 256; ++x) {}
        for (end = n; end > x && cover(inside_dial(d,end*16-8-d->centre,k,ring)) < 256; --end) {}
        for (; x < end; ++x) {
            unsigned char *p = d->image->pixels+((size_t)y*n+x)*4;
            if (p[3] == 255) dab(p,black,line*in_frame(d,x,1)/256,0);
        }
    }
}

static void paint_terminal(const Dial *d, const DockClockFace *face, const DockSettings *s, int hour, int minute)
{
    Terminal t = place_terminal(s,d->image->width);
    int digit[4], pass, i;
    digit[0] = hour/10; digit[1] = hour%10; digit[2] = minute/10; digit[3] = minute%10;
    /* All glow first: none falls on a digit. */
    for (pass = 0; pass < 2; ++pass) for (i = 0; i < 4; ++i)
        (pass ? paint_digit : paint_glow)(d,terminal_digit[digit[i]],digit[i] == 1 ? t.one[i%2] : t.x[i%2],t.y[i/2],i < 2 ? face->mark : face->hand);
    paint_scanlines(d,s,d->radius-d->radius*(256-face->ring)/256,detail(d,23));
}

static void lay(int colour[3], const unsigned char *over, int part)
{
    int c;
    for (c = 0; c < 3; ++c) colour[c] = mix(colour[c],over[c],part);
}

/* An engraved circle: -256..256, how much a point is on its shaded side, up
   left, or (below 0) on the lit one. */
static int groove(const Dial *d, int px, int py, int r)
{
    int wide = 8+d->radius/40;
    return cover(inside(px,py,r))-cover(inside(px-wide,py-wide,r));
}

/* Darker (part above 0) or lighter by part/256. */
static void shade(int colour[3], int part)
{
    int c;
    for (c = 0; c < 3; ++c) colour[c] = mix(colour[c],part > 0 ? 0 : 255,abs(part));
}

/* Four times the angle of a point, as a cosine: -256..256. twice: the sine
   of two times the angle, which is highest up left and down right. */
static int rays(int px, int py, int *twice)
{
    int c = *twice = 2*px*py/((px*px+py*py)/256+1);
    return 2*c*c/256-256;
}

/* The moon's darker patches, 0 to f, over the square round its disc. */
enum { PATCHES = 24 };
static const char patches[PATCHES][PATCHES+1] = {
    "000000000000000000000000",
    "000000000000000000000000",
    "000000000000000000000000",
    "000001321000001100000000",
    "000004cc6046118710000000",
    "000213bfb39d822300000000",
    "0029a7afebefe81001300000",
    "0005effffffffb1003910000",
    "0003dfffffdcc71004b51000",
    "00017dfffd52210019db3000",
    "000017dffc34003423331000",
    "0000016ced5946ceb8300000",
    "0000001479378dfffec41000",
    "0000026a51122bfffffc3000",
    "000029ee71011afffffc3000",
    "0006bddfc2029efffd941000",
    "00059bce8104ddbba5100000",
    "000019e82001542110000000",
    "000006920000000000000000",
    "000001200000000000000000",
    "000000000000000000000000",
    "000000000000000000000000",
    "000000000000000000000000",
    "000000000000000000000000"
};

static int patch_at(int column, int row)
{
    int c = patches[row][column];
    return c <= '9' ? c-'0' : c-'a'+10;
}

/* How much of a patch there is, 0..256, between the points of the table. u, v:
   1/256 of the radius from the middle. */
static int patch(int u, int v)
{
    int x = dock_clamp((u+256)*(PATCHES-1),0,512*(PATCHES-1)-1), y = dock_clamp((v+256)*(PATCHES-1),0,512*(PATCHES-1)-1);
    int column = x/512, row = y/512;
    x = x%512/2; y = y%512/2;
    return ((patch_at(column,row)*(256-x)+patch_at(column+1,row)*x)*(256-y)
        +(patch_at(column,row+1)*(256-x)+patch_at(column+1,row+1)*x)*y)/(15*256);
}

/* The full moon of a fairy tale at a point from its middle: warm, in shade
   towards the lower right, with soft patches; its few craters come with the
   size. */
static void moon_colour(int x, int y, int size, int fine, int colour[3])
{
    static const unsigned char light[3] = {255,234,170}, dark[3] = {172,108,68}, tan[3] = {176,124,76};
    static const unsigned char lip[3] = {255,248,214}, hollow[3] = {138,92,60}, floor[3] = {226,188,132};
    /* Across, down, radius in 1/100 of the moon's. */
    static const signed char crater[4][3] = {{-2,56,13},{52,44,8},{40,-52,7},{-66,-4,7}};
    int u = x*256/size, v = y*256/size, away = u*u+v*v, facing, i;
    facing = (189*(away < 65536 ? square_root(65536-away) : 0)-115*u-128*v)/256;
    facing = 64+dock_clamp(facing,0,256)*192/256;
    for (i = 0; i < 3; ++i) colour[i] = mix(dark[i],light[i],facing);
    lay(colour,tan,patch(u,v)*205/256);
    for (i = 0; i < 4 && fine; ++i) {
        int r = size*crater[i][2]/100, cx = x-size*crater[i][0]/100, cy = y-size*crater[i][1]/100, in;
        if (abs(cx) > r*5/4+16 || abs(cy) > r*5/4+16) continue;
        /* The far lip catches the light, the near wall is in shade. */
        in = cover(inside(cx,cy,r));
        lay(colour,lip,cover(inside(cx-r*12/100,cy-r*12/100,r*112/100))*fine/256);
        lay(colour,hollow,in*fine/256);
        lay(colour,floor,in*cover(inside(cx-r*30/100,cy-r*30/100,r))/256*fine/256);
    }
}

/* What is on a plate, at a point of it. Texture comes with the size, from
   nothing: a small dial is plain. */
static void picture_colour(const Dial *d, int picture, int px, int py, int colour[3])
{
    static const unsigned char steel[3] = {150,160,180}, cream[3] = {238,214,160}, gold[3] = {176,130,48}, glow[3] = {0,32,4}, glass[3] = {0,80,10};
    int r = d->radius, fine = detail(d,21), i;
    if (picture == DOCK_CLOCK_SUNRAY) {
        /* Brushed, very faintly; with the size, a darker ring for the hours. */
        int sheen, ray = rays(px,py,&sheen);
        shade(colour,-sheen*12/256-ray*fine/256*4/256);
        lay(colour,steel,(256-cover(inside(px,py,r*61/100)))*fine/256*80/256);
        shade(colour,groove(d,px,py,r*61/100)*fine/256*151/256);
    } else if (picture == DOCK_CLOCK_ENAMEL) {
        /* A warmer middle in a gold line. */
        int middle = inside(px,py,r*38/100), line = 256-abs(cover(middle)-cover(middle-r*16/50-160));
        lay(colour,cream,cover(middle)*fine/256*110/256);
        lay(colour,gold,(256-line)*fine/256*180/256);
    } else if (picture == DOCK_CLOCK_GLASS) {
        /* A tube glows in the middle; its glass reflects the light. */
        lay(colour,glow,soft_cover(inside(px,py,r*70/100),r*8));
        i = 256-(py+d->centre)*371/(d->centre*2);
        if (i > 0) lay(colour,glass,(256-cover(inside(px-d->shine_x,py-d->shine_y,d->shine_radius)))*i/256*150/256);
    } else if (picture == DOCK_CLOCK_NIGHT) {
        /* A full moon with its glow over two ranges of mountains. */
        static const unsigned char dusk[3] = {38,52,112}, haze[3] = {96,86,150};
        static const unsigned char halo[3] = {190,205,255};
        static const unsigned char range[2][3] = {{40,40,88},{16,18,48}};
        /* Peaks and valleys, across and down, in 1/100 of the radius. */
        static const signed char ridge[2][5][2] = {
            {{-101,48},{-56,20},{-20,44},{24,12},{101,56}}, {{-101,68},{-40,40},{4,66},{52,44},{101,72}}};
        int down = dock_clamp((py+r)*128/r,0,256), mx = px-r*36/100, my = py+r*34/100, size = r*26/100, disc, moon[3];
        for (i = 0; i < 3; ++i) colour[i] = down < 154 ? mix(10+(i > 0)*4+(i > 1)*30,dusk[i],down*256/154) : mix(dusk[i],haze[i],(down-154)*256/102);
        lay(colour,halo,soft_cover(inside(mx,my,size*12/10),size*10)*150/256);
        disc = cover(inside(mx,my,size));
        if (disc) {
            moon_colour(mx,my,size,fine,moon);
            for (i = 0; i < 3; ++i) colour[i] = mix(colour[i],moon[i],disc);
        }
        for (i = 0; i < 2; ++i) {
            int k = 0, left, wide, rise, top, part;
            while (k < 3 && px*100 >= ridge[i][k+1][0]*r) ++k;
            left = ridge[i][k][0]; wide = ridge[i][k+1][0]-left; rise = ridge[i][k+1][1]-ridge[i][k][1];
            top = r*ridge[i][k][1]/100+(px-r*left/100)*rise/wide;
            part = cover((py-top)*14);
            if (!part) continue;
            lay(colour,range[i],part);
            /* Moonlight on the ridges, most on the slopes that face it. */
            shade(colour,-cover((top+r/24-py)*14)*part/256*fine/256*((rise < 0) == (left > 20) ? 80 : 36)/256);
        }
    } else if (picture == DOCK_CLOCK_BLOCKS) {
        int right = cover(px*16), low = cover(py*16);
        for (i = 0; i < 3; ++i)
            colour[i] = mix(mix(block[0][i],block[1][i],right),mix(block[3][i],block[2][i],right),low);
    }
}

/* Ordered dither for RGB565, which truncates: 0..7, half of it for green. */
static const unsigned char dither[4][4] = {{0,4,1,5},{6,2,7,3},{1,5,0,4},{7,3,6,2}};

/* A thin gold frame, lit from above: bright along its top edge, dark along
   the bottom one. */
static void frame_colour(const Dial *d, const DockClockFace *face, int px, int py, int colour[3])
{
    static const unsigned char lit[3] = {255,248,214}, dark[3] = {62,40,14};
    int r = d->radius, edge = r*36/1000+1, fall = dock_clamp((py+r)*128/r,0,256), c;
    for (c = 0; c < 3; ++c) colour[c] = mix(face->rim[0][c],face->rim[1][c],fall);
    lay(colour,lit,256-cover(inside_dial(d,px,py-edge,0)));
    lay(colour,dark,256-cover(inside_dial(d,px,py+edge,0)));
}

/* The colour of the lit ring or the recessed plate at a point of the dial.
   row: shine_row there. */
static void ring_and_plate(const Dial *d, const DockClockFace *face, int px, int py, int row, int colour[3])
{
    int n = d->image->width, r = d->radius, ring = r-r*(256-face->ring)/256;
    int bevel = r-r*(256-(face->ring*141+128)/256)/256;
    int inner_x = n*16*12/1000, inner_y = n*16*35/1000, inner_soft = n*256*4/100;
    int light = has_blocks(face) ? 36 : 14;
    int on_plate = cover(inside_dial(d,px,py,ring)), c;
    /* 0..256 down the gradients; 217/256 of it over the image. */
    int bend = dock_clamp(128+(px+py)*181/256*217/(16*n),0,256);
    int fall = dock_clamp(128+(px*88+py*241)/256*217/(16*n),0,256);
    int turned = cover(inside_dial(d,px,py,bevel)), white = shine_at(d,row,px,py);
    int recess = soft_cover(inside_dial(d,px,py,ring),inner_soft)-
        soft_cover(inside_dial(d,px-inner_x,py-inner_y,ring),inner_soft);
    int ground[3];
    recess = recess > 0 ? recess*140/255 : 0;
    for (c = 0; c < 3; ++c) ground[c] = mix(face->plate[0][c],face->plate[1][c],fall);
    picture_colour(d,face->picture,px,py,ground);
    if (face->picture >= DOCK_CLOCK_NIGHT) {
        /* Domed: lighter towards the light, darker away from it. */
        for (c = 0; c < 3; ++c) ground[c] = mix(mix(ground[c],255,(256-bend)*light/256),0,bend*36/256);
    }
    for (c = 0; c < 3; ++c) {
        int from = face->rim[0][c], to = face->rim[1][c];
        ground[c] = mix(mix(ground[c],0,recess),255,white);
        colour[c] = mix(mix(from,to,bend),mix(to,from,bend),turned);
    }
    if (face->picture == DOCK_CLOCK_NIGHT && on_plate < 256) frame_colour(d,face,px,py,colour);
    for (c = 0; c < 3; ++c) colour[c] = mix(colour[c],ground[c],on_plate);
}

/* The ball: a checker of eighths of a half-turn, its axis tilted 17 degrees
   and the pole tipped 14 towards the viewer. Vectors are Q12, z to the
   viewer: the axis, and the planes through it that hold the meridians. */
static const short ball_axis[3] = {1162,3801,-991};
static const short ball_parallel[7] = {-3784,-2896,-1567,0,1567,2896,3784};
static const short ball_meridian[8][3] = {
    {3900,-995,758}, {3781,-1362,-792}, {3085,-1523,-2222}, {1920,-1451,-3314},
    {463,-1159,-3901}, {-1065,-690,-3895}, {-2431,-116,-3295}, {-3426,476,-2194}
};

/* Which side of an edge close to a point (x, y, z) of the ball it is on,
   -256..256 with the pixel's antialiasing: distance is to the edge's plane,
   normal is that plane's. On the screen the edge is distance*z/|G| away. */
static int ball_side(int distance, const short *normal, int x, int y, int z, int r)
{
    int gx = abs(normal[0]*z-normal[2]*x)/4096, gy = abs(normal[1]*z-normal[2]*y)/4096;
    int more = gx > gy ? gx : gy, less = gx > gy ? gy : gx;
    int length = more-more/8+less/2; /* within 3% */
    return dock_clamp(distance*z/256*r/((length > more ? length : more)+1)*2,-256,256);
}

/* The ball's colour at a point of the dial, lit from the top left. */
static void ball_colour(const Dial *d, const DockClockFace *face, int px, int py, int row, int colour[3])
{
    static const unsigned char sky[3] = {90,120,200}, night[3] = {10,8,30};
    int r = d->radius, white = shine_at(d,row,px,py), dim;
    int x = px*4096/r, y = py*4096/r, z = 4096*4096-x*x-y*y, i, c;
    int checker = 256, height, clear, light, glint, rim, rim2;
    z = z > 64*64 ? square_root(z) : 64;
    /* An edge at least this far off is half a pixel away: |G| is at most 1. */
    clear = (1<<27)/(r*z)+1;
    height = (ball_axis[0]*x+ball_axis[1]*y+ball_axis[2]*z)/4096;
    for (i = 0; i < 15; ++i) {
        const short *m = i < 7 ? ball_axis : ball_meridian[i-7];
        int distance = i < 7 ? height-ball_parallel[i] : (m[0]*x+m[1]*y+m[2]*z)/4096;
        if (distance <= -clear) checker = -checker;
        else if (distance < clear) checker = checker*ball_side(distance,m,x,y,z,r)/256;
    }
    light = (-1960*x-2286*y+2776*z)/4096;
    light = light > 0 ? light : 0;
    /* A small ball is a little calmer, but its red stays red, not pink. */
    checker = checker*(222+detail(d,20)*34/256)/256;
    /* A little down behind the hands, more away from the light. */
    dim = 112-light*78/4096;
    light = 1720+light*169/256;
    /* The highlight, a cosine to the power of 38 (32+4+2), Q15. */
    glint = (-1070*x-1248*y+3752*z)/512;
    if (glint > 26000) {
        int p2, p4;
        glint = glint > 32767 ? 32767 : glint;
        p2 = glint*glint/32768; p4 = p2*p2/32768;
        glint = p4*p4/32768; glint = glint*glint/32768; glint = glint*glint/32768;
        glint = glint*p4/32768*p2/32768;
        glint = glint*detail(d,20)/256;
    } else glint = 0;
    rim = 4096-z; rim2 = rim*rim/4096; rim = rim2*rim/4096*115/256; /* a faint blue edge */
    for (c = 0; c < 3; ++c) {
        int base = mix(face->plate[0][c],face->plate[1][c],(256+checker)/2);
        base = base*light/4096*(4096-rim*154/256)/4096;
        base += glint*230/32768+sky[c]*rim/8192;
        colour[c] = mix(mix(base > 255 ? 255 : base,night[c],dim),255,white);
    }
}

/* Stars round the moon, once there is room. */
static void paint_stars(const Dial *d)
{
    static const signed char star[][3] = { /* across, down, 1/100 of the radius; opacity */
        {-72,-66,60},{-44,-58,80},{-70,-14,64},{-22,-46,72},{8,-74,64},{-8,-30,54},{68,-72,76},{76,-22,56},
        {-28,-8,60}};
    static const unsigned char white[3] = {236,240,255};
    const Stroke dot = {0,0,3,130};
    int r = d->radius, few = detail(d,23), i;
    for (i = 0; few && i < (int)(sizeof(star)/sizeof(*star)); ++i)
        paint(d,&dot,0,r*star[i][0]/100,r*star[i][1]/100,white,few*star[i][2]/120,128);
}

/* Light in the dark: a colour's halo round a stroke, soft in 1/1000 of the
   image. Its own edges are painted over it, crisp. */
static void bloom(const Dial *d, const Stroke *s, int angle, const unsigned char *colour, int wide, int opacity)
{
    Stroke halo = *s;
    int soft = d->image->width*256*wide/1000;
    halo.half = 0; halo.least = (short)soft;
    paint(d,&halo,angle,0,0,colour,opacity,soft);
}

/* A numeral as in paint_numeral, all its lines equally thick, with its halo:
   both from one distance, to its nearest line. */
static void paint_lit_numeral(const Dial *d, const Segment *s, int count, int x, int y,
    const unsigned char *colour, int opacity)
{
    /* In 1/32 px, as the segments. */
    int n = d->image->width, soft = n*32*42/1000, half = s->half, far = half+soft, wide = 0, tall = 0;
    int left, right, top, bottom, i, col, line;
    x += d->centre; y += d->centre;
    for (i = 0; i < count; ++i) {
        int a = abs(s[i].x), b = abs(s[i].x+s[i].dx);
        if ((a > b ? a : b) > wide) wide = a > b ? a : b;
        a = abs(s[i].y); b = abs(s[i].y+s[i].dy);
        if ((a > b ? a : b) > tall) tall = a > b ? a : b;
    }
    wide = (wide+far)/2; tall = (tall+far)/2;
    left = dock_clamp((x-wide)/16,0,n-1); right = dock_clamp((x+wide)/16,0,n-1);
    top = dock_clamp((y-tall)/16,0,n-1); bottom = dock_clamp((y+tall)/16,0,n-1);
    for (line = top; line <= bottom; ++line) {
        int py = (line*16+8-y)*2;
        unsigned char *p = d->image->pixels+((size_t)line*n+left)*4;
        for (col = left; col <= right; ++col, p += 4) {
            int px = (col*16+8-x)*2, nearest = far*far, part, halo;
            if (p[3] != 255) continue;
            for (i = 0; i < count; ++i) {
                int ax = px-s[i].x, ay = py-s[i].y, along = ax*s[i].dx+ay*s[i].dy, away;
                if (along >= s[i].length2) { ax -= s[i].dx; ay -= s[i].dy; }
                else if (along > 0) {
                    along /= s[i].length2/256+1;
                    ax -= s[i].dx*along/256; ay -= s[i].dy*along/256;
                }
                away = ax*ax+ay*ay;
                if (away < nearest) nearest = away;
            }
            if (nearest >= far*far) continue;
            nearest = square_root(nearest);
            part = dock_clamp((half-nearest)*8+128,0,256);
            /* Squared: light falls off fast, and has no edge. */
            halo = (far-nearest)*256/far;
            if (part < 256) dab(p,colour,halo*halo/256*160/256*opacity/256,0);
            if (part) dab(p,colour,part*opacity/256,0);
        }
    }
}

/* A glowing needle, narrower all the way from its round butt to a tip that
   keeps a pixel to be seen by; hot inside. */
static void paint_needle(const Dial *d, const Stroke *s, int angle, const unsigned char *colour, const unsigned char *hot)
{
    int half = s->half*d->radius/16, narrow;
    Stroke core = *s;
    if (half < s->least) half = s->least;
    narrow = half*60/100 < half-130 ? half*60/100 : half-130;
    paint_blade(d,s,angle,0,0,colour,NULL,narrow,0,256,128);
    core.half = 0; core.least = (short)(half*45/100); core.from = 0; core.to = (short)(s->to*92/100);
    paint_blade(d,&core,angle,0,0,hot,NULL,core.least*50/100,0,256,half*55/100 > 128 ? half*55/100 : 128);
}

/* How brightly the hours are lit, 0..256, by their half-degrees from the hour
   hand: the nearest fully, its neighbours by 45 %, the next by 12 %. */
static int hour_light(int away)
{
    return away <= 20 ? 256 : away <= 60 ? 256-(away-20)*141/40 : 115-(away-60)*84/60 > 8 ? 115-(away-60)*84/60 : 8;
}

/* How large they are, by the same steps: 100, 84 and 63 %. */
static int hour_size(int away)
{
    return away <= 20 ? 256 : away <= 60 ? 256-(away-20)*41/40 : away < 120 ? 215-(away-60)*54/60 : 161;
}

/* An hour's tick: a smaller one is shorter and thinner, and ends on the same
   circle. */
static Stroke hour_tick(const Dial *d, int size)
{
    Stroke tick = {0,0,0,0};
    int half = 6*d->radius/16;
    if (half < 190) half = 190;
    tick.least = (short)(half*size/256);
    tick.to = (short)(236+(half-tick.least)*16/d->radius); /* its round end reaches as far */
    tick.from = (short)(tick.to-(13*size+128)/256);
    return tick;
}

/* How far out a numeral's centre is, 1/16 px: 0.66, 0.70 and 0.74 of the
   radius by its size, but clear of the hour hand's tip and of its tick. */
static int numeral_away(const Dial *d, const Segment *s, int count, int angle, int size)
{
    int sine = dock_clock_sin(angle), cosine = dock_clock_sin(angle+180), in = 0, out = 0, r = d->radius, low, high, i;
    for (i = 0; i < count; ++i) {
        int from = (s[i].x*sine-s[i].y*cosine)/16384, to = from+(s[i].dx*sine-s[i].dy*cosine)/16384;
        if (from < in) in = from;
        if (to < in) in = to;
        if (from > out) out = from;
        if (to > out) out = to;
    }
    /* The needle's tip and the tick's inner end, each with its half-width. */
    low = r/2+12-(in-s->half)/2; high = r*223/256-14-(out+s->half)/2;
    i = r*(660+(size >= 215 ? (256-size)*40/41 : 40+(215-size)*40/54))/1000;
    return low > high ? (low+high)/2 : dock_clamp(i,low,high);
}

/* An instrument at night: only what the hands point at is lit. The hours
   nearest the hour hand and the minutes round the minute hand fade outwards;
   the hours shrink too, and the smaller ones are nearer the edge.
   All of it moves with the time, so it is drawn with the hands. */
static void paint_panel(const Dial *d, const DockClockFace *face, int hour, int minute)
{
    static const char *const text[12] = {"12","1","2","3","4","5","6","7","8","9","10","11"};
    static const Stroke needle[2] = {{-22,128,16,280}, {-22,205,12,230}}, edge = {0,128,15,300};
    static const Stroke dot = {230,230,5,170}, five = {216,236,4,160}, one = {225,238,2,100};
    static const Stroke ring = {0,0,48,400}, hole = {0,0,41,300};
    static const unsigned char warm[3] = {176,84,44}, dark[3] = {12,5,4};
    int angle[2], cap = dock_clamp(150+d->radius*18/100,160,1024), numerals = detail(d,19), ones = detail(d,20);
    int soft = d->image->width*256*13/1000, hour_lit[12], hour_large[12], tick[12], pass, i;
    /* Small dials have less room between the hour hand and the ticks. */
    if (cap > d->radius*47/100) cap = d->radius*47/100;
    angle[0] = (hour%12)*60+minute; angle[1] = minute*12;
    for (i = 0; i < 12; ++i) {
        /* Half-degrees from the hour hand: five are within 75 degrees. */
        int turn = (i*60-angle[0]+1080)%720-360, minutes = abs((i*5-minute+90)%60-30);
        hour_lit[i] = turn > -150 && turn <= 150 ? hour_light(abs(turn)) : 0;
        hour_large[i] = hour_size(abs(turn));
        /* The two scales share this tick: the brighter one has it. */
        tick[i] = minutes < 8 && 256-minutes*22 > hour_lit[i] ? 0 : hour_lit[i];
    }
    for (i = 0; i < 2; ++i) {
        bloom(d,&needle[i],angle[i],face->hand,50,90);
        bloom(d,&needle[i],angle[i],face->hand,22,130);
    }
    /* All halos first: none dulls an edge. */
    for (pass = 0; pass < 2; ++pass) {
        for (i = 0; i < 12; ++i) {
            Stroke mark;
            if (!tick[i]) continue;
            mark = hour_tick(d,hour_large[i]);
            if (pass) paint(d,&mark,i*60,0,0,face->mark,tick[i],128);
            else bloom(d,&mark,i*60,face->mark,36,tick[i]*105/256);
        }
        for (i = -7; i <= 7; ++i) {
            int at = minute+i+60, fades = 256-abs(i)*22;
            if (at%5) {
                if (pass && ones) paint(d,&one,at*12,0,0,face->hand,fades*ones/256,128);
            } else if (!tick[at%60/5]) {
                /* Shorter beside a numeral. */
                Stroke mark = five;
                mark.from += (short)(9*dock_clamp(170-abs((at*12-angle[0]+1080)%720-360),0,20)/20);
                if (pass) paint(d,&mark,at*12,0,0,face->hand,fades,128);
                else bloom(d,&mark,at*12,face->hand,36,fades*115/256);
            }
        }
        for (i = 0; i < 12 && !pass && numerals; ++i) {
            Segment segments[SEGMENT_MAX];
            int away, count;
            if (!hour_lit[i]) continue;
            count = numeral_segments(segments,text[i],cap*hour_large[i]/256,76);
            away = numeral_away(d,segments,count,i*60,hour_large[i]);
            paint_lit_numeral(d,segments,count,away*dock_clock_sin(i*60)/16384,-away*dock_clock_sin(i*60+180)/16384,
                face->mark,hour_lit[i]*numerals/256);
        }
    }
    /* A dot between two hours, unless the minutes are there. */
    for (i = 0; i < 12 && ones; ++i) {
        int away = abs((i*60+30-angle[0]+1080)%720-360);
        if (away < 150 && abs((i*10+5-minute*2+180)%120-60) >= 18)
            paint(d,&dot,i*60+30,0,0,face->mark,hour_light(away)*ones/256,128);
    }
    /* The hub: a dark hole in a ring that the needles light. */
    if (soft < 128) soft = 128;
    paint(d,&ring,0,0,0,warm,numerals*170/256,soft);
    paint(d,&hole,0,0,0,dark,numerals*230/256,soft);
    paint_needle(d,&needle[0],angle[0],face->hand,face->inlay);
    /* A thin dark edge parts the minute hand from an hour hand below it. */
    if (abs((angle[1]-angle[0]+1080)%720-360) < 50)
        paint_blade(d,&edge,angle[1],0,0,rim_dark,NULL,edge.least*60/100,0,150,128);
    paint_needle(d,&needle[1],angle[1],face->hand,face->inlay);
}

void dock_clock_dial(const DockClockFace *face, DockImage *image, const DockSettings *s)
{
    Dial d = make_dial(face,image,s);
    int n = image->width, r = d.radius;
    int drop_x = n*16*12/1000, drop_y = n*16*4/100, drop_soft = n*256*56/1000;
    int x, y, c;
    unsigned char *p = image->pixels;
    for (y = 0; y < n; ++y) {
        int py = y*16+8-d.centre, row = shine_row(&d,py);
        for (x = 0; x < n; ++x, p += 4) {
            int px = x*16+8-d.centre;
            int disc = cover(inside_dial(&d,px,py,0)), drop = 0, colour[3] = {0,0,0}, alpha;
            if (disc < 256) {
                /* The nearest side of the image: the shadow ends there. */
                int side = d.centre-(abs(px) > abs(py) ? abs(px) : abs(py)), room = d.centre-r;
                drop = (d.shape ? 110 : 135)*soft_cover(inside_dial(&d,px-drop_x,py-drop_y,0),drop_soft)/256;
                if (side < room) {
                    drop = drop*side/room;
                    /* A disc leaves less room: faster, or a cut would show. */
                    if (!d.shape) drop = drop*side/room;
                }
            }
            if (disc) {
                if (face->picture == DOCK_CLOCK_BALL) ball_colour(&d,face,px,py,row,colour);
                else ring_and_plate(&d,face,px,py,row,colour);
                for (c = 0; c < 3; ++c) {
                    if (disc == 256) colour[c] += dither[y&3][x&3]/(c == 1 ? 2 : 1);
                    if (colour[c] > 255) colour[c] = 255;
                }
            }
            alpha = disc*255+(256-disc)*drop;
            for (c = 0; c < 3; ++c) p[c] = alpha ? (unsigned char)(colour[c]*disc*255/alpha) : 0;
            /* Only the disc is opaque, however dark the shadow at its edge. */
            alpha = (alpha+128)/256;
            p[3] = (unsigned char)(disc < 256 && alpha > 254 ? 254 : alpha);
            if (!p[3]) p[0] = p[1] = p[2] = 0;
        }
    }
    if (face->picture == DOCK_CLOCK_NIGHT) paint_stars(&d);
    if (face->marks < DOCK_CLOCK_NONE) paint_marks(&d,face);
}

void dock_clock_hands(const DockClockFace *face, DockImage *image, const DockSettings *s, int hour, int minute)
{
    Stroke hand[2] = {{-8,0,22,340}, {-8,0,16,260}}, rim[2];
    Dial d = make_dial(face,image,s);
    unsigned char lit[3], shaded[3];
    int angle[2], narrow[2], n = d.image->width, plate, contrast, light, blades, calm, i, c;
    if (face->marks == DOCK_CLOCK_TERMINAL) {
        paint_terminal(&d,face,s,hour,minute);
        return;
    }
    if (face->marks == DOCK_CLOCK_PANEL) {
        paint_panel(&d,face,hour,minute);
        return;
    }
    if (face->picture == DOCK_CLOCK_ENAMEL) {
        paint_watch_hands(&d,face,hour,minute);
        return;
    }
    /* Checks, blocks and mountains are busy enough. */
    if (face->picture != DOCK_CLOCK_SUNRAY) {
        hand[0].half = 16; hand[0].least = has_blades(face) ? 280 : 256; hand[1].half = 12; hand[1].least = has_blades(face) ? 220 : 200;
    }
    /* The minute hand's rim ends at the plate's edge. */
    plate = 256-face->ring;
    hand[1].to = has_blocks(face) ? 189 : (short)(plate-HAND_RIM-hand[1].half); /* 189: inside the ticks */
    /* On the ball, which has no plate, it would seem too long. */
    if (face->picture == DOCK_CLOCK_BALL) hand[1].to = (short)(hand[1].to*91/100);
    /* From tip to tip 0.62 of it: no doubt which is which. */
    hand[0].to = (short)((hand[1].to+hand[1].half)*62/100-hand[0].half);
    angle[0] = (hour%12)*60+minute; angle[1] = minute*12;
    light = is_light(face->hand,512); blades = has_blades(face);
    /* A small blade has weaker facets and a blunter tip: it has to stay one
       hand. A flat hand has no facets but, large, a line that makes it round. */
    contrast = 100+detail(&d,17)*156/256;
    /* On blocks, small dark blades drown in their light edge: at rest it is
       weaker and the lit side darker, which goes away as they grow. */
    calm = has_blocks(face) ? 256-detail(&d,17) : 0;
    for (c = 0; c < 3; ++c) {
        lit[c] = (unsigned char)mix(face->hand[c],255,blades ? (light ? 110 : 44)*contrast/256*(256-calm)/256 : 90);
        shaded[c] = (unsigned char)mix(face->hand[c],0,blades ? 120*contrast/256 : 70);
    }
    for (i = 0; i < 2; ++i) {
        int half = hand[i].half*d.radius/16;
        rim[i] = rim_of(&hand[i]);
        narrow[i] = (half > hand[i].least ? half : hand[i].least)*(blades ? 20+detail(&d,17)*35/256 : 0)/100;
    }
    /* One rim round both. */
    for (i = 0; i < 2; ++i)
        paint_blade(&d,&rim[i],angle[i],n*16*36*6/10000,n*16*36/1000,black,NULL,narrow[i],KNEE,150*256/255,shadow_soft(&d));
    for (i = 0; i < 2; ++i) paint_blade(&d,&rim[i],angle[i],0,0,rim_colour(face),NULL,narrow[i],KNEE,256-calm*72/256,128);
    for (i = 0; i < 2 && blades; ++i) {
        /* The light comes from up left: which side of the ridge faces it? */
        int right = dock_clock_sin(angle[i])+dock_clock_sin(angle[i]+180) < 0;
        Stroke ridge = {0,0,1,70};
        paint_blade(&d,&hand[i],angle[i],0,0,right ? shaded : lit,right ? lit : shaded,narrow[i],KNEE,256,128);
        ridge.to = hand[i].to;
        if (detail(&d,26)) paint(&d,&ridge,angle[i],0,0,white,detail(&d,26)*(light ? 200 : 60)/256,128);
    }
    for (i = 0; i < 2 && !blades; ++i) paint(&d,&hand[i],angle[i],0,0,face->hand,256,128);
    for (i = 0; i < 2 && !blades && detail(&d,31); ++i) {
        Stroke line = {0,0,4,128};
        int side = hand[i].half*d.radius/256/2, sign = light ? 1 : -1;
        line.to = hand[i].to;
        paint(&d,&line,angle[i],sign*side*dock_clock_sin(angle[i]+180)/16384,sign*side*dock_clock_sin(angle[i])/16384,
            light ? shaded : lit,detail(&d,31),128);
    }
}

void dock_clock_second(const DockClockFace *face, DockImage *image, const DockSettings *s, int second)
{
    static const Stroke cap = {0,0,25,390}, eye = {0,0,12,200};
    const unsigned char *edge;
    Dial d = make_dial(face,image,s);
    if (face->marks == DOCK_CLOCK_TERMINAL) return;
    if (face->marks == DOCK_CLOCK_PANEL) {
        /* The thinnest needle, a deeper green than the numerals, which its core has: a single,
           weaker halo, and no cap. */
        static const Stroke needle = {-22,218,7,180};
        if (second < 0) return;
        bloom(&d,&needle,second*12,face->second,28,100);
        paint_needle(&d,&needle,second*12,face->second,face->mark);
        return;
    }
    if (face->picture == DOCK_CLOCK_ENAMEL) {
        paint_watch_second(&d,face,second);
        return;
    }
    /* A light second hand has a dark rim even beside dark hands. */
    edge = is_light(face->second,768) ? rim_dark : rim_colour(face);
    if (second >= 0) {
        Stroke hand = {0,0,6,190}, rim;
        hand.to = (short)(has_blocks(face) ? 189 : 256-face->ring-HAND_RIM-hand.half);
        rim = rim_of(&hand);
        shadow(&d,&rim,second*12,42,120);
        paint(&d,&rim,second*12,0,0,edge,256,128);
        paint(&d,&hand,second*12,0,0,face->second,256,128);
    }
    /* Over blades a raised cap: its shadow, a lit edge up left and a shaded one. */
    if (has_blades(face)) shadow(&d,&cap,0,22,150*detail(&d,17)/256);
    paint(&d,&cap,0,0,0,face->second,256,128);
    if (has_blades(face) && detail(&d,21)) {
        Stroke top = cap;
        int move = d.radius/90+3, c;
        unsigned char lit[3], shaded[3];
        for (c = 0; c < 3; ++c) {
            lit[c] = (unsigned char)mix(face->second[c],255,150); shaded[c] = (unsigned char)mix(face->second[c],0,120);
        }
        paint(&d,&cap,0,0,0,shaded,detail(&d,21),128);
        top.half -= 3; top.least -= 50;
        paint(&d,&top,0,-move,-move,lit,detail(&d,21),128);
        top.half -= 2; top.least -= 30;
        paint(&d,&top,0,0,0,face->second,detail(&d,21),128);
    }
    paint(&d,&eye,0,0,0,has_blocks(face) ? face->mark : edge,detail(&d,16),128);
}

/* Key, name, ring's two colours, plate's two, marks, hands, second hand;
   ring width, marks, reflection; shape, picture, inlay. */
const DockClockFace dock_clock_faces[] = {
    {"chrome","Chrome",{{255,255,255},{80,85,95}},{{255,255,252},{196,200,208}},
        {30,32,38},{30,32,38},{215,45,40},42,DOCK_CLOCK_LINES,80,
        DOCK_CLOCK_ROUND,DOCK_CLOCK_SUNRAY,{84,92,108}},
    {"pocket","Pocket Watch",{{255,232,160},{125,88,30}},{{255,252,240},{232,222,196}},
        {112,68,8},{28,44,100},{175,40,40},42,DOCK_CLOCK_ROMAN,50,
        DOCK_CLOCK_ROUND,DOCK_CLOCK_ENAMEL,{255,232,160}},
    {"sport","Night Panel",{{46,48,52},{20,21,23}},{{7,8,8},{3,4,4}},
        {54,228,88},{255,106,0},{30,200,72},9,DOCK_CLOCK_PANEL,0,
        DOCK_CLOCK_ROUND,DOCK_CLOCK_PLAIN,{255,208,64}},
    {"boing","Boing",{{0,0,0},{0,0,0}},{{232,6,16},{248,246,242}},
        {0,0,0},{214,218,226},{222,186,48},0,DOCK_CLOCK_NONE,84,
        DOCK_CLOCK_ROUND,DOCK_CLOCK_BALL,{255,240,190}},
    {"terminal","Terminal",{{0,196,18},{0,44,4}},{{0,16,2},{0,16,2}},
        {0,210,20},{0,132,12},{0,0,0},20,DOCK_CLOCK_TERMINAL,0,
        DOCK_CLOCK_SQUARE,DOCK_CLOCK_GLASS,{0,0,0}},
    {"midnight","Midnight",{{250,222,150},{98,70,34}},{{10,14,44},{96,86,150}},
        {255,224,150},{255,236,190},{255,190,80},22,DOCK_CLOCK_LINES,40,
        DOCK_CLOCK_TILE,DOCK_CLOCK_NIGHT,{255,250,225}},
    {"blocks-sunset","Blocks Pop",{{255,255,255},{186,188,206}},{{0,0,0},{0,0,0}},
        {255,255,255},{23,23,31},{255,255,255},34,DOCK_CLOCK_LINES,60,
        DOCK_CLOCK_TILE,DOCK_CLOCK_BLOCKS,{255,255,255}}
};
const int dock_clock_face_count = (int)(sizeof(dock_clock_faces)/sizeof(*dock_clock_faces));

int dock_clock_face_index(const char *key)
{
    int i;
    for (i = 0; i < dock_clock_face_count; ++i) if (!strcmp(key,dock_clock_faces[i].key)) return i;
    return 0;
}

/* The layers of a level: 0 is shown, 1 the dial, 2 the dial with hands. */
static DockImage layer(const DockCache *cache, int level, int which)
{
    DockImage im = cache->image[level];
    im.pixels += (size_t)which*im.width*im.height*4;
    return im;
}

int dock_clock_cache_build(DockCache *out, const DockClockFace *face, const DockSettings *s)
{
    size_t bytes = dock_cache_bytes(s);
    int l;
    memset(out,0,sizeof(*out));
    if (!bytes || bytes > s->cache_limit) return 0;
    for (l = 0; l < s->levels; ++l) {
        DockImage *im = &out->image[l];
        int n = dock_level_size(s,l);
        size_t size = (size_t)n*n*4;
        im->width = im->height = n;
        if (!(im->pixels = malloc(3*size))) goto fail;
        dock_clock_dial(face,im,s);
        memcpy(im->pixels+size,im->pixels,size);
        memcpy(im->pixels+2*size,im->pixels,size);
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

int dock_clock_cache_hands(DockCache *cache, const DockClockFace *face, const DockSettings *s, int level,
    int hour, int minute)
{
    DockImage dial, hands;
    if (level < 0 || level >= cache->levels) return 0;
    dial = layer(cache,level,1); hands = layer(cache,level,2);
    memcpy(hands.pixels,dial.pixels,(size_t)dial.width*dial.height*4);
    dock_clock_hands(face,&hands,s,hour,minute);
    return 1;
}

int dock_clock_cache_show(DockCache *cache, const DockClockFace *face, const DockSettings *s, int level,
    int second)
{
    DockImage *shown, hands;
    if (level < 0 || level >= cache->levels) return 0;
    shown = &cache->image[level]; hands = layer(cache,level,2);
    memcpy(shown->pixels,hands.pixels,(size_t)hands.width*hands.height*4);
    dock_clock_second(face,shown,s,second);
    return 1;
}
