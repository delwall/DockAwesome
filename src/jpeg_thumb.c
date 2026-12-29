#include "jpeg_thumb.h"
#include <stdint.h>
#include <string.h>

/* The scan is copied without its stuffed bytes, so a bit position is all the
   reader keeps: one BFEXTU reads any field on the 68080, with no bit buffer
   to fill.

   A picture whose first scan holds everything wanted (baseline, or the DC
   values of a progressive one shrunk to eighths) is decoded as it is read.
   Every other one (progressive, a scan per component) is read into its
   coefficients first and transformed afterwards.

   Every read stays inside work, whatever the file says: positions are
   checked once per MCU, and PAD covers what one MCU can consume at most
   (10 blocks of 64 symbols of 31 bits). */

enum { LOOK = 11, MAX_SIDE = 8192, PAD = 4096 };
/* Blocks read over all scans, at most: a real file takes about ten scans of
   a small picture. Bounds the time a crafted one can keep the reader. */
#define MAX_BLOCK_READS (2UL<<20)
/* The most memory a picture's coefficients may take. */
#define MAX_COEFFICIENTS (64UL<<20)

/* A code's entry: the bits of the code and its value together, how far the
   code moves along the block, and the value's size. In a PLAIN table: the
   code's bits, and its symbol in the step's place. */
#define ENTRY(total,step,size) ((uint32_t)(total) | (uint32_t)(step)<<8 | (uint32_t)(size)<<16)
#define TOTAL(e) ((e) & 0xff)
#define STEP(e) (((e)>>8) & 0xff)
#define SIZE(e) (((e)>>16) & 0xff)

enum { SEQUENTIAL_DC, SEQUENTIAL_AC, PLAIN };

typedef struct {
    /* By the next LOOK bits; total 0: a longer code. */
    uint8_t total[1<<LOOK], step[1<<LOOK], size[1<<LOOK];
    /* AC: the same over two codes where the second is in those bits too,
       for stepping over values. */
    uint8_t total2[1<<LOOK], step2[1<<LOOK];
    int32_t limit[17];       /* codes of length l are below limit[l] */
    int32_t delta[17];       /* code + delta[l] indexes symbol */
    uint8_t symbol[256];
    int symbols, mode;
} Huff;

typedef struct {
    int id, h, v, quant, dc, ac, last;
    int across, down;        /* blocks, to whole MCUs */
    int x_shift, y_shift;    /* luma samples per sample, as a shift */
    int latched;             /* quant_of holds its table */
    uint16_t quant_of[64];   /* in zigzag order */
    int16_t *coefficient;    /* 64 a block, zigzag, when read first */
} Component;

typedef struct {
    int width, height, components, hmax, vmax, restart;
    int progressive, rgb, adobe;
    int scale;               /* output pixels per 8 source pixels: 1, 2, 4, 8 */
    int side, left, top;     /* the centre square in the scaled picture */
    int wide, high;          /* the scaled picture */
    int across, down;        /* MCUs */
    int direct;              /* decoded as read */
    size_t coefficients;     /* bytes, when not */
    const unsigned char *data;
    size_t length, first;    /* first: the first scan's marker */
    Component component[3];
    uint16_t quant[4][64];
    int quant_defined[4];
    const unsigned char *huff_source[2][4];
} Frame;

typedef struct {
    int count, index[3], start, end, high, low;
    const unsigned char *data;
    size_t length;
} Scan;

typedef struct {
    const unsigned char *bits;
    uint32_t position, end;
    int bad;
    uint32_t run;            /* blocks left in a progressive end-of-block run */
} Reader;

typedef struct {
    Reader reader;
    Huff huff[2][4];
    unsigned char sample[3][32*32];
} Work;

/* Where each zigzag index goes in the block. */
static const unsigned char natural[64] = {
     0, 1, 8,16, 9, 2, 3,10,17,24,32,25,18,11, 4, 5,
    12,19,26,33,40,48,41,34,27,20,13, 6, 7,14,21,28,
    35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,
    58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63};

static int word(const unsigned char *p) { return p[0]<<8 | p[1]; }

/* The next marker segment from *at, with *at moved past it; 0 at the
   image's end. Stray bytes before a marker are passed over. */
static int segment(const Frame *f, size_t *at, int *marker, const unsigned char **body, int *n)
{
    const unsigned char *data = f->data;
    while (*at+4 <= f->length &&
        (data[*at] != 0xff || data[*at+1] == 0xff || data[*at+1] == 0))
        ++*at;
    if (*at+4 > f->length || data[*at+1] == 0xd9) return 0;
    *marker = data[*at+1];
    *n = word(data+*at+2);
    if (*n < 2 || (size_t)*n > f->length-*at-2) return 0;
    *body = data+*at+4;
    *at += 2+(size_t)*n;
    *n -= 2;
    return 1;
}

/* A segment that may come before any scan; 0 when it is bad. */
static int tables(Frame *f, int marker, const unsigned char *s, int n)
{
    int i;
    if (marker == 0xc4) {
        while (n > 0) {
            int class_ = s[0]>>4, slot = s[0]&15, count = 0;
            if (n < 17 || class_ > 1 || slot > 3) return 0;
            for (i = 0; i < 16; ++i) count += s[1+i];
            if (count > 256 || n < 17+count) return 0;
            f->huff_source[class_][slot] = s+1;
            s += 17+count;
            n -= 17+count;
        }
    } else if (marker == 0xdb) {
        while (n > 0) {
            int wide = s[0]>>4, slot = s[0]&15, bytes = wide ? 129 : 65;
            if (wide > 1 || slot > 3 || n < bytes) return 0;
            for (i = 0; i < 64; ++i)
                f->quant[slot][i] = wide ? word(s+1+2*i) : s[1+i];
            f->quant_defined[slot] = 1;
            s += bytes;
            n -= bytes;
        }
    } else if (marker == 0xdd) {
        if (n < 2) return 0;
        f->restart = word(s);
    } else if (marker == 0xee && n >= 12 && !memcmp(s,"Adobe",5)) {
        f->adobe = 1+s[11];
    }
    return 1;
}

