#include "picture_thumb.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The fixtures are 320x240 in four flat quarters: red, green, blue, light. */
static const unsigned char quarter[4][3] = {{200,40,40},{40,180,60},{50,60,210},{225,225,225}};

static size_t load(const char *name, unsigned char **data)
{
    FILE *file = fopen(name,"rb");
    size_t length;
    assert(file);
    *data = malloc(1<<20);
    length = fread(*data,1,1<<20,file);
    assert(length > 100 && length < 1<<20);
    fclose(file);
    return length;
}

/* Decodes a copy of exactly length bytes, so that a read past it is caught. */
static int decode(const unsigned char *data, size_t length, int size, unsigned char **out, int *side)
{
    unsigned char *copy = malloc(length ? length : 1), *work;
    const unsigned char *rgb;
    size_t need;
    int ok = 0;
    memcpy(copy,data,length);
    need = dock_picture_thumb_work(copy,length,size);
    work = need ? malloc(need) : NULL;
    if (work && dock_picture_thumb(copy,length,size,work,&rgb,side)) {
        ok = 1;
        if (out) {
            *out = malloc((size_t)*side**side*3);
            memcpy(*out,rgb,(size_t)*side**side*3);
        }
    }
    free(work);
    free(copy);
    return ok;
}

static void check_quarters(const char *name, int size, int expected_side)
{
    unsigned char *data, *out;
    size_t length = load(name,&data);
    int side, i, k;
    assert(decode(data,length,size,&out,&side));
    assert(side == expected_side);
    for (i = 0; i < 4; ++i) {
        /* The middle of each quarter of the centre square. */
        int x = side/4+(i&1)*side/2, y = side/4+(i/2)*side/2;
        const unsigned char *pixel = out+((size_t)y*side+x)*3;
        for (k = 0; k < 3; ++k) {
            int want = quarter[i][k];
            assert(abs(pixel[k]-want) <= 1);
        }
    }
    free(out);
    free(data);
}

/* Cut and scribbled files are refused or decoded, never read or written
   outside their buffers (the sanitizer build checks that). */
static void damage(const char *name)
{
    unsigned char *data, *bad;
    size_t length = load(name,&data), at;
    unsigned long seed = 1;
    int i, k, side;
    bad = malloc(length);
    for (at = 0; at < length; at += 7) decode(data,at,112,NULL,&side);
    for (i = 0; i < 3000; ++i) {
        memcpy(bad,data,length);
        for (k = 0; k <= i%6; ++k) {
            seed = seed*1103515245+12345;
            at = (seed>>8)%(i&1 && length > 700 ? 700 : length);
            seed = seed*1103515245+12345;
            bad[at] = seed>>16;
        }
        decode(bad,length,8+i%200,NULL,&side);
    }
    free(bad);
    free(data);
}

/* More than twice as wide as high, or the reverse: whole in its square,
   the box's colour round it. A 24-bit BMP of one colour. */
static void check_whole(int width, int height)
{
    static unsigned char data[54+1210*400];
    size_t stride = (width*3+3)/4*4, length = 54+stride*height;
    unsigned char *out;
    int side, x, y;
    memset(data,0,54);
    data[0] = 'B'; data[1] = 'M'; data[10] = 54; data[14] = 40; data[26] = 1; data[28] = 24;
    data[18] = width&255; data[19] = width>>8; data[22] = height&255; data[23] = height>>8;
    memset(data+54,200,stride*height);
    assert(decode(data,length,112,&out,&side));
    assert(side >= 112);
    for (y = 0; y < side; ++y)
        for (x = 0; x < side; ++x) {
            const unsigned char *pixel = out+((size_t)y*side+x)*3;
            int across = width > height ? y : x;
            /* The middle line is the picture, the edge the box. */
            if (across == side/2) assert(pixel[0] == 200 && pixel[2] == 200);
            if (!across) assert(pixel[0] == 40 && pixel[2] == 44);
        }
    free(out);
}

/* Stripes one pixel wide, shrunk 180 to 96, come out even; a flat colour
   stays itself at any ratio; two pixels enlarged meet smoothly. */
static void check_resample(void)
{
    static unsigned char in[190*180*3], out[96*96*3];
    int x, y, i, sides[] = {1,7,95,96,97,180}, k;
    for (y = 0; y < 180; ++y)
        for (x = 0; x < 190*3; ++x) in[y*190*3+x] = (x/3)&1 ? 255 : 0;
    dock_picture_resample(in,190,180,out,96);
    for (i = 0; i < 96*96*3; ++i) assert(out[i] >= 119 && out[i] <= 136);
    memset(in,201,sizeof(in));
    for (k = 0; k < 6; ++k) {
        memset(out,0,sizeof(out));
        dock_picture_resample(in,sides[k],sides[k],out,96);
        for (i = 0; i < 96*96*3; ++i) assert(out[i] == 201);
    }
    /* The largest sides, whose sums need the shift. */
    {
        static const int large[] = {4096,4097,8191,8192};
        unsigned char *big = malloc((size_t)8192*8192*3);
        assert(big);
        memset(big,255,(size_t)8192*8192*3);
        for (k = 0; k < 4; ++k) {
            memset(out,0,sizeof(out));
            dock_picture_resample(big,large[k],large[k],out,96);
            for (i = 0; i < 96*96*3; ++i) assert(out[i] == 255);
        }
        free(big);
    }
    memset(in,0,12);
    for (i = 3; i < 6; ++i) in[i] = in[i+6] = 255;
    dock_picture_resample(in,2,2,out,5);
    assert(out[0] == 0 && out[6] == 128 && out[12] == 255);
}

int main(void)
{
    check_resample();
    {
        /* A chunk length that wraps a 32-bit step is refused, not looped. */
        static const unsigned char wrap[64] = {'F','O','R','M',0,0,0,56,'I','L','B','M',
            'A','N','N','O',0xff,0xff,0xff,0xf8};
        unsigned char *out = NULL;
        int side;
        assert(!decode(wrap,sizeof(wrap),112,&out,&side));
    }
    check_whole(400,40);
    check_whole(40,400);
    static const char *const names[5] = {"tests/data/quad.png","tests/data/quad-rgba.png",
        "tests/data/quad.gif","tests/data/quad.bmp","tests/data/quad.iff"};
    int i;
    for (i = 0; i < 5; ++i) {
        check_quarters(names[i],112,120); /* shrunk by 2 */
        check_quarters(names[i],240,240); /* as it is */
        damage(names[i]);
    }
    puts("picture thumb tests passed");
    return 0;
}
