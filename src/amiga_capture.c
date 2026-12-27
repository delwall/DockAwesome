#include <exec/memory.h>
#include <intuition/intuition.h>
#include <intuition/intuitionbase.h>
#include <intuition/screens.h>
#include <graphics/displayinfo.h>
#include <graphics/layers.h>
#include <utility/date.h>
#include <dos/dos.h>
#include <cybergraphx/cybergraphics.h>
/* A base of its own: the global one is the picture worker's. */
#define CYBERGFX_BASE_NAME capture_cyber
#include <proto/cybergraphics.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <proto/graphics.h>
#include <proto/intuition.h>
#include <proto/layers.h>
#include <proto/utility.h>
#include <stdio.h>
#include <string.h>
#include "amiga_capture.h"
#include "dock_capture.h"

static struct Library *capture_cyber;

enum { KEY_ESC = 0x45, KEY_SPACE = 0x40, MAX_WINDOWS = 64, POINTER_ROWS = 16 };

typedef struct {
    struct Window *window;
    struct BitMap *plain, *shaded, *tinted;
    int width, height;
    DockRect frames[MAX_WINDOWS];
    int frame_count;
    UWORD *pointer; /* chip: the crosshair, then the camera */
    /* What is drawn now. */
    DockRect selection, label;
    int windows; /* window mode */
} Capture;

/* The rectangles of the windows, front first. */
static void collect_windows(Capture *c, struct Screen *screen, const struct Window *skip, const DockRect *panel)
{
    struct Window *seen[MAX_WINDOWS];
    struct Layer *layer;
    const DockRect whole = {0,0,screen->Width,screen->Height};
    int count = 0, i;
    if (panel && dock_rect_intersect(&c->frames[c->frame_count],panel,&whole)) ++c->frame_count;
    LockLayerInfo(&screen->LayerInfo);
    for (layer = screen->LayerInfo.top_layer; layer && c->frame_count < MAX_WINDOWS; layer = layer->back) {
        const struct Window *w = layer->Window;
        DockRect r;
        if (!w || w == skip) continue;
        for (i = 0; i < count && seen[i] != w; ++i) ;
        if (i < count) continue;
        seen[count++] = (struct Window *)w;
        r = (DockRect){w->LeftEdge,w->TopEdge,w->LeftEdge+w->Width,w->TopEdge+w->Height};
        if (dock_rect_intersect(&c->frames[c->frame_count],&r,&whole)) ++c->frame_count;
    }
    UnlockLayerInfo(&screen->LayerInfo);
}

static void add_dock(unsigned char *rgb, int width, int height, const AmigaCaptureDock *dock)
{
    int x, y;
    if (!dock || !dock->pixels) return;
    for (y = 0; y < dock->height; ++y) {
        const unsigned char *in = dock->pixels+(size_t)y*dock->stride;
        int sy = dock->top+y;
        if (sy < 0 || sy >= height) continue;
        for (x = 0; x < dock->width; ++x) {
            unsigned int v = (in[x*2]<<8)|in[x*2+1];
            int sx = dock->left+x;
            unsigned char *out;
            if (v == 0xf81f || sx < 0 || sx >= width) continue;
            out = rgb+((size_t)sy*width+sx)*3;
            out[0] = (unsigned char)(((v>>8)&0xf8)|(v>>13));
            out[1] = (unsigned char)(((v>>3)&0xfc)|((v>>9)&3));
            out[2] = (unsigned char)(((v<<3)&0xf8)|((v>>2)&7));
        }
    }
}

