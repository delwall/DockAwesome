#include "dock_clock.h"
#include "dock_compose.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const DockClockFace *const chrome = &dock_clock_faces[0];

/* The default dock, zooming at least to this box. */
static DockSettings settings_for(int box)
{
    DockSettings s = dock_settings_default();
    if (s.max_size < box) s.max_size = box;
    return s;
}

/* hour -1: the bare dial. */
static DockImage draw(const DockClockFace *face, int box, int hour, int minute, int second)
{
    DockImage im = {box,box,malloc((size_t)box*box*4)};
    DockSettings s = settings_for(box);
    assert(im.pixels);
    memset(im.pixels,0x5a,(size_t)box*box*4); /* every pixel is written */
    dock_clock_dial(face,&im,&s);
    if (hour >= 0) {
        dock_clock_hands(face,&im,&s,hour,minute);
        dock_clock_second(face,&im,&s,second);
    }
    return im;
}

static const unsigned char *at(const DockImage *im, int x, int y)
{
    return im->pixels+((size_t)y*im->width+x)*4;
}

/* T1 */
static void test_sine(void)
{
    int a;
    assert(dock_clock_sin(0) == 0);
    assert(dock_clock_sin(1) == 143);
    assert(dock_clock_sin(60) == 8192);
    assert(dock_clock_sin(90) == 11585);
    assert(dock_clock_sin(120) == 14189);
    assert(dock_clock_sin(180) == 16384);
    for (a = 0; a < 720; ++a) {
        int s = dock_clock_sin(a), c = dock_clock_sin(a+180), one = (s*s+c*c)/16384;
        assert(one >= 16380 && one <= 16388);
        assert(dock_clock_sin(-a) == -s);
        assert(dock_clock_sin(a+720) == s && dock_clock_sin(a-720) == s && dock_clock_sin(a-7200) == s);
    }
}

/* T2: the helpers against what dock_cache_build does with square artwork. */
static void test_geometry(void)
{
    DockSettings s = dock_settings_default();
    int pass, l;
    for (pass = 0; pass < 2; ++pass) {
        DockImage source = {64,64,malloc(64*64*4)};
        DockCache cache;
        assert(source.pixels);
        memset(source.pixels,255,64*64*4);
        if (pass) { s.base_size = 72; s.max_size = 144; }
        memset(&cache,0,sizeof(cache));
        assert(dock_cache_build(&cache,&source,&s));
        for (l = 0; l < s.levels; ++l) {
            const DockImage *im = &cache.image[l];
            int n = im->width, left = n, top = n, right = -1, bottom = -1, x, y, extent;
            for (y = 0; y < n; ++y) for (x = 0; x < n; ++x) if (at(im,x,y)[3]) {
                if (x < left) left = x;
                if (x > right) right = x;
                if (y < top) top = y;
                if (y > bottom) bottom = y;
            }
            extent = dock_art_extent(&s,n);
            assert(dock_level_size(&s,l) == n && im->height == n);
            assert(right-left+1 == extent && bottom-top+1 == extent);
            assert(left == (n-extent)/2 && top == (n-extent)/2);
        }
        dock_cache_free(&cache);
        free(source.pixels);
    }
}

/* T3: the disc's centre is the box's at both parities. */
static void test_dial(void)
{
    int f, n;
    for (f = 0; f < dock_clock_face_count; ++f) for (n = 32; n <= 192; ++n) {
        const DockClockFace *face = &dock_clock_faces[f];
        DockImage im = draw(face,n,-1,0,-1);
        int last = n-1, x, y, opaque = 0;
        assert(!at(&im,0,0)[3] && !at(&im,last,0)[3] && !at(&im,0,last)[3] && !at(&im,last,last)[3]);
        for (y = 0; y < n; ++y) for (x = 0; x < n; ++x) {
            int full = at(&im,x,y)[3] == 255;
            opaque += full;
            /* The terminal's case is narrower, and may be half a pixel aside: T27. */
            if (face->shape != DOCK_CLOCK_SQUARE) assert(full == (at(&im,last-x,y)[3] == 255) && full == (at(&im,x,last-y)[3] == 255) &&
                full == (at(&im,y,x)[3] == 255));
        }
        /* pi*0.45^2 = 0.64 of the box, less the antialiased edge; a square is
           0.86^2 = 0.74. */
        if (face->shape) assert(opaque > n*n*9/20 && opaque < n*n*3/4);
        else assert(opaque > n*n/2 && opaque < n*n*13/20);
        /* The shadow falls down and fades out inside the box. */
        assert((at(&im,n/2,last-1)[3] >= at(&im,n/2,1)[3] || face->shape == DOCK_CLOCK_SQUARE) && at(&im,n/2,last)[3] < 24);
        free(im.pixels);
    }
}

/* T23: discs are 3 to 4 % larger than the terminal's panel, the two tiles
   smaller, to look alike; and at no size of any dock is the shadow cut off at
   the image's border, where it would show as a line. */
static void test_balance(void)
{
    static const int docks[][2] = {{32,64},{36,68},{48,96},{72,144},{96,192}};
    int f, b, l, i;
    for (f = 0; f < dock_clock_face_count; ++f) {
        DockImage im = draw(&dock_clock_faces[f],192,-1,0,-1);
        int across = 0, terminal;
        for (i = 0; i < 192; ++i) across += at(&im,i,96)[3] == 255;
        free(im.pixels);
        im = draw(&dock_clock_faces[dock_clock_face_index("terminal")],192,-1,0,-1);
        for (terminal = i = 0; i < 192; ++i) terminal += at(&im,96,i)[3] == 255; /* its height */
        free(im.pixels);
        if (dock_clock_faces[f].shape == DOCK_CLOCK_ROUND) assert(across*100 >= terminal*102 && across*100 <= terminal*105);
        if (dock_clock_faces[f].shape == DOCK_CLOCK_TILE) assert(across*100 >= terminal*91 && across*100 <= terminal*95);
        for (b = 0; b < (int)(sizeof(docks)/sizeof(*docks)); ++b) {
            DockSettings s = dock_settings_default();
            s.base_size = docks[b][0]; s.max_size = docks[b][1];
            for (l = 0; l < s.levels; ++l) {
                int n = dock_level_size(&s,l), most = 0;
                im.width = im.height = n; im.pixels = malloc((size_t)n*n*4);
                assert(im.pixels);
                dock_clock_dial(&dock_clock_faces[f],&im,&s);
                for (i = 0; i < n; ++i) {
                    if (at(&im,i,0)[3] > most) most = at(&im,i,0)[3];
                    if (at(&im,i,n-1)[3] > most) most = at(&im,i,n-1)[3];
                    if (at(&im,0,i)[3] > most) most = at(&im,0,i)[3];
                    if (at(&im,n-1,i)[3] > most) most = at(&im,n-1,i)[3];
                }
                if (most >= 24) fprintf(stderr,"%s at %d of %d px: alpha %d at the border\n",dock_clock_faces[f].key,n,s.base_size,most);
                assert(most < 24);
                free(im.pixels);
            }
        }
    }
}

/* T24: at rest Blocks Pop's hands darken the dial far more than their light
   edge lightens it, for a dark hand to be read at every angle. */
static void test_dark_hands(void)
{
    const DockClockFace *face = &dock_clock_faces[dock_clock_face_index("blocks-sunset")];
    DockImage bare = draw(face,32,-1,0,-1);
    int minute, i, dark = 0, light = 0;
    for (minute = 0; minute < 720; minute += 7) {
        DockImage im = draw(face,32,minute/60,minute%60,-1);
        for (i = 0; i < 32*32; ++i) {
            const unsigned char *p = im.pixels+i*4, *q = bare.pixels+i*4;
            int more = p[0]+p[1]*2+p[2]-q[0]-q[1]*2-q[2];
            if (more > 0) light += more/4; else dark -= more/4;
        }
        free(im.pixels);
    }
    if (light*100 >= dark*30) fprintf(stderr,"hands on blocks: %d darker, %d lighter\n",dark,light);
    assert(light*100 < dark*30);
    free(bare.pixels);
}

