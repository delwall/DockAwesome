#include "picture_thumb.h"
#include <stdint.h>
#include <string.h>

enum { MAX_SIDE = 8192, WINDOW = 32768, CHUNK = 65536, LOOK = 10 };

/* What shows through a transparent pixel: the box's dark glass. */
enum { BACK_R = 40, BACK_G = 40, BACK_B = 44 };

/* The centre square of a width*height picture, each factor*factor pixels
   summed into one: side of them a side. Rows may come in any order. A very
   wide or tall picture is taken whole instead: the square is its long side,
   and what it does not cover stays the box's colour. */
typedef struct {
    int factor, side, left, top, span; /* span = side*factor source pixels */
    int width, first, end;             /* the picture's width and rows used */
    uint32_t *sum;                     /* side*side*3 */
} Square;

typedef enum { KIND_PNG, KIND_GIF, KIND_ILBM, KIND_BMP } Kind;

typedef struct {
    Kind kind;
    int width, height;
    /* PNG */
    int depth, colour;
    /* ILBM */
    int planes, masking, packed, chunky;
    uint32_t viewmode;
    /* BMP */
    int bits, upward;
    size_t pixels;
    /* The pixel data, and the palette as RGB. */
    const unsigned char *body;
    size_t body_length;
    const unsigned char *palette, *alpha;
    int colours, alphas, entry;        /* entry: bytes a palette colour takes */
} Picture;

static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3];
}
static int be16(const unsigned char *p) { return p[0]<<8 | p[1]; }
static int le16(const unsigned char *p) { return p[1]<<8 | p[0]; }
static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[3]<<24 | (uint32_t)p[2]<<16 | (uint32_t)p[1]<<8 | p[0];
}

static int parse_png(const unsigned char *d, size_t n, Picture *p)
{
    size_t at = 8;
    int interlaced = 1;
    while (at+12 <= n) {
        uint32_t length = be32(d+at);
        const unsigned char *s = d+at+8;
        if (length > n-at-12) {
            /* A cut file: what is there of its last chunk. */
            if (!p->body || memcmp(d+at+4,"IDAT",4)) break;
            p->body_length += length;
            break;
        }
        if (!memcmp(d+at+4,"IHDR",4) && length >= 13) {
            uint32_t width = be32(s), height = be32(s+4);
            if (width > MAX_SIDE || height > MAX_SIDE) return 0;
            p->width = width;
            p->height = height;
            p->depth = s[8];
            p->colour = s[9];
            interlaced = s[10] || s[11] || s[12];
        } else if (!memcmp(d+at+4,"PLTE",4)) {
            p->palette = s;
            p->colours = length/3 > 256 ? 256 : length/3;
        } else if (!memcmp(d+at+4,"tRNS",4)) {
            p->alpha = s;
            p->alphas = length > 256 ? 256 : length;
        } else if (!memcmp(d+at+4,"IDAT",4)) {
            if (!p->body) p->body = d+at;
            p->body_length += length;
        } else if (!memcmp(d+at+4,"IEND",4)) {
            break;
        }
        at += 12+(size_t)length;
    }
    if (interlaced || !p->body || p->body_length > n) return 0;
    switch (p->colour) {
    case 0: return p->depth == 1 || p->depth == 2 || p->depth == 4 || p->depth == 8 || p->depth == 16;
    case 3: return p->palette && (p->depth == 1 || p->depth == 2 || p->depth == 4 || p->depth == 8);
    case 2: case 4: case 6: return p->depth == 8 || p->depth == 16;
    }
    return 0;
}

static int parse_gif(const unsigned char *d, size_t n, Picture *p)
{
    size_t at = 13;
    const unsigned char *global = NULL;
    int global_colours = 0, transparent = -1;
    if (n < 14) return 0;
    if (d[10]&0x80) {
        global = d+at;
        global_colours = 2<<(d[10]&7);
        at += (size_t)global_colours*3;
    }
    while (at < n) {
        if (d[at] == 0x21 && at+2 < n) {
            if (d[at+1] == 0xf9 && at+7 < n && d[at+2] == 4 && d[at+3]&1) transparent = d[at+6];
            for (at += 2; at < n && d[at]; at += 1+(size_t)d[at]) ;
            ++at;
        } else if (d[at] == 0x2c && at+10 < n) {
            /* The first frame: its own size is the picture's. */
            int flags = d[at+9];
            p->width = le16(d+at+5);
            p->height = le16(d+at+7);
            p->packed = flags&0x40; /* interlaced */
            at += 10;
            p->palette = global;
            p->colours = global_colours;
            if (flags&0x80) {
                p->palette = d+at;
                p->colours = 2<<(flags&7);
                at += (size_t)p->colours*3;
            }
            if (!p->palette || at+1 >= n) return 0;
            p->alphas = transparent; /* the clear index, or -1 */
            p->body = d+at;
            p->body_length = n-at;
            return 1;
        } else {
            return 0;
        }
    }
    return 0;
}

static int parse_ilbm(const unsigned char *d, size_t n, Picture *p)
{
    size_t at = 12;
    int header = 0;
    p->chunky = !memcmp(d+8,"PBM ",4);
    while (at+8 <= n) {
        uint32_t length = be32(d+at+4), there = length > n-at-8 ? n-at-8 : length;
        const unsigned char *s = d+at+8;
        if (!memcmp(d+at,"BMHD",4) && there >= 20) {
            p->width = be16(s);
            p->height = be16(s+2);
            p->planes = s[8];
            p->masking = s[9];
            p->packed = s[10];
            header = 1;
        } else if (!memcmp(d+at,"CMAP",4)) {
            p->palette = s;
            p->colours = there/3 > 256 ? 256 : there/3;
        } else if (!memcmp(d+at,"CAMG",4) && there >= 4) {
            p->viewmode = be32(s);
        } else if (!memcmp(d+at,"BODY",4)) {
            p->body = s;
            p->body_length = there;
            break;
        }
        /* A cut-off chunk is the last: with a 32-bit size_t a length near
           2^32 stepped nowhere. */
        if (length > n-at-8) break;
        at += 8+(size_t)length+(length&1);
    }
    if (!header || !p->body || p->packed > 1) return 0;
    if (p->chunky) return p->planes == 8 && p->palette;
    if (p->planes == 24 || p->planes == 32) return 1;
    return p->planes >= 1 && p->planes <= 8 && p->palette;
}