/* A copy of the screen with every pixel mixed towards a colour, in eighths. */
static struct BitMap *mixed_bitmap(struct Screen *screen, const unsigned char *rgb, unsigned char *work,
    int weight, int red, int green, int blue)
{
    struct BitMap *bitmap;
    struct RastPort port;
    const int width = screen->Width, height = screen->Height;
    size_t i, bytes = (size_t)width*height*3;
    bitmap = AllocBitMap(width,height,GetBitMapAttr(screen->RastPort.BitMap,BMA_DEPTH),BMF_MINPLANES,
        screen->RastPort.BitMap);
    if (!bitmap) return NULL;
    if (weight) {
        unsigned char table[3][256];
        int v;
        for (v = 0; v < 256; ++v) {
            table[0][v] = (unsigned char)((v*(8-weight)+red*weight)/8);
            table[1][v] = (unsigned char)((v*(8-weight)+green*weight)/8);
            table[2][v] = (unsigned char)((v*(8-weight)+blue*weight)/8);
        }
        for (i = 0; i < bytes; i += 3) {
            work[i] = table[0][rgb[i]];
            work[i+1] = table[1][rgb[i+1]];
            work[i+2] = table[2][rgb[i+2]];
        }
        rgb = work;
    }
    InitRastPort(&port);
    port.BitMap = bitmap;
    WritePixelArray((APTR)rgb,0,0,width*3,&port,0,0,width,height,RECTFMT_RGB);
    return bitmap;
}

static void blit(Capture *c, struct BitMap *from, const DockRect *r)
{
    BltBitMapRastPort(from,r->left,r->top,c->window->RPort,r->left,r->top,
        r->right-r->left,r->bottom-r->top,0xc0);
}

/* Paint r as it should look with selection: once per pixel, so no flicker. */
static void repaint(Capture *c, const DockRect *r, const DockRect *selection)
{
    const DockRect screen = {0,0,c->width,c->height};
    DockRect clipped, part, outside[4];
    int i, count;
    if (!dock_rect_intersect(&clipped,r,&screen)) return;
    if (dock_rect_intersect(&part,&clipped,selection)) blit(c,c->windows ? c->tinted : c->shaded,&part);
    count = dock_rect_subtract(&clipped,selection,outside);
    for (i = 0; i < count; ++i) blit(c,c->plain,&outside[i]);
}

static void edges(const DockRect *r, DockRect out[4])
{
    out[0] = (DockRect){r->left,r->top,r->right,r->top+1};
    out[1] = (DockRect){r->left,r->bottom-1,r->right,r->bottom};
    out[2] = (DockRect){r->left,r->top,r->left+1,r->bottom};
    out[3] = (DockRect){r->right-1,r->top,r->right,r->bottom};
}

/* The size beside the pointer, as macOS shows it. Its own digits: the
   system's Text never returned here (ApolloOS R9.5). */
static void draw_label(Capture *c, int x, int y)
{
    /* 5 x 7, one byte per row, bit 4 leftmost. */
    static const unsigned char digits[10][7] = {
        {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14}, {14,17,1,2,4,8,31}, {31,2,4,2,1,17,14},
        {2,6,10,18,31,2,2}, {31,16,30,1,1,17,14}, {6,8,16,30,17,17,14}, {31,1,2,4,8,8,8},
        {14,17,17,14,17,17,14}, {14,17,17,15,1,2,12}};
    enum { SCALE = 2, PAD = 4, ADVANCE = 6*SCALE, LINE = 9*SCALE,
        MAX_WIDTH = 5*ADVANCE+2*PAD, HEIGHT = 2*LINE-2*SCALE+2*PAD };
    static unsigned char pixels[MAX_WIDTH*HEIGHT*3];
    char text[2][8];
    int i, n, row, column, width, length = 0, left, top;
    sprintf(text[0],"%d",c->selection.right-c->selection.left);
    sprintf(text[1],"%d",c->selection.bottom-c->selection.top);
    for (i = 0; i < 2; ++i) if ((int)strlen(text[i]) > length) length = strlen(text[i]);
    width = length*ADVANCE+2*PAD-SCALE;
    left = x+14; top = y+14;
    if (left+width > c->width) left = x-14-width;
    if (top+HEIGHT > c->height) top = y-14-HEIGHT;
    if (left < 0 || top < 0) return;
    c->label = (DockRect){left,top,left+width,top+HEIGHT};
    memset(pixels,40,sizeof(pixels));
    for (i = 0; i < 2; ++i) for (n = 0; text[i][n]; ++n)
        for (row = 0; row < 7*SCALE; ++row) for (column = 0; column < 5*SCALE; ++column)
            if (digits[text[i][n]-'0'][row/SCALE]&(16>>(column/SCALE)))
                memset(pixels+((PAD+i*LINE+row)*width+PAD+n*ADVANCE+column)*3,255,3);
    WritePixelArray(pixels,0,0,width*3,c->window->RPort,left,top,width,HEIGHT,RECTFMT_RGB);
}

