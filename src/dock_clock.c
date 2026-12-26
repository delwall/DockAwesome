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
} Dial;

/* How far a point is inside a circle, in 1/256 px (negative: outside).
   Close to the edge that is (r*r-d*d)/2r, without a square root. */
static int inside(int x, int y, int r)
{
    return (r*r-x*x-y*y)*8/r;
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

/* The weight (0..256) of a layer covering part of 256 in the colour it
   gives over one of this alpha: all of part when that is opaque, more the
   more transparent it is. */
static int over(int alpha, int part)
{
    return alpha == 255 ? part : part ? part*255/mix(alpha,255,part) : 0;
}

/* Paint a colour under the reflection on a pixel of alpha above 0: alpha
   never falls. white: shine_at there. */
static void dab(unsigned char *p, const unsigned char *colour, int part, int white)
{
    int weight = over(p[3],part), c;
    for (c = 0; c < 3; ++c) p[c] = (unsigned char)mix(p[c],mix(colour[c],255,white),weight);
    if (p[3] != 255) p[3] = (unsigned char)mix(p[3],255,part);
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

/* Paint a stroke moved by (move_x, move_y) (1/16 px) in a colour under the
   reflection: opacity 0..256, edges soft over soft (1/256 px; 128 is plain
   antialiasing). Pixels of alpha 0 are left alone. */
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
            if (distance >= reach || !p[3]) continue;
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

static Dial make_dial(const DockClockFace *face, DockImage *image, int art)
{
    Dial d = {image,image->width*8,art*8*983/1000,0,0,0,face->shine};
    int plate = d.radius*(256-face->ring)/256;
    d.shine_x = plate*15/100; d.shine_y = plate*78/100; d.shine_radius = plate*5/4;
    return d;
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
            if (best && p[3]) dab(p,colour,best*opacity/256,shine_at(d,row,col*16+8-d->centre,line*16+8-d->centre));
        }
    }
}

/* The marks: a quarter's and another hour's stroke for each kind. */
static const Stroke quarter_mark[] = {{159,189,10,230}, {179,179,14,230}, {159,189,10,230}, {159,189,10,230}};
static const Stroke other_mark[] = {{174,189,6,230}, {179,179,7,230}, {182,189,4,230}, {182,189,4,230}};

static void paint_marks(const Dial *d, const DockClockFace *face)
{
    static const char *const text[2][4] = {{"12","3","6","9"}, {"XII","III","VI","IX"}};
    const Stroke *quarter = &quarter_mark[face->marks], *other = &other_mark[face->marks];
    int roman = face->marks == DOCK_CLOCK_ROMAN, n = d->image->width, i, pass;
    /* Numerals need a radius of 23 px: below, the quarters are ticks. */
    int numerals = (roman || face->marks == DOCK_CLOCK_DIGITS) && d->radius >= 23*16;
    /* All shadows first: none falls on a mark. */
    for (pass = 0; pass < 2; ++pass) {
        for (i = 0; i < 12; ++i) {
            const Stroke *s = i%3 ? other : quarter;
            if (numerals && !(i%3)) continue;
            if (pass) paint(d,s,i*60,0,0,face->mark,256,128);
            else shadow(d,s,i*60,8,80);
        }
        for (i = 0; i < 4 && numerals; ++i) {
            Segment segments[SEGMENT_MAX];
            int cap = d->radius*2*(roman ? 13 : 16)/100, least = roman ? 176 : 192, count;
            int away = d->radius*(roman ? 63 : 61)/100;
            int x = away*dock_clock_sin(i*180)/16384, y = -away*dock_clock_sin(i*180+180)/16384;
            count = numeral_segments(segments,text[roman][i],cap > least ? cap : least);
            if (pass) paint_numeral(d,segments,count,x,y,face->mark,256,128);
            else paint_numeral(d,segments,count,x+n*16*48/10000,y+n*16*8/1000,black,80*256/255,shadow_soft(d));
        }
    }
}

static void paint_hand(const Dial *d, const Stroke *s, int angle, int down, const unsigned char *colour)
{
    /* The highlight: a thin line two fifths of the half-width to the side. */
    Stroke line = {s->from,s->to,0,0};
    int side = s->half*d->radius/16*2/5, half = s->half*d->radius/16*11/40, c;
    unsigned char light[3];
    for (c = 0; c < 3; ++c) light[c] = (unsigned char)(colour[c] > 185 ? 255 : colour[c]+70);
    line.least = (short)half;
    shadow(d,s,angle,down,120);
    paint(d,s,angle,0,0,colour,256,128);
    paint(d,&line,angle,-side*dock_clock_sin(angle+180)/16384/16,-side*dock_clock_sin(angle)/16384/16,light,256,128);
}

