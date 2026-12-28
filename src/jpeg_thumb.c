#include "jpeg_thumb.h"
#include <stdint.h>
#include <string.h>

/* The scan is copied without its stuffed bytes, so a bit position is all the
   reader keeps: one BFEXTU reads any field on the 68080, with no bit buffer
   to fill.

   Every read stays inside work, whatever the file says: positions are
   checked once per block row of an MCU, and PAD covers what one MCU can
   consume at most (10 blocks of 64 symbols of 27 bits). */

enum { LOOK = 11, MAX_SIDE = 8192, PAD = 4096 };

/* A code's entry: the bits of the code and its value together, how far the
   code moves along the block, and the value's size. */
#define ENTRY(total,step,size) ((uint32_t)(total) | (uint32_t)(step)<<8 | (uint32_t)(size)<<16)
#define TOTAL(e) ((e) & 0xff)
#define STEP(e) (((e)>>8) & 0xff)
#define SIZE(e) (((e)>>16) & 0xff)

typedef struct {
    /* By the next LOOK bits; total 0: a longer code. */
    uint8_t total[1<<LOOK], step[1<<LOOK], size[1<<LOOK];
    /* AC: the same over two codes where the second is in those bits too,
       for stepping over values. */
    uint8_t total2[1<<LOOK], step2[1<<LOOK];
    int32_t limit[17];       /* codes of length l are below limit[l] */
    int32_t delta[17];       /* code + delta[l] indexes symbol */
    uint8_t symbol[256];
    int symbols, ac;
} Huff;

typedef struct {
    int id, h, v, quant, dc, ac, last;
} Component;

typedef struct {
    int width, height, components, hmax, vmax, restart;
    int progressive, scan_count, shift;
    int scale;               /* output pixels per 8 source pixels: 1 or 2 */
    int side, left, top;     /* the centre square in the scaled picture */
    int wide, high;          /* the scaled picture */
    const unsigned char *scan;
    size_t scan_length;
    Component component[3];
    int order[3];
    uint16_t quant[4][4];    /* of the coefficients kept: 0, 1, 8, 9 */
    int quant_defined[4];
    const unsigned char *huff_source[2][4];
} Frame;

typedef struct {
    Huff huff[2][4];
    const unsigned char *bits;
    uint32_t position, end;
    int bad;
} Reader;

static int word(const unsigned char *p) { return p[0]<<8 | p[1]; }