/* T25: Night Panel's second hand is light, a deep green, nowhere paler than the numerals: in a revolution it
   darkens nothing under it, stays in its own direction, and what it leaves
   comes back exactly. */
static void test_panel_second(void)
{
    const DockClockFace *face = &dock_clock_faces[dock_clock_face_index("sport")];
    DockSettings s = dock_settings_default();
    DockCache cache;
    int level, second, i;
    for (i = 0; i < 3; ++i) assert(face->second[i] < face->mark[i]);
    assert(dock_clock_cache_build(&cache,face,&s));
    for (level = 0; level < s.levels; level += s.levels > 8 ? 8 : 1) {
        int n = dock_level_size(&s,level);
        size_t size = (size_t)n*n*4;
        unsigned char *before = malloc(size);
        assert(before);
        assert(dock_clock_cache_hands(&cache,face,&s,level,10,9) && dock_clock_cache_show(&cache,face,&s,level,-1));
        memcpy(before,cache.image[level].pixels,size);
        for (second = 0; second < 60; ++second) {
            int sine = dock_clock_sin(second*12), cosine = dock_clock_sin(second*12+180), lit = 0;
            const unsigned char *p = cache.image[level].pixels, *q = before;
            assert(dock_clock_cache_show(&cache,face,&s,level,second));
            for (i = 0; i < n*n; ++i, p += 4, q += 4) {
                /* From the centre in half pixels: along the hand and beside it. */
                int x = i%n*2+1-n, y = i/n*2+1-n, along = (x*sine-y*cosine)/16384, beside = abs(x*cosine+y*sine)/16384;
                assert(p[3] == q[3] && p[1]+30 >= q[1]);
                if (memcmp(p,q,4)) assert(beside <= 4+n/8 && along >= -n/4);
                /* Green, but for its soft edge on an orange needle or tick. */
                if (p[1] > q[1]+60) { ++lit; assert(q[0] > q[1]+16 || (p[1] > p[0]+20 && p[1] > p[2]+20 && p[0] <= face->mark[0]+4 && p[2] <= face->mark[2]+4)); }
            }
            /* Over another needle, at 9 and 51, there is less to light. */
            assert(lit >= n/6 || abs(second-9) < 3 || abs(second-51) < 3);
        }
        assert(dock_clock_cache_show(&cache,face,&s,level,-1));
        assert(!memcmp(before,cache.image[level].pixels,size));
        free(before);
    }
    dock_cache_free(&cache);
}

/* T26: Pocket Watch's hands have a ring, and the dial shows through it, from
   the owner's full zoom up; at rest they are plain. Whatever a level showed
   before, no part of a hand, ring or second hand is left behind. */
static void test_watch_hands(void)
{
    static const int boxes[] = {68,144,192};
    const DockClockFace *face = &dock_clock_faces[dock_clock_face_index("pocket")];
    /* A hole has the hand's soft shadow in it. 1/256 of the radius: the rings' middles, and the middle of their walls. */
    static const int middle[2] = {81,156}, wall[2] = {22,18};
    DockSettings s = dock_settings_default();
    DockCache cache;
    int b, i, c, side, level, minute;
    for (b = 0; b < (int)(sizeof(boxes)/sizeof(*boxes)); ++b) for (i = 0; i < 2; ++i) {
        /* The hour hand to 8, the minute hand to 20: no numeral there. */
        int n = boxes[b], angle = i ? 240 : 480, radius = n*86/192;
        DockImage bare = draw(face,n,-1,0,-1), im = i ? draw(face,n,12,20,-1) : draw(face,n,8,0,-1);
        for (side = -1; side <= 1; ++side) {
            int along = radius*256*middle[i]/256, across = radius*side*wall[i];
            int x = (n*128+(along*(dock_clock_sin(angle)/64)-across*(dock_clock_sin(angle+180)/64))/256)/256;
            int y = (n*128-(along*(dock_clock_sin(angle+180)/64)+across*(dock_clock_sin(angle)/64))/256)/256;
            const unsigned char *p = at(&im,x,y), *q = at(&bare,x,y);
            int off = 0;
            for (c = 0; c < 3; ++c) if (abs(p[c]-q[c]) > off) off = abs(p[c]-q[c]);
            if (side ? off < 120 : off > 100) fprintf(stderr,"%d px, hand %d, side %d: %d off the dial\n",n,i,side,off);
            assert(side ? off >= 120 : off <= 100);
        }
        free(bare.pixels); free(im.pixels);
    }
    assert(dock_clock_cache_build(&cache,face,&s));
    for (level = 0; level < s.levels; level += s.levels > 8 ? 8 : 1)
        for (minute = 0; minute < 720; minute += 7) {
            int n = dock_level_size(&s,level);
            DockImage fresh = {n,n,malloc((size_t)n*n*4)};
            assert(fresh.pixels);
            assert(dock_clock_cache_hands(&cache,face,&s,level,minute/60,minute%60));
            assert(dock_clock_cache_show(&cache,face,&s,level,minute%60));
            dock_clock_dial(face,&fresh,&s);
            dock_clock_hands(face,&fresh,&s,minute/60,minute%60);
            dock_clock_second(face,&fresh,&s,minute%60);
            assert(!memcmp(fresh.pixels,cache.image[level].pixels,(size_t)n*n*4));
            free(fresh.pixels);
        }
    dock_cache_free(&cache);
}

/* T10: ring up left and down right, face low and high, at 192 px as the
   sketches have them; alpha 255 where theirs is 235 or more. */
static void test_colours(void)
{
    static const unsigned char want[][4][4] = {
        {{228,228,230,255},{109,113,122,255},{220,221,227,255},{233,233,235,255}},
        {{235,210,140,255},{147,112,52,255},{242,233,213,255},{248,242,228,255}},
        {{0}} /* the panel: T15 */
    };
    static const unsigned char spot[4][2] = {{40,40},{151,151},{125,125},{100,62}};
    int f, i, c;
    /* The ball and the squares, last, have their own tests below. */
    const int rings = (int)(sizeof(want)/sizeof(*want));
    assert(rings == dock_clock_face_index("boing") && dock_clock_faces[rings].picture == DOCK_CLOCK_BALL);
    for (f = 0; f < rings && want[f][0][3]; ++f) {
        DockImage im = draw(&dock_clock_faces[f],192,-1,0,-1);
        for (i = 0; i < 4; ++i) {
            const unsigned char *p = at(&im,spot[i][0],spot[i][1]);
            for (c = 0; c < 4; ++c) if (abs(p[c]-want[f][i][c]) > 10) {
                fprintf(stderr,"%s, pixel %d,%d: %d,%d,%d,%d, expected about %d,%d,%d,%d\n",dock_clock_faces[f].key,
                    spot[i][0],spot[i][1],p[0],p[1],p[2],p[3],want[f][i][0],want[f][i][1],want[f][i][2],want[f][i][3]);
                assert(0);
            }
        }
        free(im.pixels);
    }
}

/* T13: the ball is bright, lit from the top left; its checks are red and
   white. */
static void test_ball(void)
{
    DockImage im = draw(&dock_clock_faces[dock_clock_face_index("boing")],192,-1,0,-1);
    const unsigned char *lit = at(&im,60,120), *dark = at(&im,140,90), *red = at(&im,105,62), *low = at(&im,110,150);
    int c;
    for (c = 0; c < 3; ++c) assert(lit[c] > dark[c]+15);
    assert(abs(lit[0]-lit[1]) < 20 && abs(dark[0]-dark[1]) < 20);
    assert(red[0] > red[1]+50 && low[0] > low[1]+20 && red[0] > low[0]+30);
    assert(lit[1] > 150);
    free(im.pixels);
}

static int same(const DockImage *a, const DockImage *b)
{
    return !memcmp(a->pixels,b->pixels,(size_t)a->width*a->height*4);
}