/* Lay grey (0 or 255) over a colour with alpha. */
static void lay(int colour[4], int grey, int part)
{
    int weight = over(colour[3],part), c;
    for (c = 0; c < 3; ++c) colour[c] = mix(colour[c],grey,weight);
    colour[3] = mix(colour[3],255,part);
}

/* Ordered dither for RGB565, which truncates: 0..7, half of it for green. */
static const unsigned char dither[4][4] = {{0,4,1,5},{6,2,7,3},{1,5,0,4},{7,3,6,2}};

void dock_clock_dial(const DockClockFace *face, DockImage *image, int art)
{
    Dial d = make_dial(face,image,art);
    int n = image->width, r = d.radius, plate_r = r*(256-face->ring)/256;
    int bevel = face->bevel ? r*(256-(face->ring*141+128)/256)/256 : 0;
    int drop_x = n*16*12/1000, drop_y = n*16*4/100, drop_soft = n*256*56/1000;
    int inner_x = drop_x, inner_y = n*16*35/1000, inner_soft = n*256*4/100;
    int dome_x = plate_r*22/100, dome_y = plate_r*30/100, dome_r = plate_r*55/100, dome_soft = n*256*22/100;
    int x, y, c;
    unsigned char *p = image->pixels;
    for (y = 0; y < n; ++y) {
        int py = y*16+8-d.centre, row = shine_row(&d,py);
        for (x = 0; x < n; ++x, p += 4) {
            int px = x*16+8-d.centre;
            int disc = cover(inside(px,py,r)), drop = 0, colour[4] = {0,0,0,0}, alpha;
            if (disc < 256) {
                /* The nearest side of the image: the shadow ends there. */
                int side = d.centre-(abs(px) > abs(py) ? abs(px) : abs(py)), room = d.centre-r;
                drop = 135*soft_cover(inside(px-drop_x,py-drop_y,r),drop_soft)/256;
                if (side < room) drop = drop*side/room;
            }
            if (disc) {
                int on_plate = cover(inside(px,py,plate_r));
                /* 0..256 down the gradients; 217/256 of it over the image. */
                int bend = dock_clamp(128+(px+py)*181/256*217/(16*n),0,256);
                int fall = dock_clamp(128+(px*88+py*241)/256*217/(16*n),0,256);
                int turned = bevel ? cover(inside(px,py,bevel)) : 0;
                int recess = soft_cover(inside(px,py,plate_r),inner_soft)-
                    soft_cover(inside(px-inner_x,py-inner_y,plate_r),inner_soft);
                for (c = 0; c < 4; ++c) colour[c] = mix(face->plate[0][c],face->plate[1][c],fall);
                if (recess > 0) lay(colour,0,recess*face->inner/255);
                if (face->dome) lay(colour,255,soft_cover(inside(px+dome_x,py+dome_y,dome_r),dome_soft)*face->dome/255);
                lay(colour,255,shine_at(&d,row,px,py));
                for (c = 0; c < 4; ++c) {
                    int from = face->rim[0][c], to = face->rim[1][c];
                    colour[c] = mix(mix(mix(from,to,bend),mix(to,from,bend),turned),colour[c],on_plate);
                }
                if (disc == 256) for (c = 0; c < 3; ++c) {
                    int step = dither[y&3][x&3]*255/colour[3];
                    colour[c] += c == 1 ? step/2 : step;
                    if (colour[c] > 255) colour[c] = 255;
                }
            }
            alpha = disc*colour[3]+(256-disc)*drop;
            for (c = 0; c < 3; ++c) p[c] = alpha ? (unsigned char)(colour[c]*disc*colour[3]/alpha) : 0;
            /* Only the disc is opaque, however dark the shadow at its edge. */
            alpha = (alpha+128)/256;
            p[3] = (unsigned char)(disc < 256 && alpha > 254 ? 254 : alpha);
            if (!p[3]) p[0] = p[1] = p[2] = 0;
        }
    }
    paint_marks(&d,face);
}

void dock_clock_hands(const DockClockFace *face, DockImage *image, int art, int hour, int minute)
{
    static const Stroke hour_hand = {0,118,15,230}, minute_hand = {0,169,11,230};
    Dial d = make_dial(face,image,art);
    paint_hand(&d,&hour_hand,(hour%12)*60+minute,22,face->hand);
    paint_hand(&d,&minute_hand,minute*12,30,face->hand);
}