static int frame_header(Frame *f, const unsigned char *s, int n)
{
    int i, blocks = 0;
    if (f->components || n < 6 || s[0] != 8) return 0;
    f->height = word(s+1);
    f->width = word(s+3);
    f->components = s[5];
    if ((f->components != 1 && f->components != 3) || n < 6+3*f->components ||
        !f->width || !f->height || f->width > MAX_SIDE || f->height > MAX_SIDE)
        return 0;
    for (i = 0; i < f->components; ++i) {
        Component *c = &f->component[i];
        c->id = s[6+3*i];
        c->h = s[7+3*i]>>4;
        c->v = s[7+3*i]&15;
        c->quant = s[8+3*i];
        if (c->h < 1 || c->h > 4 || c->h == 3 || c->v < 1 || c->v > 4 || c->v == 3 ||
            c->quant > 3)
            return 0;
        if (c->h > f->hmax) f->hmax = c->h;
        if (c->v > f->vmax) f->vmax = c->v;
        blocks += c->h*c->v;
    }
    /* One component: its scan has one block per MCU whatever it says. */
    if (f->components == 1) f->component[0].h = f->component[0].v = f->hmax = f->vmax = 1;
    else if (blocks > 10 || f->component[0].h != f->hmax || f->component[0].v != f->vmax) return 0;
    f->across = (f->width+8*f->hmax-1)/(8*f->hmax);
    f->down = (f->height+8*f->vmax-1)/(8*f->vmax);
    for (i = 0; i < f->components; ++i) {
        Component *c = &f->component[i];
        c->across = f->across*c->h;
        c->down = f->down*c->v;
        c->x_shift = f->hmax/c->h == 4 ? 2 : f->hmax/c->h-1;
        c->y_shift = f->vmax/c->v == 4 ? 2 : f->vmax/c->v-1;
    }
    return 1;
}

static int scan_header(const Frame *f, const unsigned char *s, int n, Scan *scan, int dc[3], int ac[3])
{
    int i, k;
    if (n < 1) return 0;
    scan->count = s[0];
    if (scan->count < 1 || scan->count > f->components || n < 4+2*scan->count) return 0;
    for (i = 0; i < scan->count; ++i) {
        int j;
        for (k = 0; k < f->components && f->component[k].id != s[1+2*i]; ++k) ;
        if (k == f->components) return 0;
        for (j = 0; j < i; ++j)
            if (scan->index[j] == k) return 0;
        scan->index[i] = k;
        dc[i] = s[2+2*i]>>4;
        ac[i] = s[2+2*i]&15;
        if (dc[i] > 3 || ac[i] > 3) return 0;
    }
    s += 1+2*scan->count;
    scan->start = f->progressive ? s[0] : 0;
    scan->end = f->progressive ? s[1] : 63;
    scan->high = f->progressive ? s[2]>>4 : 0;
    scan->low = f->progressive ? s[2]&15 : 0;
    if (scan->end > 63 || scan->start > scan->end || scan->low > 13 || scan->high > 13)
        return 0;
    /* DC values alone, or one component's run of AC values. */
    if (f->progressive && (scan->start ? scan->count != 1 : scan->end != 0)) return 0;
    return 1;
}

/* The markers up to the first scan; 0 for anything this decoder leaves:
   CMYK, arithmetic coding, 12 bits, lossless. */
static int parse(const unsigned char *data, size_t length, int size, Frame *f)
{
    size_t at = 2, at_marker;
    int i, marker, n, dc[3], ac[3], side, longest;
    const unsigned char *s;
    Scan scan;
    memset(f,0,sizeof(*f));
    if (size < 8 || size > 1024 || length < 4 || length > (64UL<<20) ||
        data[0] != 0xff || data[1] != 0xd8)
        return 0;
    f->data = data;
    f->length = length;
    for (;;) {
        at_marker = at;
        if (!segment(f,&at,&marker,&s,&n)) return 0;
        if (marker == 0xc0 || marker == 0xc1 || marker == 0xc2) {
            f->progressive = marker == 0xc2;
            if (!frame_header(f,s,n)) return 0;
        } else if (marker >= 0xc3 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 &&
            marker != 0xcc) {
            return 0;
        } else if (marker == 0xda) {
            break;
        } else if (!tables(f,marker,s,n)) {
            return 0;
        }
    }
    f->first = at_marker;
    if (!f->components || !scan_header(f,s,n,&scan,dc,ac)) return 0;
    f->rgb = f->components == 3 && (f->adobe == 1 ||
        (!f->adobe && f->component[0].id == 'R' && f->component[1].id == 'G'));

    /* Very wide or tall: whole, not cut to its centre. */
    side = f->width < f->height ? f->width : f->height;
    longest = f->width < f->height ? f->height : f->width;
    if (longest > 2*side) side = longest;
    for (f->scale = 1; f->scale < 8 && side*f->scale/8 < size; f->scale *= 2) ;
    f->wide = (f->width*f->scale+7)/8;
    f->high = (f->height*f->scale+7)/8;
    f->side = f->wide < f->high ? f->wide : f->high;
    longest = f->wide < f->high ? f->high : f->wide;
    if (longest > 2*f->side) f->side = longest;
    f->left = (f->wide-f->side)/2;
    f->top = (f->high-f->side)/2;

    f->direct = scan.count == f->components && (!f->progressive ||
        (f->scale == 1 && !scan.start && !scan.high));
    if (!f->direct) {
        size_t blocks = 0;
        for (i = 0; i < f->components; ++i)
            blocks += (size_t)f->component[i].across*f->component[i].down;
        if (blocks > MAX_COEFFICIENTS/128) return 0;
        f->coefficients = blocks*128;
    }
    return 1;
}

