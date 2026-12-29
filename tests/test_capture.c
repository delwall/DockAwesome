#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dock_capture.h"
#include "picture_thumb.h"

static void rectangles(void)
{
    DockRect r, out[4];
    int ax, ay, bx, by;
    assert(dock_capture_rect(&r,10,20,4,5,100,100) && r.left == 4 && r.top == 5 && r.right == 10 && r.bottom == 20);
    assert(!dock_capture_rect(&r,7,7,7,30,100,100));
    assert(dock_capture_rect(&r,-5,-5,200,200,100,80) && r.left == 0 && r.right == 100 && r.bottom == 80);
    assert(dock_capture_rect(&r,0,0,99,79,100,80) && r.right == 100 && r.bottom == 80);
    assert(!dock_capture_rect(&r,99,0,99,40,100,80));
    /* a - b covers each pixel of a outside b exactly once. */
    for (ax = 0; ax < 6; ++ax) for (ay = 0; ay < 6; ++ay) for (bx = 0; bx < 6; ++bx) for (by = 0; by < 6; ++by) {
        const DockRect a = {ax,ay,ax+3,ay+4}, b = {bx,by,bx+4,by+2};
        int x, y, i, count = dock_rect_subtract(&a,&b,out);
        for (y = 0; y < 12; ++y) for (x = 0; x < 12; ++x) {
            int in_a = x >= a.left && x < a.right && y >= a.top && y < a.bottom;
            int in_b = x >= b.left && x < b.right && y >= b.top && y < b.bottom;
            int hit = 0;
            for (i = 0; i < count; ++i)
                hit += x >= out[i].left && x < out[i].right && y >= out[i].top && y < out[i].bottom;
            assert(hit == (in_a && !in_b));
        }
    }
}

static int to_file(void *context, const unsigned char *data, size_t length)
{
    return fwrite(data,1,length,context) == length;
}

/* A square picture comes back pixel for pixel from the thumbnail decoder. */
static void png(int size, int noise)
{
    unsigned char *rgb = malloc((size_t)size*size*3), *file_data, *work;
    const unsigned char *decoded;
    FILE *file = tmpfile();
    long length;
    size_t need;
    int x, y, side = 0;
    assert(rgb && file);
    for (y = 0; y < size; ++y) for (x = 0; x < size; ++x) {
        unsigned char *p = rgb+((size_t)y*size+x)*3;
        p[0] = (unsigned char)(noise ? rand() : x < size/2 ? 30 : x);
        p[1] = (unsigned char)(noise ? rand() : y);
        p[2] = (unsigned char)(noise ? rand() : 200);
    }
    work = malloc(dock_png_work(size,size));
    assert(work && dock_png_write(to_file,file,rgb,size,size,size*3,work));
    free(work);
    length = ftell(file);
    file_data = malloc(length);
    rewind(file);
    assert(file_data && fread(file_data,1,length,file) == (size_t)length);
    need = dock_picture_thumb_work(file_data,length,size);
    assert(need);
    work = malloc(need);
    assert(work && dock_picture_thumb(file_data,length,size,work,&decoded,&side));
    assert(side == size && !memcmp(decoded,rgb,(size_t)size*size*3));
    if (!noise && size > 100) assert(length < (long)size*size*3/10);
    fclose(file);
    free(work); free(file_data); free(rgb);
}

int main(void)
{
    rectangles();
    png(16,0);
    png(17,1);
    png(112,0);
    png(240,0);
    png(240,1); /* several IDAT chunks */
    puts("capture tests passed");
    return 0;
}
