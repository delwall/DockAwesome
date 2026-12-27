/* PNG with one deflate block of fixed Huffman codes: a screen's flat areas
   and repeats come out small without the cost of building trees. The codes
   are looked up, and rows, matches and checksums go a longword at a time
   where they can: a full screen is saved while the user waits for it. */
#include <stdint.h>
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
    /* The pointer stops one short of the far edges: there it means the edge. */
    if (r.right == width-1 && r.right > r.left) r.right = width;
    if (r.bottom == height-1 && r.bottom > r.top) r.bottom = height;
    return dock_rect_intersect(out,&r,&screen);
}

enum { CHUNK = 32768, HASH_BITS = 15 };

typedef struct {
    DockPngSink sink;
    void *context;
    uint32_t crc_table[256];
    uint32_t length_bits[259]; /* code and extra bits of a match length */
    uint16_t literal_bits[288];
    unsigned char literal_count[288], length_count[259], distance_code[30];
    int32_t head[1<<HASH_BITS];
    unsigned char out[CHUNK+8];
    size_t used;
    uint32_t bits;
    int count, failed;
} Png;

static uint32_t load(const unsigned char *p) { uint32_t v; memcpy(&v,p,4); return v; }

static void send(Png *p, const void *data, size_t length)
{
    if (!p->failed && length && !p->sink(p->context,data,length)) p->failed = 1;
}

static void chunk(Png *p, const char *type, const unsigned char *data, size_t length)
{
    unsigned char head[8], tail[4];
    uint32_t crc = 0xffffffffUL;
    size_t i;
    head[0] = (unsigned char)(length>>24); head[1] = (unsigned char)(length>>16);
    head[2] = (unsigned char)(length>>8); head[3] = (unsigned char)length;
    memcpy(head+4,type,4);
    for (i = 4; i < 8; ++i) crc = p->crc_table[(crc^head[i])&255]^(crc>>8);
    for (i = 0; i < length; ++i) crc = p->crc_table[(crc^data[i])&255]^(crc>>8);
    crc ^= 0xffffffffUL;
    tail[0] = (unsigned char)(crc>>24); tail[1] = (unsigned char)(crc>>16);
    tail[2] = (unsigned char)(crc>>8); tail[3] = (unsigned char)crc;
    send(p,head,8);
    send(p,data,length);
    send(p,tail,4);
}

/* Deflate packs from the low bit up; at most 25 bits are ever waiting. */
static void put(Png *p, uint32_t value, int count)
{
    p->bits |= value<<p->count;
    p->count += count;
    while (p->count >= 8) {
        p->out[p->used++] = (unsigned char)p->bits;
        p->bits >>= 8; p->count -= 8;
    }
    if (p->used >= CHUNK) { chunk(p,"IDAT",p->out,p->used); p->used = 0; }
}

/* A Huffman code goes high bit first. */
static uint32_t reversed(uint32_t value, int length)
{
    uint32_t out = 0;
    int i;
    for (i = 0; i < length; ++i) out |= ((value>>i)&1U)<<(length-1-i);
    return out;
}