static size_t work_bytes(const Frame *f)
{
    return sizeof(Work)+((f->length+PAD+1)&~(size_t)1)+f->coefficients+
        (size_t)f->side*f->side*3;
}

size_t dock_jpeg_thumb_work(const unsigned char *data, size_t length, int size)
{
    Frame f;
    if (!data || !parse(data,length,size,&f)) return 0;
    return work_bytes(&f);
}

static int build(Huff *h, const unsigned char *source, int mode)
{
    const unsigned char *count = source, *value = source+16;
    int l, i, n = 0;
    int32_t code = 0;
    memset(h->total,0,sizeof(h->total));
    h->mode = mode;
    for (l = 1; l <= 16; ++l) {
        h->delta[l] = n-code;
        for (i = 0; i < count[l-1]; ++i, ++n, ++code) {
            int symbol = value[n];
            int size = mode == SEQUENTIAL_AC ? symbol&15 : mode == SEQUENTIAL_DC ? symbol : 0;
            if (code >= (int32_t)1<<l || size > 15) return 0;
            h->symbol[n] = symbol;
            if (l <= LOOK) {
                int run = symbol>>4;
                int step = mode == PLAIN ? symbol : mode == SEQUENTIAL_DC ? 1 :
                    size ? run+1 : run == 15 ? 16 : 64;
                int first = code<<(LOOK-l), fill = 1<<(LOOK-l);
                memset(h->total+first,l+size,fill);
                memset(h->step+first,step,fill);
                memset(h->size+first,size,fill);
            }
        }
        h->limit[l] = code;
        code <<= 1;
    }
    h->symbols = n;
    if (mode == SEQUENTIAL_AC)
        for (i = 0; i < 1<<LOOK; ++i) {
            int total = h->total[i], step = total ? h->step[i] : 0;
            h->total2[i] = total;
            h->step2[i] = step;
            /* The second code, not its value, must lie within the window.
               An end of block has no second. */
            if (total && total < LOOK && step <= 16) {
                int next = (i<<total) & ((1<<LOOK)-1);
                if (h->total[next] && h->total[next]-h->size[next] <= LOOK-total) {
                    h->total2[i] = total+h->total[next];
                    h->step2[i] = step+h->step[next];
                }
            }
        }
    return 1;
}

/* count (1..25) bits at position. */
static inline uint32_t peek(const unsigned char *bits, uint32_t position, int count)
{
#ifdef __m68k__
    uint32_t value;
    __asm__ ("bfextu (%1){%2:%3},%0"
        : "=d" (value)
        : "a" (bits), "d" (position), "di" (count), "m" (*(const unsigned char (*)[])bits)
        : "cc");
    return value;
#else
    const unsigned char *p = bits+(position>>3);
    uint32_t window = (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3];
    return window<<(position&7)>>(32-count);
#endif
}

/* The entry for a code longer than LOOK bits; a bad code ends the block. */
static __attribute__((noinline)) uint32_t long_code(Reader *r, const Huff *h, uint32_t position)
{
    uint32_t next = peek(r->bits,position,16);
    int l;
    for (l = LOOK+1; l <= 16; ++l) {
        int32_t code = next>>(16-l), at = code+h->delta[l];
        if (code < h->limit[l] && at >= 0 && at < h->symbols) {
            int symbol = h->symbol[at], run = symbol>>4;
            int size = h->mode == SEQUENTIAL_AC ? symbol&15 :
                h->mode == SEQUENTIAL_DC ? symbol : 0;
            return ENTRY(l+size,h->mode == PLAIN ? symbol : h->mode == SEQUENTIAL_DC ? 1 :
                size ? run+1 : run == 15 ? 16 : 64,size);
        }
    }
    r->bad = 1;
    return h->mode == PLAIN ? ENTRY(16,0,0) : ENTRY(16,64,0);
}

static inline uint32_t symbol(Reader *r, const Huff *h, uint32_t position)
{
    uint32_t i = peek(r->bits,position,LOOK);
    return __builtin_expect(h->total[i] != 0,1) ?
        ENTRY(h->total[i],h->step[i],h->size[i]) : long_code(r,h,position);
}

/* The size-bit value that ends at position, with JPEG's sign rule. */
static inline int value(const Reader *r, uint32_t position, int size)
{
    int v;
    if (!size) return 0;
    v = peek(r->bits,position-size,size);
    return v < 1<<(size-1) ? v-(1<<size)+1 : v;
}

/* Step over codes and their values while counter + step stays negative
   (the pair loop) or does not carry (the single loop). Stops early, with
   total 0, at a code longer than LOOK bits. */