/* Move what is drawn to selection (empty: none). */
static void show(Capture *c, const DockRect *selection, int x, int y, int label)
{
    static const DockRect none = {0,0,0,0};
    DockRect old = c->selection, parts[4], lines[4];
    int i, count;
    if (!selection) selection = &none;
    repaint(c,&c->label,selection);
    c->label = none;
    count = dock_rect_subtract(&old,selection,parts);
    for (i = 0; i < count; ++i) repaint(c,&parts[i],selection);
    count = dock_rect_subtract(selection,&old,parts);
    for (i = 0; i < count; ++i) repaint(c,&parts[i],selection);
    if (old.right > old.left) {
        edges(&old,lines);
        for (i = 0; i < 4; ++i) repaint(c,&lines[i],selection);
    }
    c->selection = *selection;
    if (c->windows || selection->right <= selection->left) return;
    edges(selection,lines);
    for (i = 0; i < 4; ++i)
        FillPixelArray(c->window->RPort,lines[i].left,lines[i].top,
            lines[i].right-lines[i].left,lines[i].bottom-lines[i].top,0x00ffffff);
    if (label) draw_label(c,x,y);
}

static void pick_window(Capture *c, int x, int y)
{
    int i;
    for (i = 0; i < c->frame_count; ++i) {
        const DockRect *r = &c->frames[i];
        if (x >= r->left && x < r->right && y >= r->top && y < r->bottom) break;
    }
    if (i == c->frame_count) show(c,NULL,x,y,0);
    else if (memcmp(&c->selection,&c->frames[i],sizeof(c->selection))) show(c,&c->frames[i],x,y,0);
}

static void set_pointer(Capture *c)
{
    UWORD *image = c->pointer+(c->windows ? (POINTER_ROWS+2)*2 : 0);
    SetPointer(c->window,image,POINTER_ROWS,16,-7,-7);
}

static void build_pointers(UWORD *data)
{
    static const UWORD cross[POINTER_ROWS] = {0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0xfc7e,
        0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0000};
    static const UWORD camera[POINTER_ROWS] = {0x0000,0x0000,0x0000,0x07c0,0x0fe0,0x7ffc,0x783c,0x739c,
        0x66cc,0x66cc,0x739c,0x783c,0x7ffc,0x0000,0x0000,0x0000};
    int i;
    for (i = 0; i < POINTER_ROWS; ++i) {
        data[2+i*2] = data[3+i*2] = cross[i];
        data[(POINTER_ROWS+2)*2+2+i*2] = data[(POINTER_ROWS+2)*2+3+i*2] = camera[i];
    }
}

/* 1 with *result set when something was chosen, 0 when cancelled. */
static int choose(Capture *c, DockRect *result)
{
    const DockRect screen = {0,0,c->width,c->height};
    int x = c->window->MouseX, y = c->window->MouseY, anchor_x = 0, anchor_y = 0, dragging = 0;
    for (;;) {
        struct IntuiMessage *msg;
        int moved = 0;
        WaitPort(c->window->UserPort);
        while ((msg = (struct IntuiMessage *)GetMsg(c->window->UserPort))) {
            ULONG cls = msg->Class;
            UWORD code = msg->Code;
            x = msg->MouseX; y = msg->MouseY;
            ReplyMsg((struct Message *)msg);
            if (cls == IDCMP_MOUSEMOVE) moved = 1;
            else if (cls == IDCMP_RAWKEY) {
                if (code == KEY_ESC) return 0;
                if (code == KEY_SPACE && !dragging) {
                    show(c,NULL,x,y,0);
                    c->windows = !c->windows;
                    set_pointer(c);
                    moved = 1;
                }
            } else if (cls == IDCMP_MOUSEBUTTONS) {
                if (code == MENUDOWN) return 0;
                if (code == SELECTDOWN && c->windows) {
                    pick_window(c,x,y);
                    *result = c->selection;
                    if (result->right > result->left) return 1;
                } else if (code == SELECTDOWN) {
                    anchor_x = x; anchor_y = y; dragging = 1;
                } else if (code == SELECTUP && dragging) {
                    return dock_capture_rect(result,anchor_x,anchor_y,x,y,screen.right,screen.bottom);
                }
            }
        }
        if (!moved) continue;
        if (c->windows) pick_window(c,x,y);
        else if (dragging) {
            DockRect r;
            show(c,dock_capture_rect(&r,anchor_x,anchor_y,x,y,c->width,c->height) ? &r : NULL,x,y,1);
        }
    }
}

