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

int main(void)
{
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
