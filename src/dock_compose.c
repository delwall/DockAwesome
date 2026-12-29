#include "dock_compose.h"
#include "dock_pixel.h"
#include <string.h>

/* dock_settings_valid only reads *s. Telling GCC so keeps the canvas fields
   dock_render_oriented_clip loaded before the call in registers, as when
   both lived in dock_core.c; without it the compositor's code changes. */
#ifdef __GNUC__
int dock_settings_valid(const DockSettings *s) __attribute__((pure));
#endif

#if defined(__GNUC__) && defined(__mc68000__)
/* One pixel as a single long move. GCC 6 routes a 4-byte memcpy through a
   stack slot on the 68k; pixels are long-aligned there. */
typedef uint32_t __attribute__((may_alias)) pixel32;
#define LOAD_PIXEL(p) (*(const pixel32 *)(const void *)(p))
#define STORE_PIXEL(p,v) (*(pixel32 *)(void *)(p) = (v))
#define ALWAYS_INLINE inline __attribute__((always_inline))
#else
#define LOAD_PIXEL(p) load32(p)
#define STORE_PIXEL(p,v) store32(p,v)
#define ALWAYS_INLINE inline
#endif

/* Copy `n` > 0 opaque pixels. Long runs go to memcpy (exec's CopyMem on
   the Amiga); short ones are not worth the call. */
static ALWAYS_INLINE void copy_pixels(unsigned char *d, const unsigned char *s, int n)
{
    if (n >= 16) { memcpy(d,s,(size_t)n*4); return; }
    do { STORE_PIXEL(d,LOAD_PIXEL(s)); s += 4; d += 4; } while (--n);
}

/* Blend one translucent pixel exactly as blend_mask does. Inlined with a
   constant `pressed`: a call per antialiased pixel cost more than the blend. */
static ALWAYS_INLINE void blend_pixel(unsigned char *d, const unsigned char *s, int pressed)
{
    uint32_t a = s[3];
    if (!pressed) {
        /* Two channels per multiply in 16-bit lanes, each (v+127)/255
           without a divide. s*a + d*(255-a) is (s-d)*a + d*255 modulo 2^32,
           and every lane's true sum fits its 16 bits, so one multiply per
           pair gives the same bits. The alpha lane is reset below. */
        uint32_t sw = LOAD_PIXEL(s), dw = LOAD_PIXEL(d), lo, hi, sl, dl, sh, dh;
        sl = sw & UINT32_C(0x00ff00ff); dl = dw & UINT32_C(0x00ff00ff);
        sh = (sw>>8) & UINT32_C(0x00ff00ff); dh = (dw>>8) & UINT32_C(0x00ff00ff);
        lo = (sl-dl)*a + (dl<<8) - dl + UINT32_C(0x00800080);
        hi = (sh-dh)*a + (dh<<8) - dh + UINT32_C(0x00800080);
        lo = ((lo + ((lo>>8) & UINT32_C(0x00ff00ff))) >> 8) & UINT32_C(0x00ff00ff);
        hi = (hi + ((hi>>8) & UINT32_C(0x00ff00ff))) & UINT32_C(0xff00ff00);
        STORE_PIXEL(d, lo | hi);
    } else {
        uint32_t inv = 255 - a, t;
        int c;
        for (c = 0; c < 3; ++c) {
            /* (v+127)/255 without a divide; exact for v <= 65025. */
            t = (s[c]*3u+2)/4 * a + d[c] * inv + 128;
            d[c] = (unsigned char)((t + (t >> 8)) >> 8);
        }
    }
    d[3] = 255;
}

/* The source rows and columns [left,right)x[top,bottom) that land inside
   clip, itself bounded by the destination. Returns 0 when nothing does. */
