/* PNG with one deflate block of fixed Huffman codes: a screen's flat areas
   and repeats come out small without the cost of building trees. Each row is
   filtered Sub or Up, whichever leaves less. */
#include <stdlib.h>
#include <string.h>
#include "dock_capture.h"

int dock_rect_intersect(DockRect *out, const DockRect *a, const DockRect *b)
{
    DockRect r = *a;
    if (b->left > r.left) r.left = b->left;
    if (b->top > r.top) r.top = b->top;
    if (b->right < r.right) r.right = b->right;
    if (b->bottom < r.bottom) r.bottom = b->bottom;
    if (r.left >= r.right || r.top >= r.bottom) return 0;
    *out = r;
    return 1;
}

int dock_rect_subtract(const DockRect *a, const DockRect *b, DockRect out[4])
{
    DockRect cut;
    int count = 0;
    if (a->left >= a->right || a->top >= a->bottom) return 0;
    if (!dock_rect_intersect(&cut,a,b)) { out[0] = *a; return 1; }
    if (a->top < cut.top) out[count++] = (DockRect){a->left,a->top,a->right,cut.top};
    if (cut.bottom < a->bottom) out[count++] = (DockRect){a->left,cut.bottom,a->right,a->bottom};
    if (a->left < cut.left) out[count++] = (DockRect){a->left,cut.top,cut.left,cut.bottom};
    if (cut.right < a->right) out[count++] = (DockRect){cut.right,cut.top,a->right,cut.bottom};
    return count;
}

int dock_capture_rect(DockRect *out, int x0, int y0, int x1, int y1, int width, int height)
{
    const DockRect screen = {0,0,width,height};
    DockRect r = {x0 < x1 ? x0 : x1, y0 < y1 ? y0 : y1, x0 < x1 ? x1 : x0, y0 < y1 ? y1 : y0};
    return dock_rect_intersect(out,&r,&screen);
}

enum { CHUNK = 32768, HASH_BITS = 15 };

typedef struct {
    FILE *file;
    unsigned long crc_table[256];
    unsigned char out[CHUNK+8];
    size_t used;
    unsigned long bits;
    int count, failed;
} Png;

static void chunk(Png *p, const char *type, const unsigned char *data, size_t length)
{
    unsigned char head[8], tail[4];
    unsigned long crc = 0xffffffffUL;
    size_t i;
    head[0] = (unsigned char)(length>>24); head[1] = (unsigned char)(length>>16);
    head[2] = (unsigned char)(length>>8); head[3] = (unsigned char)length;
    memcpy(head+4,type,4);
    for (i = 4; i < 8; ++i) crc = p->crc_table[(crc^head[i])&255]^(crc>>8);
    for (i = 0; i < length; ++i) crc = p->crc_table[(crc^data[i])&255]^(crc>>8);
    crc ^= 0xffffffffUL;
    tail[0] = (unsigned char)(crc>>24); tail[1] = (unsigned char)(crc>>16);
    tail[2] = (unsigned char)(crc>>8); tail[3] = (unsigned char)crc;
    if (fwrite(head,1,8,p->file) != 8 || (length && fwrite(data,1,length,p->file) != length) ||
        fwrite(tail,1,4,p->file) != 4) p->failed = 1;
}

static void byte(Png *p, unsigned int value)
{
    p->out[p->used++] = (unsigned char)value;
    if (p->used == CHUNK) { chunk(p,"IDAT",p->out,p->used); p->used = 0; }
}

/* Deflate packs from the low bit up. */
static void put(Png *p, unsigned long value, int count)
{
    p->bits |= value<<p->count;
    p->count += count;
    while (p->count >= 8) { byte(p,p->bits&255); p->bits >>= 8; p->count -= 8; }
}

/* A Huffman code goes high bit first. */
static void code(Png *p, unsigned int value, int length)
{
    unsigned int reversed = 0;
    int i;
    for (i = 0; i < length; ++i) reversed |= ((value>>i)&1U)<<(length-1-i);
    put(p,reversed,length);
}

static void symbol(Png *p, int s)
{
    if (s < 144) code(p,0x30+s,8);
    else if (s < 256) code(p,0x190+s-144,9);
    else if (s < 280) code(p,s-256,7);
    else code(p,0xc0+s-280,8);
}