static int parse_bmp(const unsigned char *d, size_t n, Picture *p)
{
    uint32_t header, compression, offset;
    int32_t width, height;
    size_t stride;
    if (n < 54) return 0;
    offset = le32(d+10);
    header = le32(d+14);
    if (header < 40 || header > n-14) return 0;
    width = (int32_t)le32(d+18);
    height = (int32_t)le32(d+22);
    p->bits = le16(d+28);
    compression = le32(d+30);
    if (width < 1 || width > MAX_SIDE || height < -MAX_SIDE || height > MAX_SIDE || !height) return 0;
    p->width = width;
    p->height = height < 0 ? -height : height;
    p->upward = height > 0;
    /* 3: bit fields, taken for 32 bits in the usual BGRA order. */
    if (compression != 0 && !(compression == 3 && p->bits == 32)) return 0;
    if (p->bits != 1 && p->bits != 4 && p->bits != 8 && p->bits != 24 && p->bits != 32) return 0;
    if (p->bits <= 8) {
        uint32_t used = le32(d+46);
        p->colours = used && used < 1u<<p->bits ? used : 1u<<p->bits;
        p->palette = d+14+header;
        p->entry = 4;
        if (14+header+(size_t)p->colours*4 > n) return 0;
    }
    stride = ((size_t)p->width*p->bits+31)/32*4;
    if (offset > n || stride*p->height > n-offset) return 0;
    p->pixels = offset;
    return 1;
}

static int parse(const unsigned char *d, size_t n, int size, Picture *p)
{
    int ok = 0;
    memset(p,0,sizeof(*p));
    p->entry = 3;
    if (size < 8 || size > 512 || n < 26 || n > (64UL<<20)) return 0;
    if (!memcmp(d,"\x89PNG\r\n\x1a\n",8)) {
        p->kind = KIND_PNG;
        ok = parse_png(d,n,p);
    } else if (!memcmp(d,"GIF87a",6) || !memcmp(d,"GIF89a",6)) {
        p->kind = KIND_GIF;
        ok = parse_gif(d,n,p);
    } else if (!memcmp(d,"FORM",4) && (!memcmp(d+8,"ILBM",4) || !memcmp(d+8,"PBM ",4))) {
        p->kind = KIND_ILBM;
        ok = parse_ilbm(d,n,p);
    } else if (d[0] == 'B' && d[1] == 'M') {
        p->kind = KIND_BMP;
        ok = parse_bmp(d,n,p);
    }
    return ok && p->width >= 1 && p->height >= 1 && p->width <= MAX_SIDE && p->height <= MAX_SIDE;
}

static void square_shape(const Picture *p, int size, Square *q)
{
    int shorter = p->width < p->height ? p->width : p->height;
    int longer = p->width < p->height ? p->height : p->width;
    int side = longer > 2*shorter ? longer : shorter;
    q->factor = side/size > 1 ? side/size : 1;
    q->side = side/q->factor;
    q->span = q->side*q->factor;
    q->left = (p->width-q->span)/2;
    q->top = (p->height-q->span)/2;
    q->width = p->width;
    q->first = q->top > 0 ? q->top : 0;
    q->end = q->top+q->span < p->height ? q->top+q->span : p->height;
}

/* A square wider than the picture: sums of differences from the box's
   colour, which every output pixel starts as. */
static void whole_row(const Square *q, const unsigned char *rgb, uint32_t *sum)
{
    int x;
    for (x = 0; x < q->span; ++x) {
        int from = q->left+x;
        uint32_t *to = sum+x/q->factor*3;
        if (from < 0 || from >= q->width) continue;
        to[0] += (uint32_t)(rgb[from*3]-BACK_R);
        to[1] += (uint32_t)(rgb[from*3+1]-BACK_G);
        to[2] += (uint32_t)(rgb[from*3+2]-BACK_B);
    }
}

/* One row of the picture, RGB for each of its pixels. */
static void square_row(Square *q, int y, const unsigned char *rgb)
{
    uint32_t *sum;
    int x, i;
    y -= q->top;
    if (y < 0 || y >= q->span) return;
    sum = q->sum+(size_t)(y/q->factor)*q->side*3;
    if (q->left < 0 || q->top < 0) { whole_row(q,rgb,sum); return; }
    rgb += q->left*3;
    for (x = 0; x < q->side; ++x, sum += 3) {
        uint32_t r = sum[0], g = sum[1], b = sum[2];
        for (i = 0; i < q->factor; ++i, rgb += 3) { r += rgb[0]; g += rgb[1]; b += rgb[2]; }
        sum[0] = r; sum[1] = g; sum[2] = b;
    }
}

static inline void blend(unsigned char *to, int r, int g, int b, int a)
{
    if (a != 255) {
        r = BACK_R+((r-BACK_R)*a+127)/255;
        g = BACK_G+((g-BACK_G)*a+127)/255;
        b = BACK_B+((b-BACK_B)*a+127)/255;
    }
    to[0] = r; to[1] = g; to[2] = b;
}