/* T14: the terminal shows the day's 24 hours in ten different digits,
   ignores seconds, and has the hours over the minutes, each in its exact
   colour. It is green alone: hardly any red or blue is left in RGB565. */
static void test_terminal(void)
{
    static const int boxes[] = {32,36,68,192};
    const DockClockFace *face = &dock_clock_faces[dock_clock_face_index("terminal")];
    size_t b;
    int i, j;
    assert(face->marks == DOCK_CLOCK_TERMINAL);
    for (b = 0; b < sizeof(boxes)/sizeof(*boxes); ++b) {
        int n = boxes[b], x, y, hours = 0, minutes = 0, stray = 0;
        DockImage digit[10], one = draw(face,n,1,0,-1), other = draw(face,n,13,0,-1);
        for (i = 0; i < 10; ++i) {
            digit[i] = draw(face,n,0,i,i);
            for (j = 0; j < i; ++j) assert(!same(&digit[i],&digit[j]));
        }
        assert(!same(&one,&other) && !same(&one,&digit[0]));
        free(other.pixels);
        other = draw(face,n,1,0,30);
        assert(same(&one,&other));
        free(one.pixels); free(other.pixels);
        for (i = 0; i < 10; ++i) free(digit[i].pixels);
        one = draw(face,n,8,8,-1);
        if (n == 36) { /* a dock of 36 px at rest: whole pixels there, not in a zoom from 32 */
            DockSettings s = settings_for(68);
            s.base_size = n;
            dock_clock_dial(face,&one,&s);
            dock_clock_hands(face,&one,&s,8,8);
        }
        for (y = 0; y < n; ++y) for (x = 0; x < n; ++x) {
            const unsigned char *p = at(&one,x,y);
            if (p[3] != 255) continue;
            assert(p[0] < 8 && p[2] < 32 && p[2] <= p[1]);
            /* The bevel goes through the digits' colours. */
            if (x < n/9 || y < n/9 || x >= n-n/9 || y >= n-n/9) continue;
            if (!memcmp(p,face->mark,3)) ++*(y < n/2 ? &hours : &stray);
            if (!memcmp(p,face->hand,3)) { ++minutes; assert(y >= n/2-1); }
        }
        /* An edge of something brighter may have the hours' colour. */
        assert(hours > n*n/65 && minutes > n*n/65 && stray < n/8); /* 1 px strokes at 36 px */
        free(one.pixels);
    }
}

/* The edges, 1/256 px from the centre, of the minutes' digits in one level, or
   of the hours' mirrored to below the middle: left, right, top (from the middle down) and bottom. The first pixels count
   by how much of them is covered, against the glow just outside, 3/8. */
static void digit_box(const DockImage *im, const DockSettings *s, int hours, int green, int box[4])
{
    /* first: the first whole pixel inside the frame, 1/13 of half the panel
       or 1.5 px. */
    int n = im->width, r = n*8*(s->base_size-2*DOCK_ICON_INSET)/s->base_size*983/1000;
    int first = (n*8-r+(r/13 > 24 ? r/13 : 24)+15)/16, side, i, k, glow = green*3/8;
    for (side = 0; side < 4; ++side) for (i = side == 2 ? n/2 : first+n/16; i < n; ++i) {
        int most = 0, line = side%2 ? n-1-i : i, part;
        for (k = n/2+(side < 2); k < n-first-n/12; ++k) { /* not the round corner */
            int x = side < 2 ? line : k, y = side < 2 ? k : line;
            const unsigned char *p = at(im,x,hours ? n-1-y : y);
            if (p[1] <= most) continue;
            most = p[1];
        }
        part = (most-glow)*256/(green-glow);
        if (part <= 32) continue;
        part = part > 256 ? 256 : part;
        box[side] = side%2 ? line*256+part-n*128 : (line+1)*256-part-n*128;
        break;
    }
}

/* T17: the terminal's digits grow evenly in a zoom: from level to level no
   edge strays half a pixel from the straight line between its places at rest
   and at full zoom, none turns back, and they stay in the middle.
   A scanline over an edge misleads digit_box by up to 71/256 px (without the
   lines all is within 60). */
static void test_zoom(void)
{
    static const int sizes[][2] = {{32,64},{36,68},{41,77},{72,144}};
    const DockClockFace *face = &dock_clock_faces[dock_clock_face_index("terminal")];
    size_t i;
    int l, k;
    for (i = 0; i < sizeof(sizes)/sizeof(*sizes); ++i) {
        DockSettings s = dock_settings_default();
        int first[4] = {0}, last[4] = {0}, before[4] = {0}, pass;
        s.base_size = sizes[i][0]; s.max_size = sizes[i][1];
        for (pass = 0; pass < 2; ++pass) for (l = 0; l < s.levels; ++l) {
            int n = dock_level_size(&s,l), box[4] = {0}, rest = s.base_size, full = s.max_size;
            DockImage im;
            if (!pass && l && l < s.levels-1) continue;
            im.width = im.height = n;
            im.pixels = malloc((size_t)n*n*4);
            assert(im.pixels);
            dock_clock_dial(face,&im,&s);
            dock_clock_hands(face,&im,&s,0,0);
            digit_box(&im,&s,0,face->hand[1],box);
            free(im.pixels);
            for (k = 0; k < 4; ++k) {
                int even = first[k]+(last[k]-first[k])*(n-rest)/(full-rest);
                if (!pass) { if (l) last[k] = box[k]; else first[k] = box[k]; continue; }
                if (abs(box[k]-even) >= 128 || (l && abs(box[k]) < abs(before[k])-76)) {
                    fprintf(stderr,"terminal, %d to %d px, at %d: side %d at %d/256 px, before %d, expected about %d\n",
                        rest,full,n,k,box[k],before[k],even);
                    assert(0);
                }
                before[k] = box[k];
            }
            /* In the middle, or half a pixel before it, at rest and at full zoom. */
            if (pass) assert(abs(box[0]+box[1]-(first[0]+first[1])-(last[0]+last[1]-first[0]-first[1])*(n-rest)/(full-rest)) <= 64);
            /* A digit is about 0.8 as wide as tall, so two with their gap twice. */
            {
                int wide = box[1]-box[0], tall = box[3]-box[2];
                if (wide*100 < tall*170 || wide*100 > tall*230) fprintf(stderr,"terminal, %d px: digits %d by %d\n",n,wide,tall);
                assert(wide*100 >= tall*170 && wide*100 <= tall*230);
            }
        }
    }
}

/* T27: every digit is drawn as wide as the others, so at every level both rows
   have the same columns whatever the time, in the middle of the case; the
   hours are the brighter row. Exact at rest and at full zoom; between,
   none is wider than the 0. */