static int clip_source(const DockImage *dst, const DockImage *src, int x, int y,
                       const DockRect *clip, int *left, int *top, int *right, int *bottom)
{
    int64_t cl = clip->left > 0 ? clip->left : 0, ct = clip->top > 0 ? clip->top : 0;
    int64_t cr = clip->right < dst->width ? clip->right : dst->width;
    int64_t cb = clip->bottom < dst->height ? clip->bottom : dst->height;
    int64_t l = cl-x, t = ct-y, r = cr-x, b = cb-y;
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (r > src->width) r = src->width;
    if (b > src->height) b = src->height;
    if (l >= r || t >= b) return 0;
    *left = (int)l; *top = (int)t; *right = (int)r; *bottom = (int)b;
    return 1;
}

static void blend_mask(DockImage *dst, const DockImage *src, int x, int y,
                        unsigned char *coverage, int pressed, const DockRect *clip)
{
    int sx, sy, left, top;
    int right, bottom;
    if (!dst || !src || !dst->pixels || !src->pixels ||
        dst->width <= 0 || dst->height <= 0 || src->width <= 0 || src->height <= 0) return;
    if (!clip_source(dst,src,x,y,clip,&left,&top,&right,&bottom)) return;
    for (sy = top; sy < bottom; ++sy) {
        const unsigned char *s = src->pixels + ((size_t)sy * src->width + left) * 4;
        unsigned char *d = dst->pixels + ((size_t)(sy + y) * dst->width + left + x) * 4;
        unsigned char *m = coverage ? coverage + (size_t)(sy + y) * dst->width + left + x : NULL;
        sx = left;
        while (sx < right) {
            int run = sx;
            /* Transparent and opaque pixels come in runs: skip or copy them whole. */
            while (run < right && !s[3]) { ++run; s += 4; }
            d += (size_t)(run-sx)*4; if (m) m += run-sx;
            sx = run;
            if (!pressed) {
                while (run < right && s[(run-sx)*4+3] == 255) ++run;
                if (run > sx) {
                    size_t n = (size_t)(run-sx);
                    memcpy(d, s, n*4);
                    if (m) { memset(m, 255, n); m += n; }
                    s += n*4; d += n*4; sx = run;
                    continue;
                }
            }
            if (sx < right) {
                if (pressed) blend_pixel(d, s, 1); else blend_pixel(d, s, 0);
                if (m) *m++ = 255;
                s += 4; d += 4; ++sx;
            }
        }
    }
}

/* blend_mask with the image's precomputed runs: the same pixels, without
   scanning transparent ones. */
static void blend_runs(DockImage *dst, const DockImage *src, const uint16_t *runs,
                       int x, int y, unsigned char *coverage, int pressed, const DockRect *clip)
{
    int sy, left, top, right, bottom, h = src->height;
    if (!dst->pixels || dst->width <= 0 || dst->height <= 0) return;
    if (!clip_source(dst,src,x,y,clip,&left,&top,&right,&bottom)) return;
    for (sy = top; sy < bottom; ++sy) {
        const uint16_t *r = runs+h+1+(size_t)runs[sy]*2, *end = runs+h+1+(size_t)runs[sy+1]*2;
        const unsigned char *srow = src->pixels+(size_t)sy*src->width*4;
        size_t row = (size_t)(sy+y)*dst->width;
        for (; r < end; r += 2) {
            int a = r[0], b = a+(r[1] & ~RUN_OPAQUE), n;
            const unsigned char *s;
            unsigned char *d;
            if (a < left) a = left;
            if (b > right) b = right;
            if (a >= b) continue;
            /* Clipped, so a+x is inside the destination row. */
            n = b-a; s = srow+a*4; d = dst->pixels+(row+(size_t)(a+x))*4;
            if (coverage) memset(coverage+row+(size_t)(a+x),255,(size_t)n);
            if (pressed) for (; n; --n, s += 4, d += 4) blend_pixel(d,s,1);
            else if (r[1] & RUN_OPAQUE) copy_pixels(d,s,n);
            else for (; n; --n, s += 4, d += 4) blend_pixel(d,s,0);
        }
    }
}

void dock_blend(DockImage *dst, const DockImage *src, int x, int y)
{
    DockRect full = {0,0,dst ? dst->width : 0,dst ? dst->height : 0};
    blend_mask(dst, src, x, y, NULL, 0, &full);
}