#ifdef __m68k__
#define STEP_OVER(totals,steps,again) \
    __asm__ ("1:\n\t" \
        "bfextu (%[bits]){%[at]:#11},%[window]\n\t" \
        "move.b (%[total_of],%[window].l),%[total]\n\t" \
        "beq.s 2f\n\t" \
        "add.l %[total],%[at]\n\t" \
        "add.b (%[step_of],%[window].l),%[counter]\n\t" \
        again " 1b\n" \
        "2:" \
        : [at] "+d" (position), [counter] "+d" (counter), [total] "+d" (total), \
          [window] "=&d" (window) \
        : [bits] "a" (r->bits), [total_of] "a" (totals), [step_of] "a" (steps), \
          "m" (*(const unsigned char (*)[])r->bits), "m" (*h) \
        : "cc")
#endif

/* Step over the AC values from index k on. */
static inline uint32_t skip_block(Reader *r, const Huff *h, uint32_t position, int k)
{
#ifdef __m68k__
    /* Pairs as far as no first code can be the block's last. */
    while (k < 48) {
        uint32_t window, total = 0;
        signed char counter = k-48;
        STEP_OVER(h->total2,h->step2,"bmi.s");
        k = counter+48;
        if (!total) {
            uint32_t e = long_code(r,h,position);
            position += TOTAL(e);
            k += STEP(e);
        }
    }
    while (k < 64) {
        uint32_t window, total = 0;
        unsigned char counter = k+192;
        STEP_OVER(h->total,h->step,"bcc.s");
        if (total) break; /* carried: the block's end */
        {
            uint32_t e = long_code(r,h,position);
            position += TOTAL(e);
            k = counter-192+STEP(e);
        }
    }
#else
    while (k < 48) {
        uint32_t i = peek(r->bits,position,LOOK);
        if (h->total2[i]) { position += h->total2[i]; k += h->step2[i]; }
        else { uint32_t e = long_code(r,h,position); position += TOTAL(e); k += STEP(e); }
    }
    while (k < 64) {
        uint32_t e = symbol(r,h,position);
        position += TOTAL(e);
        k += STEP(e);
    }
#endif
    return position;
}

/* The limits keep the transforms' arithmetic in 32 bits whatever the file
   says; no 8-bit picture reaches them. */
static inline int limit(int v, int most)
{
    return (unsigned int)(v+most) <= (unsigned int)(2*most) ? v : v < 0 ? -most : most;
}

enum { DEQUANTIZED = 8191, INTERMEDIATE = 16383 };

/* The next DC value. */
static inline int read_dc(Reader *r, const Huff *h, Component *c, uint32_t *position)
{
    uint32_t e = symbol(r,h,*position);
    *position += TOTAL(e);
    c->last = limit(c->last+value(r,*position,SIZE(e)),32767);
    return c->last;
}

/* One block as it is read: its DC, and at block (natural order, all zero
   but what is written here) the AC values up to zigzag index last, those in
   the rows and columns unused masks left out. Whether there were any. */
static inline int read_block(Reader *r, const Huff *dc, const Huff *ac, Component *c,
    int *block, int last, int unused)
{
    uint32_t position = r->position;
    int k = 1, v = read_dc(r,dc,c,&position), any = 0;
    block[0] = limit(v*c->quant_of[0],DEQUANTIZED);
    while (k <= last) {
        uint32_t e = symbol(r,ac,position);
        int at = k+STEP(e)-1;
        position += TOTAL(e);
        if (SIZE(e) && at < 64 && !(natural[at] & unused)) {
            block[natural[at]] =
                limit(value(r,position,SIZE(e))*c->quant_of[at],DEQUANTIZED);
            any = 1;
        }
        k += STEP(e);
    }
    r->position = skip_block(r,ac,position,k);
    return any;
}

static inline int clamp(int v)
{
    return (unsigned int)v <= 255 ? v : v < 0 ? 0 : 255;
}

/* The inverse transforms: Loeffler, Ligtenberg and Moschytz, with constants
   of 13 bits, keeping 2 more bits between the passes. */
#define F(x) ((int)((x)*8192+0.5))

static inline int bound(int v, int most)
{
    return most ? limit(v,most) : v;
}

static inline void transform8(const int *in, int step, int *out, int out_step, int shift,
    int most) /* 0: none, the caller clamps */
{
    int z1, z2, z3, z4, z5, even0, even1, even2, even3, odd0, odd1, odd2, odd3;
    int round = 1<<(shift-1);
    z2 = in[2*step];
    z3 = in[6*step];
    z1 = (z2+z3)*F(0.541196100);
    even2 = z1-z3*F(1.847759065);
    even3 = z1+z2*F(0.765366865);
    z2 = in[0]*8192+round;
    z3 = in[4*step]*8192;
    even0 = z2+z3;
    even1 = z2-z3;
    z2 = even0+even3; z3 = even0-even3;
    even0 = z2; even3 = z3;
    z2 = even1+even2; z3 = even1-even2;
    even1 = z2; even2 = z3;
    odd0 = in[7*step];
    odd1 = in[5*step];
    odd2 = in[3*step];
    odd3 = in[step];
    z1 = odd0+odd3;
    z2 = odd1+odd2;
    z3 = odd0+odd2;
    z4 = odd1+odd3;
    z5 = (z3+z4)*F(1.175875602);
    odd0 *= F(0.298631336);
    odd1 *= F(2.053119869);
    odd2 *= F(3.072711026);
    odd3 *= F(1.501321110);
    z1 *= -F(0.899976223);
    z2 *= -F(2.562915447);
    z3 = z5-z3*F(1.961570560);
    z4 = z5-z4*F(0.390180644);
    odd0 += z1+z3;
    odd1 += z2+z4;
    odd2 += z2+z3;
    odd3 += z1+z4;
    out[0] = bound((even0+odd3)>>shift,most);
    out[7*out_step] = bound((even0-odd3)>>shift,most);
    out[out_step] = bound((even1+odd2)>>shift,most);
    out[6*out_step] = bound((even1-odd2)>>shift,most);
    out[2*out_step] = bound((even2+odd1)>>shift,most);
    out[5*out_step] = bound((even2-odd1)>>shift,most);
    out[3*out_step] = bound((even3+odd0)>>shift,most);
    out[4*out_step] = bound((even3-odd0)>>shift,most);
}