static void test_columns(void)
{
    static const int sizes[][2] = {{32,64},{36,68},{41,77},{72,144}};
    const DockClockFace *face = &dock_clock_faces[dock_clock_face_index("terminal")];
    size_t i;
    int l, digit, row, k;
    assert(face->mark[1] > face->hand[1]+50);
    /* The case's corner is as round as Midnight's: how far in along the diagonal? */
    {
        DockImage im = draw(face,192,-1,0,-1);
        int side = 0, in = 0;
        while (at(&im,side,96)[3] != 255) ++side;
        while (at(&im,in,in)[3] != 255) ++in;
        if (in-side < 9 || in-side > 13) fprintf(stderr,"terminal: the corner is %d px in\n",in-side);
        assert(in-side >= 9 && in-side <= 13);
        free(im.pixels);
    }
    for (i = 0; i < sizeof(sizes)/sizeof(*sizes); ++i) {
        DockSettings s = dock_settings_default();
        s.base_size = sizes[i][0]; s.max_size = sizes[i][1];
        for (l = 0; l < s.levels; ++l) {
            int n = dock_level_size(&s,l), all[2][4] = {{0}}, off = l && l < s.levels-1 ? 176 : 8, whole = off == 8;
            int edge[4] = {n,0,n,0}, x, y; /* the case: left, right, top, bottom */
            DockImage im = {n,n,malloc((size_t)n*n*4)};
            assert(im.pixels);
            for (digit = 0; digit < 10; ++digit) {
                int box[2][4] = {{0}};
                dock_clock_dial(face,&im,&s);
                dock_clock_hands(face,&im,&s,digit*11,digit*11); /* 88:88 too: a digit in every place */
                for (row = 0; row < 2; ++row) {
                    digit_box(&im,&s,!row,row ? face->hand[1] : face->mark[1],box[row]);
                    if (!digit) memcpy(all[row],box[row],sizeof(all[row]));
                    if (!digit && row) assert(abs(all[0][0]-all[1][0]) <= off && abs(all[0][1]-all[1][1]) <= off);
                    for (k = 0; k < 4; ++k) {
                        /* A scanline may dim a bar's edge. Between, a
                           thin bar over two rows seems shorter, never longer. */
                        int most = k > 1 && off < 128 ? 128 : off;
                        int out = k%2 ? box[row][k]-all[row][k] : all[row][k]-box[row][k];
                        if (out > most || (whole && out < -128)) fprintf(stderr,"terminal, %d of %d px: %d in row %d, side %d at %d/256 px, not %d\n",
                            n,s.base_size,digit,row,k,box[row][k],all[row][k]);
                        assert(out <= most && (!whole || out >= -128));
                    }
                }
            }
            /* The case: as much room to the left as to the right of the digits, and
               over as under them; narrower than high by what the digits' gap lost. */
            for (y = 0; y < n; ++y) for (x = 0; x < n; ++x) if (at(&im,x,y)[3] == 255) {
                if (x < edge[0]) edge[0] = x;
                if (x+1 > edge[1]) edge[1] = x+1;
                if (y < edge[2]) edge[2] = y;
                if (y+1 > edge[3]) edge[3] = y+1;
            }
            for (k = 0; k < 4; ++k) edge[k] = edge[k]*256-n*128;
            /* The owner's size at rest: 7 px digits 3 px apart, 3 px between the
               rows, and 6 px to each side in a case of 29 by 31. */
            if (whole && n == 36)
                assert(all[0][1]-all[0][0] == 17*256 && all[0][2]+all[1][2] == 3*256 &&
                    edge[1]-edge[0] == 29*256 && edge[3]-edge[2] == 31*256);
            {
                int left = all[0][0]-edge[0], right = edge[1]-all[0][1], over = -all[0][3]-edge[2], under = edge[3]-all[1][3];
                int corner = n*128*(s.base_size-2*DOCK_ICON_INSET)/s.base_size*983/1000*44/100;
                int most = whole ? 8 : 300, high = edge[3]-edge[2], wide = edge[1]-edge[0];
                if (abs(left-right) > most || abs(over-under) > (whole ? 264 : 400) || wide > high+256 || high-wide > n*8+512)
                    fprintf(stderr,"terminal, %d of %d px: case %d by %d, room %d %d %d %d\n",n,s.base_size,wide,high,left,right,over,under);
                assert(abs(left-right) <= most && abs(over-under) <= (whole ? 264 : 400));
                assert(wide <= high+256 && high-wide <= n*8+512);
                /* Clear of the round corners by a pixel. */
                if (corner > left && corner > under)
                    assert((corner-left)*(corner-left)+(corner-under)*(corner-under) < (corner-256)*(corner-256));
            }
            free(im.pixels);
        }
    }
}

/* T18: nothing pops up in a zoom: averaged over an eighth of its side each
   way, no part of a dial changes by a tenth from one level to the next. */
static void test_steps(void)
{
    int f, l, i, c;
    for (f = 0; f < dock_clock_face_count; ++f) {
        DockSettings s = dock_settings_default();
        int before[64][3] = {{0}}, most = 0;
        s.base_size = 36; s.max_size = 68;
        for (l = 0; l < s.levels; ++l) {
            int n = dock_level_size(&s,l), sum[64][4] = {{0}}, x, y;
            DockImage im = {n,n,malloc((size_t)n*n*4)};
            assert(im.pixels);
            dock_clock_dial(&dock_clock_faces[f],&im,&s);
            for (i = 0; i < 64; ++i) {
                /* Eighths of the side, to eighths of a pixel. */
                int left = i%8*n, top = i/8*n;
                for (y = top/8; y*8 < top+n; ++y) for (x = left/8; x*8 < left+n; ++x) {
                    int wide = (x*8+8 < left+n ? x*8+8 : left+n)-(x*8 > left ? x*8 : left);
                    int high = (y*8+8 < top+n ? y*8+8 : top+n)-(y*8 > top ? y*8 : top);
                    const unsigned char *p = at(&im,x,y);
                    for (c = 0; c < 3; ++c) sum[i][c] += p[c]*p[3]/255*wide*high;
                    sum[i][3] += wide*high;
                }
            }
            free(im.pixels);
            for (i = 0; i < 64; ++i) for (c = 0; c < 3; ++c) {
                int mean = sum[i][c]/sum[i][3];
                if (l && abs(mean-before[i][c]) > most) most = abs(mean-before[i][c]);
                before[i][c] = mean;
            }
        }
        if (most > 20) fprintf(stderr,"%s: a part changes by %d from one level to the next\n",dock_clock_faces[f].key,most);
        assert(most <= 20);
    }
}

/* T20: midnight has no marks at rest, all of them at full zoom. */
static void test_midnight_marks(void)
{
    const DockClockFace *face = &dock_clock_faces[dock_clock_face_index("midnight")];
    DockImage im = draw(face,36,-1,0,-1);
    int x, y, i;
    for (y = 20; y < 30; ++y) for (x = 7; x < 29; ++x) assert(at(&im,x,y)[0] < 110);
    free(im.pixels);
    im = draw(face,68,-1,0,-1);
    /* Every hour and quarter stands close to the frame, corners too. */
    for (i = 0; i < 12; ++i) {
        int sine = dock_clock_sin(i*60), cosine = dock_clock_sin(i*60+180), k, most = 0;
        /* 25 px out along the straight sides, more towards the corners. */
        int far = 25*16384/(abs(sine) > abs(cosine) ? abs(sine) : abs(cosine));
        for (k = far-3; k <= far; ++k) for (y = -1; y <= 0; ++y) for (x = -1; x <= 0; ++x) {
            const unsigned char *p = at(&im,34+x+k*sine/16384,34+y-k*cosine/16384);
            if (p[0] > most) most = p[0];
        }
        if (most <= 180) fprintf(stderr,"midnight: %d o'clock is %d\n",i,most);
        assert(most > 180);
    }
    free(im.pixels);
}

/* T21: every mark of the blocks is light, on a dark outline. */
static void test_block_marks(void)
{
    const DockClockFace *face = &dock_clock_faces[dock_clock_face_index("blocks-sunset")];
    DockImage im;
    int i;
    im = draw(face,36,-1,0,-1);
    for (i = 0; i < 4; ++i) {
        const unsigned char *p = at(&im,18+11*dock_clock_sin(i*180)/16384,18-11*dock_clock_sin(i*180+180)/16384);
        assert(p[0] > 180 && p[1] > 180 && p[2] > 160);
    }
    free(im.pixels);
    /* All twelve hours alike on the four colours: white, a dark outline
       beside it. */
    im = draw(face,144,-1,0,-1);
    for (i = 0; i < 12; ++i) {
        int sine = dock_clock_sin(i*60), cosine = dock_clock_sin(i*60+180), k, w, most = 0, least = 255;
        for (k = 40; k < 56; ++k) for (w = -6; w <= 6; ++w) {
            const unsigned char *p = at(&im,72+(k*sine+w*cosine)/16384,72+(w*sine-k*cosine)/16384);
            int low = p[0] < p[1] ? p[0] : p[1], high = p[0] > p[1] ? p[0] : p[1];
            if (p[2] < low) low = p[2];
            if (p[2] > high) high = p[2];
            if (low > most) most = low;
            if (high < least) least = high;
        }
        if (most <= 220 || least >= 110) fprintf(stderr,"blocks: %d o'clock is %d on %d\n",i,most,least);
        assert(most > 220 && least < 110);
    }
    free(im.pixels);
}