static void tables(Png *p)
{
    static const uint16_t base[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,
        67,83,99,115,131,163,195,227,258};
    static const unsigned char extra[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    int i, k, length;
    for (i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (k = 0; k < 8; ++k) c = c&1 ? 0xedb88320UL^(c>>1) : c>>1;
        p->crc_table[i] = c;
    }
    for (i = 0; i < 288; ++i) {
        int n = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
        uint32_t code = i < 144 ? 0x30+i : i < 256 ? 0x190+i-144 : i < 280 ? i-256 : 0xc0+i-280;
        p->literal_bits[i] = (uint16_t)reversed(code,n);
        p->literal_count[i] = (unsigned char)n;
    }
    for (length = 3, i = 0; length <= 258; ++length) {
        while (i < 28 && base[i+1] <= length) ++i;
        p->length_bits[length] = p->literal_bits[257+i]|
            (uint32_t)(length-base[i])<<p->literal_count[257+i];
        p->length_count[length] = (unsigned char)(p->literal_count[257+i]+extra[i]);
    }
    for (i = 0; i < 30; ++i) p->distance_code[i] = (unsigned char)reversed(i,5);
}

static void match(Png *p, int length, uint32_t distance)
{
    uint32_t d = distance-1;
    int code = (int)d, extra = 0;
    if (d >= 4) {
        int top = 2;
        while (d>>(top+1)) ++top;
        extra = top-1;
        code = 2*top+(int)((d>>extra)&1U);
    }
    put(p,p->length_bits[length],p->length_count[length]);
    put(p,p->distance_code[code]|(d&((1UL<<extra)-1))<<5,5+extra);
}

/* The first row against its left neighbour, the others against the row
   above: flat areas and repeated rows become zeros. */
static void filter_row(unsigned char *out, const unsigned char *row, const unsigned char *above, size_t bytes)
{
    size_t i = 0;
    if (!above) {
        *out++ = 1;
        for (; i < bytes; ++i) out[i] = (unsigned char)(row[i]-(i < 3 ? 0 : row[i-3]));
        return;
    }
    *out++ = 2;
    for (; i+4 <= bytes; i += 4) {
        uint32_t x = load(row+i), y = load(above+i);
        /* Four bytes subtracted, none borrowing from the next. */
        uint32_t v = ((x|0x80808080UL)-(y&0x7f7f7f7fUL))^((x^~y)&0x80808080UL);
        memcpy(out+i,&v,4);
    }
    for (; i < bytes; ++i) out[i] = (unsigned char)(row[i]-above[i]);
}

static uint32_t adler(const unsigned char *data, size_t length)
{
    uint32_t a = 1, b = 0;
    while (length) {
        size_t n = length < 5552 ? length : 5552;
        length -= n;
        for (; n >= 8; n -= 8, data += 8) {
            a += data[0]; b += a; a += data[1]; b += a; a += data[2]; b += a; a += data[3]; b += a;
            a += data[4]; b += a; a += data[5]; b += a; a += data[6]; b += a; a += data[7]; b += a;
        }
        while (n--) { a += *data++; b += a; }
        a %= 65521; b %= 65521;
    }
    return b<<16|a;
}

static size_t filtered_size(int width, int height) { return ((size_t)width*3+1)*height; }

size_t dock_png_work(int width, int height)
{
    if (width < 1 || height < 1 || width > 16384 || height > 16384) return 0;
    return sizeof(Png)+filtered_size(width,height);
}

int dock_png_write(DockPngSink sink, void *context, const unsigned char *rgb,
    int width, int height, int stride, void *work)
{
    Png *p = work;
    unsigned char *raw, header[13] = {0}, tail[4];
    size_t row, total, at, i;
    uint32_t sum;
    int y;
    if (!sink || !work || !dock_png_work(width,height)) return 0;
    row = (size_t)width*3+1;
    total = filtered_size(width,height);
    raw = (unsigned char *)(p+1);
    for (y = 0; y < height; ++y)
        filter_row(raw+y*row,rgb+(size_t)y*stride,y ? rgb+(size_t)(y-1)*stride : NULL,row-1);
    p->sink = sink; p->context = context;
    p->used = 0; p->bits = 0; p->count = 0; p->failed = 0;
    tables(p);
    send(p,"\x89PNG\r\n\x1a\n",8);
    header[2] = (unsigned char)(width>>8); header[3] = (unsigned char)width;
    header[6] = (unsigned char)(height>>8); header[7] = (unsigned char)height;
    header[8] = 8; header[9] = 2;
    chunk(p,"IHDR",header,13);
    put(p,0x78,8); put(p,0x01,8);
    put(p,1,1); put(p,1,2); /* the last block, fixed codes */
    for (i = 0; i < (1U<<HASH_BITS); ++i) p->head[i] = -1;
    for (at = 0; at < total;) {
        int length = 0;
        uint32_t distance = 0;
        if (at+4 <= total) {
            uint32_t word = load(raw+at);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
            uint32_t key = word&0xffffffUL;
#else
            uint32_t key = word>>8;
#endif
            uint32_t slot = (uint32_t)(key*2654435761UL)>>(32-HASH_BITS);
            int32_t from = p->head[slot];
            p->head[slot] = (int32_t)at;
            if (from >= 0 && at-(size_t)from <= 32768) {
                const unsigned char *x = raw+from, *z = raw+at;
                int limit = total-at < 258 ? (int)(total-at) : 258;
                while (length+4 <= limit && load(x+length) == load(z+length)) length += 4;
                while (length < limit && x[length] == z[length]) ++length;
                distance = (uint32_t)(at-(size_t)from);
            }
        }
        if (length >= 3) { match(p,length,distance); at += length; }
        else { put(p,p->literal_bits[raw[at]],p->literal_count[raw[at]]); ++at; }
    }
    put(p,p->literal_bits[256],p->literal_count[256]);
    if (p->count) put(p,0,8-p->count);
    sum = adler(raw,total);
    tail[0] = (unsigned char)(sum>>24); tail[1] = (unsigned char)(sum>>16);
    tail[2] = (unsigned char)(sum>>8); tail[3] = (unsigned char)sum;
    for (i = 0; i < 4; ++i) put(p,tail[i],8);
    if (p->used) chunk(p,"IDAT",p->out,p->used);
    chunk(p,"IEND",NULL,0);
    return !p->failed;
}