static inline void indexed(const Picture *p, unsigned char *to, int index)
{
    if (index < p->colours) {
        const unsigned char *c = p->palette+(size_t)index*p->entry;
        if (p->entry == 4) { to[0] = c[2]; to[1] = c[1]; to[2] = c[0]; }
        else { to[0] = c[0]; to[1] = c[1]; to[2] = c[2]; }
    } else {
        to[0] = BACK_R; to[1] = BACK_G; to[2] = BACK_B;
    }
}

/* ---- inflate ---------------------------------------------------------- */

typedef struct {
    uint16_t fast[1<<LOOK];   /* symbol<<4 | length; 0: longer */
    uint16_t count[16];       /* codes of each length */
    uint16_t symbol[288];     /* in code order */
} Codes;

typedef struct {
    const unsigned char *in, *end;
    uint32_t bits;            /* the next bits, lowest first */
    int count, overrun;
    Codes literal, distance;
    unsigned char *out;       /* history and what is not yet taken */
    size_t at, taken, limit;
    /* PNG rows as they arrive. */
    const Picture *picture;
    Square *square;
    unsigned char *row, *previous, *rgb;
    size_t stride;
    int y, step;              /* step: bytes a whole pixel takes, at least 1 */
} Png;

/* Four bytes, the first one lowest. */
static inline uint32_t load_le(const unsigned char *p)
{
    uint32_t w;
    __builtin_memcpy(&w,p,4);
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#ifdef __m68k__
    __asm__ ("ror.w #8,%0\n\tswap %0\n\tror.w #8,%0" : "+d" (w) : : "cc");
#else
    w = __builtin_bswap32(w);
#endif
#endif
    return w;
}

static inline void fill(Png *z)
{
    while (z->count <= 24) {
        if (z->in < z->end) z->bits |= (uint32_t)*z->in++<<z->count;
        else ++z->overrun;
        z->count += 8;
    }
}

static inline uint32_t take(Png *z, int n)
{
    uint32_t value;
    if (z->count < n) fill(z);
    value = z->bits&((1u<<n)-1);
    z->bits >>= n;
    z->count -= n;
    return value;
}

static unsigned int reverse(unsigned int code, int length)
{
    unsigned int r = 0;
    while (length--) { r = r<<1 | (code&1); code >>= 1; }
    return r;
}

static int make_codes(Codes *c, const unsigned char *lengths, int n)
{
    uint16_t first[16], next[16];
    int i, l, code = 0, left = 1;
    memset(c->count,0,sizeof(c->count));
    memset(c->fast,0,sizeof(c->fast));
    for (i = 0; i < n; ++i) ++c->count[lengths[i]];
    c->count[0] = 0;
    first[0] = 0;
    for (l = 1; l < 16; ++l) {
        left = left*2-c->count[l];
        if (left < 0) return 0; /* more codes than the length holds */
        first[l] = first[l-1]+c->count[l-1];
    }
    memcpy(next,first,sizeof(next));
    for (i = 0; i < n; ++i)
        if (lengths[i]) c->symbol[next[lengths[i]]++] = i;
    for (l = 1; l <= LOOK; ++l, code <<= 1)
        for (i = 0; i < c->count[l]; ++i, ++code) {
            uint16_t entry = c->symbol[first[l]+i]<<4 | l;
            unsigned int j;
            for (j = reverse(code,l); j < 1<<LOOK; j += 1u<<l) c->fast[j] = entry;
        }
    return 1;
}

/* A code longer than LOOK bits, bit by bit; -1 for none. */
static __attribute__((noinline)) int long_symbol(Png *z, const Codes *c)
{
    int code = 0, first = 0, index = 0, l;
    for (l = 1; l < 16; ++l) {
        code |= take(z,1);
        if (code-first < c->count[l]) return c->symbol[index+code-first];
        index += c->count[l];
        first = (first+c->count[l])<<1;
        code <<= 1;
    }
    return -1;
}

static inline int next_symbol(Png *z, const Codes *c)
{
    uint16_t entry;
    if (z->count < 15) fill(z);
    entry = c->fast[z->bits&((1<<LOOK)-1)];
    if (!entry) return long_symbol(z,c);
    z->bits >>= entry&15;
    z->count -= entry&15;
    return entry>>4;
}

#ifndef __m68k__
static int paeth(int a, int b, int c)
{
    int pa = b-c, pb = a-c, pc = pa+pb;
    if (pa < 0) pa = -pa;
    if (pb < 0) pb = -pb;
    if (pc < 0) pc = -pc;
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}
#endif

/* count bytes of a Paeth row: left is the byte a pixel back in to, up and
   corner the two in the row above. */