/* T22: frames top and bottom, grounds high and low at 192 px, as in the
   sketch: midnight's sky and near mountains. */
static void test_frames(void)
{
    static const struct { const char *key; unsigned char line[2], want[4][3]; } frames[] = {
        {"midnight",{22,169},{{252,221,153},{102,71,40},{49,54,89},{18,20,46}}}
    };
    size_t i;
    int k, c;
    for (i = 0; i < sizeof(frames)/sizeof(*frames); ++i) {
        DockImage im = draw(&dock_clock_faces[dock_clock_face_index(frames[i].key)],192,-1,0,-1);
        for (k = 0; k < 4; ++k) {
            const unsigned char *p = k < 2 ? at(&im,96,frames[i].line[k]) : at(&im,80,k == 2 ? 50 : 160);
            for (c = 0; c < 3; ++c) if (abs(p[c]-frames[i].want[k][c]) > 20) {
                fprintf(stderr,"%s, spot %d: %d,%d,%d\n",frames[i].key,k,p[0],p[1],p[2]);
                assert(0);
            }
        }
        free(im.pixels);
    }
}

/* The strongest green, or orange, close to a place on a night panel of 192 px:
   distance in 1/100 of the radius. */
static int panel_light(const DockImage *im, int angle, int distance, int near, int orange)
{
    int x0 = 96+dock_clock_sin(angle)*distance/100*83/16384, y0 = 96-dock_clock_sin(angle+180)*distance/100*83/16384, x, y, most = 0;
    for (y = y0-near; y <= y0+near; ++y) for (x = x0-near; x <= x0+near; ++x) {
        const unsigned char *p = at(im,x,y);
        int light = orange ? p[0]-p[1] : p[1]-p[0];
        if (light > most) most = light;
    }
    return most;
}

/* T29: the terminal's scanlines dim the screen, never the frame round it. A
   pixel that the digits' layer darkens is a scanline's. */
static void test_scanlines(void)
{
    const DockClockFace *face = &dock_clock_faces[dock_clock_face_index("terminal")];
    int n, x, y;
    for (n = 36; n <= 178; ++n) {
        DockImage bare = draw(face,n,-1,0,-1), shown = draw(face,n,20,34,-1);
        int edge[4] = {n,0,n,0}, half, corner, frame, dimmed = 0;
        for (y = 0; y < n; ++y) for (x = 0; x < n; ++x) if (at(&bare,x,y)[3] == 255) {
            if (x < edge[0]) edge[0] = x;
            if (x+1 > edge[1]) edge[1] = x+1;
            if (y < edge[2]) edge[2] = y;
            if (y+1 > edge[3]) edge[3] = y+1;
        }
        /* The case's own soft edge pixel is not in edge: up to 1 px less. */
        half = (edge[3]-edge[2])*128; corner = half*44/100; frame = half*20/256-256;
        for (y = 0; y < n; ++y) for (x = 0; x < n; ++x) {
            /* From the sides of the case, 1/256 px, at the pixel's centre. */
            int in_x = (x*2+1 < edge[0]+edge[1] ? x-edge[0] : edge[1]-1-x)*256+128;
            int in_y = (y*2+1 < edge[2]+edge[3] ? y-edge[2] : edge[3]-1-y)*256+128;
            int a = corner-in_x, b = corner-in_y, room = corner-frame;
            if (at(&shown,x,y)[1] >= at(&bare,x,y)[1]) continue;
            ++dimmed;
            if (in_x < frame || in_y < frame || (a > 0 && b > 0 && a*a+b*b > room*room))
                fprintf(stderr,"terminal, %d px: a scanline on the frame at %d,%d\n",n,x,y);
            assert(in_x >= frame && in_y >= frame && (a <= 0 || b <= 0 || a*a+b*b <= room*room));
        }
        assert(n < 60 || dimmed > n*n/20);
        free(bare.pixels); free(shown.pixels);
    }
}

/* T28: an hour's numeral shrinks with the hour hand's distance, 100, 84 and
   63 % at 0, 1 and 2 hours, and the smaller is nearer the edge: 0.66, 0.70 and
   0.74 of the radius. Evenly from minute to minute round the dial, with dark
   between numeral and tick; and a level that has shown other minutes looks as
   one that has not. */
static void test_panel_taper(void)
{
    const DockClockFace *face = &dock_clock_faces[dock_clock_face_index("sport")];
    DockSettings s = dock_settings_default();
    DockCache walked, fresh;
    int full[12] = {0}, pass, time, i, x, y, level;
    for (pass = 0; pass < 2; ++pass) for (time = 0; time < 720; ++time) {
        DockImage im = draw(face,192,time/60,time%60,-1);
        for (i = 0; i < 12; ++i) {
            int away = abs((i*60-time+1080)%720-360), size = away <= 20 ? 1000 : away <= 60 ? 1000-(away-20)*4 : 840-(away-60)*210/60;
            int place = away <= 20 ? 660 : away <= 60 ? 640+away : 700+(away-60)*40/60;
            int sine = dock_clock_sin(i*60), cosine = dock_clock_sin(i*60+180), box[4] = {192,0,192,0}, most = 0, turn, off, gap = 255;
            /* The minute hand and its light are not measured. */
            if (away > 120 || abs((i*60-time%60*12+1080)%720-360) < 100) continue;
            for (turn = 0; turn < 2; ++turn) for (y = 0; y < 192; ++y) for (x = 0; x < 192; ++x) {
                int px = x*2-191, py = y*2-191, along = (px*sine-py*cosine)/16384, beside = abs(px*cosine+py*sine)/16384;
                const unsigned char *p = at(&im,x,y);
                int light = p[1]-p[0];
                if (along < 88 || along > 143 || beside > 32) continue;
                if (!turn) { if (light > most) most = light; continue; }
                if (light*2 < most) continue;
                if (x < box[0]) box[0] = x;
                if (x > box[1]) box[1] = x;
                if (y < box[2]) box[2] = y;
                if (y > box[3]) box[3] = y;
            }
            if (!pass) { if (away <= 20) full[i] = box[3]-box[2]+1; continue; }
            /* 1/10 px, over 86 px of radius. */
            x = (box[0]+box[1]-191)*5; y = (box[2]+box[3]-191)*5;
            off = (x*(sine/16)-y*(cosine/16))/1024-place*86/100;
            turn = (box[3]-box[2]+1)*1000-full[i]*size;
            /* Between the numeral and its tick. */
            for (y = 134; y <= 146; ++y) {
                const unsigned char *p = at(&im,(191+y*sine/16384)/2,(191-y*cosine/16384)/2);
                if (p[1]-p[0] < gap) gap = p[1]-p[0];
            }
            if (abs(off) > 15 || abs(turn) > 1500 || gap*2 > most)
                fprintf(stderr,"%d:%02d: the %d is %d/10 px off, %d/1000 px too tall, %d of %d at its tick\n",time/60,time%60,i,off,turn,gap,most);
            assert(full[i] && abs(off) <= 15 && abs(turn) <= 1500 && gap*2 <= most);
        }
        free(im.pixels);
    }
    assert(dock_clock_cache_build(&walked,face,&s) && dock_clock_cache_build(&fresh,face,&s));
    level = s.levels-1; i = dock_level_size(&s,level);
    for (time = 0; time < 720; time += 7) assert(dock_clock_cache_hands(&walked,face,&s,level,time/60,time%60));
    assert(dock_clock_cache_hands(&walked,face,&s,level,16,46) && dock_clock_cache_hands(&fresh,face,&s,level,16,46));
    assert(!memcmp(walked.image[level].pixels,fresh.image[level].pixels,(size_t)i*i*4));
    dock_cache_free(&walked); dock_cache_free(&fresh);
}