static inline void transform4(const int *in, int step, int *out, int out_step, int shift,
    int most)
{
    int round = 1<<(shift-1);
    int a = in[0]*8192+round, b = in[2*step]*8192;
    int even0 = a+b, even1 = a-b;
    int c = in[step], d = in[3*step];
    int z = (c+d)*F(0.541196100);
    int odd0 = z+c*F(0.765366865), odd1 = z-d*F(1.847759065);
    out[0] = bound((even0+odd0)>>shift,most);
    out[3*out_step] = bound((even0-odd0)>>shift,most);
    out[out_step] = bound((even1+odd1)>>shift,most);
    out[2*out_step] = bound((even1-odd1)>>shift,most);
}

/* The block's scale*scale samples into out, level shifted here: 128.5 is
   1028 before a division by 8. */
static inline void block_samples(int scale, const int *block, int any, unsigned char *out,
    int stride)
{
    int workspace[64], row[8], x, y;
    if (scale == 1) {
        out[0] = clamp((block[0]+1028)>>3);
    } else if (!any) {
        int flat = clamp((block[0]+1028)>>3);
        for (y = 0; y < scale; ++y, out += stride) memset(out,flat,scale);
    } else if (scale == 2) {
        int a = block[0]+1028+block[8], b = block[0]+1028-block[8];
        int c = block[1]+block[9], d = block[1]-block[9];
        out[0] = clamp((a+c)>>3);
        out[1] = clamp((a-c)>>3);
        out[stride] = clamp((b+d)>>3);
        out[stride+1] = clamp((b-d)>>3);
    } else if (scale == 4) {
        for (x = 0; x < 4; ++x) {
            const int *in = block+x;
            if (!(in[8] | in[16] | in[24]))
                workspace[x] = workspace[x+8] = workspace[x+16] = workspace[x+24] = in[0]*4;
            else transform4(in,8,workspace+x,8,11,INTERMEDIATE);
        }
        for (y = 0; y < 4; ++y, out += stride) {
            transform4(workspace+y*8,1,row,1,18,0);
            for (x = 0; x < 4; ++x) out[x] = clamp(row[x]+128);
        }
    } else {
        for (x = 0; x < 8; ++x) {
            const int *in = block+x;
            if (!(in[8] | in[16] | in[24] | in[32] | in[40] | in[48] | in[56]))
                for (y = 0; y < 8; ++y) workspace[y*8+x] = in[0]*4;
            else transform8(in,8,workspace+x,8,11,INTERMEDIATE);
        }
        for (y = 0; y < 8; ++y, out += stride) {
            transform8(workspace+y*8,1,row,1,18,0);
            for (x = 0; x < 8; ++x) out[x] = clamp(row[x]+128);
        }
    }
}

/* The samples of the MCU at (x0,y0) of the square, as RGB into out. */
static void put_mcu(const Frame *f, unsigned char sample[3][32*32], unsigned char *out,
    int x0, int y0)
{
    int width = f->hmax*f->scale, height = f->vmax*f->scale;
    int first = x0 < 0 ? -x0 : 0, x, y;
    /* Not the blocks' padding past the picture's edges. */
    if (width > f->side-x0) width = f->side-x0;
    if (width > f->wide-f->left-x0) width = f->wide-f->left-x0;
    if (height > f->side-y0) height = f->side-y0;
    if (height > f->high-f->top-y0) height = f->high-f->top-y0;
    for (y = y0 < 0 ? -y0 : 0; y < height; ++y) {
        const unsigned char *luma = sample[0]+y*32;
        unsigned char *to = out+((size_t)(y0+y)*f->side+x0+first)*3;
        if (f->components == 1) {
            for (x = first; x < width; ++x, to += 3) to[0] = to[1] = to[2] = luma[x];
        } else {
            const Component *u = &f->component[1], *v = &f->component[2];
            const unsigned char *blue = sample[1]+(y>>u->y_shift)*32;
            const unsigned char *red = sample[2]+(y>>v->y_shift)*32;
            if (f->rgb) {
                for (x = first; x < width; ++x, to += 3) {
                    to[0] = luma[x];
                    to[1] = blue[x>>u->x_shift];
                    to[2] = red[x>>v->x_shift];
                }
            } else {
                for (x = first; x < width; ++x, to += 3) {
                    int l = luma[x], b = blue[x>>u->x_shift]-128, r = red[x>>v->x_shift]-128;
                    to[0] = clamp(l+((359*r+128)>>8));
                    to[1] = clamp(l-((88*b+183*r-128)>>8));
                    to[2] = clamp(l+((454*b+128)>>8));
                }
            }
        }
    }
}

/* The scan without stuffed bytes; restart markers stay. Its length, and in
   *stop where it ended. Four bytes at a time while none of them is 0xff. */
