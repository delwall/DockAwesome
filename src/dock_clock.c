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
   antialiasing). Mixing the colour and raising alpha by the same coverage
   keeps every alpha above 0, and pixels of alpha 0 are left alone. */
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
            int distance = abs(across)/1024, end, part, white, c;
            if (distance >= reach || !p[3]) continue;
            end = along/1024;
            end = end < from ? from-end : end > to ? end-to : 0;
            if (end >= reach) continue;
            if (end) distance = square_root(end*end+distance*distance);
            if (distance >= reach) continue;
            part = (reach-distance)*128/soft;
            if (part > most) part = most;
            part = part*opacity/256;
            white = shine_at(d,row,x*16+8-d->centre,y*16+8-d->centre);
            for (c = 0; c < 3; ++c) p[c] = (unsigned char)mix(p[c],mix(colour[c],255,white),part);
            if (p[3] != 255) p[3] = (unsigned char)mix(p[3],255,part);
        }
    }
}

/* "Chrome": a bevelled ring round a recessed, near-white face under glass.
   Fractions of the image's side are out of 1000, of the radius out of 256. */
enum { FACE = 218 /* the face's radius */, BEVEL = 235 /* where the ring turns */ };
static const unsigned char ink[3] = {30,32,38}, ink_light[3] = {100,102,108};
static const unsigned char red[3] = {215,45,40}, red_light[3] = {255,115,110}, black[3] = {0,0,0};

static Dial chrome_dial(DockImage *image, int art)
{
    Dial d = {image,image->width*8,art*8*983/1000,0,0,0,80};
    int face = d.radius*FACE/256;
    d.shine_x = face*15/100; d.shine_y = face*78/100; d.shine_radius = face*5/4;
    return d;
}

/* The black shadow of a stroke lying down/1000 of the image above the face. */
static void chrome_shadow(const Dial *d, const Stroke *s, int angle, int down, int alpha)
{
    int n = d->image->width, soft = n*256*24/1000;
    paint(d,s,angle,n*16*down*6/10000,n*16*down/1000,black,alpha*256/255,soft > 128 ? soft : 128);
}

static void chrome_ticks(const Dial *d)
{
    static const Stroke quarter = {159,189,10,230}, other = {174,189,6,230};
    int i;
    for (i = 0; i < 12; ++i) chrome_shadow(d,i%3 ? &other : &quarter,i*60,8,80);
    for (i = 0; i < 12; ++i) paint(d,i%3 ? &other : &quarter,i*60,0,0,ink,256,128);
}

static void chrome_hand(const Dial *d, const Stroke *s, int angle, int down,
    const unsigned char *colour, const unsigned char *light)
{
    /* The highlight: a thin line two fifths of the half-width to the side. */
    Stroke line = {s->from,s->to,0,0};
    int side = s->half*d->radius/16*2/5, half = s->half*d->radius/16*11/40;
    line.least = (short)half;
    chrome_shadow(d,s,angle,down,120);
    paint(d,s,angle,0,0,colour,256,128);
    paint(d,&line,angle,-side*dock_clock_sin(angle+180)/16384/16,-side*dock_clock_sin(angle)/16384/16,light,256,128);
}

/* Ordered dither for RGB565, which truncates: 0..7, half of it for green. */
static const unsigned char dither[4][4] = {{0,4,1,5},{6,2,7,3},{1,5,0,4},{7,3,6,2}};