static void paeth_run(unsigned char *to, const unsigned char *from, const unsigned char *left,
    const unsigned char *up, const unsigned char *corner, size_t count)
{
#ifdef __m68k__
    uint32_t a, b, c, pa, pb, pc;
    if (!count) return;
    /* A Bcc.S over one instruction costs no branch on the 68080. */
    __asm__ volatile ("1:\n\t"
        "moveq #0,%[a]\n\t" "move.b (%[left])+,%[a]\n\t"
        "moveq #0,%[b]\n\t" "move.b (%[up])+,%[b]\n\t"
        "moveq #0,%[c]\n\t" "move.b (%[corner])+,%[c]\n\t"
        "move.l %[b],%[pa]\n\t" "sub.l %[c],%[pa]\n\t"
        "move.l %[a],%[pb]\n\t" "sub.l %[c],%[pb]\n\t"
        "move.l %[pa],%[pc]\n\t" "add.l %[pb],%[pc]\n\t"
        "tst.l %[pa]\n\t" "bpl.s 2f\n\t" "neg.l %[pa]\n"
        "2:\n\t" "tst.l %[pb]\n\t" "bpl.s 3f\n\t" "neg.l %[pb]\n"
        "3:\n\t" "tst.l %[pc]\n\t" "bpl.s 4f\n\t" "neg.l %[pc]\n"
        /* b where it is nearer than a, then c where nearer than both. */
        "4:\n\t" "cmp.l %[pb],%[pa]\n\t" "ble.s 5f\n\t" "move.l %[b],%[a]\n"
        "5:\n\t" "cmp.l %[pb],%[pa]\n\t" "ble.s 6f\n\t" "move.l %[pb],%[pa]\n"
        "6:\n\t" "cmp.l %[pc],%[pa]\n\t" "ble.s 7f\n\t" "move.l %[c],%[a]\n"
        "7:\n\t"
        "add.b (%[from])+,%[a]\n\t" "move.b %[a],(%[to])+\n\t"
        "subq.l #1,%[count]\n\t" "bne.s 1b"
        : [to] "+a" (to), [from] "+a" (from), [left] "+a" (left), [up] "+a" (up),
          [corner] "+a" (corner), [count] "+d" (count), [a] "=&d" (a), [b] "=&d" (b),
          [c] "=&d" (c), [pa] "=&d" (pa), [pb] "=&d" (pb), [pc] "=&d" (pc)
        :
        : "cc", "memory");
#else
    size_t i;
    for (i = 0; i < count; ++i) to[i] = from[i]+paeth(left[i],up[i],corner[i]);
#endif
}

/* A filtered row into z->row; z->previous is the one above. */
static int unfilter(Png *z, int filter, const unsigned char *from)
{
    unsigned char *to = z->row;
    const unsigned char *up = z->previous;
    size_t i, n = z->stride, step = z->step;
    switch (filter) {
    case 0:
        memcpy(to,from,n);
        break;
    case 1:
        for (i = 0; i < step; ++i) to[i] = from[i];
        for (; i < n; ++i) to[i] = from[i]+to[i-step];
        break;
    case 2:
        for (i = 0; i+4 <= n; i += 4) {
            /* Four bytes at once, without carries between them. */
            uint32_t a, b;
            __builtin_memcpy(&a,from+i,4);
            __builtin_memcpy(&b,up+i,4);
            a = ((a&0x7f7f7f7fu)+(b&0x7f7f7f7fu))^((a^b)&0x80808080u);
            __builtin_memcpy(to+i,&a,4);
        }
        for (; i < n; ++i) to[i] = from[i]+up[i];
        break;
    case 3:
        for (i = 0; i < step; ++i) to[i] = from[i]+(up[i]>>1);
        for (; i < n; ++i) to[i] = from[i]+((to[i-step]+up[i])>>1);
        break;
    case 4:
        for (i = 0; i < step; ++i) to[i] = from[i]+up[i];
        if (n > step) paeth_run(to+step,from+step,to,up+step,up,n-step);
        break;
    default:
        return 0;
    }
    return 1;
}

/* The unfiltered row as RGB. */
static void png_colours(const Png *z)
{
    const Picture *p = z->picture;
    const unsigned char *s = z->row;
    unsigned char *to = z->rgb;
    int x, width = p->width, deep = p->depth == 16 ? 2 : 1;
    if (p->depth < 8) {
        int per = 8/p->depth, mask = (1<<p->depth)-1;
        for (x = 0; x < width; ++x, to += 3) {
            int v = s[x/per]>>(8-p->depth*(x%per+1)) & mask;
            if (p->colour == 3) {
                int a = v < p->alphas ? p->alpha[v] : 255;
                unsigned char c[3];
                indexed(p,c,v);
                blend(to,c[0],c[1],c[2],a);
            } else to[0] = to[1] = to[2] = v*255/mask;
        }
        return;
    }
    switch (p->colour) {
    case 0:
        for (x = 0; x < width; ++x, to += 3, s += deep) to[0] = to[1] = to[2] = s[0];
        break;
    case 2:
        for (x = 0; x < width; ++x, to += 3, s += 6) { to[0] = s[0]; to[1] = s[2]; to[2] = s[4]; }
        break;
    case 3:
        for (x = 0; x < width; ++x, to += 3, ++s) {
            unsigned char c[3];
            indexed(p,c,*s);
            blend(to,c[0],c[1],c[2],*s < p->alphas ? p->alpha[*s] : 255);
        }
        break;
    case 4:
        for (x = 0; x < width; ++x, to += 3, s += 2*deep) blend(to,s[0],s[0],s[0],s[deep]);
        break;
    default:
        for (x = 0; x < width; ++x, to += 3, s += 4*deep) blend(to,s[0],s[deep],s[2*deep],s[3*deep]);
    }
}

/* Use the rows that are whole, then drop what neither a row nor a match can
   reach. 0 when the rows are done or one is bad. */
static __attribute__((noinline)) int drain(Png *z)
{
    size_t keep;
    while (z->y < z->picture->height && z->at-z->taken > z->stride) {
        unsigned char *swap;
        if (!unfilter(z,z->out[z->taken],z->out+z->taken+1)) return 0;
        /* Rows above the square are still needed by the ones below. */
        if (z->y >= z->square->first) {
            if (z->picture->colour == 2 && z->picture->depth == 8)
                square_row(z->square,z->y,z->row);
            else {
                png_colours(z);
                square_row(z->square,z->y,z->rgb);
            }
        }
        swap = z->previous; z->previous = z->row; z->row = swap;
        z->taken += z->stride+1;
        if (++z->y >= z->square->end) return 0;
    }
    keep = z->at > WINDOW ? z->at-WINDOW : 0;
    if (keep > z->taken) keep = z->taken;
    if (keep) {
        memmove(z->out,z->out+keep,z->at-keep);
        z->at -= keep;
        z->taken -= keep;
    }
    return 1;
}