/* The markers up to the first scan; 0 for anything this decoder leaves. */
static int parse(const unsigned char *data, size_t length, int size, Frame *f)
{
    size_t at = 2;
    int i, adobe_rgb = 0;
    memset(f,0,sizeof(*f));
    if (size < 8 || size > 1024 || length < 4 || length > (64UL<<20) ||
        data[0] != 0xff || data[1] != 0xd8)
        return 0;
    for (;;) {
        const unsigned char *s;
        int marker, n;
        if (at+4 > length || data[at] != 0xff) return 0;
        marker = data[at+1];
        if (marker == 0xff) { ++at; continue; }
        n = word(data+at+2);
        if (n < 2 || (size_t)n > length-at-2) return 0;
        s = data+at+4;
        at += 2+(size_t)n;
        n -= 2;
        if (marker == 0xc0 || marker == 0xc1 || marker == 0xc2) {
            if (f->components || n < 6 || s[0] != 8) return 0;
            f->progressive = marker == 0xc2;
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
                if (c->h < 1 || c->h > 2 || c->v < 1 || c->v > 2 || c->quant > 3) return 0;
                if (c->h > f->hmax) f->hmax = c->h;
                if (c->v > f->vmax) f->vmax = c->v;
            }
            /* One component: its scan has one block per MCU whatever it says. */
            if (f->components == 1) f->component[0].h = f->component[0].v = f->hmax = f->vmax = 1;
            else if (f->component[0].h != f->hmax || f->component[0].v != f->vmax) return 0;
        } else if (marker >= 0xc3 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 &&
            marker != 0xcc) {
            return 0;
        } else if (marker == 0xc4) {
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
                /* In zigzag order: 0, 1, 2, 4 are coefficients 0, 1, 8, 9. */
                static const unsigned char kept[4] = {0,1,2,4};
                int wide = s[0]>>4, slot = s[0]&15, bytes = wide ? 129 : 65;
                if (wide > 1 || slot > 3 || n < bytes) return 0;
                for (i = 0; i < 4; ++i)
                    f->quant[slot][i] = wide ? word(s+1+2*kept[i]) : s[1+kept[i]];
                f->quant_defined[slot] = 1;
                s += bytes;
                n -= bytes;
            }
        } else if (marker == 0xdd) {
            if (n < 2) return 0;
            f->restart = word(s);
        } else if (marker == 0xee && n >= 12 && !memcmp(s,"Adobe",5)) {
            adobe_rgb = s[11] == 0;
        } else if (marker == 0xda) {
            int side, k;
            if (!f->components || n < 1) return 0;
            f->scan_count = s[0];
            /* All components in one scan, or another decoder. */
            if (f->scan_count != f->components || n < 4+2*f->scan_count) return 0;
            for (i = 0; i < f->scan_count; ++i) {
                for (k = 0; k < f->components && f->component[k].id != s[1+2*i]; ++k) ;
                if (k == f->components) return 0;
                f->order[i] = k;
                f->component[k].dc = s[2+2*i]>>4;
                f->component[k].ac = s[2+2*i]&15;
                if (f->component[k].dc > 3 || f->component[k].ac > 3 ||
                    !f->huff_source[0][f->component[k].dc] ||
                    !f->quant_defined[f->component[k].quant])
                    return 0;
                if (!f->progressive && !f->huff_source[1][f->component[k].ac]) return 0;
            }
            s += 1+2*f->scan_count;
            if (f->progressive) {
                /* The first scan must be the DC values. */
                if (s[0] != 0 || s[1] != 0 || (s[2]>>4) != 0) return 0;
                f->shift = s[2]&15;
                if (f->shift > 13) return 0;
            }
            if (adobe_rgb && f->components == 3) return 0;
            if (f->components == 3 && f->component[0].id == 'R') return 0;
            /* Very wide or tall: whole, not cut to its centre. */
            side = f->width < f->height ? f->width : f->height;
            if ((f->width < f->height ? f->height : f->width) > 2*side)
                side = f->width < f->height ? f->height : f->width;
            if (f->progressive) {
                /* DC only: eighths, stretched a little where need be. */
                if (side/8 < size*2/3) return 0;
                f->scale = 1;
            } else {
                for (f->scale = 1; f->scale <= 2 && side*f->scale/8 < size; ++f->scale) ;
                if (f->scale > 2) return 0;
            }
            {
                int wide = (f->width*f->scale+7)/8, high = (f->height*f->scale+7)/8;
                f->side = wide < high ? wide : high;
                if ((wide < high ? high : wide) > 2*f->side) f->side = wide < high ? high : wide;
                f->wide = wide;
                f->high = high;
                f->left = (wide-f->side)/2;
                f->top = (high-f->side)/2;
            }
            f->scan = data+at;
            f->scan_length = length-at;
            return 1;
        }
    }
}

size_t dock_jpeg_thumb_work(const unsigned char *data, size_t length, int size)
{
    Frame f;
    if (!data || !parse(data,length,size,&f)) return 0;
    return sizeof(Reader)+f.scan_length+PAD+(size_t)f.side*f.side*3;
}