void dock_ring(DockImage *image, int x, int y, int width, int height,
    int radius, int thickness, unsigned long rgb)
{
    const unsigned int color[4] = {rgb>>16&255,rgb>>8&255,rgb&255,255};
    int row, column, sx, sy, c;
    if (!image || !image->pixels) return;
    for (row = 0; row < height; ++row) {
        /* Rows from the nearer horizontal edge, columns from the nearer side. */
        const int edge = row < height-1-row ? row : height-1-row;
        if (y+row < 0 || y+row >= image->height) continue;
        for (column = 0; column < width; ++column) {
            const int side = column < width-1-column ? column : width-1-column;
            unsigned char *p;
            int inside = 0;
            /* Nothing between the two sides of a middle row. */
            if (edge >= radius && edge >= thickness && side >= thickness) {
                column = width-1-thickness;
                continue;
            }
            if (x+column < 0 || x+column >= image->width) continue;
            if (edge < radius && side < radius) {
                const int outer = radius*8, inner = (radius-thickness)*8;
                for (sy = 0; sy < 4; ++sy) for (sx = 0; sx < 4; ++sx) {
                    const int dx = outer-(side*8+1+2*sx), dy = outer-(edge*8+1+2*sy);
                    const int d = dx*dx+dy*dy;
                    inside += d <= outer*outer && (inner <= 0 || d > inner*inner);
                }
            } else if (edge < thickness || side < thickness) inside = 16;
            if (!inside) continue;
            p = image->pixels+((size_t)(y+row)*image->width+x+column)*4;
            for (c = 0; c < 4; ++c) p[c] = (p[c]*(16-inside)+color[c]*inside+8)/16;
        }
    }
}

void dock_blend_masked(DockImage *dst, const DockImage *src, int x, int y, unsigned char *coverage)
{
    DockRect full = {0,0,dst ? dst->width : 0,dst ? dst->height : 0};
    blend_mask(dst, src, x, y, coverage, 0, &full);
}

unsigned long dock_overlay_onto_capture(DockImage *capture, int capture_left, int capture_top,
    const DockImage *canvas, const unsigned char *coverage, int visible,
    int canvas_left, int canvas_top)
{
    unsigned long replaced = 0;
    int x0, y0, x1, y1, y;
    if (!capture || !capture->pixels || !canvas || !canvas->pixels) return 0;
    if (visible > canvas->width) visible = canvas->width;
    /* The overlap in screen coordinates. */
    x0 = capture_left > canvas_left ? capture_left : canvas_left;
    y0 = capture_top > canvas_top ? capture_top : canvas_top;
    x1 = capture_left+capture->width < canvas_left+visible ? capture_left+capture->width : canvas_left+visible;
    y1 = capture_top+capture->height < canvas_top+canvas->height ? capture_top+capture->height :
        canvas_top+canvas->height;
    if (x1 <= x0 || y1 <= y0) return 0;
    for (y = y0; y < y1; ++y) {
        uint32_t *out = (uint32_t *)capture->pixels+(size_t)(y-capture_top)*capture->width+(x0-capture_left);
        size_t at = (size_t)(y-canvas_top)*canvas->width+(x0-canvas_left);
        const uint32_t *in = (const uint32_t *)canvas->pixels+at;
        const unsigned char *covered = coverage ? coverage+at : NULL;
        int x;
        for (x = 0; x < x1-x0; ++x) if (!covered || covered[x]) { out[x] = in[x]; ++replaced; }
    }
    return replaced;
}

/* Area coverage of a circular corner cell. Supersampling is confined to the
   boundary and cached by DockRenderer. All coordinates use integer sixteenths. */
static unsigned char corner_coverage(int x, int y, int radius, int inset)
{
    int r = radius - inset, dx = radius - x, dy = radius - y;
    int near = (dx - 1) * (dx - 1) + (dy - 1) * (dy - 1);
    int far = dx * dx + dy * dy;
    int sx, sy, covered = 0, rr = r * 16;
    if (r <= 0 || near >= r * r) return 0;
    if (far <= r * r) return 255;
    for (sy = 0; sy < 8; ++sy) for (sx = 0; sx < 8; ++sx) {
        int px = dx * 16 - (sx * 2 + 1);
        int py = dy * 16 - (sy * 2 + 1);
        if (px * px + py * py <= rr * rr) ++covered;
    }
    return (unsigned char)((covered * 255 + 32) / 64);
}