static int stored_block(Png *z)
{
    uint32_t length;
    take(z,z->count&7);
    length = take(z,16);
    if ((take(z,16)^length) != 0xffff) return 0;
    while (length--) {
        z->out[z->at++] = take(z,8);
        if (z->at >= z->limit && !drain(z)) return 0;
        if (z->overrun > 4) return 0;
    }
    return 1;
}

static int dynamic_codes(Png *z)
{
    static const unsigned char order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    unsigned char lengths[320];
    int literals = take(z,5)+257, distances = take(z,5)+1, codes = take(z,4)+4, i;
    memset(lengths,0,19);
    for (i = 0; i < codes; ++i) lengths[order[i]] = take(z,3);
    if (!make_codes(&z->distance,lengths,19)) return 0;
    for (i = 0; i < literals+distances;) {
        int symbol = next_symbol(z,&z->distance), repeat, value = 0;
        if (symbol < 0 || z->overrun > 4) return 0;
        if (symbol < 16) { lengths[i++] = symbol; continue; }
        if (symbol == 16) {
            if (!i) return 0;
            value = lengths[i-1];
            repeat = 3+take(z,2);
        } else repeat = symbol == 17 ? 3+take(z,3) : 11+take(z,7);
        if (i+repeat > literals+distances) return 0;
        while (repeat--) lengths[i++] = value;
    }
    if (literals > 286 || distances > 30) return 0;
    return make_codes(&z->literal,lengths,literals) &&
        make_codes(&z->distance,lengths+literals,distances);
}

static void fixed_codes(Png *z)
{
    unsigned char lengths[288];
    memset(lengths,8,144);
    memset(lengths+144,9,112);
    memset(lengths+256,7,24);
    memset(lengths+280,8,8);
    make_codes(&z->literal,lengths,288);
    memset(lengths,5,30);
    make_codes(&z->distance,lengths,30);
}

static int coded_block(Png *z)
{
    static const uint16_t length_base[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,
        59,67,83,99,115,131,163,195,227,258};
    static const unsigned char length_extra[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,
        4,4,5,5,5,5,0};
    static const uint16_t distance_base[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,
        385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    /* The reader's state in registers; z's copy is brought up to date
       around the calls that use it. */
    const unsigned char *in = z->in, *fast_end = z->end-z->in >= 4 ? z->end-4 : z->in-1;
    uint32_t bits = z->bits;
    int count = z->count;
    size_t at = z->at;
    unsigned char *out = z->out;

#define KEEP() (z->in = in, z->bits = bits, z->count = count, z->at = at)
#define BACK() (in = z->in, bits = z->bits, count = z->count, at = z->at)
#define REFILL() do { \
        if (__builtin_expect(in <= fast_end,1)) { \
            /* Whole bytes up to 24..31 bits; what lies above them is the \
               next bytes' own bits, so loading them again changes nothing. */ \
            bits |= load_le(in)<<count; \
            in += (31-count)>>3; \
            count |= 24; \
        } else { KEEP(); fill(z); BACK(); } \
    } while (0)
#define DROP(n) (bits >>= (n), count -= (n))
#define SYMBOL(codes,symbol) do { \
        uint16_t entry; \
        if (count < 15) REFILL(); \
        entry = (codes).fast[bits&((1<<LOOK)-1)]; \
        if (__builtin_expect(entry != 0,1)) { DROP(entry&15); symbol = entry>>4; } \
        else { KEEP(); symbol = long_symbol(z,&(codes)); BACK(); } \
    } while (0)
#define TAKE(n,value) do { \
        if (count < (n)) REFILL(); \
        value = bits&((1u<<(n))-1); \
        DROP(n); \
    } while (0)

    for (;;) {
        int symbol;
        if (__builtin_expect(at >= z->limit,0)) {
            KEEP();
            if (!drain(z)) return 0;
            BACK();
        }
        SYMBOL(z->literal,symbol);
        if (__builtin_expect(z->overrun > 4,0)) return 0;
        if (symbol < 256) {
            if (symbol < 0) return 0;
            out[at++] = symbol;
        } else if (symbol == 256) {
            KEEP();
            return 1;
        } else {
            size_t length, distance;
            unsigned char *to;
            const unsigned char *from;
            uint32_t extra;
            int d;
            symbol -= 257;
            if (symbol >= 29) return 0;
            TAKE(length_extra[symbol],extra);
            length = length_base[symbol]+extra;
            SYMBOL(z->distance,d);
            if (d < 0 || d >= 30) return 0;
            TAKE(d < 4 ? 0 : d/2-1,extra);
            distance = distance_base[d]+extra;
            if (distance > at) return 0;
            to = out+at;
            from = to-distance;
            at += length;
            if (distance >= 4)
                /* May write up to 3 bytes past the match, within the slack. */
                for (;;) {
                    __builtin_memcpy(to,from,4);
                    if (length <= 4) break;
                    to += 4; from += 4; length -= 4;
                }
            else
                while (length--) *to++ = *from++;
        }
    }
#undef KEEP
#undef BACK
#undef REFILL
#undef DROP
#undef SYMBOL
#undef TAKE
}

/* The zlib stream across the IDAT chunks, into rows. The chunks' data is
   first put end to end at to. */