static void chrome_face(DockImage *image, int art)
{
    static const short light[3] = {255,255,255}, dark[3] = {80,85,95};
    static const short high[3] = {255,255,252}, low[3] = {196,200,208};
    Dial d = chrome_dial(image,art);
    int n = image->width, r = d.radius, face = r*FACE/256, bevel = r*BEVEL/256;
    int shadow_x = n*16*12/1000, shadow_y = n*16*4/100, shadow_soft = n*256*56/1000;
    int inner_x = shadow_x, inner_y = n*16*35/1000, inner_soft = n*256*4/100, x, y, c;
    unsigned char *p = image->pixels;
    for (y = 0; y < n; ++y) {
        int py = y*16+8-d.centre, row = shine_row(&d,py);
        for (x = 0; x < n; ++x, p += 4) {
            int px = x*16+8-d.centre;
            int disc = cover(inside(px,py,r)), shadow = 0, colour[3] = {0,0,0}, alpha;
            if (disc < 256) {
                /* The nearest side of the image: the shadow ends there. */
                int side = d.centre-(abs(px) > abs(py) ? abs(px) : abs(py)), room = d.centre-r;
                shadow = 135*soft_cover(inside(px-shadow_x,py-shadow_y,r),shadow_soft)/256;
                if (side < room) shadow = shadow*side/room;
            }
            if (disc) {
                int on_face = cover(inside(px,py,face)), on_inner = cover(inside(px,py,bevel));
                /* 0..256 down the gradients; 217/256 of it over the image. */
                int bend = dock_clamp(128+(px+py)*181/256*217/(16*n),0,256);
                int fall = dock_clamp(128+(px*88+py*241)/256*217/(16*n),0,256);
                int recess = soft_cover(inside(px,py,face),inner_soft)-
                    soft_cover(inside(px-inner_x,py-inner_y,face),inner_soft);
                int white = shine_at(&d,row,px,py);
                recess = recess > 0 ? recess*140/255 : 0;
                for (c = 0; c < 3; ++c) {
                    int ring = mix(mix(light[c],dark[c],bend),mix(dark[c],light[c],bend),on_inner);
                    int plate = mix(mix(mix(high[c],low[c],fall),0,recess),255,white);
                    colour[c] = mix(ring,plate,on_face);
                }
            }
            alpha = disc*255+(256-disc)*shadow;
            for (c = 0; c < 3; ++c) p[c] = alpha ? (unsigned char)(colour[c]*disc*255/alpha) : 0;
            /* Only the disc is opaque, however dark the shadow at its edge. */
            alpha = (alpha+128)/256;
            p[3] = (unsigned char)(disc < 256 && alpha > 254 ? 254 : alpha);
            if (!p[3]) p[0] = p[1] = p[2] = 0;
        }
    }
    chrome_ticks(&d);
    /* Last, so the ticks' soft shadows are dithered too. */
    for (p = image->pixels, y = 0; y < n; ++y) for (x = 0; x < n; ++x, p += 4)
        if (p[3] == 255 && p[0] > ink[0]) for (c = 0; c < 3; ++c) {
            int v = p[c]+(c == 1 ? dither[y&3][x&3]/2 : dither[y&3][x&3]);
            p[c] = (unsigned char)(v > 255 ? 255 : v);
        }
}

static void chrome_hands(DockImage *image, int art, int hour, int minute)
{
    static const Stroke hour_hand = {0,118,15,230}, minute_hand = {0,169,11,230};
    Dial d = chrome_dial(image,art);
    chrome_hand(&d,&hour_hand,(hour%12)*60+minute,22,ink,ink_light);
    chrome_hand(&d,&minute_hand,minute*12,30,ink,ink_light);
}

/* The ball over the hands' axis, lit from the top left. */
static void chrome_ball(const Dial *d)
{
    static const Stroke ball = {0,0,22,320};
    int n = d->image->width, r = 22*d->radius/256, first, last, x, y, c;
    if (r < 20) r = 20;
    chrome_shadow(d,&ball,0,20,120);
    first = (d->centre-r-8)/16; last = (d->centre+r+8)/16;
    for (y = first; y <= last; ++y) for (x = first; x <= last; ++x) {
        static const unsigned char dark[3] = {90,90,95};
        unsigned char *p = d->image->pixels+((size_t)y*n+x)*4;
        int px = x*16+8-d->centre, py = y*16+8-d->centre, part = cover(inside(px,py,r));
        int fall = dock_clamp(128+(px+py)*66/r,0,256);
        if (part) for (c = 0; c < 3; ++c) p[c] = (unsigned char)mix(p[c],mix(255,dark[c],fall),part);
    }
}

static void chrome_second(DockImage *image, int art, int second)
{
    static const Stroke second_hand = {-41,184,5,230};
    Dial d = chrome_dial(image,art);
    if (second >= 0) chrome_hand(&d,&second_hand,second*12,42,red,red_light);
    chrome_ball(&d);
}

const DockClockFace dock_clock_faces[] = {
    {"chrome","Chrome",chrome_face,chrome_hands,chrome_second,0}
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
        face->dial(im,dock_art_extent(s,n));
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
    face->hands(&hands,dock_art_extent(s,hands.width),hour,minute);
    return 1;
}

int dock_clock_cache_show(DockCache *cache, const DockClockFace *face, const DockSettings *s, int level,
    int second)
{
    DockImage *shown, hands;
    if (level < 0 || level >= cache->levels) return 0;
    shown = &cache->image[level]; hands = layer(cache,level,2);
    memcpy(shown->pixels,hands.pixels,(size_t)hands.width*hands.height*4);
    face->second(shown,dock_art_extent(s,shown->width),second);
    if (face->glass) {
        free(cache->runs[level]);
        cache->runs[level] = dock_image_runs(shown);
    }
    return 1;
}