static size_t unstuff(const unsigned char *in, size_t length, unsigned char *out,
    const unsigned char **stop)
{
    const unsigned char *end = in+length;
    unsigned char *to = out;
    while (in < end) {
#ifdef __m68k__
        if (end-in >= 4) {
            uint32_t word, found, longs = (uint32_t)(end-in)/4;
            __asm__ volatile ("1:\n\t"
                "move.l (%[in])+,%[word]\n\t"
                /* A byte of word is 0xff where one of ~word is zero. */
                "move.l #0xfefefefe,%[found]\n\t"
                "sub.l %[word],%[found]\n\t"
                "and.l %[word],%[found]\n\t"
                "and.l #0x80808080,%[found]\n\t"
                "bne.s 2f\n\t"
                "move.l %[word],(%[to])+\n\t"
                "subq.l #1,%[longs]\n\t"
                "bne.s 1b\n\t"
                "bra.s 3f\n"
                "2:\n\t"
                "subq.l #4,%[in]\n"
                "3:"
                : [in] "+a" (in), [to] "+a" (to), [longs] "+d" (longs), [word] "=&d" (word),
                  [found] "=&d" (found)
                :
                : "cc", "memory");
        }
#else
        while (end-in >= 4) {
            uint32_t word;
            __builtin_memcpy(&word,in,4);
            if ((~word-0x01010101u) & word & 0x80808080u) break;
            __builtin_memcpy(to,&word,4);
            to += 4;
            in += 4;
        }
#endif
        if (in >= end) break;
        if (*in != 0xff) { *to++ = *in++; continue; }
        if (end-in < 2) break;
        if (in[1] == 0) { *to++ = 0xff; in += 2; }
        else if (in[1] == 0xff) ++in;
        else if ((in[1]&0xf8) == 0xd0) { *to++ = 0xff; *to++ = in[1]; in += 2; }
        else break; /* the scan's end */
    }
    *stop = in;
    return (size_t)(to-out);
}

/* Step to the next restart interval. */
static int restart(Frame *f, Reader *r)
{
    const unsigned char *marker;
    int i;
    r->position = (r->position+7)&~7u;
    marker = r->bits+r->position/8;
    if (r->position >= r->end || marker[0] != 0xff || (marker[1]&0xf8) != 0xd0) return 0;
    r->position += 16;
    r->run = 0;
    for (i = 0; i < f->components; ++i) f->component[i].last = 0;
    return 1;
}

/* The scan's bytes into bits, the reader at their start. Where the input
   goes on. */
static size_t begin_scan(const Frame *f, size_t at, unsigned char *bits, Reader *r)
{
    const unsigned char *stop;
    size_t bytes = unstuff(f->data+at,f->length-at,bits,&stop);
    memset(bits+bytes,0,PAD);
    r->bits = bits;
    r->position = 0;
    r->end = (uint32_t)bytes*8;
    r->bad = 0;
    r->run = 0;
    return (size_t)(stop-f->data);
}

/* A scan that broke off at the MCU row starting at y0 of the square: with at
   least half of the rows read, the rest turns gray and the picture stands. */
static int broken(const Frame *f, unsigned char *out, int y0, int read, int rows)
{
    int y = y0 < 0 ? 0 : y0, end = f->high-f->top < f->side ? f->high-f->top : f->side;
    if (read*2 < rows) return 0;
    if (y < end) memset(out+(size_t)y*f->side*3,128,(size_t)(end-y)*f->side*3);
    return 1;
}

/* The one scan of a picture that needs no more, straight to RGB. */
static int decode_direct(Frame *f, Work *work, unsigned char *bits, unsigned char *out)
{
    Reader *r = &work->reader;
    Scan scan;
    const unsigned char *s;
    size_t at = f->first;
    int marker, n, dc[3], ac[3], i, mx, my, down, left;
    int mcu_width = f->hmax*f->scale, mcu_height = f->vmax*f->scale;
    /* The AC values the scale's transform reads: none, to zigzag index 4,
       to 24, all. */
    int last = f->progressive || f->scale == 1 ? 0 : f->scale == 2 ? 4 : f->scale == 4 ? 24 : 63;
    int block[64];
    int unused = f->scale == 4 ? 0x24 : 0; /* rows and columns 4 to 7 */

    if (!segment(f,&at,&marker,&s,&n) || !scan_header(f,s,n,&scan,dc,ac)) return 0;
    for (i = 0; i < scan.count; ++i) {
        Component *c = &f->component[scan.index[i]];
        c->dc = dc[i];
        c->ac = ac[i];
        if (!f->quant_defined[c->quant] || !f->huff_source[0][c->dc] ||
            !build(&work->huff[0][c->dc],f->huff_source[0][c->dc],SEQUENTIAL_DC))
            return 0;
        if (!f->progressive && (!f->huff_source[1][c->ac] ||
            !build(&work->huff[1][c->ac],f->huff_source[1][c->ac],SEQUENTIAL_AC)))
            return 0;
        memcpy(c->quant_of,f->quant[c->quant],sizeof(c->quant_of));
    }
    begin_scan(f,at,bits,r);
    memset(block,0,sizeof(block));
    /* Nothing below the square is needed. */
    down = (f->top+f->side+mcu_height-1)/mcu_height;
    if (down > f->down) down = f->down;
    left = f->restart;
    for (my = 0; my < down; ++my) {
        int y0 = my*mcu_height-f->top;
        for (mx = 0; mx < f->across; ++mx) {
            int x0 = mx*mcu_width-f->left;
            int shown = x0+mcu_width > 0 && x0 < f->side && y0+mcu_height > 0 && y0 < f->side;
            if (f->restart && !left) {
                if (!restart(f,r)) return broken(f,out,y0,my,down);
                left = f->restart;
            }
            --left;
            for (i = 0; i < scan.count; ++i) {
                int index = scan.index[i], bx, by;
                Component *c = &f->component[index];
                const Huff *dc_table = &work->huff[0][c->dc], *ac_table = &work->huff[1][c->ac];
                for (by = 0; by < c->v; ++by)
                    for (bx = 0; bx < c->h; ++bx) {
                        int any = 0;
                        if (f->progressive) {
                            uint32_t position = r->position;
                            int v = limit(read_dc(r,dc_table,c,&position)*(1<<scan.low),32767);
                            block[0] = limit(v*c->quant_of[0],DEQUANTIZED);
                            r->position = position;
                        } else {
                            /* The scale's part of the block, cleared. */
                            if (last) {
                                if (f->scale == 8) memset(block,0,sizeof(block));
                                else if (f->scale == 4) memset(block,0,28*sizeof(*block));
                                else block[1] = block[8] = block[9] = 0;
                            }
                            any = read_block(r,dc_table,ac_table,c,block,shown ? last : 0,unused);
                        }
                        if (shown)
                            block_samples(f->scale,block,any,
                                &work->sample[index][(by*32+bx)*f->scale],32);
                    }
            }
            if (r->bad || r->position > r->end) return broken(f,out,y0,my,down);
            if (shown) put_mcu(f,work->sample,out,x0,y0);
        }
    }
    return 1;
}

