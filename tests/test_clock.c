#include "dock_clock.h"
#include "dock_compose.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const DockClockFace *const chrome = &dock_clock_faces[0];
static int art_of(int box)
{
    DockSettings s = dock_settings_default();
    return dock_art_extent(&s,box);
}

/* hour -1: the bare dial. */
static DockImage draw(const DockClockFace *face, int box, int hour, int minute, int second)
{
    DockImage im = {box,box,malloc((size_t)box*box*4)};
    assert(im.pixels);
    memset(im.pixels,0x5a,(size_t)box*box*4); /* every pixel is written */
    dock_clock_dial(face,&im,art_of(box));
    if (hour >= 0) {
        dock_clock_hands(face,&im,art_of(box),hour,minute);
        dock_clock_second(face,&im,art_of(box),second);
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
            assert(full == (at(&im,last-x,y)[3] == 255) && full == (at(&im,x,last-y)[3] == 255) &&
                full == (at(&im,y,x)[3] == 255));
        }
        /* pi*0.43^2 = 0.58 of the box, less the antialiased edge; a panel
           is 0.82^2 = 0.67. */
        if (face->marks == DOCK_CLOCK_MATRIX) assert(opaque > n*n*11/20 && opaque < n*n*7/10);
        else assert(opaque > n*n/2 && opaque < n*n*3/5);
        /* The shadow falls down and fades out inside the box. */
        assert(at(&im,n/2,last-1)[3] >= at(&im,n/2,1)[3] && at(&im,n/2,last)[3] < 24);
        free(im.pixels);
    }
}

/* T10: ring up left and down right, face low and high, at 192 px as the
   sketches have them; alpha 255 where theirs is 235 or more. */
static void test_colours(void)
{
    static const unsigned char want[][4][4] = {
        {{230,230,232,255},{107,111,119,255},{216,218,222,255},{235,238,238,255}},
        {{234,204,132,255},{132,97,45,255},{19,32,60,255},{64,80,110,255}},
        {{129,132,141,255},{34,35,38,255},{20,21,24,255},{45,46,50,255}},
        {{236,211,141,255},{145,110,50,255},{240,231,210,255},{247,242,226,255}},
        {{234,104,88,255},{132,25,27,255},{19,20,26,255},{64,64,70,255}},
        {{65,115,82,255},{20,52,34,255},{234,224,194,255},{242,236,212,255}},
        {{112,117,126,255},{31,32,35,255},{8,17,13,255},{23,37,30,255}}
    };
    static const unsigned char spot[4][2] = {{40,40},{151,151},{125,125},{100,62}};
    int f, i, c;
    /* The ball and the matrixes, last, have their own tests below. */
    const int rings = (int)(sizeof(want)/sizeof(*want));
    assert(rings == dock_clock_face_count-3 && dock_clock_faces[rings].marks == DOCK_CLOCK_BALL);
    for (f = 0; f < rings; ++f) {
        DockImage im = draw(&dock_clock_faces[f],192,-1,0,-1);
        for (i = 0; i < 4; ++i) {
            const unsigned char *p = at(&im,spot[i][0],spot[i][1]);
            for (c = 0; c < 4; ++c) if (abs(p[c]-want[f][i][c]) > 10) {
                fprintf(stderr,"%s, pixel %d,%d: %d,%d,%d,%d, expected about %d,%d,%d,%d\n",dock_clock_faces[f].key,
                    spot[i][0],spot[i][1],p[0],p[1],p[2],p[3],want[f][i][0],want[f][i][1],want[f][i][2],want[f][i][3]);
                assert(0);
            }
        }
        if (dock_clock_faces[f].marks == DOCK_CLOCK_LINES || dock_clock_faces[f].marks == DOCK_CLOCK_DOTS)
            assert(!memcmp(at(&im,152,96),dock_clock_faces[f].mark,3) && at(&im,152,96)[3] == 255);
        free(im.pixels);
    }
}

/* T13: the ball is lit from the top left and stays well under the white
   hands; its checks are red and grey. */
static void test_ball(void)
{
    DockImage im = draw(&dock_clock_faces[dock_clock_face_index("boing")],192,-1,0,-1);
    const unsigned char *lit = at(&im,60,120), *dark = at(&im,140,90), *red = at(&im,105,62), *low = at(&im,110,150);
    int i, c;
    for (c = 0; c < 3; ++c) assert(lit[c] > dark[c]+15);
    assert(abs(lit[0]-lit[1]) < 20 && abs(dark[0]-dark[1]) < 20);
    assert(red[0] > red[1]+50 && low[0] > low[1]+20 && red[0] > low[0]+30);
    for (i = 0; i < 192*192; ++i) if (im.pixels[i*4+3] == 255) assert(im.pixels[i*4+1] < 215);
    free(im.pixels);
}