static void panel_shape_prepare(DockPanelShape *shape, int radius)
{
    int x, y;
    if (!shape || shape->radius == radius) return;
    for (y = 0; y < radius; ++y) for (x = 0; x < radius; ++x) {
        int index = y * DOCK_PANEL_MAX_RADIUS + x;
        shape->outer[index] = corner_coverage(x, y, radius, 0);
        shape->inner[index] = corner_coverage(x, y, radius, 1);
    }
    shape->radius = radius;
}

static void panel_corner(const DockPanelShape *shape, int x, int y, int radius,
                         unsigned int *outer, unsigned int *inner)
{
    if (shape) {
        int index = y * DOCK_PANEL_MAX_RADIUS + x;
        *outer = shape->outer[index]; *inner = shape->inner[index];
    } else {
        *outer = corner_coverage(x, y, radius, 0);
        *inner = corner_coverage(x, y, radius, 1);
    }
}

static void panel_edge(unsigned char *pixel, const unsigned char *background,
                       unsigned int coverage, unsigned int inside, unsigned int strength)
{
    static const unsigned char rim[3] = {238, 242, 248};
    unsigned int alpha = ((coverage-inside)*strength+127)/255;
    int c;
    if (coverage < 255) for (c = 0; c < 3; ++c)
        pixel[c] = (unsigned char)((pixel[c] * coverage + background[c] * (255 - coverage) + 127) / 255);
    if (alpha) for (c = 0; c < 3; ++c)
        pixel[c] = (unsigned char)((rim[c] * alpha + pixel[c] * (255 - alpha) + 127) / 255);
}

/* Pixels [first, first+count) of the canvas from the backdrop, or the flat fill. */
static void background_span(unsigned char *pixels, const unsigned char *backdrop,
                            const unsigned char *flat, size_t first, size_t count)
{
    if (!count) return;
    if (backdrop) memcpy(pixels+first*4, backdrop+first*4, count*4);
    else {
        size_t i, done;
        memcpy(pixels+first*4, flat, 4);
        /* Doubling copies: a few memcpy calls instead of one per pixel. */
        for (done = 1; done < count; done += i) {
            i = done < count-done ? done : count-done;
            memcpy(pixels+(first+done)*4, pixels+first*4, i*4);
        }
    }
}

static const unsigned char dock_panel_background[4] = {20, 24, 32, 255};

int dock_render_panel(const DockSettings *s, int edge, const DockPlacement *p, int count,
                      int width, int height, const DockRect *include, DockRect *out, int *out_radius)
{
    DockRect rect;
    int radius;
    if (!dock_edge_panel_reach(s, (DockEdge)edge, p, count, width, height, include, &rect)) return 0;
    if (rect.right <= rect.left || rect.bottom <= rect.top) rect = (DockRect){0,0,0,0};
    radius = (edge == DOCK_EDGE_BOTTOM ? rect.bottom-rect.top : rect.right-rect.left)/4;
    if (radius > (rect.right - rect.left) / 2) radius = (rect.right - rect.left) / 2;
    if (radius > (rect.bottom-rect.top)/2) radius = (rect.bottom-rect.top)/2;
    if (radius > DOCK_PANEL_MAX_RADIUS) radius = DOCK_PANEL_MAX_RADIUS;
    if (radius < 0) radius = 0;
    *out = rect; *out_radius = radius;
    return 1;
}

/* Background (backdrop or flat fill) and zero coverage for columns [a,b) of row y. */
static void background_row(unsigned char *pixels, unsigned char *coverage, const unsigned char *backdrop,
                           const unsigned char *flat, int width, int y, int a, int b)
{
    size_t start = (size_t)y*width+a;
    if (a >= b) return;
    background_span(pixels, backdrop, flat, start, (size_t)(b-a));
    if (coverage) memset(coverage+start, 0, (size_t)(b-a));
}