/* T15: the night panel lights five hours, those nearest the hour hand, and the
   minutes within seven of the minute hand. The hours fade steeply: the
   outermost are barely visible.
   The dial itself is dark, so it can stand still. */
static void test_panel(void)
{
    static const int times[][2] = {{10,9},{16,23},{0,0},{23,45},{6,30},{12,59}};
    const DockClockFace *face = &dock_clock_faces[dock_clock_face_index("sport")];
    DockImage im = draw(face,192,-1,0,-1);
    int t, i, reach[2];
    for (i = 0; i < 192*192; ++i) {
        const unsigned char *p = im.pixels+i*4;
        assert(p[3] != 255 || (abs(p[0]-p[1]) < 14 && abs(p[1]-p[2]) < 14 && p[1] < 130));
    }
    free(im.pixels);
    /* Straight down: the hour hand is 0.62 of the minute hand. */
    for (t = 0; t < 2; ++t) {
        im = draw(face,192,t ? 0 : 6,t ? 30 : 0,-1);
        for (reach[t] = 20; at(&im,96,96+reach[t])[0] > 170; ++reach[t]) {}
        free(im.pixels);
    }
    if (reach[0]*100 < reach[1]*56 || reach[0]*100 > reach[1]*68) fprintf(stderr,"panel: needles of %d and %d px\n",reach[0],reach[1]);
    assert(reach[0]*100 >= reach[1]*56 && reach[0]*100 <= reach[1]*68);
    for (t = 0; t < (int)(sizeof(times)/sizeof(*times)); ++t) {
        int hand = times[t][0]%12*60+times[t][1];
        im = draw(face,192,times[t][0],times[t][1],-1);
        for (i = 0; i < 12; ++i) {
            int away = abs((i*60-hand+1080)%720-360), light = panel_light(&im,i*60,away <= 20 ? 68 : away < 120 ? 68+(away-20)*8/100 : 76,5,0);
            /* Bright, clearly dimmer, barely visible, dark. */
            int least = away <= 20 ? 140 : away <= 70 ? 55 : away <= 130 ? 10 : 0;
            int most = away <= 20 ? 255 : away < 50 ? 190 : away <= 70 ? 125 : away < 110 ? 90 : away <= 150 ? 46 : 6;
            /* The minute hand may be over it. */
            if (abs((i*60-times[t][1]*12+1080)%720-360) <= 40) continue;
            if (light < least || light > most) fprintf(stderr,"%d:%02d: %d, %d away, is %d\n",times[t][0],times[t][1],i,away,light);
            assert(light >= least && light <= most);
        }
        for (i = 0; i < 60; ++i) {
            int away = abs((i-times[t][1]+90)%60-30), light = panel_light(&im,i*12,91,1,1);
            if (away > 10) assert(light < 40);
            /* An hour's tick may be the brighter one, green. */
            if (away <= 7 && i%5 && light <= 30) fprintf(stderr,"%d:%02d: minute %d is %d\n",times[t][0],times[t][1],i,light);
            if (away <= 7 && i%5) assert(light > 30);
            /* Thin ones never cover a whole pixel. */
            if (away <= 2 && i%5 && light <= 90) fprintf(stderr,"%d:%02d: minute %d is %d\n",times[t][0],times[t][1],i,light);
            if (away <= 2 && i%5) assert(light > 90);
        }
        free(im.pixels);
    }
}

/* T16: every outline is its own: which corners of its square at 192 px are
   filled (up left, up right, down left, down right) and how far it goes
   up and to the right. */
static void test_outlines(void)
{
    static const struct { const char *key; unsigned char shape, corner[4], top, right; } outlines[] = {
        {"chrome",DOCK_CLOCK_ROUND,{0,0,0,0},10,181}, {"terminal",DOCK_CLOCK_SQUARE,{1,1,1,1},14,174},
        {"sport",DOCK_CLOCK_ROUND,{0,0,0,0},10,181}, {"midnight",DOCK_CLOCK_TILE,{0,0,0,0},19,172}
    };
    static const unsigned char spot[4][2] = {{28,28},{163,28},{28,163},{163,163}};
    size_t i;
    int k;
    for (i = 0; i < sizeof(outlines)/sizeof(*outlines); ++i) {
        const DockClockFace *face = &dock_clock_faces[dock_clock_face_index(outlines[i].key)];
        DockImage im = draw(face,192,-1,0,-1);
        assert(face->shape == outlines[i].shape);
        for (k = 0; k < 4; ++k) assert((at(&im,spot[k][0],spot[k][1])[3] == 255) == outlines[i].corner[k]);
        for (k = 0; at(&im,96,k)[3] != 255; ++k) {}
        assert(abs(k-outlines[i].top) <= 1);
        for (k = 191; at(&im,k,96)[3] != 255; --k) {}
        assert(abs(k-outlines[i].right) <= 1);
        free(im.pixels);
    }
}

/* T11: numerals have the mark's exact colour somewhere in their place when
   they fit, and are centred on the vertical axis. */
static void test_numerals(void)
{
    int f, place;
    for (f = 0; f < dock_clock_face_count; ++f) {
        const DockClockFace *face = &dock_clock_faces[f];
        DockImage im;
        if (face->marks != DOCK_CLOCK_ROMAN) continue;
        im = draw(face,192,-1,0,-1);
        for (place = 0; place < 2; ++place) {
            int left = 192, right = -1, x, y, first = place ? 130 : 30;
            for (y = first; y < first+32; ++y) for (x = 72; x < 120; ++x) {
                const unsigned char *p = at(&im,x,y);
                /* Closer to the mark than to the face under it. */
                if (abs(p[1]-face->mark[1]) < abs(p[1]-(face->plate[0][1]+face->plate[1][1])/2)) {
                    if (x < left) left = x;
                    if (x > right) right = x;
                }
            }
            assert(right-left >= 5 && abs(left+right-191) <= 2);
        }
        free(im.pixels);
    }
}

static void render(DockImage *canvas, const DockImage *back, const DockSettings *s,
    const DockCache *const *icon, const DockPlacement *p)
{
    dock_render_oriented_mask(canvas,back,icon,p,1,s,NULL,NULL,NULL,0,DOCK_EDGE_BOTTOM,NULL,NULL);
}

/* T12: the dial's runs stay right under any hands: a dock drawn with them
   equals one drawn by scanning each pixel. */
static void test_runs(void)
{
    int f, l, t;
    for (f = 0; f < dock_clock_face_count; ++f) {
        DockSettings s = dock_settings_default();
        const DockClockFace *face = &dock_clock_faces[f];
        DockCache cache;
        assert(dock_clock_cache_build(&cache,face,&s));
        for (l = 0; l < s.levels; l += 8) for (t = 0; t < 720; t += 41) {
            const DockCache *icon = &cache;
            DockPlacement p;
            DockImage a = {96,96,malloc(96*96*4)}, b = {96,96,malloc(96*96*4)}, back = {96,96,malloc(96*96*4)};
            uint16_t *runs = cache.runs[l];
            int i;
            assert(a.pixels && b.pixels && back.pixels);
            for (i = 0; i < 96*96*4; ++i) back.pixels[i] = (unsigned char)(i%4 == 3 ? 255 : i*37);
            memset(&p,0,sizeof(p));
            p.x = p.y = 8; p.level = l; p.size = cache.image[l].width;
            assert(dock_clock_cache_hands(&cache,face,&s,l,t/60,t%60));
            assert(dock_clock_cache_show(&cache,face,&s,l,t%60));
            render(&a,&back,&s,&icon,&p);
            cache.runs[l] = NULL;
            render(&b,&back,&s,&icon,&p);
            cache.runs[l] = runs;
            assert(!memcmp(a.pixels,b.pixels,96*96*4));
            free(a.pixels); free(b.pixels); free(back.pixels);
        }
        dock_cache_free(&cache);
    }
}