static int png(const unsigned char *data, size_t length, const Picture *p, Square *q, Png *z,
    unsigned char *to)
{
    const unsigned char *chunk = p->body, *end = data+length;
    unsigned char *joined = to;
    int last = 0;
    while (chunk+12 <= end && !memcmp(chunk+4,"IDAT",4)) {
        size_t n = be32(chunk), there = (size_t)(end-chunk)-8;
        if (n > there) n = there;
        if (n > p->body_length-(size_t)(to-joined)) break;
        memcpy(to,chunk+8,n);
        to += n;
        if (there < n+4) break;
        chunk += n+12;
    }
    z->in = joined+2; /* past the zlib header */
    z->end = to;
    if (z->in > z->end || (joined[0]&15) != 8 || joined[1]&32) return 0;
    z->picture = p;
    z->square = q;
    while (!last) {
        int type;
        last = take(z,1);
        type = take(z,2);
        if (type == 0) { if (!stored_block(z)) break; }
        else if (type == 1) { fixed_codes(z); if (!coded_block(z)) break; }
        else if (type == 2) { if (!dynamic_codes(z) || !coded_block(z)) break; }
        else return 0;
    }
    drain(z);
    return z->y >= q->end;
}

/* ---- GIF -------------------------------------------------------------- */

typedef struct {
    uint16_t prefix[4096];
    uint8_t suffix[4096], first[4096], stack[4097];
} Lzw;

static int gif(const Picture *p, Square *q, Lzw *t, unsigned char *joined, unsigned char *rgb)
{
    static const unsigned char pass_start[4] = {0,4,2,1}, pass_step[4] = {8,8,4,2};
    const unsigned char *s = p->body, *end = p->body+p->body_length, *in;
    unsigned char *to = joined;
    int minimum = *s++, clear, width, next, previous = -1, count = 0, x = 0, y = 0, pass = 0, rows = 0, i;
    uint32_t bits = 0;
    if (minimum < 2 || minimum > 8) return 0;
    while (s < end && *s) {
        size_t n = *s++;
        if (n > (size_t)(end-s)) n = end-s;
        memcpy(to,s,n);
        to += n;
        s += n;
    }
    clear = 1<<minimum;
    width = minimum+1;
    next = clear+2;
    for (i = 0; i < clear; ++i) t->first[i] = t->suffix[i] = i;
    in = joined;
    for (;;) {
        int code, entry, depth = 0;
        while (count < width) {
            if (in >= to) return 0;
            bits |= (uint32_t)*in++<<count;
            count += 8;
        }
        code = bits&((1u<<width)-1);
        bits >>= width;
        count -= width;
        if (code == clear) { width = minimum+1; next = clear+2; previous = -1; continue; }
        if (code == clear+1 || code > next || (code == next && previous < 0)) return 0;
        entry = code;
        if (code == next) { t->stack[depth++] = t->first[previous]; entry = previous; }
        while (entry >= clear+2 && depth < 4096) {
            t->stack[depth++] = t->suffix[entry];
            entry = t->prefix[entry];
        }
        t->stack[depth++] = entry;
        if (previous >= 0 && next < 4096) {
            t->prefix[next] = previous;
            t->first[next] = t->first[previous];
            t->suffix[next] = entry;
            ++next;
            if (next == 1<<width && width < 12) ++width;
        }
        previous = code;
        while (depth) {
            int v = t->stack[--depth];
            if (v == p->alphas) { rgb[x*3] = BACK_R; rgb[x*3+1] = BACK_G; rgb[x*3+2] = BACK_B; }
            else indexed(p,rgb+x*3,v);
            if (++x < p->width) continue;
            x = 0;
            square_row(q,y,rgb);
            if (++rows == p->height) return 1;
            if (!p->packed) ++y;
            else {
                y += pass_step[pass];
                while (y >= p->height && pass < 3) y = pass_start[++pass];
            }
        }
    }
}

/* ---- IFF ILBM and PBM ------------------------------------------------- */

/* One row of bytes, plain or ByteRun1; 0 when the data ends early. */
static int body_row(const unsigned char **from, const unsigned char *end, unsigned char *to,
    size_t n, int packed)
{
    const unsigned char *s = *from;
    size_t done = 0;
    if (!packed) {
        if (n > (size_t)(end-s)) return 0;
        memcpy(to,s,n);
        *from = s+n;
        return 1;
    }
    while (done < n) {
        int control;
        size_t run;
        if (s >= end) return 0;
        control = (signed char)*s++;
        if (control >= 0) {
            run = control+1;
            if (run > (size_t)(end-s)) return 0;
            memcpy(to+done,s,run > n-done ? n-done : run);
            s += run;
        } else if (control != -128) {
            run = 1-control;
            if (s >= end) return 0;
            memset(to+done,*s++,run > n-done ? n-done : run);
        } else continue;
        done += run;
    }
    *from = s;
    return 1;
}

/* Eight pixels from a byte of each of eight planes: the bits transposed,
   with shifts and masks only. high holds planes 7..4, low planes 3..0. */
static inline void chunky8(uint32_t high, uint32_t low, unsigned char *to)
{
    uint32_t t;
    t = (high^(high>>7))&0x00aa00aau; high ^= t^(t<<7);
    t = (low^(low>>7))&0x00aa00aau; low ^= t^(t<<7);
    t = (high^(high>>14))&0x0000ccccu; high ^= t^(t<<14);
    t = (low^(low>>14))&0x0000ccccu; low ^= t^(t<<14);
    t = (high&0xf0f0f0f0u)|((low>>4)&0x0f0f0f0fu);
    low = ((high<<4)&0xf0f0f0f0u)|(low&0x0f0f0f0fu);
    high = t;
    to[0] = high>>24; to[1] = high>>16; to[2] = high>>8; to[3] = high;
    to[4] = low>>24; to[5] = low>>16; to[6] = low>>8; to[7] = low;
}