static void match(Png *p, int length, int distance)
{
    static const unsigned short length_base[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,
        67,83,99,115,131,163,195,227,258};
    static const unsigned char length_extra[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static const unsigned short distance_base[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,
        769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    static const unsigned char distance_extra[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,
        12,12,13,13};
    int i = 28, d = 29;
    while (length_base[i] > length) --i;
    while (distance_base[d] > distance) --d;
    symbol(p,257+i);
    put(p,length-length_base[i],length_extra[i]);
    code(p,d,5);
    put(p,distance-distance_base[d],distance_extra[d]);
}

static void filter_row(unsigned char *out, const unsigned char *row, const unsigned char *above, size_t bytes)
{
    unsigned long sub = 0, up = 0;
    size_t i;
    if (above) for (i = 0; i < bytes; ++i) {
        sub += (unsigned)abs((signed char)(row[i]-(i < 3 ? 0 : row[i-3])));
        up += (unsigned)abs((signed char)(row[i]-above[i]));
    }
    if (above && up <= sub) {
        *out++ = 2;
        for (i = 0; i < bytes; ++i) out[i] = (unsigned char)(row[i]-above[i]);
    } else {
        *out++ = 1;
        for (i = 0; i < bytes; ++i) out[i] = (unsigned char)(row[i]-(i < 3 ? 0 : row[i-3]));
    }
}

int dock_png_write(FILE *file, const unsigned char *rgb, int width, int height, int stride)
{
    Png *p;
    unsigned char *raw, header[13] = {0};
    long *head;
    size_t row, total, at, i;
    unsigned long a = 1, b = 0;
    int y, ok;
    if (width < 1 || height < 1 || width > 16384 || height > 16384) return 0;
    row = (size_t)width*3+1;
    total = row*height;
    p = calloc(1,sizeof(*p));
    raw = malloc(total);
    head = malloc(sizeof(*head)<<HASH_BITS);
    if (!p || !raw || !head) { free(p); free(raw); free(head); return 0; }
    for (y = 0; y < height; ++y)
        filter_row(raw+y*row,rgb+(size_t)y*stride,y ? rgb+(size_t)(y-1)*stride : NULL,row-1);
    for (i = 0; i < 256; ++i) {
        unsigned long c = i;
        int k;
        for (k = 0; k < 8; ++k) c = c&1 ? 0xedb88320UL^(c>>1) : c>>1;
        p->crc_table[i] = c;
    }
    p->file = file;
    if (fwrite("\x89PNG\r\n\x1a\n",1,8,file) != 8) p->failed = 1;
    header[2] = (unsigned char)(width>>8); header[3] = (unsigned char)width;
    header[6] = (unsigned char)(height>>8); header[7] = (unsigned char)height;
    header[8] = 8; header[9] = 2;
    chunk(p,"IHDR",header,13);
    byte(p,0x78); byte(p,0x01);
    put(p,1,1); put(p,1,2); /* the last block, fixed codes */
    for (i = 0; i < (1U<<HASH_BITS); ++i) head[i] = -1;
    for (at = 0; at < total;) {
        int length = 0, distance = 0;
        if (at+3 <= total) {
            unsigned long key = ((unsigned long)raw[at]<<16)|((unsigned long)raw[at+1]<<8)|raw[at+2];
            unsigned int slot = (unsigned int)(((key*2654435761UL)&0xffffffffUL)>>(32-HASH_BITS));
            long from = head[slot];
            head[slot] = (long)at;
            if (from >= 0 && at-(size_t)from <= 32768) {
                const unsigned char *x = raw+from, *z = raw+at;
                int limit = total-at < 258 ? (int)(total-at) : 258;
                while (length < limit && x[length] == z[length]) ++length;
                distance = (int)(at-(size_t)from);
            }
        }
        if (length >= 3) { match(p,length,distance); at += length; }
        else symbol(p,raw[at++]);
    }
    symbol(p,256);
    if (p->count) put(p,0,8-p->count);
    for (at = 0; at < total;) {
        size_t n = total-at < 5552 ? total-at : 5552;
        for (i = 0; i < n; ++i) { a += raw[at+i]; b += a; }
        a %= 65521; b %= 65521; at += n;
    }
    byte(p,b>>8); byte(p,b&255); byte(p,a>>8); byte(p,a&255);
    if (p->used) chunk(p,"IDAT",p->out,p->used);
    chunk(p,"IEND",NULL,0);
    ok = !p->failed && !ferror(file);
    free(p); free(raw); free(head);
    return ok;
}