/* Is a pixel of a large dial on a hand? 1: in its exact colour, or on the lit
   side of a blade; 2: on a blade's shaded side. */
static int on_hand(const unsigned char *p, const DockClockFace *face)
{
    int blade = face->picture == DOCK_CLOCK_NIGHT || face->picture == DOCK_CLOCK_BLOCKS;
    int c, lit = 1, shaded = 2, lift = face->hand[1] > 128 ? 110 : 44;
    if (!blade) return !memcmp(p,face->hand,3);
    for (c = 0; c < 3; ++c) {
        if (abs(p[c]-(face->hand[c]+(255-face->hand[c])*lift/256)) > 6) lit = 0;
        if (abs(p[c]-face->hand[c]*136/256) > 6) shaded = 0;
    }
    return lit|shaded;
}

/* How far down from the middle a hand goes, from outside the cap and the
   second hand's shadow to the first row without it. A mark may have its
   colour too. */
static int reach_down(const DockImage *im, const DockClockFace *face)
{
    int x, y, found = 1;
    /* The hole in a pocket watch's hand is not its end. */
    if (face->picture == DOCK_CLOCK_ENAMEL) {
        for (y = 185; y > 118; --y) for (x = 91; x < 102; ++x) if (on_hand(at(im,x,y),face)) return y-96;
        return 0;
    }
    for (y = 118; found; ++y) for (x = 91, found = 0; x < 102; ++x) found |= on_hand(at(im,x,y),face);
    return y-1-96;
}

/* T4: on every dial with hands the minute hand reaches nine tenths of the
   plate, the hour hand not, and both have their exact colour beside the line
   along them and the cap, or a blade's two sides. The rim parts them from the plate. */
static void test_hands(void)
{
    int f;
    for (f = 0; f < dock_clock_face_count; ++f) {
        const DockClockFace *face = &dock_clock_faces[f];
        /* The plate in the hands' direction; on blocks, the circle of ticks. */
        int plate = face->picture == DOCK_CLOCK_BLOCKS ? 58 : !face->shape ? (256-face->ring)*82/256 :
            68;
        int light = face->hand[1] > 128, x, c, rim, inner = 0, outer = 0, sides = 0, least, hour, minute;
        DockImage im;
        if (face->marks >= DOCK_CLOCK_TERMINAL) continue; /* the panel's needles: T15 */
        im = draw(face,192,9,30,-1); /* the minute hand down */
        for (x = 91; x < 102; ++x) {
            int in = on_hand(at(&im,x,96+plate/2),face), out = on_hand(at(&im,x,96+plate*86/100),face);
            inner += in > 0; outer += out > 0; sides |= in;
        }
        /* A line along the hand takes a pixel or two of a slim one, and a
           blade narrows towards its tip. */
        least = sides > 1 ? 1 : 3;
        if (inner < 3 || outer < least) fprintf(stderr,"%s: %d and %d px of the minute hand, sides %d\n",face->key,inner,outer,sides);
        assert(inner >= 3 && outer >= least);
        /* Midnight's hands have a lit and a shaded side. */
        assert(sides == 3 || strcmp(face->key,"midnight"));
        /* The rim is left of the hand, closer to a slim one. */
        for (x = 88, rim = 0; x < 93; ++x) {
            const unsigned char *p = at(&im,x,96+plate/2);
            rim += light ? p[0] < 60 && p[1] < 60 && p[2] < 60 : p[0] > 200 && p[1] > 200 && p[2] > 200;
        }
        assert(rim);
        free(im.pixels);
        im = draw(face,192,6,0,15);
        /* Straight down, from tip to tip: the hour hand is about 0.62 of the
           minute hand. */
        hour = reach_down(&im,face);
        free(im.pixels);
        im = draw(face,192,12,30,15);
        minute = reach_down(&im,face);
        if (hour*100 < minute*56 || hour*100 > minute*66) fprintf(stderr,"%s: hands of %d and %d px\n",face->key,hour,minute);
        assert(hour*100 >= minute*56 && hour*100 <= minute*66);
        for (c = 0; c < 3; ++c) assert(abs(at(&im,96+plate*85/100,96)[c]-face->second[c]) < 40);
        free(im.pixels);
    }
}

/* Hands leave the support and the opaque pixels alone. */
static void expect_support(const DockImage *im, const DockImage *bare)
{
    int i;
    for (i = 0; i < im->width*im->height; ++i) {
        int a = im->pixels[i*4+3], b = bare->pixels[i*4+3];
        assert(!a == !b && a >= b && (a == 255) == (b == 255));
    }
}

/* T19: a round dial with a ring shows all twelve hours at rest: each stands
   out from the plate, 10 to 12 px from the centre at 36 px. */
static void test_rest(void)
{
    int f, hour, k, x, y;
    for (f = 0; f < dock_clock_face_index("boing"); ++f) {
        const DockClockFace *face = &dock_clock_faces[f];
        int plate = (face->plate[0][1]+face->plate[1][1])/2;
        DockImage im;
        if (face->marks == DOCK_CLOCK_PANEL) continue; /* lights only five, with the hands */
        im = draw(face,36,-1,0,-1);
        for (hour = 0; hour < 12; ++hour) {
            int most = 0;
            for (k = 10; k <= 12; ++k) for (y = -1; y <= 1; ++y) for (x = -1; x <= 1; ++x) {
                const unsigned char *p = at(&im,18+x+k*dock_clock_sin(hour*60)/16384,18+y-k*dock_clock_sin(hour*60+180)/16384);
                if (abs(p[1]-plate) > most) most = abs(p[1]-plate);
            }
            if (most < 90) fprintf(stderr,"%s: %d o'clock differs by %d from the plate\n",face->key,hour,most);
            assert(most >= 90);
        }
        free(im.pixels);
    }
    /* No numerals at rest: beside the bars at twelve and six the plate is
       empty. At full zoom they are there. */
    for (k = 0; k < 2; ++k) {
        const DockClockFace *face = &dock_clock_faces[dock_clock_face_index("pocket")];
        int n = k ? 68 : 36, dark = 0;
        DockImage im = draw(face,n,-1,0,-1);
        for (y = n*20/100; y < n*32/100; ++y) for (x = n*38/100; x < n*46/100; ++x) dark += at(&im,x,y)[2] < 140;
        if (k ? dark < 5 : dark) fprintf(stderr,"pocket at %d px: %d dark px beside twelve\n",n,dark);
        assert(k ? dark >= 5 : !dark);
        free(im.pixels);
    }
    /* At no size between is the place of twelve empty. */
    for (k = 36; k <= 68; ++k) {
        DockImage im = draw(&dock_clock_faces[dock_clock_face_index("pocket")],k,-1,0,-1);
        int least = 255;
        for (y = k*19/100; y < k*33/100; ++y) for (x = k*42/100; x < k*58/100; ++x) if (at(&im,x,y)[2] < least) least = at(&im,x,y)[2];
        if (least >= 160) fprintf(stderr,"pocket at %d px: %d at twelve\n",k,least);
        assert(least < 160);
        free(im.pixels);
    }
    /* The ball's minute hand ends well inside it. */
    {
        const DockClockFace *face = &dock_clock_faces[dock_clock_face_index("boing")];
        DockImage im = draw(face,192,12,30,-1);
        int reach = reach_down(&im,face);
        if (reach < 66 || reach > 76) fprintf(stderr,"boing: minute hand of %d px\n",reach);
        assert(reach >= 66 && reach <= 76);
        free(im.pixels);
    }
}