static int build(Huff *h, const unsigned char *source, int ac)
{
    const unsigned char *count = source, *value = source+16;
    int l, i, n = 0;
    int32_t code = 0;
    memset(h->total,0,sizeof(h->total));
    memset(h->step,0,sizeof(h->step));
    memset(h->size,0,sizeof(h->size));
    h->ac = ac;
    for (l = 1; l <= 16; ++l) {
        h->delta[l] = n-code;
        for (i = 0; i < count[l-1]; ++i, ++n, ++code) {
            int symbol = value[n], size = ac ? symbol&15 : symbol;
            if (code >= (int32_t)1<<l || size > 15) return 0;
            h->symbol[n] = symbol;
            if (l <= LOOK) {
                int run = symbol>>4;
                int step = !ac ? 1 : size ? run+1 : run == 15 ? 16 : 64;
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
    if (ac)
        for (i = 0; i < 1<<LOOK; ++i) {
            int total = h->total[i], step = h->step[i];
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
            int symbol = h->symbol[at], size = h->ac ? symbol&15 : symbol, run = symbol>>4;
            return ENTRY(l+size,!h->ac ? 1 : size ? run+1 : run == 15 ? 16 : 64,size);
        }
    }
    r->bad = 1;
    return ENTRY(16,64,0);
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

/* One block: its DC into c->last, and when coefficient is given, those at
   zigzag 1, 2 and 4 too. */
static inline void read_block(Reader *r, const Frame *f, Component *c, int coefficient[4])
{
    const Huff *dc = &r->huff[0][c->dc], *ac = &r->huff[1][c->ac];
    uint32_t position = r->position, e = symbol(r,dc,position);
    int k = 1;
    position += TOTAL(e);
    c->last += value(r,position,SIZE(e));
    if (f->progressive) {
        r->position = position;
        return;
    }
    if (coefficient) {
        coefficient[1] = coefficient[2] = coefficient[3] = 0;
        while (k <= 4) {
            int at;
            e = symbol(r,ac,position);
            position += TOTAL(e);
            at = k+STEP(e)-1;
            if (SIZE(e) && (at == 1 || at == 2 || at == 4))
                coefficient[at == 4 ? 3 : at] = value(r,position,SIZE(e));
            k += STEP(e);
        }
    }
    r->position = skip_block(r,ac,position,k);
}

static inline int clamp(int v)
{
    return (unsigned int)v <= 255 ? v : v < 0 ? 0 : 255;
}

/* The block's scale*scale samples, level shifted, into out. */
static inline void block_samples(const Frame *f, const Component *c, const int coefficient[4],
    unsigned char *out, int stride)
{
    const uint16_t *q = f->quant[c->quant];
    /* 128.5 before the division by 8. */
    int dc = (c->last*(1<<f->shift))*q[0]+1028;
    if (f->scale == 1) {
        out[0] = clamp(dc>>3);
    } else {
        int right = coefficient[1]*q[1], down = coefficient[2]*q[2], both = coefficient[3]*q[3];
        int a = dc+down, b = dc-down, c0 = right+both, d = right-both;
        out[0] = clamp((a+c0)>>3);
        out[1] = clamp((a-c0)>>3);
        out[stride] = clamp((b+d)>>3);
        out[stride+1] = clamp((b-d)>>3);
    }
}

/* The scan without stuffed bytes; restart markers stay. Its length. Four
   bytes at a time while none of them is 0xff. */
static size_t unstuff(const unsigned char *in, size_t length, unsigned char *out)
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
    return (size_t)(to-out);
}

int dock_jpeg_thumb(const unsigned char *data, size_t length, int size, void *work,
    const unsigned char **rgb, int *side)
{
    Frame f;
    Reader *r = work;
    unsigned char *bits, *out;
    unsigned char sample[3][4*4];
    size_t scan;
    int i, mx, my, across, down, mcu_width, mcu_height, restart;

    if (!data || !work || !parse(data,length,size,&f)) return 0;
    bits = (unsigned char *)(r+1);
    scan = unstuff(f.scan,f.scan_length,bits);
    memset(bits+scan,0,f.scan_length+PAD-scan);
    out = bits+f.scan_length+PAD;
    r->bits = bits;
    r->position = 0;
    r->end = (uint32_t)scan*8;
    r->bad = 0;
    /* The box's colour round a picture that does not fill the square. */
    if (f.left < 0 || f.top < 0)
        for (i = 0; i < f.side*f.side; ++i) {
            out[i*3] = 40; out[i*3+1] = 40; out[i*3+2] = 44;
        }
    for (i = 0; i < f.components; ++i) {
        const Component *c = &f.component[i];
        if (!build(&r->huff[0][c->dc],f.huff_source[0][c->dc],0) ||
            (!f.progressive && !build(&r->huff[1][c->ac],f.huff_source[1][c->ac],1)))
            return 0;
    }

    mcu_width = f.hmax*f.scale;
    mcu_height = f.vmax*f.scale;
    across = (f.width+8*f.hmax-1)/(8*f.hmax);
    down = (f.height+8*f.vmax-1)/(8*f.vmax);
    /* Nothing below the square is needed. */
    if (down > (f.top+f.side+mcu_height-1)/mcu_height) down = (f.top+f.side+mcu_height-1)/mcu_height;
    restart = f.restart;
    memset(sample,128,sizeof(sample));
    for (my = 0; my < down; ++my) {
        int y0 = my*mcu_height-f.top;
        for (mx = 0; mx < across; ++mx) {
            int x0 = mx*mcu_width-f.left;
            int shown = x0+mcu_width > 0 && x0 < f.side && y0+mcu_height > 0 && y0 < f.side;
            if (f.restart && !restart) {
                const unsigned char *marker;
                r->position = (r->position+7)&~7u;
                marker = bits+r->position/8;
                if (r->position >= r->end || marker[0] != 0xff || (marker[1]&0xf8) != 0xd0)
                    return 0;
                r->position += 16;
                for (i = 0; i < f.components; ++i) f.component[i].last = 0;
                restart = f.restart;
            }
            --restart;
            for (i = 0; i < f.scan_count; ++i) {
                int index = f.order[i], bx, by;
                Component *c = &f.component[index];
                for (by = 0; by < c->v; ++by)
                    for (bx = 0; bx < c->h; ++bx) {
                        int coefficient[4];
                        read_block(r,&f,c,shown && f.scale == 2 ? coefficient : NULL);
                        if (shown)
                            block_samples(&f,c,coefficient,&sample[index][by*f.scale*4+bx*f.scale],4);
                    }
            }
            if (r->bad || r->position > r->end) return 0;
            if (shown) {
                /* How far one output pixel goes in each component. */
                int cx = f.components == 3 ? f.component[1].h < f.hmax : 0;
                int cy = f.components == 3 ? f.component[1].v < f.vmax : 0;
                int rx = f.components == 3 ? f.component[2].h < f.hmax : 0;
                int ry = f.components == 3 ? f.component[2].v < f.vmax : 0;
                int x, y;
                for (y = 0; y < mcu_height; ++y) {
                    unsigned char *to;
                    /* Not the blocks' padding past the picture's edges. */
                    if (y0+y < 0 || y0+y >= f.side || y0+y >= f.high-f.top) continue;
                    x = x0 < 0 ? -x0 : 0;
                    to = out+((size_t)(y0+y)*f.side+x0+x)*3;
                    for (; x < mcu_width && x0+x < f.side && x0+x < f.wide-f.left; ++x, to += 3) {
                        int luma = sample[0][y*4+x];
                        if (f.components == 1) {
                            to[0] = to[1] = to[2] = luma;
                        } else {
                            int blue = sample[1][(y>>cy)*4+(x>>cx)]-128;
                            int red = sample[2][(y>>ry)*4+(x>>rx)]-128;
                            to[0] = clamp(luma+((359*red+128)>>8));
                            to[1] = clamp(luma-((88*blue+183*red-128)>>8));
                            to[2] = clamp(luma+((454*blue+128)>>8));
                        }
                    }
                }
            }
        }
    }
    *rgb = out;
    *side = f.side;
    return 1;
}
