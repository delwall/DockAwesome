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
static int shine_at(const Dial *d, int row, int px, int py)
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
   antialiasing). Only the opaque disc is painted. */
static void paint(const Dial *d, const Stroke *s, int angle, int move_x, int move_y,
    const unsigned char *colour, int opacity, int soft)
{
    int sine_a = dock_clock_sin(angle), cosine_a = dock_clock_sin(angle+180);
    int n = d->image->width, centre_x = d->centre+move_x, centre_y = d->centre+move_y;
    int half = s->half*d->radius/16, from = s->from*d->radius/16, to = s->to*d->radius/16;
    int reach, most, steep, across_half, ax, ay, bx, by, left, right, top, bottom, y;
    if (half < s->least) half = s->least;
    reach = half+soft;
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
            if (distance >= reach || p[3] != 255) continue;
            end = along/1024;
            end = end < from ? from-end : end > to ? end-to : 0;
            if (end >= reach) continue;
            if (end) distance = square_root(end*end+distance*distance);
            if (distance >= reach) continue;
            part = (reach-distance)*128/soft;
            if (part > most) part = most;
            dab(p,colour,part*opacity/256,shine_at(d,row,x*16+8-d->centre,y*16+8-d->centre));
        }
    }
}

/* The dial's parts. Fractions of the image's side are out of 1000, of the
   radius out of 256. */
static const unsigned char black[3] = {0,0,0};

/* A superellipse, wide by high in 1/256 of half. Its power, 2+2*fourth/256,
   is imitated by a sum g of fourth and second powers. The distance is
   (1-g)/|its gradient|. Q12. */
static int inside_super(int x, int y, int half, int wide, int high, int fourth)
{
    int u, v, gx, gy, more, less, g;
    x = abs(x)*4096/(half*wide/256); y = abs(y)*4096/(half*high/256);
    u = x*x/4096; v = y*y/4096;
    g = (u*u/4096+v*v/4096)*fourth/256+(u+v)*(256-fourth)/256;
    gx = (u*fourth/64+(256-fourth)*32)*(x/4)/1024*256/wide;
    gy = (v*fourth/64+(256-fourth)*32)*(y/4)/1024*256/high;
    more = gx > gy ? gx : gy; less = gx > gy ? gy : gx;
    less = more-more/8+less/2;
    return (4096-g)*half/((less > more ? less : more)+256)*16;
}

/* A pebble: a circle whose radius swings by 6% three times round. */
static int inside_pebble(int x, int y, int half)
{
    int away = square_root((x*x+y*y)*4), s, c, swing; /* away in 1/32 px */
    if (away < half) return half*8;
    s = x*8192/away; c = -y*8192/away;
    /* cos(3t+1), from the sine and cosine of t. */
    swing = ((4*(c*c/4096*c/4096)-3*c)*138-(3*s-4*(s*s/4096*s/4096))*215)/256;
    return half*(4096+swing*15/256)/256-away*8;
}

/* How far inside the dial's outline a point is, in 1/256 px; inset: the same
   for the outline that much (1/16 px) farther in, the frame's inner edge. */
