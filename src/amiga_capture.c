#include <exec/memory.h>
#include <intuition/intuition.h>
#include <intuition/intuitionbase.h>
#include <intuition/screens.h>
#include <graphics/displayinfo.h>
#include <graphics/layers.h>
#include <utility/date.h>
#include <dos/dos.h>
#include <dos/dostags.h>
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
#include "amiga_picture.h"

static struct Library *capture_cyber;

enum { KEY_ESC = 0x45, KEY_SPACE = 0x40, MAX_WINDOWS = 64, POINTER_ROWS = 16,
    POINTER_HOT = 7, BLANK_WORDS = 6 };

typedef struct {
    struct Window *window;
    struct BitMap *plain, *shaded, *tinted;
    int width, height;
    DockRect frames[MAX_WINDOWS];
    int frame_count;
    UWORD *pointer; /* chip: an empty sprite, the mouse pointer while we draw our own */
    int cursor_x, cursor_y, cursor_on;
    /* What is drawn now. */
    DockRect selection;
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
    for (layer = screen->LayerInfo.top_layer; layer && c->frame_count < MAX_WINDOWS && count < MAX_WINDOWS;
        layer = layer->back) {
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

static struct BitMap *screen_bitmap(struct Screen *screen, const unsigned char *rgb)
{
    struct BitMap *bitmap;
    struct RastPort port;
    const int width = screen->Width, height = screen->Height;
    bitmap = AllocBitMap(width,height,GetBitMapAttr(screen->RastPort.BitMap,BMA_DEPTH),BMF_MINPLANES,
        screen->RastPort.BitMap);
    if (!bitmap) return NULL;
    InitRastPort(&port);
    port.BitMap = bitmap;
    WritePixelArray((APTR)rgb,0,0,width*3,&port,0,0,width,height,RECTFMT_RGB);
    return bitmap;
}

/* Each byte of rgb mixed towards a colour, into out, four at a time: with
   blue unset, 7/8 of the pixel and 1/8 white (the selection); set, 5/8 of
   it and 3/8 of macOS's blue (the window). The bytes repeat every twelve. */
static void mix(const unsigned char *rgb, unsigned char *out, size_t bytes, int blue)
{
    static const unsigned char added[2][3] = {{31,31,31},{15,49,95}};
    const ULONG *in = (const ULONG *)rgb;
    ULONG *to = (ULONG *)out, add[3];
    unsigned char pattern[12];
    size_t i, groups = bytes/12;
    for (i = 0; i < 12; ++i) pattern[i] = added[blue][i%3];
    memcpy(add,pattern,sizeof(add));
#define SHADE(n) v = in[n]; to[n] = blue ? ((v>>1)&0x7f7f7f7fUL)+((v>>3)&0x1f1f1f1fUL)+add[n] : \
    v-((v>>3)&0x1f1f1f1fUL)+add[n]
    for (i = 0; i < groups; ++i, in += 3, to += 3) {
        ULONG v;
        SHADE(0); SHADE(1); SHADE(2);
    }
#undef SHADE
    for (i = groups*12; i < bytes; ++i) {
        unsigned int v = rgb[i];
        out[i] = (unsigned char)((blue ? (v>>1)+(v>>3) : v-(v>>3))+added[blue][i%3]);
    }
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

/* Move what is drawn to selection (empty: none). */
static void show(Capture *c, const DockRect *selection)
{
    static const DockRect none = {0,0,0,0};
    DockRect old = c->selection, parts[4], lines[4];
    int i, count;
    if (!selection) selection = &none;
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
}

static void pick_window(Capture *c, int x, int y)
{
    int i;
    for (i = 0; i < c->frame_count; ++i) {
        const DockRect *r = &c->frames[i];
        if (x >= r->left && x < r->right && y >= r->top && y < r->bottom) break;
    }
    if (i == c->frame_count) show(c,NULL);
    else if (memcmp(&c->selection,&c->frames[i],sizeof(c->selection))) show(c,&c->frames[i]);
}

/* The crosshair and the camera are drawn here, not made sprites: a sprite
   cannot start left of the screen. Drawn twice, the picture is as before. */
static void flip_cursor(Capture *c)
{
    static const UWORD cross[POINTER_ROWS] = {0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0xfc7e,
        0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0000};
    static const UWORD camera[POINTER_ROWS] = {0x0000,0x0000,0x0000,0x07c0,0x0fe0,0x7ffc,0x783c,0x739c,
        0x66cc,0x66cc,0x739c,0x783c,0x7ffc,0x0000,0x0000,0x0000};
    const UWORD *rows = c->windows ? camera : cross;
    struct RastPort *rp = c->window->RPort;
    int row, column, end;
    for (row = 0; row < POINTER_ROWS; ++row) {
        const int y = c->cursor_y-POINTER_HOT+row;
        if (y < 0 || y >= c->height) continue;
        for (column = 0; column < 16; column = end) {
            int left, right;
            end = column+1;
            if (!(rows[row] & (0x8000 >> column))) continue;
            while (end < 16 && (rows[row] & (0x8000 >> end))) ++end;
            left = c->cursor_x-POINTER_HOT+column;
            right = c->cursor_x-POINTER_HOT+end-1;
            if (left < 0) left = 0;
            if (right >= c->width) right = c->width-1;
            if (left <= right) InvertPixelArray(rp,left,y,right-left+1,1);
        }
    }
}

static void hide_cursor(Capture *c)
{
    if (c->cursor_on) flip_cursor(c);
    c->cursor_on = 0;
}

static void show_cursor(Capture *c, int x, int y)
{
    hide_cursor(c);
    c->cursor_x = x;
    c->cursor_y = y;
    flip_cursor(c);
    c->cursor_on = 1;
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
                    hide_cursor(c);
                    show(c,NULL);
                    c->windows = !c->windows;
                    moved = 1;
                }
            } else if (cls == IDCMP_MOUSEBUTTONS) {
                if (code == MENUDOWN) return 0;
                if (code == SELECTDOWN && c->windows) {
                    hide_cursor(c);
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
        /* Off, the change and on again between two frames, so nothing flickers. */
        WaitTOF();
        hide_cursor(c);
        if (c->windows) pick_window(c,x,y);
        else if (dragging) {
            DockRect r;
            show(c,dock_capture_rect(&r,anchor_x,anchor_y,x,y,c->width,c->height) ? &r : NULL);
        }
        show_cursor(c,x,y);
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

/* The file is written by a process of its own, below everything else:
   compressing a full screen takes a second or two, and neither the dock nor
   the machine waits for it. One at a time. */
static struct {
    struct Message start;
    UBYTE *rgb; /* the whole screen; the process frees it */
    int width;
    DockRect area;
    char path[600];
    volatile int running, failed;
    struct Task *owner;
} saving;

static int to_file(void *context, const unsigned char *data, size_t length)
{
    return Write((BPTR)context,(APTR)data,length) == (LONG)length;
}

static void saver(void)
{
    struct Process *self = (struct Process *)FindTask(NULL);
    const DockRect *r = &saving.area;
    int width, height, ok = 0;
    void *work;
    BPTR file;
    WaitPort(&self->pr_MsgPort);
    GetMsg(&self->pr_MsgPort);
    width = r->right-r->left; height = r->bottom-r->top;
    work = AllocVec(dock_png_work(width,height),MEMF_ANY);
    file = work ? Open((STRPTR)saving.path,MODE_NEWFILE) : 0;
    if (file) {
        ok = dock_png_write(to_file,(void *)file,
            saving.rgb+((size_t)r->top*saving.width+r->left)*3,width,height,saving.width*3,work);
        if (!Close(file)) ok = 0;
        if (!ok) DeleteFile((STRPTR)saving.path);
    }
    FreeVec(work);
    FreeVec(saving.rgb);
    /* No requester here: the dock would wait for its answer in
       amiga_capture_finish with its input stopped. */
    saving.failed = !ok;
    Forbid(); /* gone before the dock can unload this code */
    if (!ok) Signal(saving.owner,AMIGA_PICTURE_SIGNAL);
    saving.running = 0;
}

const char *amiga_capture_failed(void)
{
    if (saving.running || !saving.failed) return NULL;
    saving.failed = 0;
    return saving.path;
}

void amiga_capture_finish(void)
{
    while (saving.running) Delay(5);
}

/* Hands rgb over to the saving process. 0, and rgb stays the caller's. */
static int save(const char *drawer, UBYTE *rgb, int width, const DockRect *area)
{
    struct Process *process;
    amiga_capture_finish();
    if (!shot_path(drawer,saving.path,sizeof(saving.path))) return 0;
    saving.rgb = rgb;
    saving.width = width;
    saving.area = *area;
    saving.running = 1;
    saving.failed = 0;
    saving.owner = FindTask(NULL);
    process = CreateNewProcTags(NP_Entry,(ULONG)saver,NP_Name,(ULONG)"DockAwesome screenshot",
        NP_Priority,(ULONG)-25,NP_StackSize,65536,NP_CopyVars,FALSE,TAG_DONE);
    if (!process) { saving.running = 0; return 0; }
    PutMsg(&process->pr_MsgPort,&saving.start);
    return 1;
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
    c.pointer = AllocVec(BLANK_WORDS*sizeof(UWORD),MEMF_CHIP|MEMF_CLEAR);
    if (!rgb || !work || !c.pointer) goto done;
    collect_windows(&c,screen,skip,dock ? &dock->panel : NULL);
    ReadPixelArray(rgb,0,0,c.width*3,&screen->RastPort,0,0,c.width,c.height,RECTFMT_RGB);
    add_dock(rgb,c.width,c.height,dock);
    c.plain = screen_bitmap(screen,rgb);
    if (!c.plain) goto done;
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
    SetPointer(c.window,c.pointer,1,16,0,0);
    show_cursor(&c,c.window->MouseX,c.window->MouseY);
    WaitBlit();
    ScreenToFront(own);
    ActivateWindow(c.window);
    /* The dock stays until its copy is on the display. */
    settle(own,1);
    if (dock && dock->pixels && dock->hide) dock->hide(dock->context);
    /* The tints now, with the crosshair already up: what the mouse does
       meanwhile waits in the window's port. */
    mix(rgb,work,bytes,0);
    c.shaded = screen_bitmap(screen,work);
    mix(rgb,work,bytes,1);
    c.tinted = screen_bitmap(screen,work);
    *error = "Not enough memory for a screen capture.";
    chosen = c.shaded && c.tinted ? choose(&c,&result) : -1;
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
    if (chosen < 0) status = -1;
    else if (chosen) {
        *error = "Cannot save the screen capture. Check the Screenshots drawer.";
        if (save(drawer,rgb,c.width,&result)) { rgb = NULL; status = 1; }
        else status = -1;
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