/* The steel ball over the hands' axis, lit from the top left. */
static void paint_ball(const Dial *d)
{
    static const Stroke ball = {0,0,22,320};
    int n = d->image->width, r = 22*d->radius/256, first, last, x, y;
    if (r < 20) r = 20;
    shadow(d,&ball,0,20,120);
    first = (d->centre-r-8)/16; last = (d->centre+r+8)/16;
    for (y = first; y <= last; ++y) for (x = first; x <= last; ++x) {
        int px = x*16+8-d->centre, py = y*16+8-d->centre, part = cover(inside(px,py,r));
        int fall = dock_clamp(128+(px+py)*66/r,0,256);
        unsigned char steel[3];
        steel[0] = steel[1] = (unsigned char)mix(255,90,fall); steel[2] = (unsigned char)mix(255,95,fall);
        if (part) dab(d->image->pixels+((size_t)y*n+x)*4,steel,part,0);
    }
}

void dock_clock_second(const DockClockFace *face, DockImage *image, int art, int second)
{
    static const Stroke second_hand = {-41,184,5,230};
    Dial d = make_dial(face,image,art);
    if (second >= 0) paint_hand(&d,&second_hand,second*12,42,face->second);
    paint_ball(&d);
}

/* Key, name, ring's two colours, plate's two, marks, hands, second hand;
   ring width, bevel, kind of marks; inner shadow, dome, reflection. */
const DockClockFace dock_clock_faces[] = {
    {"chrome","Chrome",{{255,255,255,255},{80,85,95,255}},{{255,255,252,255},{196,200,208,255}},
        {30,32,38},{30,32,38},{215,45,40},38,1,DOCK_CLOCK_LINES,140,0,80},
    {"lens","Glass Lens",{{225,228,235,200},{70,72,80,200}},{{80,84,96,170},{24,24,30,190}},
        {230,233,240},{222,226,233},{255,159,10},18,0,DOCK_CLOCK_LINES,140,70,110},
    {"brass","Brass",{{255,226,150,255},{110,74,26,255}},{{40,66,110,255},{8,16,36,255}},
        {236,204,134},{226,194,128},{230,100,75},41,1,DOCK_CLOCK_DOTS,140,0,75},
    {"black","Black",{{150,154,164,255},{12,12,14,255}},{{52,54,60,255},{6,6,8,255}},
        {245,245,245},{235,235,238},{255,60,50},33,1,DOCK_CLOCK_LINES,140,0,65},
    {"copper","Copper",{{255,196,160,255},{105,48,28,255}},{{250,240,224,255},{214,196,170,255}},
        {92,46,28},{92,46,28},{30,120,110},38,1,DOCK_CLOCK_LINES,140,0,70},
    {"racing","Racing Green",{{235,238,242,255},{70,76,84,255}},{{26,104,72,255},{4,40,30,255}},
        {240,236,214},{240,236,214},{255,170,40},33,1,DOCK_CLOCK_DIGITS,140,0,75},
    {"pocket","Pocket Watch",{{255,232,160,255},{125,88,30,255}},{{255,252,240,255},{232,222,196,255}},
        {30,32,38},{28,44,100},{175,40,40},36,1,DOCK_CLOCK_ROMAN,140,0,65},
    {"sport","Sport",{{255,120,100,255},{110,8,14,255}},{{48,50,58,255},{6,6,10,255}},
        {245,245,245},{245,245,245},{255,214,30},38,1,DOCK_CLOCK_DIGITS,140,0,75},
    {"frosted","Frosted Glass",{{255,255,255,210},{130,140,160,170}},{{255,255,255,125},{190,200,218,100}},
        {30,32,38},{30,32,38},{225,50,45},20,0,DOCK_CLOCK_LINES,80,110,130},
    {"forest","Forest Green",{{74,128,92,255},{10,38,24,255}},{{250,244,222,255},{226,216,180,255}},
        {20,56,36},{20,56,36},{190,55,35},41,1,DOCK_CLOCK_DIGITS,140,0,55},
    {"phosphor","Phosphor",{{130,136,146,255},{12,12,14,255}},{{20,38,28,255},{2,8,5,255}},
        {110,255,150},{120,255,160},{235,245,240},33,1,DOCK_CLOCK_LINES,140,0,60}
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
