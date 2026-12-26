#include "dock_clock.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const DockClockFace *const chrome = &dock_clock_faces[0];
static const unsigned char body[4] = {30,32,38,255}, highlight[4] = {100,102,108,255};
static const unsigned char accent[4] = {215,45,40,255};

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
    face->dial(&im,art_of(box));
    if (hour >= 0) {
        face->hands(&im,art_of(box),hour,minute);
        face->second(&im,art_of(box),second);
    }
    return im;
}

static const unsigned char *at(const DockImage *im, int x, int y)
{
    return im->pixels+((size_t)y*im->width+x)*4;
}

static void expect(const DockImage *im, int x, int y, const unsigned char *colour)
{
    const unsigned char *p = at(im,x,y);
    if (memcmp(p,colour,4)) {
        fprintf(stderr,"%d px dial, pixel %d,%d: %d,%d,%d,%d, expected %d,%d,%d,%d\n",im->width,x,y,
            p[0],p[1],p[2],p[3],colour[0],colour[1],colour[2],colour[3]);
        assert(0);
    }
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

/* Within a dither step and rounding of a colour. */
static void expect_about(const DockImage *im, int x, int y, int r, int g, int b)
{
    const unsigned char *p = at(im,x,y);
    if (abs(p[0]-r) > 9 || abs(p[1]-g) > 9 || abs(p[2]-b) > 9 || p[3] != 255) {
        fprintf(stderr,"%d px dial, pixel %d,%d: %d,%d,%d,%d, expected about %d,%d,%d\n",im->width,x,y,
            p[0],p[1],p[2],p[3],r,g,b);
        assert(0);
    }
}

/* T3: the disc's centre is the box's at both parities, and the ring's bevel
   and the face have the sketch's colours. R is 82.6 at 192 px. */
static void test_dial(void)
{
    DockImage im;
    int n;
    for (n = 32; n <= 192; ++n) {
        int last = n-1, x, y, opaque = 0;
        im = draw(chrome,n,-1,0,-1);
        assert(!at(&im,0,0)[3] && !at(&im,last,0)[3] && !at(&im,0,last)[3] && !at(&im,last,last)[3]);
        for (y = 0; y < n; ++y) for (x = 0; x < n; ++x) {
            int full = at(&im,x,y)[3] == 255;
            opaque += full;
            assert(full == (at(&im,last-x,y)[3] == 255) && full == (at(&im,x,last-y)[3] == 255) &&
                full == (at(&im,y,x)[3] == 255));
        }
        /* pi*0.43^2 = 0.58 of the box, less the antialiased edge. */
        assert(opaque > n*n/2 && opaque < n*n*3/5);
        /* The shadow falls down and fades out inside the box. */
        assert(at(&im,n/2,last-1)[3] >= at(&im,n/2,1)[3] && at(&im,n/2,last)[3] < 24);
        free(im.pixels);
    }
    im = draw(chrome,192,-1,0,-1);
    /* 0.96 R and 0.885 R from the centre, up left and down right. */
    expect_about(&im,40,40,229,229,232);
    expect_about(&im,151,151,106,110,118);
    expect_about(&im,44,44,111,116,124);
    expect_about(&im,147,147,224,225,226);
    expect_about(&im,96,96,225,227,230);
    free(im.pixels);
}

/* T4: at 192 px the hour hand is 4.8 px and the second hand 1.5 px to
   each side; below the centre there is no reflection. */
static void test_hands(void)
{
    DockImage im = draw(chrome,192,6,0,-1);
    expect(&im,93,96+20,body);
    expect(&im,97,96+20,highlight);
    free(im.pixels);
    im = draw(chrome,192,6,0,15);
    expect(&im,96+40,96,accent);
    free(im.pixels);
}

/* Hands leave the support alone, and without glass the opaque pixels too. */
static void expect_support(const DockImage *im, const DockImage *bare, int glass)
{
    int i;
    for (i = 0; i < im->width*im->height; ++i) {
        int a = im->pixels[i*4+3], b = bare->pixels[i*4+3];
        assert(!a == !b && a >= b && (glass || (a == 255) == (b == 255)));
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
                expect_support(&im,&bare,face->glass);
                free(im.pixels);
            }
            for (second = 0; second < 60; ++second) {
                DockImage im = draw(face,boxes[i],10,9,second);
                expect_support(&im,&bare,face->glass);
                free(im.pixels);
            }
            free(bare.pixels);
        }
}

