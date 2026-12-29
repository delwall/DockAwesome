#include "jpeg_thumb.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The fixtures are 640x480 in four flat quarters: red, green, blue, light. */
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
    need = dock_jpeg_thumb_work(copy,length,size);
    work = need ? malloc(need) : NULL;
    if (work && dock_jpeg_thumb(copy,length,size,work,&rgb,side)) {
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

static void check_quarters(const char *name, int size, int expected_side, int gray)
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
            int want = gray ? (quarter[i][0]*299+quarter[i][1]*587+quarter[i][2]*114+500)/1000 :
                quarter[i][k];
            assert(abs(pixel[k]-want) <= 4);
        }
    }
    free(out);
    free(data);
}

static void same(const char *one, const char *other, int size)
{
    unsigned char *a, *b, *out_a, *out_b;
    size_t length_a = load(one,&a), length_b = load(other,&b);
    int side_a, side_b;
    assert(decode(a,length_a,size,&out_a,&side_a));
    assert(decode(b,length_b,size,&out_b,&side_b));
    assert(side_a == side_b && !memcmp(out_a,out_b,(size_t)side_a*side_a*3));
    free(out_a);
    free(out_b);
    free(a);
    free(b);
}

/* A file cut near its end keeps what was read; stray bytes before a marker
   are passed over. */
static void damaged_but_usable(const char *name)
{
    unsigned char *data, *padded;
    size_t length = load(name,&data), at;
    int side;
    assert(decode(data,length-length/10,112,NULL,&side));
    assert(!decode(data,length/8,112,NULL,&side));
    for (at = 2; data[at] != 0xff || data[at+1] != 0xdb; ++at) ;
    padded = malloc(length+1);
    memcpy(padded,data,at);
    padded[at] = 0;
    memcpy(padded+at+1,data+at,length-at);
    assert(decode(padded,length+1,112,NULL,&side));
    free(padded);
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
    for (at = 0; at < length; at += 7) decode(data,at,i = 8+(int)(at%400),NULL,&side);
    for (i = 0; i < 3000; ++i) {
        memcpy(bad,data,length);
        for (k = 0; k <= i%6; ++k) {
            seed = seed*1103515245+12345;
            at = (seed>>8)%(i&1 && length > 700 ? 700 : length);
            seed = seed*1103515245+12345;
            bad[at] = seed>>16;
        }
        decode(bad,length,8+i%500,NULL,&side);
    }
    free(bad);
    free(data);
}

int main(void)
{
    static const char *const names[5] = {
        "tests/data/quad.jpg","tests/data/quad-progressive.jpg","tests/data/quad-gray.jpg",
        "tests/data/quad-scans.jpg","tests/data/quad-restart.jpg"};
    int i;
    check_quarters(names[0],112,120,0); /* 2/8 */
    check_quarters(names[0],40,60,0);   /* 1/8 */
    check_quarters(names[1],60,60,0);   /* the first scan */
    check_quarters(names[2],112,120,1);
    check_quarters(names[0],200,240,0); /* 4/8 */
    check_quarters(names[0],400,480,0); /* whole */
    check_quarters(names[1],112,120,0); /* every scan */
    check_quarters(names[1],400,480,0);
    /* The same coefficients, read in scans or as they come: the same pixels
       where every scan is read, and at 1/8. */
    same(names[0],names[1],400);
    same(names[0],names[1],40);
    check_quarters(names[3],112,120,0); /* a scan per component */
    check_quarters(names[3],40,60,0);
    check_quarters(names[4],112,120,0); /* restart markers between scans' blocks */
    check_quarters(names[4],400,480,0);
    damaged_but_usable(names[0]);
    for (i = 0; i < 5; ++i) damage(names[i]);
    puts("jpeg thumb tests passed");
    return 0;
}