/* planes (up to 8) rows of bytes each into one byte a pixel. */
static void deplane(const unsigned char *rows, size_t row, int planes, unsigned char *to,
    size_t pixels)
{
    size_t i;
    for (i = 0; i < (pixels+7)/8; ++i, to += 8) {
        uint32_t high = 0, low = 0;
        int k;
        for (k = 0; k < planes; ++k) {
            uint32_t v = rows[k*row+i];
            if (k < 4) low |= v<<(8*k);
            else high |= v<<(8*(k-4));
        }
        chunky8(high,low,to);
    }
}

static int ilbm(const Picture *p, Square *q, unsigned char *planes, unsigned char *index,
    unsigned char *rgb)
{
    const unsigned char *from = p->body, *end = p->body+p->body_length;
    size_t row = (size_t)(p->width+15)/16*2;
    int stored = p->planes+(p->masking == 1), y, x, k;
    int ham = !p->chunky && p->planes >= 6 && p->planes <= 8 && (p->viewmode&0x800);
    int half = !p->chunky && p->planes == 6 && (p->viewmode&0x80);
    for (y = 0; y < q->end; ++y) {
        if (p->chunky) {
            if (!body_row(&from,end,index,(size_t)(p->width+1)&~1,p->packed)) return 0;
        } else
            for (k = 0; k < stored; ++k)
                if (!body_row(&from,end,planes+k*row,row,p->packed)) return 0;
        if (y < q->first) continue;
        if (p->planes >= 24) {
            /* Red, green and blue, eight planes each. */
            for (k = 0; k < 3; ++k) {
                deplane(planes+(size_t)k*8*row,row,8,index,p->width);
                for (x = 0; x < p->width; ++x) rgb[x*3+k] = index[x];
            }
        } else {
            if (!p->chunky) deplane(planes,row,p->planes,index,p->width);
            if (ham) {
                /* The top two planes say which part of the colour to change. */
                int bits = p->planes-2, value = (1<<bits)-1;
                int r = 0, g = 0, b = 0;
                if (p->colours) { r = p->palette[0]; g = p->palette[1]; b = p->palette[2]; }
                for (x = 0; x < p->width; ++x) {
                    int v = index[x]&value, mode = index[x]>>bits;
                    int full = bits == 4 ? v*17 : bits == 6 ? v<<2 | v>>4 : v*255/(value ? value : 1);
                    if (mode == 0) {
                        unsigned char c[3];
                        indexed(p,c,v);
                        r = c[0]; g = c[1]; b = c[2];
                    } else if (mode == 1) b = full;
                    else if (mode == 2) r = full;
                    else g = full;
                    rgb[x*3] = r; rgb[x*3+1] = g; rgb[x*3+2] = b;
                }
            } else
                for (x = 0; x < p->width; ++x) {
                    if (half && index[x] >= 32) {
                        unsigned char c[3];
                        indexed(p,c,index[x]-32);
                        rgb[x*3] = c[0]>>1; rgb[x*3+1] = c[1]>>1; rgb[x*3+2] = c[2]>>1;
                    } else indexed(p,rgb+x*3,index[x]);
                }
        }
        square_row(q,y,rgb);
    }
    return y >= q->end;
}

/* ---- BMP -------------------------------------------------------------- */

static int bmp(const unsigned char *data, const Picture *p, Square *q, unsigned char *rgb)
{
    size_t stride = ((size_t)p->width*p->bits+31)/32*4;
    int y, x;
    for (y = q->first; y < q->end; ++y) {
        const unsigned char *s = data+p->pixels+stride*(p->upward ? p->height-1-y : y);
        unsigned char *to = rgb;
        if (p->bits >= 24)
            for (x = 0; x < p->width; ++x, to += 3, s += p->bits/8) {
                to[0] = s[2]; to[1] = s[1]; to[2] = s[0];
            }
        else
            for (x = 0; x < p->width; ++x, to += 3) {
                int per = 8/p->bits;
                indexed(p,to,s[x/per]>>(8-p->bits*(x%per+1)) & ((1<<p->bits)-1));
            }
        square_row(q,y,rgb);
    }
    return 1;
}

/* ---- entry ------------------------------------------------------------ */

/* The parts of the work memory, each rounded up to a long. */
typedef struct {
    size_t state, sum, out, rgb, rows, joined, total;
} Layout;

static size_t rounded(size_t n) { return (n+15)&~(size_t)15; }

static size_t png_stride(const Picture *p)
{
    int samples = p->colour == 2 ? 3 : p->colour == 4 ? 2 : p->colour == 6 ? 4 : 1;
    return ((size_t)p->width*samples*p->depth+7)/8;
}

static void layout(const Picture *p, const Square *q, Layout *l)
{
    size_t width = rounded((size_t)p->width+16), state = 0, rows = 0, joined = 0;
    if (p->kind == KIND_PNG) {
        state = sizeof(Png);
        /* Two unfiltered rows and the inflate buffer. */
        rows = 2*rounded(png_stride(p)+8)+WINDOW+CHUNK+png_stride(p)+1+320;
        joined = p->body_length+4;
    } else if (p->kind == KIND_GIF) {
        state = sizeof(Lzw);
        joined = p->body_length+4;
    } else if (p->kind == KIND_ILBM) {
        /* A row of each plane (mask too), and a byte a pixel. */
        rows = (size_t)(p->planes+1)*((size_t)(p->width+15)/16*2)+width;
    }
    l->state = 0;
    l->sum = rounded(state);
    l->out = l->sum+rounded((size_t)q->side*q->side*3*sizeof(uint32_t));
    l->rgb = l->out+rounded((size_t)q->side*q->side*3);
    l->rows = l->rgb+rounded(width*3);
    l->joined = l->rows+rounded(rows);
    l->total = l->joined+rounded(joined);
}

size_t dock_picture_thumb_work(const unsigned char *data, size_t length, int size)
{
    Picture p;
    Square q;
    Layout l;
    if (!data || !parse(data,length,size,&p)) return 0;
    square_shape(&p,size,&q);
    layout(&p,&q,&l);
    return l.total;
}