/* One block of a progressive or sequential scan into its coefficients. */
static void read_coefficients(Reader *r, const Frame *f, const Scan *scan,
    const Huff *dc, const Huff *ac, Component *c, int16_t *block)
{
    uint32_t position = r->position, e;
    int k = scan->start, one = 1<<scan->low;

    if (!f->progressive) {
        block[0] = (int16_t)read_dc(r,dc,c,&position);
        for (k = 1; k < 64; ) {
            int at;
            e = symbol(r,ac,position);
            at = k+STEP(e)-1;
            position += TOTAL(e);
            if (SIZE(e) && at < 64) block[at] = (int16_t)value(r,position,SIZE(e));
            k += STEP(e);
        }
    } else if (!k) {
        if (scan->high) {
            if (peek(r->bits,position,1)) block[0] |= one;
            ++position;
        } else {
            int size;
            e = symbol(r,dc,position);
            position += TOTAL(e);
            size = STEP(e);
            if (size > 15) { r->bad = 1; size = 0; }
            position += size;
            c->last = limit(c->last+value(r,position,size),32767);
            block[0] = (int16_t)limit(c->last*one,32767);
        }
    } else if (!scan->high) {
        if (r->run) { --r->run; return; }
        for (; k <= scan->end; ++k) {
            int run, size;
            e = symbol(r,ac,position);
            position += TOTAL(e);
            run = STEP(e)>>4;
            size = STEP(e)&15;
            if (size) {
                int v;
                k += run;
                position += size;
                v = value(r,position,size)*one;
                if (k <= scan->end) block[k] = (int16_t)limit(v,32767);
            } else if (run == 15) {
                k += 15;
            } else {
                r->run = (1u<<run)-1;
                if (run) r->run += peek(r->bits,position,run);
                position += run;
                break;
            }
        }
    } else {
        /* One more bit for the values there are, and new ones of size 1. */
        if (!r->run) {
            for (; k <= scan->end; ++k) {
                int run, size, v = 0;
                e = symbol(r,ac,position);
                position += TOTAL(e);
                run = STEP(e)>>4;
                size = STEP(e)&15;
                if (size) {
                    v = peek(r->bits,position,1) ? one : -one;
                    ++position;
                } else if (run != 15) {
                    r->run = 1u<<run;
                    if (run) r->run += peek(r->bits,position,run);
                    position += run;
                    break;
                }
                /* Past run zeros, correcting the others on the way. */
                for (; k <= scan->end; ++k) {
                    if (block[k]) {
                        if (peek(r->bits,position,1) && !(block[k]&one))
                            block[k] += block[k] < 0 ? -one : one;
                        ++position;
                    } else if (--run < 0) {
                        break;
                    }
                }
                if (v && k <= scan->end) block[k] = (int16_t)v;
            }
        }
        if (r->run) {
            for (; k <= scan->end; ++k)
                if (block[k]) {
                    if (peek(r->bits,position,1) && !(block[k]&one))
                        block[k] += block[k] < 0 ? -one : one;
                    ++position;
                }
            --r->run;
        }
    }
    r->position = position;
}

/* One scan into the coefficients; 0 when it breaks off. */
static int read_scan(Frame *f, Work *work, const Scan *scan, const int dc[3], const int ac[3])
{
    Reader *r = &work->reader;
    int left = f->restart, mx, my, i;
    int alone = scan->count == 1;
    int across = f->across, down = f->down;

    for (i = 0; i < scan->count; ++i) {
        Component *c = &f->component[scan->index[i]];
        c->dc = dc[i];
        c->ac = ac[i];
        c->last = 0;
        if (!c->latched) {
            if (!f->quant_defined[c->quant]) return 0;
            memcpy(c->quant_of,f->quant[c->quant],sizeof(c->quant_of));
            c->latched = 1;
        }
        if (!scan->start && !scan->high && (!f->huff_source[0][c->dc] ||
            !build(&work->huff[0][c->dc],f->huff_source[0][c->dc],
                f->progressive ? PLAIN : SEQUENTIAL_DC)))
            return 0;
        if (scan->end && (!f->huff_source[1][c->ac] ||
            !build(&work->huff[1][c->ac],f->huff_source[1][c->ac],
                f->progressive ? PLAIN : SEQUENTIAL_AC)))
            return 0;
    }
    /* A scan of one component has its blocks alone, without the padding to
       whole MCUs. */
    if (alone) {
        const Component *c = &f->component[scan->index[0]];
        across = ((f->width*c->h+f->hmax-1)/f->hmax+7)/8;
        down = ((f->height*c->v+f->vmax-1)/f->vmax+7)/8;
    }
    for (my = 0; my < down; ++my)
        for (mx = 0; mx < across; ++mx) {
            if (f->restart && !left) {
                if (!restart(f,r)) return 0;
                left = f->restart;
            }
            --left;
            for (i = 0; i < scan->count; ++i) {
                Component *c = &f->component[scan->index[i]];
                int h = alone ? 1 : c->h, v = alone ? 1 : c->v, bx, by;
                const Huff *dc_table = &work->huff[0][c->dc], *ac_table = &work->huff[1][c->ac];
                for (by = 0; by < v; ++by)
                    for (bx = 0; bx < h; ++bx)
                        read_coefficients(r,f,scan,dc_table,ac_table,c,
                            c->coefficient+((size_t)(my*v+by)*c->across+mx*h+bx)*64);
            }
            if (r->bad || r->position > r->end) return 0;
        }
    return 1;
}