/* drawer/Shot 2026-12-27 16.30.05.png: 30 characters at most, for FFS. */
static int shot_path(const char *drawer, char *path, size_t capacity)
{
    struct DateStamp now;
    struct ClockData date;
    char name[40];
    BPTR lock = Lock((STRPTR)drawer,ACCESS_READ);
    int number;
    if (!lock) lock = CreateDir((STRPTR)drawer);
    if (!lock) return 0;
    UnLock(lock);
    DateStamp(&now);
    Amiga2Date((ULONG)now.ds_Days*86400UL+(ULONG)now.ds_Minute*60UL+(ULONG)now.ds_Tick/TICKS_PER_SECOND,&date);
    for (number = 1; number < 10; ++number) {
        char again[3] = "";
        if (number > 1) sprintf(again," %d",number);
        sprintf(name,"Shot %04d-%02d-%02d %02d.%02d.%02d%s.png",date.year,date.month,date.mday,
            date.hour,date.min,date.sec,again);
        if (strlen(drawer)+1 >= capacity) return 0;
        strcpy(path,drawer);
        if (!AddPart((STRPTR)path,(STRPTR)name,capacity)) return 0;
        lock = Lock((STRPTR)path,ACCESS_READ);
        if (!lock) return 1;
        UnLock(lock);
    }
    return 0;
}

/* The frozen copy gets a screen of its own, in the same mode: a window
   over Workbench made every window and icon under it draw again when it
   closed. Built behind, so it can be shown complete. */
static struct Screen *open_screen(struct Screen *like)
{
    return OpenScreenTags(NULL, SA_LikeWorkbench,TRUE,
        SA_DisplayID,GetVPModeID(&like->ViewPort), SA_Width,like->Width, SA_Height,like->Height,
        SA_Depth,GetBitMapAttr(like->RastPort.BitMap,BMA_DEPTH),
        SA_Quiet,TRUE, SA_ShowTitle,FALSE, SA_Behind,TRUE, SA_Type,CUSTOMSCREEN, TAG_DONE);
}

/* The window that had the keyboard, if it is still open. */
static void activate_again(struct Screen *screen, struct Window *active)
{
    struct Window *w;
    ULONG lock = LockIBase(0);
    for (w = screen->FirstWindow; w && w != active; w = w->NextWindow) ;
    UnlockIBase(lock);
    if (w) ActivateWindow(w);
}

/* A screen switch reaches the display later than the call: wait it out, at
   most a second, then a few fields more. */
static void settle(const struct Screen *own, int front)
{
    int fields;
    for (fields = 0; fields < 50 && (IntuitionBase->FirstScreen == own) != front; ++fields) WaitTOF();
    for (fields = 0; fields < 3; ++fields) WaitTOF();
}

static int save(const char *drawer, const unsigned char *rgb, int width, const DockRect *r)
{
    char path[600];
    FILE *file;
    int ok;
    if (!shot_path(drawer,path,sizeof(path))) return 0;
    file = fopen(path,"wb");
    if (!file) return 0;
    ok = dock_png_write(file,rgb+((size_t)r->top*width+r->left)*3,r->right-r->left,r->bottom-r->top,width*3);
    if (fclose(file)) ok = 0;
    if (!ok) DeleteFile((STRPTR)path);
    return ok;
}