/* T5: the input handler tests alpha while hands are drawn over the dial. */
static void test_support(void)
{
    static const int boxes[] = {32,37,64,192};
    int f, minute, second;
    size_t i;
    for (f = 0; f < dock_clock_face_count; ++f)
        for (i = 0; i < sizeof(boxes)/sizeof(*boxes); ++i) {
            const DockClockFace *face = &dock_clock_faces[f];
            DockImage bare = draw(face,boxes[i],-1,0,-1);
            for (minute = 0; minute < 720; minute += boxes[i] > 64 ? 7 : 1) {
                DockImage im = draw(face,boxes[i],minute/60,minute%60,minute%61-1);
                expect_support(&im,&bare);
                free(im.pixels);
            }
            for (second = 0; second < 60; ++second) {
                DockImage im = draw(face,boxes[i],10,9,second);
                expect_support(&im,&bare);
                free(im.pixels);
            }
            free(bare.pixels);
        }
}

static void expect_level(const DockCache *cache, int level, const DockClockFace *face,
    int hour, int minute, int second)
{
    const DockImage *im = &cache->image[level];
    DockImage fresh = draw(face,im->width,hour,minute,second), bare = draw(face,im->width,-1,0,-1);
    uint16_t *runs = dock_image_runs(&bare);
    assert(!memcmp(im->pixels,fresh.pixels,(size_t)im->width*im->width*4));
    assert(runs && cache->runs[level]);
    assert(!memcmp(runs,cache->runs[level],((size_t)im->width+1+(size_t)runs[im->width]*2)*sizeof(*runs)));
    free(runs); free(fresh.pixels); free(bare.pixels);
}

/* T6 and T7: a level shows exactly the image of a dial drawn afresh,
   whatever it showed before, with the bare dial's runs. */
static void test_cache(void)
{
    static const DockCache empty;
    int f, l;
    for (f = 0; f < dock_clock_face_count; ++f) {
        DockSettings s = dock_settings_default();
        const DockClockFace *face = &dock_clock_faces[f];
        DockCache cache;
        assert(dock_clock_cache_build(&cache,face,&s));
        assert(cache.levels == s.levels && cache.bytes == dock_cache_bytes(&s) && cache.stamp);
        for (l = 0; l < s.levels; ++l) {
            assert(cache.image[l].width == dock_level_size(&s,l) && cache.image[l].height == cache.image[l].width);
            expect_level(&cache,l,face,-1,0,-1);
        }
        for (l = 0; l < s.levels; l += 8) {
            assert(dock_clock_cache_hands(&cache,face,&s,l,10,9));
            expect_level(&cache,l,face,-1,0,-1); /* not shown yet */
            assert(dock_clock_cache_show(&cache,face,&s,l,36));
            expect_level(&cache,l,face,10,9,36);
            assert(dock_clock_cache_show(&cache,face,&s,l,37));
            expect_level(&cache,l,face,10,9,37);
            assert(dock_clock_cache_show(&cache,face,&s,l,-1));
            expect_level(&cache,l,face,10,9,-1);
            assert(dock_clock_cache_hands(&cache,face,&s,l,16,41));
            assert(dock_clock_cache_show(&cache,face,&s,l,-1));
            expect_level(&cache,l,face,16,41,-1);
        }
        assert(!dock_clock_cache_hands(&cache,face,&s,-1,1,2) && !dock_clock_cache_show(&cache,face,&s,-1,2));
        assert(!dock_clock_cache_hands(&cache,face,&s,s.levels,1,2) && !dock_clock_cache_show(&cache,face,&s,s.levels,2));
        dock_cache_free(&cache);
        s.cache_limit = dock_cache_bytes(&s)-1;
        memset(&cache,0x55,sizeof(cache));
        assert(!dock_clock_cache_build(&cache,face,&s));
        assert(!memcmp(&cache,&empty,sizeof(cache)));
    }
}

/* T8 */
static void test_registry(void)
{
    int i, j;
    /* Keys outlive names, for saved preferences: Sport, then Dark, is now the
       night panel. */
    assert(!strcmp(dock_clock_faces[dock_clock_face_index("sport")].name,"Night Panel"));
    assert(!strcmp(dock_clock_faces[dock_clock_face_index("midnight")].name,"Midnight"));
    assert(!strcmp(dock_clock_faces[dock_clock_face_index("blocks-sunset")].name,"Blocks Pop"));
    assert(dock_clock_face_count >= 1 && !strcmp(dock_clock_faces[0].key,"chrome"));
    for (i = 0; i < dock_clock_face_count; ++i) {
        const DockClockFace *f = &dock_clock_faces[i];
        assert(f->key[0] && strlen(f->key) < 32 && f->name[0]);
        for (j = 0; j < i; ++j) assert(strcmp(f->key,dock_clock_faces[j].key));
        assert(dock_clock_face_index(f->key) == i);
    }
    assert(dock_clock_face_index("no such face") == 0 && dock_clock_face_index("") == 0);
}

/* T9: the overlay keeps five bits of red. Down the middle of the lower
   face the red falls by about a quarter a row: undithered, a value of the
   overlay fills some 32 rows. Dithered, a 4 px wide strip is of one value
   only while the red is at a step, about 4 rows. */
static void test_dither(void)
{
    DockImage im = draw(chrome,192,-1,0,-1);
    int y, x, flat = 0, longest = 0, last = -1;
    for (y = 104; y < 144; ++y) {
        int first = at(&im,94,y)[0]>>3, same = 1;
        for (x = 95; x < 98; ++x) same &= at(&im,x,y)[0]>>3 == first;
        flat = same && first == last ? flat+1 : same;
        last = same ? first : -1;
        if (flat > longest) longest = flat;
    }
    assert(longest <= 8);
    free(im.pixels);
}

/* DOCK_CLOCK_SHEET=<file>: every face at five sizes with the second hand,
   over a dark and a light ground, as a PPM to look at. */
static void write_sheet(const char *path)
{
    static const int sizes[] = {36,52,68,96,128};
    static const unsigned char ground[2][3] = {{86,90,98},{200,204,210}};
    enum { GAP = 12, HALF = 36+52+68+96+128+6*GAP, WIDTH = 2*HALF, ROW = 128+GAP };
    int height = ROW*dock_clock_face_count, f, side, i, x, y, c;
    unsigned char *sheet = malloc((size_t)WIDTH*height*3);
    FILE *file;
    assert(sheet);
    for (y = 0; y < height; ++y) for (x = 0; x < WIDTH; ++x)
        memcpy(sheet+((size_t)y*WIDTH+x)*3,ground[x/HALF],3);
    for (f = 0; f < dock_clock_face_count; ++f) for (side = 0; side < 2; ++side) {
        int left = side*HALF+GAP;
        for (i = 0; i < 5; left += sizes[i++]+GAP) {
            int n = sizes[i];
            DockImage im = draw(&dock_clock_faces[f],n,10,9,36);
            for (y = 0; y < n; ++y) for (x = 0; x < n; ++x) {
                const unsigned char *p = at(&im,x,y);
                unsigned char *q = sheet+((size_t)(f*ROW+(ROW-n)/2+y)*WIDTH+left+x)*3;
                for (c = 0; c < 3; ++c) q[c] = (unsigned char)((p[c]*p[3]+q[c]*(255-p[3])+127)/255);
            }
            free(im.pixels);
        }
    }
    file = fopen(path,"wb");
    assert(file);
    fprintf(file,"P6\n%d %d\n255\n",WIDTH,height);
    assert(fwrite(sheet,3,(size_t)WIDTH*height,file) == (size_t)WIDTH*height);
    assert(!fclose(file));
    free(sheet);
}

int main(void)
{
    const char *sheet = getenv("DOCK_CLOCK_SHEET");
    test_sine();
    test_geometry();
    test_dial();
    test_balance();
    test_dark_hands();
    test_panel_second();
    test_watch_hands();
    test_colours();
    test_ball();
    test_terminal();
    test_zoom();
    test_columns();
    test_steps();
    test_frames();
    test_panel();
    test_panel_taper();
    test_scanlines();
    test_midnight_marks();
    test_block_marks();
    test_outlines();
    test_numerals();
    test_rest();
    test_runs();
    test_hands();
    test_support();
    test_cache();
    test_registry();
    test_dither();
    if (sheet && *sheet) write_sheet(sheet);
    puts("dock clock tests passed");
    return 0;
}