/* Every scan into the coefficients, then those of the square to RGB. */
static int decode_coefficients(Frame *f, Work *work, unsigned char *bits, int16_t *coefficient,
    unsigned char *out)
{
    size_t at = f->first;
    int i, marker, n, dc[3], ac[3], seen = 0, mx, my;
    size_t reads = 0;
    int mcu_width = f->hmax*f->scale, mcu_height = f->vmax*f->scale;
    int last = f->scale == 1 ? 0 : f->scale == 2 ? 4 : f->scale == 4 ? 24 : 63;
    const unsigned char *s;
    Scan scan;
    int block[64];

    memset(coefficient,0,f->coefficients);
    for (i = 0; i < f->components; ++i) {
        f->component[i].coefficient = coefficient;
        coefficient += (size_t)f->component[i].across*f->component[i].down*64;
    }
    /* A file cut short shows what it has, once every DC value is there. */
    while (segment(f,&at,&marker,&s,&n)) {
        int wanted;
        if (marker != 0xda) {
            if (!tables(f,marker,s,n)) break;
            continue;
        }
        if (!scan_header(f,s,n,&scan,dc,ac)) break;
        /* Shrunk, a thumbnail shows nothing of the AC values' last bit (the
           dearest scans), and only the values its transform reads. */
        wanted = !f->progressive || !scan.start ||
            (scan.start <= last && (!scan.high || scan.low || f->scale == 8));
        if (!wanted) {
            /* To the next marker that is not a restart's. */
            while (at+1 < f->length && !(f->data[at] == 0xff && f->data[at+1] != 0 &&
                f->data[at+1] != 0xff && (f->data[at+1]&0xf8) != 0xd0))
                ++at;
            continue;
        }
        for (i = 0; i < scan.count; ++i)
            reads += (size_t)f->component[scan.index[i]].across*f->component[scan.index[i]].down;
        if (reads > MAX_BLOCK_READS) break;
        at = begin_scan(f,at,bits,&work->reader);
        if (!read_scan(f,work,&scan,dc,ac)) break;
        if (!scan.start)
            for (i = 0; i < scan.count; ++i) seen |= 1<<scan.index[i];
    }
    if (seen != (1<<f->components)-1) return 0;

    memset(block,0,sizeof(block));
    for (my = 0; my < f->down; ++my) {
        int y0 = my*mcu_height-f->top;
        if (y0+mcu_height <= 0 || y0 >= f->side) continue;
        for (mx = 0; mx < f->across; ++mx) {
            int x0 = mx*mcu_width-f->left;
            if (x0+mcu_width <= 0 || x0 >= f->side) continue;
            for (i = 0; i < f->components; ++i) {
                const Component *c = &f->component[i];
                int bx, by, k;
                for (by = 0; by < c->v; ++by)
                    for (bx = 0; bx < c->h; ++bx) {
                        const int16_t *in = c->coefficient+
                            ((size_t)(my*c->v+by)*c->across+mx*c->h+bx)*64;
                        int any = 0;
                        for (k = 1; k <= last; ++k) {
                            block[natural[k]] = limit(in[k]*c->quant_of[k],DEQUANTIZED);
                            any |= in[k];
                        }
                        block[0] = limit(in[0]*c->quant_of[0],DEQUANTIZED);
                        block_samples(f->scale,block,any,
                            &work->sample[i][(by*32+bx)*f->scale],32);
                    }
            }
            put_mcu(f,work->sample,out,x0,y0);
        }
    }
    return 1;
}

int dock_jpeg_thumb(const unsigned char *data, size_t length, int size, void *memory,
    const unsigned char **rgb, int *side)
{
    Frame f;
    Work *work = memory;
    unsigned char *bits, *out;
    int16_t *coefficient;
    int i;

    if (!data || !memory || !parse(data,length,size,&f)) return 0;
    bits = (unsigned char *)(work+1);
    coefficient = (int16_t *)(bits+((f.length+PAD+1)&~(size_t)1));
    out = (unsigned char *)coefficient+f.coefficients;
    /* The box's colour round a picture that does not fill the square. */
    if (f.left < 0 || f.top < 0)
        for (i = 0; i < f.side*f.side; ++i) {
            out[i*3] = 40; out[i*3+1] = 40; out[i*3+2] = 44;
        }
    if (!(f.direct ? decode_direct(&f,work,bits,out) :
        decode_coefficients(&f,work,bits,coefficient,out)))
        return 0;
    *rgb = out;
    *side = f.side;
    return 1;
}