int amiga_capture_run(struct Screen *screen, const AmigaCaptureDock *dock,
    const struct Window *skip, const char *drawer, const char **error)
{
    static Capture c;
    unsigned char *rgb = NULL, *work = NULL;
    struct Screen *own = NULL;
    struct Window *active = IntuitionBase->ActiveWindow;
    DockRect result;
    size_t bytes;
    int status = -1, chosen = 0;
    memset(&c,0,sizeof(c));
    c.width = screen->Width; c.height = screen->Height;
    bytes = (size_t)c.width*c.height*3;
    *error = "Screen capture needs a 15-bit or deeper screen.";
    if (GetBitMapAttr(screen->RastPort.BitMap,BMA_DEPTH) < 15) return -1;
    *error = "Screen capture needs cybergraphics.library.";
    capture_cyber = OpenLibrary((STRPTR)"cybergraphics.library",40);
    if (!capture_cyber) return -1;
    *error = "Not enough memory for a screen capture.";
    rgb = AllocVec(bytes,MEMF_ANY);
    work = AllocVec(bytes,MEMF_ANY);
    c.pointer = AllocVec((POINTER_ROWS+2)*2*2*sizeof(UWORD),MEMF_CHIP|MEMF_CLEAR);
    if (!rgb || !work || !c.pointer) goto done;
    build_pointers(c.pointer);
    collect_windows(&c,screen,skip,dock ? &dock->panel : NULL);
    ReadPixelArray(rgb,0,0,c.width*3,&screen->RastPort,0,0,c.width,c.height,RECTFMT_RGB);
    add_dock(rgb,c.width,c.height,dock);
    c.plain = mixed_bitmap(screen,rgb,work,0,0,0,0);
    c.shaded = mixed_bitmap(screen,rgb,work,1,255,255,255);
    c.tinted = mixed_bitmap(screen,rgb,work,3,40,130,255);
    if (!c.plain || !c.shaded || !c.tinted) goto done;
    *error = "Cannot open the screen capture screen.";
    own = open_screen(screen);
    if (!own) goto done;
    c.window = OpenWindowTags(NULL, WA_CustomScreen,(ULONG)own, WA_Left,0, WA_Top,0,
        WA_Width,c.width, WA_Height,c.height, WA_Borderless,TRUE, WA_Backdrop,TRUE, WA_RMBTrap,TRUE,
        WA_ReportMouse,TRUE, WA_SimpleRefresh,TRUE, WA_NoCareRefresh,TRUE,
        WA_BackFill,(ULONG)LAYERS_NOBACKFILL,
        WA_IDCMP,IDCMP_MOUSEMOVE|IDCMP_MOUSEBUTTONS|IDCMP_RAWKEY, TAG_DONE);
    if (!c.window) goto done;
    BltBitMapRastPort(c.plain,0,0,c.window->RPort,0,0,c.width,c.height,0xc0);
    set_pointer(&c);
    WaitBlit();
    ScreenToFront(own);
    ActivateWindow(c.window);
    /* The dock stays until its copy is on the display. */
    settle(own,1);
    if (dock && dock->pixels && dock->hide) dock->hide(dock->context);
    chosen = choose(&c,&result);
    ClearPointer(c.window);
    /* The dock is back over its own copy before the copy goes, and once
       more after, should the switch have turned it off. */
    BltBitMapRastPort(c.plain,0,0,c.window->RPort,0,0,c.width,c.height,0xc0);
    WaitBlit();
    if (dock && dock->pixels && dock->show) dock->show(dock->context);
    WaitTOF();
    ScreenToBack(own);
    settle(own,0);
    if (dock && dock->pixels && dock->show) dock->show(dock->context);
    CloseWindow(c.window);
    CloseScreen(own);
    own = NULL;
    activate_again(screen,active);
    status = 0;
    if (chosen) {
        *error = "Cannot save the screen capture. Check the Screenshots drawer.";
        status = save(drawer,rgb,c.width,&result) ? 1 : -1;
    }
done:
    if (own) CloseScreen(own);
    WaitBlit();
    if (c.plain) FreeBitMap(c.plain);
    if (c.shaded) FreeBitMap(c.shaded);
    if (c.tinted) FreeBitMap(c.tinted);
    FreeVec(c.pointer);
    FreeVec(work);
    FreeVec(rgb);
    CloseLibrary(capture_cyber);
    return status;
}