static int inside_dial(const Dial *d, int x, int y, int inset)
{
    int half = d->radius-inset, corner;
    switch (d->shape) {
    case DOCK_CLOCK_SQUARE:
        corner = d->radius/5-inset;
        return inside_square(x,y,half,!inset || corner > 16 ? corner : 16);
    case DOCK_CLOCK_TILE:
        return inside_square(x,y,half,d->radius*44/100-inset);
    case DOCK_CLOCK_OCTAGON:
        x = abs(x); y = abs(y);
        corner = (half*369/256-x-y)*181/16; /* 1.44 of half, over the root of 2 */
        x = (half-(x > y ? x : y))*16;
        return x < corner ? x : corner;
    case DOCK_CLOCK_TV:
        return inside_super(x,y,half,271,246,205);
    case DOCK_CLOCK_PEBBLE:
        return inside_pebble(x,y,half);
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

static Dial make_dial(const DockClockFace *face, DockImage *image, const DockSettings *s)
{
    Dial d = {image,image->width*8,even_radius(s,image->width),0,0,0,face->shine,0,0};
    int plate = d.radius*(256-face->ring)/256;
    d.shine_x = plate*15/100; d.shine_y = plate*78/100; d.shine_radius = plate*5/4;
    if (face->shape != DOCK_CLOCK_ROUND) {
        /* The terminal gets a larger panel with a thinner frame. */
        int large = face->marks == DOCK_CLOCK_TERMINAL;
        if (!large) d.radius = d.radius*41/43;
        d.shape = face->shape;
        d.frame = large ? terminal_frame(d.radius) : d.radius*face->ring/256;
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
static const unsigned char block[][4][3] = {
    {{232,217,192}, {125,154,140}, {200,116,90}, {47,72,88}},
    {{246,176,66}, {239,111,74}, {142,59,118}, {59,58,120}},
    {{245,184,176}, {247,220,143}, {169,205,234}, {181,220,185}},
    {{169,194,93}, {79,138,76}, {31,77,58}, {216,182,90}},
    {{229,83,61}, {243,233,216}, {229,83,61}, {243,233,216}}
};
static const unsigned char block_light[3] = {245,242,234}, block_dark[3] = {30,30,34};

static int has_blocks(const DockClockFace *face)
{
    return face->picture >= DOCK_CLOCK_NORDIC;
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
/* The Roman ones have serifs, and thick and thin strokes. */
static const unsigned char glyph_i[] = {10,2, 25,8, 25,92, 4,2, 8,4, 42,4, 4,2, 8,96, 42,96, 0,0};
static const unsigned char glyph_v[] = {10,2, 20,8, 50,90, 5,2, 79,6, 51,92, 4,2, 4,4, 37,4, 4,2, 65,4, 94,4, 0,0};
static const unsigned char glyph_x[] = {10,2, 21,8, 77,92, 5,2, 77,6, 21,94, 4,2, 5,4, 38,4, 4,2, 62,4, 93,4,
    4,2, 5,96, 36,96, 4,2, 61,96, 95,96, 0,0};

typedef struct { char letter; unsigned char advance; const unsigned char *lines; } Glyph;
static const Glyph glyphs[] = {
    {'1',66,glyph_1}, {'2',76,glyph_2}, {'3',76,glyph_3}, {'6',76,glyph_6}, {'9',76,glyph_9},
    {'I',50,glyph_i}, {'V',98,glyph_v}, {'X',98,glyph_x}
};

/* A segment of a numeral, in 1/32 px from the numeral's centre. */
typedef struct { int x, y, dx, dy, length2, half; } Segment;
enum { SEGMENT_MAX = 24 }; /* 6 and 9 have 16, the most */

/* The segments of a text cap high (1/32 px), centred by its bounding box. */
static int numeral_segments(Segment *out, const char *text, int cap)
{
    int count = 0, pen = 0, low = 1<<20, high = 0, i;
    for (; *text; ++text) {
        const Glyph *g = glyphs;
        const unsigned char *p;
        while (g->letter != *text) ++g;
        for (p = g->lines; p[1]; p += 2+2*p[1]) {
            int half = p[0]*cap/100;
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

/* The marks: bold bars or dots at the quarters; then, as the dial grows, the
   other hours, numerals in the quarters' place, and the minutes. */
static const Stroke quarter_bar = {168,196,13,300};
static const Stroke hour_bar = {186,199,8,200}, hour_dot = {198,198,9,200}, minute_dot = {203,203,4,150};

/* In a frame the marks follow a square with soft corners: how much farther
   out than at the quarters, for the minutes from a quarter to the corner,
   256 is 1. */
static const Stroke square_quarter = {169,215,11,280}, square_hour = {189,215,6,190}, square_minute = {212,212,3,140};
/* On blocks: a circle of batons. */
/* Raised marks round a plate with a ring, inside a track of minutes. */
static const Stroke hour_lume = {178,192,10,200}, hour_stud = {209,209,9,200}, minute_line = {207,212,2,110};
static const Stroke ball_quarter = {214,214,13,200}, ball_hour = {216,216,9,150};
static const Stroke block_quarter = {154,200,12,250}, block_hour = {174,200,8,190}, block_minute = {197,201,3,110};
static const short square_reach[8] = {256,257,262,269,279,292,305,314};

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
    const unsigned char *inlay)
{
    int sine_a = dock_clock_sin(angle), cosine_a = dock_clock_sin(angle+180), raised = detail(d,21);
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
    paint(d,&edge,angle,0,0,inlay,detail(d,23),128);
}

static const unsigned char numeral_light[3] = {255,246,214};

static void paint_marks(const Dial *d, const DockClockFace *face)
{
    static const char *const text[2][4] = {{"12","3","6","9"}, {"XII","III","VI","IX"}};
    int roman = face->marks == DOCK_CLOCK_ROMAN, n = d->image->width, i, pass;
    int numerals = roman || face->marks == DOCK_CLOCK_DIGITS ? detail(d,21) : 0;
    /* The quarters' ticks are gone before the numerals come. */
    int ticks = dock_clamp(256-numerals*2,0,256);
    int hours = detail(d,numerals ? 23 : 19), minutes = detail(d,36);
    const Stroke *quarter = &quarter_bar, *minute = &minute_dot;
    const Stroke *hour = face->marks == DOCK_CLOCK_LINES ? &hour_bar : &hour_dot;
    if (d->shape) { quarter = &square_quarter; hour = &square_hour; minute = &square_minute; }
    if (face->ring) {
        if (!d->shape) minute = &minute_line;
        if (roman) hour = &hour_stud;
        else if (face->marks == DOCK_CLOCK_DIGITS) hour = &hour_lume;
        minutes = detail(d,23)*176/256;
    }
    if (face->marks == DOCK_CLOCK_STUDS) { quarter = &ball_quarter; hour = &ball_hour; ticks = hours = detail(d,20); minutes = 0; }
    if (has_blocks(face)) { quarter = &block_quarter; hour = &block_hour; minute = &block_minute; minutes = detail(d,23)*160/256; }
    numerals = dock_clamp(numerals*2-256,0,256);
    /* All shadows first: none falls on a mark. */
    for (pass = 0; pass < 2; ++pass) {
        for (i = 0; i < 60; ++i) {
            Stroke s = i%5 ? *minute : i%15 ? *hour : *quarter;
            int opacity = i%5 ? minutes : i%15 ? hours : ticks;
            const unsigned char *mark = face->mark;
            if (!opacity) continue;
            if (d->shape && !has_blocks(face)) {
                int reach = square_reach[i%15 > 7 ? 15-i%15 : i%15];
                int over = s.to*reach/256+s.half+12-plate_reach(d,i*12);
                /* Never into the frame. */
                if (over < 0) over = 0;
                s.from = (short)(s.from*reach/256-over); s.to = (short)(s.to*reach/256-over);
            }
            if (has_blocks(face)) /* the block under a tick: a border belongs to the one before it */
                mark = is_light(block[face->picture-DOCK_CLOCK_NORDIC][i ? ((i+14)/15)%4 : 1],530) ? block_dark : block_light;
            if (pass) {
                paint(d,&s,i*12,0,0,mark,opacity,128);
                if (!(i%5) && opacity == 256)
                    raise_baton(d,&s,i*12,mark,i%15 == 0 || face->marks == DOCK_CLOCK_DIGITS ? face->inlay : NULL);
            } else if (!(i%5)) shadow(d,&s,i*12,14,120*opacity/256);
        }
        for (i = 0; i < 4 && numerals; ++i) {
            Segment segments[SEGMENT_MAX];
            int cap = d->radius*2*(roman ? 13 : 16)/100, least = roman ? 176 : 192, count;
            int away = d->radius*(roman ? 63 : 61)/100;
            int x = away*dock_clock_sin(i*180)/16384, y = -away*dock_clock_sin(i*180+180)/16384;
            count = numeral_segments(segments,text[roman][i],cap > least ? cap : least);
            if (pass) {
                /* Applied: a lit edge up left, a shaded one down right. */
                int edge = d->radius/64+2, relief = detail(d,23)*numerals/256;
                paint_numeral(d,segments,count,x+edge,y+edge,black,relief*150/256,128);
                if (!is_light(face->mark,512)) paint_numeral(d,segments,count,x-edge,y-edge,numeral_light,relief,128);
                paint_numeral(d,segments,count,x,y,face->mark,numerals,128);
            }
            else paint_numeral(d,segments,count,x+n*16*48/10000,y+n*16*8/1000,black,80*numerals/255,shadow_soft(d));
        }
    }
}

/* The hands are flat and thick, with a rim that parts them from anything
   behind: dark round light hands, light round dark ones. */
enum { HAND_RIM = 8 };

/* How long a hand can be, in 1/256 of the radius: to where the plate ends in
   its narrowest direction. */
static int plate_end(const Dial *d, const DockClockFace *face)
{
    int least = d->shape == DOCK_CLOCK_TV ? 246 : d->shape == DOCK_CLOCK_PEBBLE ? 241 : 256;
    return d->shape ? least-d->frame*256/d->radius : 256-face->ring;
}

static const unsigned char rim_dark[3] = {8,8,16}, rim_light[3] = {222,225,232};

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

/* Terminal digits of 7 by 7 cells, the zero slashed. A row's leftmost cell
   is bit 6. */
static const unsigned char terminal_digit[10][7] = {
    {62,103,111,123,115,99,62}, {28,60,12,12,12,12,63}, {62,99,3,14,56,96,127}, {126,3,3,30,3,3,126},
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
typedef struct { int x[2][14], y[2][14]; } Terminal;

static void place_cells(int n, int size, int gap, int thin, const int edge[8], int out[2][14])
{
    int total = 2*size+gap-thin, digit, i;
    /* In the very middle: the gap gives or takes the odd pixel. */
    if ((n-total)%2) { int more = gap > 2 ? -1 : 1; gap += more; total += more; }
    for (digit = 0; digit < 2; ++digit) for (i = 0; i < 7; ++i) {
        int at = digit*(size+gap)*256-total*128;
        out[digit][2*i] = at+edge[i]*256;
        out[digit][2*i+1] = at+(edge[i+1]-thin)*256;
    }
}

/* All of it on whole pixels, for a dial of n px. */
static Terminal whole_terminal(const DockSettings *s, int n)
{
    /* Spare columns widen the counters, spare rows the space between bars. */
    static const unsigned char columns[] = {2,4, 3, 1,5, 7}, rows[] = {1,5, 2,4, 7};
    Terminal t;
    int radius = even_radius(s,n), first = (n*8-radius+terminal_frame(radius)+15)/16;
    int room = n-2*first-2-n/48*2, cell = room*10/156, gap = cell > 1 ? cell*7/5 : 2, size = (room-gap)/2, edge[8], wide;
    /* Strokes, two cells wide or one high, lose about a third. */
    cut_cells(size,columns,edge);
    wide = edge[1];
    place_cells(n,edge[7],gap,wide < 3 ? 1 : (wide+1)/3,edge,t.x);
    cut_cells(size,rows,edge);
    place_cells(n,edge[7],gap,wide/3,edge,t.y);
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
    for (i = 0; i < 28; ++i) {
        int *x = &t.x[i/14][i%14], *y = &t.y[i/14][i%14];
        *x += (end.x[i/14][i%14]-*x)*(n-rest)/(full-rest);
        *y += (end.y[i/14][i%14]-*y)*(n-rest)/(full-rest);
    }
    return t;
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
    int in = dock_clamp(i,0,6);
    return (at[2*in]+at[2*in+1])/2+(i-in)*(at[2]-at[0]);
}

/* How much of column or row i is inside the frame, 0..256. */
static int in_frame(const Dial *d, int i)
{
    return cover((d->radius-d->frame)*16-abs(i*256+128-d->centre*16));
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
            int part = y*256+128-middle-top, inner = in_frame(d,y), from, to, step, now;
            unsigned char *p;
            if (part < 0 || !inner) continue;
            from = (up[0]+(down[0]-up[0])*part/high)*inner/256; to = (up[1]+(down[1]-up[1])*part/high)*inner/256;
            x = dock_clamp((left+middle+127)/256,0,n);
            /* The light at x and its change a pixel, 1/4096. */
            step = (to-from)*4096*256/wide;
            now = from*4096+(x*256+128-middle-left)*step/256;
            p = d->image->pixels+((size_t)y*n+x)*4;
            for (; x < n && x*256+128-middle < left+wide; ++x, p += 4, now += step)
                if (now >= 4096 && p[3] == 255) dab(p,colour,now/4096*in_frame(d,x)/256,0);
        }
    }
}

/* Faint lines, on whole pixels at full zoom; smaller dials have as many. */
static void paint_scanlines(const Dial *d, const DockSettings *s, int opacity)
{
    int n = d->image->width, full = dock_level_size(s,s->levels-1), step = full < 100 ? 3 : 4, x, y, k;
    for (y = 0; y < n && opacity; ++y) {
        int inner = in_frame(d,y), line = 0, near = (y*256-n*128)*full/n/(step*256);
        if (!inner) continue;
        for (k = near-2; k <= near+2; ++k) {
            int top = k*step*256+full%2*128;
            line += overlap(n,y,top*n/full,(top+256)*n/full);
        }
        line = line*inner/256*70/256*opacity/256;
        for (x = 0; x < n && line; ++x) {
            unsigned char *p = d->image->pixels+((size_t)y*n+x)*4;
            if (p[3] == 255) dab(p,black,line*in_frame(d,x)/256,0);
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
        (pass ? paint_digit : paint_glow)(d,terminal_digit[digit[i]],t.x[i%2],t.y[i/2],i < 2 ? face->mark : face->hand);
    /* Between the rows, once there is room: a prompt and its cursor. */
    if (detail(d,32)) {
        int room = t.y[1][0]-t.y[0][13], arm = room*8, side;
        Stroke line = {0,0,0,0};
        line.to = (short)(arm/d->radius); line.least = (short)(room/9);
        for (side = 0; side < 2; ++side)
            paint(d,&line,side ? 630 : 450,t.x[0][0]/16+room/36,0,face->hand,detail(d,32)*200/256,128);
        line.to = (short)(arm*2/d->radius);
        paint(d,&line,180,t.x[0][0]/16+room/18,room/64,face->hand,detail(d,32)*200/256,128);
    }
    paint_scanlines(d,s,detail(d,23));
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

/* Eight times the angle of a point, as a cosine: -256..256. twice: the sine
   of two times the angle, which is highest up left and down right. */
static int rays(int px, int py, int *twice)
{
    int square = (px*px+py*py)/256+1, c, i;
    *twice = c = 2*px*py/square;
    for (i = 0; i < 2; ++i) c = 2*c*c/256-256;
    return c;
}

/* What is on a plate, at a point of it. Texture comes with the size, from
   nothing: a small dial is plain. */
static void picture_colour(const Dial *d, int picture, int px, int py, int colour[3])
{
    static const unsigned char sand[3][3] = {{206,146,112}, {186,98,66}, {118,56,52}};
    static const unsigned char sun[3] = {255,228,160}, sea[3][3] = {{22,104,104}, {36,138,130}, {80,176,160}};
    static const unsigned char stripe[3][3] = {{236,190,60}, {224,120,40}, {190,60,44}};
    static const unsigned char chapter[3] = {84,88,98}, glow[3] = {0,32,4}, glass[3] = {0,80,10};
    int r = d->radius, fine = detail(d,21), finest = detail(d,26), i;
    if (picture == DOCK_CLOCK_SUNRAY) {
        /* Brushed from the middle: a broad sheen, then rays. */
        int sheen, ray = rays(px,py,&sheen);
        shade(colour,-sheen*20/256-(2*ray*ray/256-256)*fine/256*7/256-ray*fine/256*7/256);
        shade(colour,groove(d,px,py,r*62/100)*fine/256*60/256);
    } else if (picture == DOCK_CLOCK_GUILLOCHE) {
        /* A turned rosette in the middle, and a line inside the minutes. */
        int sheen, ray = rays(px,py,&sheen), away = square_root(px*px+py*py);
        if (away < r*46/100)
            shade(colour,(ray*dock_clock_sin(away*7200/r)/16384+dock_clock_sin(away*7200/r+180)/128)*finest/256*16/256);
        shade(colour,groove(d,px,py,r*46/100)*fine/256*110/256);
        shade(colour,groove(d,px,py,r*79/100)*fine/256*80/256);
    } else if (picture == DOCK_CLOCK_TRACK) {
        /* Turned, with a raised track for the minutes. */
        int away = square_root(px*px+py*py);
        shade(colour,dock_clock_sin(away*7200/r)/64*fine/256*10/256);
        lay(colour,chapter,(256-cover(inside(px,py,r*78/100)))*fine/256*100/256);
        shade(colour,groove(d,px,py,r*78/100)*fine/256*150/256);
    } else if (picture == DOCK_CLOCK_GLASS) {
        /* A tube glows in the middle; its glass reflects the light. */
        lay(colour,glow,soft_cover(inside(px,py,r*70/100),r*8));
        i = 256-(py+d->centre)*371/(d->centre*2);
        if (i > 0) lay(colour,glass,(256-cover(inside(px-d->shine_x,py-d->shine_y,d->shine_radius)))*i/256*150/256);
    } else if (picture == DOCK_CLOCK_DUNES) {
        /* Dunes under a sun, the nearest darkest, each with a lit ridge and
           a shaded side; the farthest comes with the size. */
        int turn = (px+d->centre)*745/(d->centre*2), edge = r/20;
        lay(colour,sun,soft_cover(inside(px-r*34/100,py+r*36/100,r*16/100),r*2)*fine/256*150/256);
        lay(colour,sun,cover(inside(px-r*34/100,py+r*36/100,r*12/100))*fine/256);
        for (i = 0; i < 3; ++i) {
            static const short height[3] = {14,56,141}, swing[3] = {15,31,23}, phase[3] = {90,332,573};
            int top = r*height[i]/256+r*swing[i]/256*dock_clock_sin(turn+phase[i])/16384;
            int part = cover((py-top)*16)*(i ? 256 : fine)/256;
            if (!part) continue;
            lay(colour,sand[i],part);
            shade(colour,(dock_clock_sin(turn+phase[i]+180)/512+dock_clamp((py-top)*64/r,0,32))*part/256*fine/256);
            shade(colour,-cover((top+edge-py)*16)*part/256*fine/256*90/256);
        }
    } else if (picture == DOCK_CLOCK_RINGS) {
        for (i = 0; i < 3; ++i) {
            lay(colour,sea[i],cover(inside(px,py,r*(88-28*i)/100)));
            shade(colour,groove(d,px,py,r*(88-28*i)/100)*(80+fine/4)/256);
            shade(colour,groove(d,px,py,r*(74-28*i)/100)*finest/256*64/256);
        }
    } else if (picture == DOCK_CLOCK_STRIPES) {
        /* Raised bands: lit above, shaded below, with a shadow on the next. */
        int edge = r/18;
        for (i = 0; i < 3; ++i) {
            int top = r*(22+24*i)/100, end = top+r/5, on;
            on = cover((py-top)*16)*cover((end-py)*16)/256;
            shade(colour,cover((py-end)*16)*cover((end+r*4/100-py)*16)/256*fine/256*110/256);
            lay(colour,stripe[i],on);
            shade(colour,-cover((top+edge-py)*16)*on/256*fine/256*110/256);
            shade(colour,cover((py-end+edge)*16)*on/256*fine/256*70/256);
        }
    } else if (picture == DOCK_CLOCK_NIGHT) {
        /* A moon with its glow and craters over two ranges of mountains. */
        static const unsigned char dusk[3] = {38,52,112}, haze[3] = {96,86,150}, moon[3] = {255,236,184};
        static const unsigned char halo[3] = {255,230,170}, hollow[3] = {214,190,140};
        static const unsigned char range[2][3] = {{40,40,88},{16,18,48}};
        static const signed char crater[3][3] = {{-30,-20,22},{35,15,17},{-5,45,13}};
        /* Peaks and valleys, across and down, in 1/100 of the radius. */
        static const signed char ridge[2][5][2] = {
            {{-101,48},{-56,20},{-20,44},{24,12},{101,56}}, {{-101,68},{-40,40},{4,66},{52,44},{101,72}}};
        int down = dock_clamp((py+r)*128/r,0,256), mx = px-r*36/100, my = py+r*34/100, size = r*26/100, disc;
        for (i = 0; i < 3; ++i) colour[i] = down < 154 ? mix(10+(i > 0)*4+(i > 1)*30,dusk[i],down*256/154) : mix(dusk[i],haze[i],(down-154)*256/102);
        lay(colour,halo,soft_cover(inside(mx,my,size*13/10),size*12)*90/256);
        disc = cover(inside(mx,my,size));
        lay(colour,moon,disc);
        for (i = 0; i < 3 && disc && fine; ++i)
            lay(colour,hollow,cover(inside(mx-size*crater[i][0]/100,my-size*crater[i][1]/100,size*crater[i][2]/100))*fine/256*200/256);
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
    } else if (picture >= DOCK_CLOCK_NORDIC) {
        const unsigned char (*four)[3] = block[picture-DOCK_CLOCK_NORDIC];
        int right = cover(px*16), low = cover(py*16);
        for (i = 0; i < 3; ++i)
            colour[i] = mix(mix(four[0][i],four[1][i],right),mix(four[3][i],four[2][i],right),low);
    }
}

/* Ordered dither for RGB565, which truncates: 0..7, half of it for green. */
static const unsigned char dither[4][4] = {{0,4,1,5},{6,2,7,3},{1,5,0,4},{7,3,6,2}};

/* The colour of the lit ring or the recessed plate at a point of the dial.
   row: shine_row there. */
static void ring_and_plate(const Dial *d, const DockClockFace *face, int px, int py, int row, int colour[3])
{
    int n = d->image->width, r = d->radius, ring = r-r*(256-face->ring)/256;
    int bevel = r-r*(256-(face->ring*141+128)/256)/256;
    int inner_x = n*16*12/1000, inner_y = n*16*35/1000, inner_soft = n*256*4/100;
    int light = has_blocks(face) ? 52 : 14;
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
    if (face->picture >= DOCK_CLOCK_DUNES) {
        /* Domed: lighter towards the light, darker away from it. */
        for (c = 0; c < 3; ++c) ground[c] = mix(mix(ground[c],255,(256-bend)*light/256),0,bend*36/256);
    }
    for (c = 0; c < 3; ++c) {
        int from = face->rim[0][c], to = face->rim[1][c];
        int plate = mix(mix(ground[c],0,recess),255,white);
        colour[c] = mix(mix(mix(from,to,bend),mix(to,from,bend),turned),plate,on_plate);
    }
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
    /* A small ball is calmer: weaker checks and no highlight. */
    checker = checker*(140+detail(d,20)*116/256)/256;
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

/* Stars round the moon, two of them sparkling, once there is room. */
static void paint_stars(const Dial *d)
{
    static const signed char star[][3] = { /* across, down, 1/100 of the radius; opacity */
        {-72,-66,90},{-44,-58,120},{-36,-36,80},{-70,-14,100},{-22,-46,110},{-50,-4,70},{8,-74,100},{-8,-30,80},
        {38,-76,90},{68,-72,120},{76,-22,80},{-28,-8,90},{56,4,70},{-80,6,80},{16,-52,70}};
    static const signed char sparkle[2][2] = {{-56,-40},{-20,-70}};
    static const unsigned char white[3] = {236,240,255};
    const Stroke dot = {0,0,3,130}, ray = {-14,14,1,90};
    int r = d->radius, few = detail(d,23), i;
    for (i = 0; few && i < (int)(sizeof(star)/sizeof(*star)); ++i)
        paint(d,&dot,0,r*star[i][0]/100,r*star[i][1]/100,white,few*star[i][2]/120,128);
    for (i = 0; few && i < 4; ++i)
        paint(d,&ray,i%2*180,r*sparkle[i/2][0]/100,r*sparkle[i/2][1]/100,white,few*220/256,128);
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
                if (side < room) drop = drop*side/room;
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
    if (face->marks != DOCK_CLOCK_TERMINAL) paint_marks(&d,face);
}

void dock_clock_hands(const DockClockFace *face, DockImage *image, const DockSettings *s, int hour, int minute)
{
    Stroke hand[2] = {{-8,0,22,340}, {-8,0,16,260}}, rim[2];
    Dial d = make_dial(face,image,s);
    unsigned char line_colour[3];
    int angle[2], plate, i, c;
    if (face->marks == DOCK_CLOCK_TERMINAL) {
        paint_terminal(&d,face,s,hour,minute);
        return;
    }
    /* Checks and blocks are busy enough: slimmer hands there. */
    if (face->picture == DOCK_CLOCK_BALL || has_blocks(face)) {
        hand[0].half = 16; hand[0].least = 256; hand[1].half = 12; hand[1].least = 200;
    }
    /* The minute hand's rim ends at the plate's edge. */
    plate = plate_end(&d,face);
    hand[0].to = (short)(plate*58/100); hand[1].to = (short)(plate-HAND_RIM-hand[1].half);
    if (has_blocks(face)) { hand[0].to = 123; hand[1].to = 189; } /* inside the ticks */
    angle[0] = (hour%12)*60+minute; angle[1] = minute*12;
    for (i = 0; i < 2; ++i) rim[i] = rim_of(&hand[i]);
    /* One rim round both. */
    for (i = 0; i < 2; ++i) shadow(&d,&rim[i],angle[i],36,150);
    for (i = 0; i < 2; ++i) paint(&d,&rim[i],angle[i],0,0,rim_colour(face),256,128);
    for (i = 0; i < 2; ++i) paint(&d,&hand[i],angle[i],0,0,face->hand,256,128);
    /* On larger dials a line along each makes it round: a shade on a light
       hand, a light on a dark one. */
    for (c = 0; c < 3; ++c) line_colour[c] = (unsigned char)(is_light(face->hand,512) ? mix(face->hand[c],0,70) : mix(face->hand[c],255,90));
    for (i = 0; i < 2 && detail(&d,31); ++i) {
        Stroke line = {0,0,4,128};
        int side = hand[i].half*d.radius/256/2, sign = is_light(face->hand,512) ? 1 : -1;
        line.to = hand[i].to;
        paint(&d,&line,angle[i],sign*side*dock_clock_sin(angle[i]+180)/16384,sign*side*dock_clock_sin(angle[i])/16384,
            line_colour,detail(&d,31),128);
    }
}

void dock_clock_second(const DockClockFace *face, DockImage *image, const DockSettings *s, int second)
{
    static const Stroke cap = {0,0,25,390}, eye = {0,0,12,200};
    const unsigned char *edge;
    Dial d = make_dial(face,image,s);
    if (face->marks == DOCK_CLOCK_TERMINAL) return;
    /* A light second hand has a dark rim even beside dark hands. */
    edge = is_light(face->second,768) ? rim_dark : rim_colour(face);
    if (second >= 0) {
        Stroke hand = {0,0,6,190}, rim;
        hand.to = (short)(has_blocks(face) ? 189 : plate_end(&d,face)-HAND_RIM-hand.half);
        rim = rim_of(&hand);
        shadow(&d,&rim,second*12,42,120);
        paint(&d,&rim,second*12,0,0,edge,256,128);
        paint(&d,&hand,second*12,0,0,face->second,256,128);
    }
    paint(&d,&cap,0,0,0,face->second,256,128);
    paint(&d,&eye,0,0,0,has_blocks(face) ? block_light : edge,detail(&d,16),128);
}

/* Key, name, ring's two colours, plate's two, marks, hands, second hand;
   ring width, marks, reflection; shape, picture, inlay. */
const DockClockFace dock_clock_faces[] = {
    {"chrome","Chrome",{{255,255,255},{80,85,95}},{{255,255,252},{196,200,208}},
        {30,32,38},{30,32,38},{215,45,40},38,DOCK_CLOCK_LINES,80,
        DOCK_CLOCK_ROUND,DOCK_CLOCK_SUNRAY,{128,136,150}},
    {"pocket","Pocket Watch",{{255,232,160},{125,88,30}},{{255,252,240},{232,222,196}},
        {122,78,14},{28,44,100},{175,40,40},36,DOCK_CLOCK_ROMAN,65,
        DOCK_CLOCK_ROUND,DOCK_CLOCK_GUILLOCHE,{255,232,160}},
    {"sport","Sport",{{255,120,100},{110,8,14}},{{48,50,58},{6,6,10}},
        {245,245,245},{214,218,226},{222,186,40},38,DOCK_CLOCK_DIGITS,75,
        DOCK_CLOCK_ROUND,DOCK_CLOCK_TRACK,{150,226,150}},
    {"boing","Boing",{{0,0,0},{0,0,0}},{{226,24,34},{248,246,242}},
        {222,186,48},{214,218,226},{222,186,48},0,DOCK_CLOCK_STUDS,84,
        DOCK_CLOCK_ROUND,DOCK_CLOCK_BALL,{255,240,190}},
    {"terminal","Terminal",{{0,196,18},{0,44,4}},{{0,16,2},{0,16,2}},
        {0,132,12},{0,210,20},{0,0,0},20,DOCK_CLOCK_TERMINAL,0,
        DOCK_CLOCK_SQUARE,DOCK_CLOCK_GLASS,{0,0,0}},
    {"midnight","Midnight",{{250,222,150},{98,70,34}},{{10,14,44},{96,86,150}},
        {255,224,150},{255,236,190},{255,190,80},33,DOCK_CLOCK_LINES,40,
        DOCK_CLOCK_TILE,DOCK_CLOCK_NIGHT,{255,250,225}},
    {"desert","Desert",{{250,226,192},{112,80,60}},{{28,98,134},{140,200,196}},
        {240,234,220},{222,218,210},{232,170,40},30,DOCK_CLOCK_LINES,40,
        DOCK_CLOCK_PEBBLE,DOCK_CLOCK_DUNES,{40,132,142}},
    {"sea-rings","Sea Rings",{{164,236,224},{10,62,66}},{{14,70,74},{14,70,74}},
        {232,240,236},{214,222,220},{240,150,60},30,DOCK_CLOCK_LINES,40,
        DOCK_CLOCK_OCTAGON,DOCK_CLOCK_RINGS,{240,150,60}},
    {"seventies","Seventies",{{240,192,136},{78,44,24}},{{76,48,34},{40,24,18}},
        {238,224,196},{222,212,190},{232,120,40},30,DOCK_CLOCK_LINES,40,
        DOCK_CLOCK_TV,DOCK_CLOCK_STRIPES,{232,120,40}},
    {"blocks-nordic","Blocks Nordic",{{255,252,244},{146,136,118}},{{0,0,0},{0,0,0}},
        {0,0,0},{32,34,38},{217,164,65},34,DOCK_CLOCK_LINES,60,
        DOCK_CLOCK_TILE,DOCK_CLOCK_NORDIC,{217,164,65}},
    {"blocks-sunset","Blocks Sunset",{{116,104,160},{18,14,32}},{{0,0,0},{0,0,0}},
        {0,0,0},{251,246,234},{246,176,66},34,DOCK_CLOCK_LINES,60,
        DOCK_CLOCK_TILE,DOCK_CLOCK_SUNSET,{246,176,66}},
    {"blocks-pastel","Blocks Pastel",{{255,255,255},{160,164,180}},{{0,0,0},{0,0,0}},
        {0,0,0},{52,52,60},{232,111,111},34,DOCK_CLOCK_LINES,60,
        DOCK_CLOCK_TILE,DOCK_CLOCK_PASTEL,{232,111,111}},
    {"blocks-forest","Blocks Forest",{{104,138,114},{14,26,18}},{{0,0,0},{0,0,0}},
        {0,0,0},{251,246,234},{226,112,58},34,DOCK_CLOCK_LINES,60,
        DOCK_CLOCK_TILE,DOCK_CLOCK_FOREST,{226,112,58}},
    {"blocks-two-tone","Blocks Two-Tone",{{128,128,138},{14,14,18}},{{0,0,0},{0,0,0}},
        {0,0,0},{32,34,38},{242,177,52},34,DOCK_CLOCK_LINES,60,
        DOCK_CLOCK_TILE,DOCK_CLOCK_TWO_TONE,{242,177,52}}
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