static int same(const DockImage *a, const DockImage *b)
{
    return !memcmp(a->pixels,b->pixels,(size_t)a->width*a->height*4);
}

/* T14: the matrix shows the day's 24 hours in ten different digits, ignores
   seconds, and its dots, hours over minutes, are in their colours. */
static void test_matrix(void)
{
    static const int boxes[] = {36,68,192};
    const DockClockFace *neon = &dock_clock_faces[dock_clock_face_index("matrix-neon")];
    size_t b;
    int i, j;
    assert(neon->marks == DOCK_CLOCK_MATRIX);
    for (b = 0; b < sizeof(boxes)/sizeof(*boxes); ++b) {
        DockImage digit[10], one = draw(neon,boxes[b],1,0,-1), afternoon = draw(neon,boxes[b],13,0,-1);
        for (i = 0; i < 10; ++i) {
            digit[i] = draw(neon,boxes[b],0,i,i);
            for (j = 0; j < i; ++j) assert(!same(&digit[i],&digit[j]));
        }
        assert(!same(&one,&afternoon) && !same(&one,&digit[0]));
        free(afternoon.pixels);
        afternoon = draw(neon,boxes[b],1,0,30);
        assert(same(&one,&afternoon));
        free(one.pixels); free(afternoon.pixels);
        for (i = 0; i < 10; ++i) free(digit[i].pixels);
    }
    {
        DockImage im = draw(neon,192,8,8,-1);
        int x, y, hours = 0, minutes = 0;
        for (y = 0; y < 192; ++y) for (x = 0; x < 192; ++x) {
            const unsigned char *p = at(&im,x,y);
            int blue = abs(p[0]-neon->mark[0])+abs(p[1]-neon->mark[1])+abs(p[2]-neon->mark[2]) < 12;
            int pink = abs(p[0]-neon->hand[0])+abs(p[1]-neon->hand[1])+abs(p[2]-neon->hand[2]) < 12;
            assert(!(blue && y >= 96) && !(pink && y < 96));
            hours += blue; minutes += pink;
        }
        assert(hours > 500 && minutes > 500);
        free(im.pixels);
    }
}

/* T11: numerals have the mark's exact colour somewhere in their place when
   they fit, are centred on the vertical axis, and are gone at rest size. */
static void test_numerals(void)
{
    int f, place;
    for (f = 0; f < dock_clock_face_count; ++f) {
        const DockClockFace *face = &dock_clock_faces[f];
        DockImage im;
        if (face->marks != DOCK_CLOCK_DIGITS && face->marks != DOCK_CLOCK_ROMAN) continue;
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
            assert(right-left >= 6 && abs(left+right-191) <= 2);
        }
        free(im.pixels);
        /* At 36 px the quarters are ticks: as narrow as the ones of Chrome. */
        im = draw(face,36,-1,0,-1);
        {
            int x, wide = 0;
            for (x = 14; x < 22; ++x) {
                const unsigned char *p = at(&im,x,28);
                wide += abs(p[1]-face->mark[1]) < abs(p[1]-(face->plate[0][1]+face->plate[1][1])/2);
            }
            assert(wide >= 1 && wide <= 3);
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

/* T4: on every dial with hands the minute hand reaches nine tenths of the
   plate, the hour hand not, and both have their exact colour beside the line
   along them and the cap. The rim parts them from the plate. */
static void test_hands(void)
{
    int f;
    for (f = 0; f < dock_clock_face_count; ++f) {
        const DockClockFace *face = &dock_clock_faces[f];
        int plate = (256-face->ring)*82/256, light = face->hand[1] > 128, x, c, inner = 0, outer = 0;
        DockImage im;
        if (face->marks == DOCK_CLOCK_MATRIX) continue;
        im = draw(face,192,9,30,-1); /* the minute hand down */
        for (x = 91; x < 102; ++x) {
            inner += !memcmp(at(&im,x,96+plate/2),face->hand,3);
            outer += !memcmp(at(&im,x,96+plate*86/100),face->hand,3);
        }
        assert(inner >= 5 && outer >= 5);
        for (c = 0; c < 3; ++c) assert(light ? at(&im,85,96+plate/2)[c] < 60 : at(&im,85,96+plate/2)[c] > 200);
        free(im.pixels);
        im = draw(face,192,6,0,15);
        for (x = 91; x < 102; ++x) assert(memcmp(at(&im,x,96+plate*78/100),face->hand,3));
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
    test_colours();
    test_ball();
    test_matrix();
    test_numerals();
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