/* Rows [top,bottom) outside the plate: one span when the clip spans the width. */
static void background_rows(unsigned char *pixels, unsigned char *coverage, const unsigned char *backdrop,
                            const unsigned char *flat, int width, int top, int bottom, int left, int right)
{
    int y;
    if (top >= bottom) return;
    if (!left && right == width) {
        size_t start = (size_t)width*top, n = (size_t)width*(bottom-top);
        background_span(pixels, backdrop, flat, start, n);
        if (coverage) memset(coverage+start, 0, n);
    } else for (y = top; y < bottom; ++y)
        background_row(pixels, coverage, backdrop, flat, width, y, left, right);
}

void dock_render_oriented_clip(DockImage *canvas, const DockImage *backdrop,
                 const DockCache *const *icons, const DockPlacement *p, int count,
                 const DockSettings *s, DockMixHalf mix_half, DockPanelShape *shape,
                 unsigned char *coverage, int pressed_item, int edge, const DockRect *panel_include,
                 DockGlass *glass, const DockOverlay *overlays, int overlay_count,
                 const DockRect *clip)
{
    enum { RIM_STRENGTH = 52 };
    static const unsigned char flat_background[4] = {32, 36, 42, 255};
    int x, y, shelf_top, shelf_bottom, left, right, radius, i;
    int captured, width, height, first, last;
    DockRect rect, c;
    unsigned char *pixels;
    const unsigned char *back;
    if (!canvas || !canvas->pixels || canvas->width < 1 || canvas->height < 1 ||
        !dock_settings_valid(s) || count < 0 || count > DOCK_MAX_ITEMS ||
        (count && (!icons || !p)) || !clip) return;
    if (overlay_count < 0 || !overlays) overlay_count = 0;
    width = canvas->width; height = canvas->height; pixels = canvas->pixels;
    /* Every canvas and coverage write below stays inside c. */
    c.left = clip->left > 0 ? clip->left : 0; c.top = clip->top > 0 ? clip->top : 0;
    c.right = clip->right < width ? clip->right : width;
    c.bottom = clip->bottom < height ? clip->bottom : height;
    if (c.left >= c.right || c.top >= c.bottom) return;
    if (!dock_render_panel(s, edge, p, count, width, height, panel_include, &rect, &radius)) return;
    captured = backdrop && backdrop->pixels && backdrop->width == width && backdrop->height == height;
    if (!captured || !glass || !glass->image.pixels || !glass->ready ||
        glass->image.width != width || glass->image.height != height) glass = NULL;
    back = captured ? backdrop->pixels : NULL;
    left = rect.left; right = rect.right;
    shelf_top = rect.top; shelf_bottom = rect.bottom;
    /* The plate rows draw their own background around the plate; every
       other row gets the backdrop (or flat fill) and no coverage here. */
    background_rows(pixels, coverage, back, flat_background, width,
                    c.top, shelf_top < c.bottom ? shelf_top : c.bottom, c.left, c.right);
    background_rows(pixels, coverage, back, flat_background, width,
                    shelf_bottom > c.top ? shelf_bottom : c.top, c.bottom, c.left, c.right);
    panel_shape_prepare(shape, radius);
    if (!mix_half) mix_half = dock_mix_half_c;
    first = shelf_top > c.top ? shelf_top : c.top;
    last = shelf_bottom < c.bottom ? shelf_bottom : c.bottom;
    if (right > left && shelf_bottom > shelf_top) for (y = first; y < last; ++y) {
        int cy = y - shelf_top, row_inset = 0, px, center_left, center_right, a, b;
        unsigned int outer = 255, inner = 255;
        unsigned char *row = pixels + (size_t)y * width * 4;
        size_t start = (size_t)y*width;
        if (shelf_bottom - 1 - y < cy) cy = shelf_bottom - 1 - y;
        if (cy < radius) {
            while (row_inset < radius) {
                panel_corner(shape,row_inset,cy,radius,&outer,&inner);
                if (outer) break;
                ++row_inset;
            }
        }
        /* Outside the plate interior: background, no coverage. */
        background_row(pixels, coverage, back, flat_background, width, y,
                       c.left, left+row_inset < c.right ? left+row_inset : c.right);
        background_row(pixels, coverage, back, flat_background, width, y,
                       right-row_inset > c.left ? right-row_inset : c.left, c.right);
        a = left+row_inset > c.left ? left+row_inset : c.left;
        b = right-row_inset < c.right ? right-row_inset : c.right;
        if (coverage && a < b) memset(coverage+start+a, 255, (size_t)(b-a));
        if (glass) {
            /* The same bytes as the fill and mix below, mixed once per backdrop row. */
            unsigned char *g = glass->image.pixels+start*4;
            if (!glass->ready[y]) {
                for (x = 0; x < width; ++x) memcpy(g+x*4,dock_panel_background,4);
                mix_half(g,backdrop->pixels+start*4,(unsigned long)width);
                glass->ready[y] = 1;
            }
            if (a < b) memcpy(row+a*4, g+a*4, (size_t)(b-a)*4);
        } else if (a < b) {
            for (x = a; x < b; ++x) memcpy(row+x*4,dock_panel_background,4);
            if (captured) mix_half(row+a*4, backdrop->pixels+(start+a)*4, (unsigned long)(b-a));
        }
        center_left = left + (cy < radius ? radius : 1);
        center_right = right - (cy < radius ? radius : 1);
        for (px = left + row_inset; px < center_left; ++px) {
            int mirror = right - 1 - (px - left);
            int draw_left = px >= c.left && px < c.right;
            int draw_right = mirror != px && mirror >= c.left && mirror < c.right;
            if (!draw_left && !draw_right) continue;
            if (cy < radius) panel_corner(shape,px-left,cy,radius,&outer,&inner);
            else { outer = 255; inner = 0; }
            if (outer == 255 && inner == 255) continue;
            if (draw_left) panel_edge(row+px*4, captured ? back+(start+px)*4 : flat_background,
                outer,inner,RIM_STRENGTH);
            if (draw_right) panel_edge(row+mirror*4, captured ? back+(start+mirror)*4 : flat_background,
                outer,inner,RIM_STRENGTH);
        }
        if (!cy) {
            a = center_left > c.left ? center_left : c.left;
            b = center_right < c.right ? center_right : c.right;
            for (px = a; px < b; ++px) {
                unsigned char *edge_pixel = row+px*4;
                panel_edge(edge_pixel,edge_pixel,255,0,RIM_STRENGTH);
            }
        }
    }
    for (i = 0; i < count; ++i) {
        const DockImage *image = level_image(icons[i], p[i].level);
        if (!image) continue;
        if (icons[i]->runs[p[i].level])
            blend_runs(canvas, image, icons[i]->runs[p[i].level], p[i].x, p[i].y,
                       coverage, pressed_item == i+1, &c);
        else blend_mask(canvas, image, p[i].x, p[i].y, coverage, pressed_item == i+1, &c);
    }
    for (i = 0; i < overlay_count; ++i)
        if (overlays[i].image)
            blend_mask(canvas, overlays[i].image, overlays[i].x, overlays[i].y, coverage, 0, &c);
}

void dock_render_oriented_mask(DockImage *canvas, const DockImage *backdrop,
                 const DockCache *const *icons, const DockPlacement *p, int count,
                 const DockSettings *s, DockMixHalf mix_half, DockPanelShape *shape,
                 unsigned char *coverage, int pressed_item, int edge, const DockRect *panel_include,
                 DockGlass *glass)
{
    DockRect full;
    if (!canvas) return;
    full = (DockRect){0, 0, canvas->width, canvas->height};
    dock_render_oriented_clip(canvas, backdrop, icons, p, count, s, mix_half, shape, coverage,
                              pressed_item, edge, panel_include, glass, NULL, 0, &full);
}
