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
    int corner; /* 0: round; else a square's corner radius, and radius is half its side */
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

/* How far inside the dial's outline a point is, in 1/256 px. */
static int inside_dial(const Dial *d, int x, int y)
{
    return d->corner ? inside_square(x,y,d->radius,d->corner) : inside(x,y,d->radius);
}

static Dial make_dial(const DockClockFace *face, DockImage *image, int art)
{
    Dial d = {image,image->width*8,art*8*983/1000,0,0,0,face->shine,0};
    int plate = d.radius*(256-face->ring)/256;
    d.shine_x = plate*15/100; d.shine_y = plate*78/100; d.shine_radius = plate*5/4;
    if (face->marks == DOCK_CLOCK_MATRIX) {
        d.radius = d.radius*41/43; d.corner = d.radius*12/100;
        d.shine = 0;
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
static const Stroke quarter_bar = {168,196,13,300}, quarter_dot = {188,188,19,330};
static const Stroke hour_bar = {186,199,8,200}, hour_dot = {198,198,9,200}, minute_dot = {203,203,4,150};

static void paint_marks(const Dial *d, const DockClockFace *face)
{
    static const char *const text[2][4] = {{"12","3","6","9"}, {"XII","III","VI","IX"}};
    int roman = face->marks == DOCK_CLOCK_ROMAN, n = d->image->width, i, pass;
    int numerals = roman || face->marks == DOCK_CLOCK_DIGITS ? detail(d,21) : 0;
    /* The quarters' ticks are gone before the numerals come. */
    int ticks = dock_clamp(256-numerals*2,0,256);
    int hours = detail(d,numerals ? 23 : 19), minutes = detail(d,36);
    const Stroke *quarter = face->marks == DOCK_CLOCK_DOTS ? &quarter_dot : &quarter_bar;
    const Stroke *hour = face->marks == DOCK_CLOCK_LINES ? &hour_bar : &hour_dot;
    numerals = dock_clamp(numerals*2-256,0,256);
    /* All shadows first: none falls on a mark. */
    for (pass = 0; pass < 2; ++pass) {
        for (i = 0; i < 60; ++i) {
            const Stroke *s = i%5 ? &minute_dot : i%15 ? hour : quarter;
            int opacity = i%5 ? minutes : i%15 ? hours : ticks;
            if (!opacity) continue;
            if (pass) paint(d,s,i*12,0,0,face->mark,opacity,128);
            else if (!(i%5)) shadow(d,s,i*12,8,80*opacity/256);
        }
        for (i = 0; i < 4 && numerals; ++i) {
            Segment segments[SEGMENT_MAX];
            int cap = d->radius*2*(roman ? 13 : 16)/100, least = roman ? 176 : 192, count;
            int away = d->radius*(roman ? 63 : 61)/100;
            int x = away*dock_clock_sin(i*180)/16384, y = -away*dock_clock_sin(i*180+180)/16384;
            count = numeral_segments(segments,text[roman][i],cap > least ? cap : least);
            if (pass) paint_numeral(d,segments,count,x,y,face->mark,numerals,128);
            else paint_numeral(d,segments,count,x+n*16*48/10000,y+n*16*8/1000,black,80*numerals/255,shadow_soft(d));
        }
    }
}

/* The hands are flat and thick, with a rim that parts them from anything
   behind: dark round light hands, light round dark ones. */
enum { HAND_RIM = 8 };

static int light_hand(const DockClockFace *face)
{
    return face->hand[0]+face->hand[1]*2+face->hand[2] > 512;
}

static const unsigned char *rim_colour(const DockClockFace *face)
{
    static const unsigned char dark[3] = {8,8,16}, light[3] = {222,225,232};
    return light_hand(face) ? dark : light;
}

static Stroke rim_of(const Stroke *s)
{
    Stroke rim = *s;
    rim.half += HAND_RIM; rim.least += 130;
    return rim;
}

/* The LED matrix: 5 by 7 dots a digit, hours over minutes, two empty
   columns and rows between. A row's leftmost dot is bit 4. */
static const unsigned char matrix_digit[10][7] = {
    {14,17,17,17,17,17,14}, {4,12,4,4,4,4,14}, {14,17,1,2,4,8,31}, {30,1,1,14,1,1,30}, {2,6,10,18,31,2,2},
    {31,16,30,1,1,17,14}, {6,8,16,30,17,17,14}, {31,1,2,4,8,8,8}, {14,17,17,14,17,17,14}, {14,17,17,15,1,2,12}
};

/* The frame's width, 1/16 px: never under 2 px. */
static int panel_frame(const Dial *d)
{
    int frame = d->radius*35/1000;
    return frame > 32 ? frame : 32;
}

/* The dots' distance, and the first dot of each digit across and down, in
   1/256 px. A distance close to a half or whole pixel becomes that, with
   the digits' first dots on pixel centres: small sizes are crisp so. */
typedef struct { int pitch, left[2], top[2]; } Grid;

static Grid make_grid(const Dial *d)
{
    Grid g;
    int pitch = (d->radius-panel_frame(d))*320/168, near = (pitch+64)/128*128, snap, i;
    snap = abs(pitch-near)*24 <= pitch;
    if (snap) pitch = near;
    g.pitch = pitch;
    for (i = 0; i < 2; ++i) {
        g.left[i] = d->centre*16-pitch*11/2+i*7*pitch;
        g.top[i] = d->centre*16-pitch*15/2+i*9*pitch;
        if (snap) { g.left[i] = g.left[i]/256*256+128; g.top[i] = g.top[i]/256*256+128; }
    }
    return g;
}

/* Paint a dot of this radius at (x, y), 1/256 px; glow: fading from its
   centre to nothing at the radius. Nothing falls on the frame. */
static void paint_dot(const Dial *d, int x, int y, int radius, int glow, const unsigned char *colour, int opacity)
{
    int n = d->image->width, r = radius/8, edge = d->radius-panel_frame(d);
    int first = (d->centre-edge+15)/16, last = (d->centre+edge)/16-1;
    int reach = radius+(glow ? 0 : 128), left, right, top, bottom, col, line;
    /* A dot smaller than a pixel covers its area of it. */
    int most = radius < 144 ? radius*radius*201/16384 : 256;
    left = dock_clamp((x-reach)/256,first,last); right = dock_clamp((x+reach)/256,first,last);
    top = dock_clamp((y-reach)/256,first,last); bottom = dock_clamp((y+reach)/256,first,last);
    for (line = top; line <= bottom; ++line) {
        int dy = (line*256+128-y)/8;
        unsigned char *p = d->image->pixels+((size_t)line*n+left)*4;
        for (col = left; col <= right; ++col, p += 4) {
            int dx = (col*256+128-x)/8, away = dx*dx+dy*dy, part;
            if (glow) {
                if (away >= r*r) continue;
                part = 256-away*256/(r*r); part = part*part/256;
            } else {
                part = cover((r*r-away)*4/r);
                if (part > most) part = most;
            }
            if (part && p[3] == 255) dab(p,colour,part*opacity/256,0);
        }
    }
}

/* The unlit diodes, one column more on each side. Small panels have none. */
static void paint_diodes(const Dial *d, const DockClockFace *face)
{
    Grid g = make_grid(d);
    int col, row, opacity = detail(d,20)*30/256+detail(d,36)*20/256;
    if (!opacity) return;
    for (row = 0; row < 16; ++row) for (col = -1; col < 13; ++col)
        paint_dot(d,g.left[col > 6]+(col > 6 ? col-7 : col)*g.pitch,g.top[row > 8]+(row > 8 ? row-9 : row)*g.pitch,
            g.pitch*30/100,0,face->mark,opacity);
}

static void paint_time(const Dial *d, const DockClockFace *face, int hour, int minute)
{
    Grid g = make_grid(d);
    /* Dots under 2.5 px apart are fuller, to stay bright. */
    int full = 47+dock_clamp((640-g.pitch)/20,0,12), pass, digit, row, col, c;
    /* All glow first: none falls on a dot. */
    for (pass = 0; pass < 2; ++pass) for (digit = 0; digit < 4; ++digit) {
        int low = digit/2, value = low ? minute : hour;
        const unsigned char *dots = matrix_digit[digit%2 ? value%10 : value/10], *colour = low ? face->hand : face->mark;
        unsigned char bright[3];
        for (c = 0; c < 3; ++c) bright[c] = (unsigned char)mix(colour[c],255,179);
        for (row = 0; row < 7; ++row) for (col = 0; col < 5; ++col) {
            int x = g.left[digit%2]+col*g.pitch, y = g.top[low]+row*g.pitch;
            if (!(dots[row]>>(4-col)&1)) continue;
            if (!pass) paint_dot(d,x,y,g.pitch*3/2,1,colour,80);
            else {
                paint_dot(d,x,y,g.pitch*full/100,0,colour,256);
                paint_dot(d,x,y,g.pitch*22/100,0,bright,256);
            }
        }
    }
}

/* The matrix's frame and ground at a point of the dial. */
static void panel_colour(const Dial *d, const DockClockFace *face, int px, int py, int colour[3])
{
    int n = d->image->width, frame = panel_frame(d), half = d->radius-frame, corner = d->corner > frame+16 ? d->corner-frame : 16;
    int fall = dock_clamp(128+py*243/(16*n),0,256), soft = n*256*3/100, c;
    int ground = inside_square(px,py,half,corner), on_ground = cover(ground);
    int recess = soft_cover(ground,soft)-soft_cover(inside_square(px-n*16*12/1000,py-n*16*32/1000,half,corner),soft);
    /* The reflection: the top quarter, fading downwards. */
    int white = py < -half*45/100 ? face->shine*(256-(py+d->centre)*371/(d->centre*2))/255 : 0;
    recess = recess > 0 ? recess*90/255 : 0;
    for (c = 0; c < 3; ++c) {
        int plate = mix(mix(mix(face->plate[0][c],face->plate[1][c],fall),0,recess),255,white);
        colour[c] = mix(mix(face->rim[0][c],face->rim[1][c],fall),plate,on_ground);
    }
}

/* Ordered dither for RGB565, which truncates: 0..7, half of it for green. */
static const unsigned char dither[4][4] = {{0,4,1,5},{6,2,7,3},{1,5,0,4},{7,3,6,2}};

/* The colour of the lit ring or the recessed plate at a point of the dial.
   row: shine_row there. */
static void ring_and_plate(const Dial *d, const DockClockFace *face, int px, int py, int row, int colour[3])
{
    int n = d->image->width, r = d->radius, plate_r = r*(256-face->ring)/256;
    int bevel = r*(256-(face->ring*141+128)/256)/256;
    int inner_x = n*16*12/1000, inner_y = n*16*35/1000, inner_soft = n*256*4/100;
    int on_plate = cover(inside(px,py,plate_r)), c;
    /* 0..256 down the gradients; 217/256 of it over the image. */
    int bend = dock_clamp(128+(px+py)*181/256*217/(16*n),0,256);
    int fall = dock_clamp(128+(px*88+py*241)/256*217/(16*n),0,256);
    int turned = cover(inside(px,py,bevel)), white = shine_at(d,row,px,py);
    int recess = soft_cover(inside(px,py,plate_r),inner_soft)-
        soft_cover(inside(px-inner_x,py-inner_y,plate_r),inner_soft);
    recess = recess > 0 ? recess*140/255 : 0;
    for (c = 0; c < 3; ++c) {
        int from = face->rim[0][c], to = face->rim[1][c];
        int plate = mix(mix(mix(face->plate[0][c],face->plate[1][c],fall),0,recess),255,white);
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
    /* Toned down behind the hands, more away from the light. */
    dim = 186-light*78/4096;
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

void dock_clock_dial(const DockClockFace *face, DockImage *image, int art)
{
    Dial d = make_dial(face,image,art);
    int n = image->width, r = d.radius;
    int drop_x = n*16*12/1000, drop_y = n*16*4/100, drop_soft = n*256*56/1000;
    int x, y, c;
    unsigned char *p = image->pixels;
    for (y = 0; y < n; ++y) {
        int py = y*16+8-d.centre, row = shine_row(&d,py);
        for (x = 0; x < n; ++x, p += 4) {
            int px = x*16+8-d.centre;
            int disc = cover(inside_dial(&d,px,py)), drop = 0, colour[3] = {0,0,0}, alpha;
            if (disc < 256) {
                /* The nearest side of the image: the shadow ends there. */
                int side = d.centre-(abs(px) > abs(py) ? abs(px) : abs(py)), room = d.centre-r;
                drop = (d.corner ? 110 : 135)*soft_cover(inside_dial(&d,px-drop_x,py-drop_y),drop_soft)/256;
                if (side < room) drop = drop*side/room;
            }
            if (disc) {
                if (face->marks == DOCK_CLOCK_BALL) ball_colour(&d,face,px,py,row,colour);
                else if (face->marks == DOCK_CLOCK_MATRIX) panel_colour(&d,face,px,py,colour);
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
    if (face->marks == DOCK_CLOCK_MATRIX) paint_diodes(&d,face);
    else if (face->marks != DOCK_CLOCK_BALL) paint_marks(&d,face);
}

void dock_clock_hands(const DockClockFace *face, DockImage *image, int art, int hour, int minute)
{
    Stroke hand[2] = {{-8,0,22,340}, {-8,0,16,260}}, rim[2];
    Dial d = make_dial(face,image,art);
    unsigned char line_colour[3];
    int angle[2], plate, i, c;
    if (face->marks == DOCK_CLOCK_MATRIX) {
        paint_time(&d,face,hour,minute);
        return;
    }
    /* The minute hand's rim ends at the plate's edge. */
    plate = 256-face->ring;
    hand[0].to = (short)(plate*58/100); hand[1].to = (short)(plate-HAND_RIM-hand[1].half);
    angle[0] = (hour%12)*60+minute; angle[1] = minute*12;
    for (i = 0; i < 2; ++i) rim[i] = rim_of(&hand[i]);
    /* One rim round both. */
    for (i = 0; i < 2; ++i) shadow(&d,&rim[i],angle[i],36,150);
    for (i = 0; i < 2; ++i) paint(&d,&rim[i],angle[i],0,0,rim_colour(face),256,128);
    for (i = 0; i < 2; ++i) paint(&d,&hand[i],angle[i],0,0,face->hand,256,128);
    /* On larger dials a line along each makes it round: a shade on a light
       hand, a light on a dark one. */
    for (c = 0; c < 3; ++c) line_colour[c] = (unsigned char)(light_hand(face) ? mix(face->hand[c],0,70) : mix(face->hand[c],255,90));
    for (i = 0; i < 2 && detail(&d,31); ++i) {
        Stroke line = {0,0,4,128};
        int side = hand[i].half*d.radius/256/2, sign = light_hand(face) ? 1 : -1;
        line.to = hand[i].to;
        paint(&d,&line,angle[i],sign*side*dock_clock_sin(angle[i]+180)/16384,sign*side*dock_clock_sin(angle[i])/16384,
            line_colour,detail(&d,31),128);
    }
}

void dock_clock_second(const DockClockFace *face, DockImage *image, int art, int second)
{
    static const Stroke cap = {0,0,25,390}, eye = {0,0,12,200};
    Dial d = make_dial(face,image,art);
    if (face->marks == DOCK_CLOCK_MATRIX) return;
    if (second >= 0) {
        Stroke hand = {0,0,6,190}, rim;
        hand.to = (short)(256-face->ring-HAND_RIM-hand.half);
        rim = rim_of(&hand);
        shadow(&d,&rim,second*12,42,120);
        paint(&d,&rim,second*12,0,0,rim_colour(face),256,128);
        paint(&d,&hand,second*12,0,0,face->second,256,128);
    }
    paint(&d,&cap,0,0,0,face->second,256,128);
    paint(&d,&eye,0,0,0,rim_colour(face),detail(&d,16),128);
}

/* Key, name, ring's two colours, plate's two, marks, hands, second hand;
   ring width, kind of marks, reflection. */
const DockClockFace dock_clock_faces[] = {
    {"chrome","Chrome",{{255,255,255},{80,85,95}},{{255,255,252},{196,200,208}},
        {30,32,38},{30,32,38},{215,45,40},38,DOCK_CLOCK_LINES,80},
    {"brass","Brass",{{255,226,150},{110,74,26}},{{40,66,110},{8,16,36}},
        {236,204,134},{222,208,176},{214,94,70},41,DOCK_CLOCK_DOTS,75},
    {"black","Black",{{150,154,164},{12,12,14}},{{52,54,60},{6,6,8}},
        {245,245,245},{214,218,226},{220,54,46},33,DOCK_CLOCK_LINES,65},
    {"pocket","Pocket Watch",{{255,232,160},{125,88,30}},{{255,252,240},{232,222,196}},
        {30,32,38},{28,44,100},{175,40,40},36,DOCK_CLOCK_ROMAN,65},
    {"sport","Sport",{{255,120,100},{110,8,14}},{{48,50,58},{6,6,10}},
        {245,245,245},{214,218,226},{222,186,40},38,DOCK_CLOCK_DIGITS,75},
    {"forest","Forest Green",{{74,128,92},{10,38,24}},{{250,244,222},{226,216,180}},
        {20,56,36},{20,56,36},{190,55,35},41,DOCK_CLOCK_DIGITS,55},
    {"phosphor","Phosphor",{{130,136,146},{12,12,14}},{{20,38,28},{2,8,5}},
        {110,255,150},{125,220,152},{205,214,210},33,DOCK_CLOCK_LINES,60},
    {"boing","Boing",{{0,0,0},{0,0,0}},{{226,24,34},{248,246,242}},
        {0,0,0},{214,218,226},{222,186,48},0,DOCK_CLOCK_BALL,60},
    {"matrix-amber","Matrix Amber",{{158,99,12},{158,99,12}},{{38,22,8},{8,5,2}},
        {255,160,20},{255,160,20},{0,0,0},0,DOCK_CLOCK_MATRIX,24},
    {"matrix-neon","Matrix Neon",{{25,143,146},{158,37,105}},{{20,10,40},{3,2,10}},
        {40,230,235},{255,60,170},{0,0,0},0,DOCK_CLOCK_MATRIX,24}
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
        dock_clock_dial(face,im,dock_art_extent(s,n));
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
    dock_clock_hands(face,&hands,dock_art_extent(s,hands.width),hour,minute);
    return 1;
}

int dock_clock_cache_show(DockCache *cache, const DockClockFace *face, const DockSettings *s, int level,
    int second)
{
    DockImage *shown, hands;
    if (level < 0 || level >= cache->levels) return 0;
    shown = &cache->image[level]; hands = layer(cache,level,2);
    memcpy(shown->pixels,hands.pixels,(size_t)hands.width*hands.height*4);
    dock_clock_second(face,shown,dock_art_extent(s,shown->width),second);
    return 1;
}
