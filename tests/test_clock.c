#include "dock_clock.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { int box, art; } Dial;

static const unsigned char glass[4] = {44,44,48,176};
static const unsigned char rim[4] = {132,132,132,220};
static const unsigned char hand[4] = {222,226,233,255};
static const unsigned char accent[4] = {255,159,10,255};

static DockImage dial(int box, int art, int hour, int minute, int second)
{
    DockImage im = {box,box,malloc((size_t)box*box*4)};
    assert(im.pixels);
    memset(im.pixels,0x5a,(size_t)box*box*4); /* every pixel is written */
    dock_clock_draw(&im,art,hour,minute,second);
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

static void expect_near(const DockImage *im, int x, int y, int x2, int y2)
{
    int c;
    for (c = 0; c < 4; ++c) assert(abs(at(im,x,y)[c]-at(im,x2,y2)[c]) <= 2);
}

/* T3 */
static void test_bare_dial(void)
{
    static const Dial dials[] = {{32,28},{48,42},{64,56},{127,111},{192,168}};
    size_t i;
    for (i = 0; i < sizeof(dials)/sizeof(*dials); ++i) {
        int n = dials[i].box, last = n-1, x, y;
        DockImage im = dial(n,dials[i].art,-1,0,-1);
        assert(!at(&im,0,0)[3] && !at(&im,last,0)[3] && !at(&im,0,last)[3] && !at(&im,last,last)[3]);
        expect(&im,n/2,n/2,glass);
        for (y = 0; y < n; ++y) for (x = 0; x < n; ++x) {
            expect_near(&im,x,y,last-x,y);
            expect_near(&im,x,y,x,last-y);
            expect_near(&im,x,y,y,x);
        }
        if (n == 127) expect(&im,63,8+1,rim);
        if (n == 192) { expect(&im,95,12+2,rim); expect(&im,96,12+2,rim); }
        free(im.pixels);
    }
}

/* T4 */
static void test_hands(void)
{
    DockImage im = dial(64,56,3,0,-1);
    expect(&im,32,32-17,hand);
    expect(&im,32+10,32,hand);
    expect(&im,32-14,32,glass);
    free(im.pixels);
    im = dial(64,56,6,0,-1);
    expect(&im,32,32+10,hand);
    free(im.pixels);
    im = dial(63,55,6,0,15);
    expect(&im,31+19,31,accent);
    free(im.pixels);
    im = dial(63,55,6,0,-1);
    expect(&im,31+19,31,glass);
    free(im.pixels);
}

static void expect_support(const DockImage *im, const DockImage *bare)
{
    int i;
    for (i = 0; i < im->width*im->height; ++i)
        assert(!im->pixels[i*4+3] == !bare->pixels[i*4+3]);
}

/* T5: the input handler tests alpha while the dial is redrawn. The hour
   is also redrawn over the last time, as a cache level is. */
static void test_support(void)
{
    static const Dial dials[] = {{32,28},{64,56},{192,168}};
    size_t i;
    for (i = 0; i < sizeof(dials)/sizeof(*dials); ++i) {
        int art = dials[i].art, minute, second;
        DockImage bare = dial(dials[i].box,art,-1,0,-1), im = dial(dials[i].box,art,0,0,-1);
        for (minute = 0; minute < 720; ++minute) {
            dock_clock_draw(&im,art,minute/60,minute%60,-1);
            expect_support(&im,&bare);
        }
        for (minute = 0; minute < 720; minute += 37) for (second = 0; second < 60; ++second) {
            dock_clock_draw(&im,art,minute/60,minute%60,second);
            expect_support(&im,&bare);
        }
        free(im.pixels); free(bare.pixels);
    }
}

static void expect_same_level(const DockCache *a, const DockCache *b, int level)
{
    const DockImage *x = &a->image[level], *y = &b->image[level];
    assert(x->width == y->width && x->height == y->height);
    assert(!memcmp(x->pixels,y->pixels,(size_t)x->width*x->height*4));
}

/* T6 */
static void test_no_residue(void)
{
    DockSettings s = dock_settings_default();
    DockCache used, fresh;
    int level;
    assert(dock_clock_cache_build(&used,&s) && dock_clock_cache_build(&fresh,&s));
    for (level = 0; level < s.levels; level += 16) {
        assert(dock_clock_cache_show(&used,&s,level,10,9,36));
        assert(dock_clock_cache_show(&used,&s,level,4,41,-1));
        assert(dock_clock_cache_show(&fresh,&s,level,4,41,-1));
        expect_same_level(&used,&fresh,level);
        assert(dock_clock_cache_show(&used,&s,level,4,41,-1));
        expect_same_level(&used,&fresh,level);
        assert(dock_clock_cache_show(&used,&s,level,0,0,-1));
        assert(dock_clock_cache_show(&fresh,&s,level,12,0,-1));
        expect_same_level(&used,&fresh,level);
        assert(dock_clock_cache_show(&used,&s,level,15,0,-1));
        assert(dock_clock_cache_show(&fresh,&s,level,3,0,-1));
        expect_same_level(&used,&fresh,level);
    }
    dock_cache_free(&used); dock_cache_free(&fresh);
}

/* T7 */
static void test_cache(void)
{
    static const DockCache empty;
    DockSettings s = dock_settings_default();
    DockCache cache;
    DockImage bare;
    uint16_t *runs;
    size_t length;
    int l;
    assert(dock_clock_cache_build(&cache,&s));
    assert(cache.levels == s.levels && cache.bytes == dock_cache_bytes(&s) && cache.stamp);
    for (l = 0; l < s.levels; ++l) {
        assert(cache.image[l].width == dock_level_size(&s,l) && cache.image[l].height == cache.image[l].width);
        assert(cache.runs[l]);
    }
    bare = dial(64,56,-1,0,-1);
    assert(!memcmp(bare.pixels,cache.image[32].pixels,64*64*4));
    free(bare.pixels);
    assert(!dock_clock_cache_show(&cache,&s,-1,1,2,3));
    assert(!dock_clock_cache_show(&cache,&s,s.levels,1,2,3));
    assert(dock_clock_cache_show(&cache,&s,32,10,9,36));
    runs = dock_image_runs(&cache.image[32]);
    assert(runs && cache.runs[32]);
    length = ((size_t)64+1+(size_t)runs[64]*2)*sizeof(*runs);
    assert(!memcmp(runs,cache.runs[32],length));
    free(runs);
    dock_cache_free(&cache);
    s.cache_limit = dock_cache_bytes(&s)-1;
    memset(&cache,0x55,sizeof(cache));
    assert(!dock_clock_cache_build(&cache,&s));
    assert(!memcmp(&cache,&empty,sizeof(cache)));
}

/* DOCK_CLOCK_SHEET=<file>: the dial at five sizes, without and with the
   second hand, over a dark and a light ground, as a PPM to look at. */
static void write_sheet(const char *path)
{
    static const int sizes[] = {32,48,64,96,128};
    static const unsigned char ground[2][3] = {{86,90,98},{200,204,210}};
    enum { GAP = 16, WIDTH = 32+48+64+96+128+6*GAP, ROW = 128+2*GAP, ROWS = 4 };
    DockSettings s = dock_settings_default();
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
            DockImage im = dial(n,dock_art_extent(&s,n),10,9,row&1 ? 36 : -1);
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
    test_bare_dial();
    test_hands();
    test_support();
    test_no_residue();
    test_cache();
    if (sheet && *sheet) write_sheet(sheet);
    puts("dock clock tests passed");
    return 0;
}