static void expect_level(const DockCache *cache, int level, const DockClockFace *face,
    int hour, int minute, int second)
{
    const DockImage *im = &cache->image[level];
    DockImage fresh = draw(face,im->width,hour,minute,second);
    uint16_t *runs = dock_image_runs(&fresh);
    assert(!memcmp(im->pixels,fresh.pixels,(size_t)im->width*im->width*4));
    assert(runs && cache->runs[level]);
    assert(!memcmp(runs,cache->runs[level],((size_t)im->width+1+(size_t)runs[im->width]*2)*sizeof(*runs)));
    free(runs); free(fresh.pixels);
}

/* A face of the test's own: a flat glass square whose hands raise alpha. */
static void square_dial(DockImage *im, int art)
{
    int x, y, first = (im->width-art)/2;
    memset(im->pixels,0,(size_t)im->width*im->height*4);
    for (y = first; y < first+art; ++y) for (x = first; x < first+art; ++x)
        memset(im->pixels+((size_t)y*im->width+x)*4,100,4);
}
static void square_hands(DockImage *im, int art, int hour, int minute)
{
    (void)art;
    memset(im->pixels+((size_t)im->width/2*im->width+im->width/2-hour%12)*4,255,4);
    memset(im->pixels+((size_t)(im->width/2+1)*im->width+im->width/2-minute/6)*4,255,4);
}
static void square_second(DockImage *im, int art, int second)
{
    (void)art;
    if (second >= 0) memset(im->pixels+((size_t)(im->width/2+2)*im->width+im->width/2-second/6)*4,255,4);
}
static const DockClockFace square = {"square","Square",square_dial,square_hands,square_second,1};

/* T6 and T7: a level shows exactly the image and runs of a dial drawn
   afresh, whatever it showed before, for any face. */
static void test_cache(void)
{
    static const DockCache empty;
    const DockClockFace *const faces[] = {chrome,&square};
    int f, l;
    for (f = 0; f < 2; ++f) {
        DockSettings s = dock_settings_default();
        const DockClockFace *face = faces[f];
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
            expect_level(&cache,l,face,4,41,-1);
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
        assert(f->key[0] && f->name[0] && f->dial && f->hands && f->second);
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

/* DOCK_CLOCK_SHEET=<file>: the dial at five sizes, without and with the
   second hand, over a dark and a light ground, as a PPM to look at. */
static void write_sheet(const char *path)
{
    static const int sizes[] = {32,48,64,96,128};
    static const unsigned char ground[2][3] = {{86,90,98},{200,204,210}};
    enum { GAP = 16, WIDTH = 32+48+64+96+128+6*GAP, ROW = 128+2*GAP, ROWS = 4 };
    unsigned char *sheet = malloc((size_t)WIDTH*ROW*ROWS*3);
    FILE *file;
    int row, i, x, y, c;
    assert(sheet);
    for (y = 0; y < ROW*ROWS; ++y) for (x = 0; x < WIDTH; ++x)
        memcpy(sheet+((size_t)y*WIDTH+x)*3,ground[y/ROW/2],3);
    for (row = 0; row < ROWS; ++row) {
        int left = GAP;
        for (i = 0; i < 5; left += sizes[i++]+GAP) {
            int n = sizes[i];
            DockImage im = draw(chrome,n,10,9,row&1 ? 36 : -1);
            for (y = 0; y < n; ++y) for (x = 0; x < n; ++x) {
                const unsigned char *p = at(&im,x,y);
                unsigned char *q = sheet+((size_t)(row*ROW+(ROW-n)/2+y)*WIDTH+left+x)*3;
                for (c = 0; c < 3; ++c) q[c] = (unsigned char)((p[c]*p[3]+q[c]*(255-p[3])+127)/255);
            }
            free(im.pixels);
        }
    }
    file = fopen(path,"wb");
    assert(file);
    fprintf(file,"P6\n%d %d\n255\n",WIDTH,ROW*ROWS);
    assert(fwrite(sheet,3,(size_t)WIDTH*ROW*ROWS,file) == (size_t)WIDTH*ROW*ROWS);
    assert(!fclose(file));
    free(sheet);
}

int main(void)
{
    const char *sheet = getenv("DOCK_CLOCK_SHEET");
    test_sine();
    test_geometry();
    test_dial();
    test_hands();
    test_support();
    test_cache();
    test_registry();
    test_dither();
    if (sheet && *sheet) write_sheet(sheet);
    puts("dock clock tests passed");
    return 0;
}