int dock_picture_thumb(const unsigned char *data, size_t length, int size, void *work,
    const unsigned char **rgb, int *side)
{
    Picture p;
    Square q;
    Layout l;
    unsigned char *w = work, *out, *row, *rows;
    uint32_t count;
    size_t i, n;
    int ok = 0;

    if (!data || !work || !parse(data,length,size,&p)) return 0;
    square_shape(&p,size,&q);
    layout(&p,&q,&l);
    q.sum = (uint32_t *)(w+l.sum);
    out = w+l.out;
    row = w+l.rgb;
    rows = w+l.rows;
    n = (size_t)q.side*q.side*3;
    count = (uint32_t)q.factor*q.factor;
    if (q.left < 0 || q.top < 0)
        for (i = 0; i < n; i += 3) {
            q.sum[i] = BACK_R*count; q.sum[i+1] = BACK_G*count; q.sum[i+2] = BACK_B*count;
        }
    else memset(q.sum,0,n*sizeof(*q.sum));

    if (p.kind == KIND_PNG) {
        Png *z = (Png *)(w+l.state);
        size_t stride = png_stride(&p), gap = rounded(stride+8);
        memset(z,0,sizeof(*z));
        z->row = rows;
        z->previous = rows+gap;
        memset(z->previous,0,gap);
        z->out = rows+2*gap;
        /* A match may run 258 bytes past the limit. */
        z->limit = WINDOW+CHUNK+stride+1;
        z->rgb = row;
        z->stride = stride;
        z->step = (p.colour == 2 ? 3 : p.colour == 4 ? 2 : p.colour == 6 ? 4 : 1)*(p.depth == 16 ? 2 : 1);
        ok = png(data,length,&p,&q,z,w+l.joined);
    } else if (p.kind == KIND_GIF) {
        ok = gif(&p,&q,(Lzw *)(w+l.state),w+l.joined,row);
    } else if (p.kind == KIND_ILBM) {
        size_t plane_bytes = (size_t)(p.planes+1)*((size_t)(p.width+15)/16*2);
        ok = ilbm(&p,&q,rows,rows+plane_bytes,row);
    } else {
        ok = bmp(data,&p,&q,row);
    }
    if (!ok) return 0;

    for (i = 0; i < n; ++i) out[i] = (q.sum[i]+count/2)/count;
    *rgb = out;
    *side = q.side;
    return 1;
}

/* The source pixels of one output pixel, in size-ths of a pixel: head of the
   first, all of the full ones after it, tail of the last. */
typedef struct {
    uint16_t at, full, head, tail;
} Span;

static void resample_spans(int side, int size, Span *span)
{
    int x, at = 0, left = size; /* the source pixel, and what is left of it */
    for (x = 0; x < size; ++x, ++span) {
        int need = side, head = need < left ? need : left;
        span->at = at;
        span->head = head;
        need -= head;
        left -= head;
        if (!left) { ++at; left = size; }
        span->full = need/size;
        at += span->full;
        need -= span->full*size;
        span->tail = need;
        left -= need;
    }
}

/* One source row into size pixels, each the sum of its span times size-ths:
   side times their mean. */
static void resample_row(const unsigned char *row, const Span *span, int size, uint32_t *out)
{
    int x, i;
    for (x = 0; x < size; ++x, ++span, out += 3) {
        const unsigned char *in = row+span->at*3;
        uint32_t r = in[0]*(uint32_t)span->head, g = in[1]*(uint32_t)span->head,
            b = in[2]*(uint32_t)span->head;
        in += 3;
        if (span->full) {
            uint32_t red = 0, green = 0, blue = 0;
            for (i = span->full; i; --i, in += 3) {
                red += in[0];
                green += in[1];
                blue += in[2];
            }
            r += red*size;
            g += green*size;
            b += blue*size;
        }
        if (span->tail) {
            r += in[0]*(uint32_t)span->tail;
            g += in[1]*(uint32_t)span->tail;
            b += in[2]*(uint32_t)span->tail;
        }
        out[0] = r;
        out[1] = g;
        out[2] = b;
    }
}

void dock_picture_resample(const unsigned char *rgb, int width, int height, unsigned char *out,
    int size)
{
    const int side = width < height ? width : height;
    const unsigned char *corner = rgb+((size_t)((height-side)/2)*width+(width-side)/2)*3;
    /* A sum is at most 255*side*side: above side 4096 the row sums lose two
       bits to keep it in 32. */
    const int shift = side > 4096 ? 2 : 0;
    const uint32_t whole = (uint32_t)side*side>>shift;
    Span span[256];
    uint32_t line[256*3], sum[256*3];
    int y, i, at = 0, left = size, have = -1;
    if (side < 1 || side > 8192 || size < 1 || size > 256) return;
    if (side == size) {
        for (y = 0; y < size; ++y)
            memcpy(out+(size_t)y*size*3,corner+(size_t)y*width*3,(size_t)size*3);
        return;
    }
    resample_spans(side,size,span);
    for (y = 0; y < size; ++y, out += size*3) {
        int need = side;
        memset(sum,0,(size_t)size*3*sizeof(*sum));
        while (need) {
            const int weight = need < left ? need : left;
            /* A row on a border is summed once for both its pixels. */
            if (at != have) { resample_row(corner+(size_t)at*width*3,span,size,line); have = at; }
            for (i = 0; i < size*3; ++i) sum[i] += (line[i]>>shift)*(uint32_t)weight;
            need -= weight;
            left -= weight;
            if (!left) { ++at; left = size; }
        }
        for (i = 0; i < size*3; ++i) out[i] = (sum[i]+whole/2)/whole;
    }
}
