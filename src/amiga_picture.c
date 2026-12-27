#include "amiga_picture.h"
#include <datatypes/datatypesclass.h>
#include <cybergraphx/cybergraphics.h>
#include <datatypes/pictureclass.h>
#include <dos/dosextens.h>
#include <dos/dostags.h>
#include <exec/memory.h>
#include <graphics/rastport.h>
#include <proto/alib.h>
#include <proto/cybergraphics.h>
#include <proto/datatypes.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <proto/graphics.h>
#include <proto/intuition.h>
#include <stdlib.h>
#include <string.h>

struct Library *DataTypesBase;
struct Library *CyberGfxBase;

/* A 5 MB JPEG took 69 s: larger files keep their icon. */
enum { CORNER = 6, MAX_SIDE = 8192, MAX_BYTES = 3*1024*1024 };

struct AmigaPictureJob {
    char path[512];
    int size, ok;
    volatile int done;
    UBYTE *pixels; /* AllocVec: the worker stays out of the C library's heap */
};

/* Cut the corners to a quarter circle of CORNER px, antialiased by 4x4
   samples per pixel. */
static void round_corners(UBYTE *pixels, int size)
{
    int x, y, sx, sy;
    for (y = 0; y < CORNER; ++y) for (x = 0; x < CORNER; ++x) {
        int inside = 0, alpha, corner;
        for (sy = 0; sy < 4; ++sy) for (sx = 0; sx < 4; ++sx) {
            int dx = CORNER*8-(x*8+1+2*sx), dy = CORNER*8-(y*8+1+2*sy);
            inside += dx*dx+dy*dy <= CORNER*CORNER*64;
        }
        alpha = inside*255/16;
        for (corner = 0; corner < 4; ++corner) {
            int px = corner&1 ? size-1-x : x, py = corner&2 ? size-1-y : y;
            pixels[((size_t)py*size+px)*4+3] = alpha;
        }
    }
}

/* Each output pixel is the mean of the source pixels it covers; the picture
   is read one output row's worth at a time. */
static int sample_square(struct RastPort *source, int left, int top, int side,
    UBYTE *out, int size)
{
    int rows = side/size+2, x, y, ok = 0;
    unsigned char *strip = AllocVec((ULONG)side*rows*3,MEMF_ANY);
    if (!strip) return 0;
    for (y = 0; y < size; ++y) {
        int y0 = y*side/size, y1 = (y+1)*side/size;
        if (y1 <= y0) y1 = y0+1;
        if (!ReadPixelArray(strip,0,0,side*3,source,left,top+y0,side,y1-y0,RECTFMT_RGB)) goto done;
        for (x = 0; x < size; ++x) {
            int x0 = x*side/size, x1 = (x+1)*side/size, sx, sy;
            unsigned long r = 0, g = 0, b = 0, count;
            unsigned char *to = out+((size_t)y*size+x)*4;
            if (x1 <= x0) x1 = x0+1;
            for (sy = 0; sy < y1-y0; ++sy) {
                const unsigned char *from = strip+((size_t)sy*side+x0)*3;
                for (sx = x0; sx < x1; ++sx, from += 3) { r += from[0]; g += from[1]; b += from[2]; }
            }
            count = (unsigned long)(x1-x0)*(y1-y0);
            to[0] = r/count; to[1] = g/count; to[2] = b/count; to[3] = 255;
        }
    }
    ok = 1;
done:
    FreeVec(strip);
    return ok;
}

/* The bitmap datatypes laid the picture out in, sampled into job->pixels.
   -1 when it is not truecolor (a paletted picture without remapping).
   (PDTM_READPIXELARRAY returns nothing on ApolloOS.) */
static int read_picture(struct AmigaPictureJob *job, struct Screen *screen)
{
    struct BitMapHeader *header = NULL;
    struct BitMap *bitmap = NULL;
    struct gpLayout layout;
    Object *object;
    int result = 0;

    object = NewDTObject((APTR)job->path,DTA_GroupID,GID_PICTURE,PDTA_DestMode,PMODE_V43,
        PDTA_Remap,screen != NULL,PDTA_Screen,(ULONG)screen,TAG_DONE);
    if (!object) return 0;
    memset(&layout,0,sizeof(layout));
    layout.MethodID = DTM_PROCLAYOUT;
    layout.gpl_Initial = 1;
    if (DoMethodA(object,(Msg)&layout) &&
        GetDTAttrs(object,PDTA_BitMapHeader,(ULONG)&header,PDTA_DestBitMap,(ULONG)&bitmap,
            TAG_DONE) && header) {
        int width = header->bmh_Width, height = header->bmh_Height;
        int side = width < height ? width : height;
        if (!bitmap) GetDTAttrs(object,PDTA_BitMap,(ULONG)&bitmap,TAG_DONE);
        if (bitmap && side > 0 && width <= MAX_SIDE && height <= MAX_SIDE) {
            if (!GetCyberMapAttr(bitmap,CYBRMATTR_ISCYBERGFX) ||
                GetCyberMapAttr(bitmap,CYBRMATTR_DEPTH) <= 8) result = -1;
            else {
                struct RastPort source;
                InitRastPort(&source);
                source.BitMap = bitmap;
                job->pixels = AllocVec((ULONG)job->size*job->size*4,MEMF_ANY);
                result = job->pixels && sample_square(&source,(width-side)/2,(height-side)/2,
                    side,job->pixels,job->size);
            }
        }
    }
    DisposeDTObject(object);
    return result;
}

/* A JPEG other than baseline or extended sequential (its frame marker C0 or
   C1): a progressive one hangs ApolloOS's datatype for good. */
static int other_jpeg(BPTR file)
{
    UBYTE b[4];
    if (Read(file,b,2) != 2 || b[0] != 0xff || b[1] != 0xd8) return 0;
    while (Read(file,b,4) == 4 && b[0] == 0xff && b[1] != 0xda) {
        if (b[1] >= 0xc2 && b[1] <= 0xcf && b[1] != 0xc4 && b[1] != 0xc8 && b[1] != 0xcc) return 1;
        if (b[1] == 0xc0 || b[1] == 0xc1) return 0;
        if (Seek(file,((b[2]<<8)|b[3])-2,OFFSET_CURRENT) < 0) break;
    }
    return 0;
}

/* Worth handing to datatypes: not too large, and no JPEG it cannot finish. */
static int decodable(const char *path)
{
    BPTR file = Open((STRPTR)path,MODE_OLDFILE);
    int ok;
    if (!file) return 0;
    ok = Seek(file,0,OFFSET_END) >= 0 && Seek(file,0,OFFSET_BEGINNING) <= MAX_BYTES &&
        !other_jpeg(file);
    Close(file);
    return ok;
}

static void worker(void)
{
    struct Process *self = (struct Process *)FindTask(NULL);
    struct AmigaPictureJob *job;
    WaitPort(&self->pr_MsgPort);
    job = (struct AmigaPictureJob *)((struct Message *)GetMsg(&self->pr_MsgPort))->mn_Node.ln_Name;
    DataTypesBase = OpenLibrary((STRPTR)"datatypes.library",39);
    CyberGfxBase = OpenLibrary((STRPTR)"cybergraphics.library",40);
    if (DataTypesBase && CyberGfxBase && decodable(job->path)) {
        /* Without remapping first: it costs more than the decoding, and only
           paletted pictures need it, mapped to the screen's colours. */
        int result = read_picture(job,NULL);
        if (result < 0) {
            struct Screen *screen = LockPubScreen(NULL);
            result = screen ? read_picture(job,screen) : 0;
            if (screen) UnlockPubScreen(NULL,screen);
        }
        job->ok = result > 0;
        if (job->ok) round_corners(job->pixels,job->size);
    }
    if (CyberGfxBase) CloseLibrary(CyberGfxBase);
    if (DataTypesBase) CloseLibrary(DataTypesBase);
    Forbid(); /* gone before the dock can unload this code */
    job->done = 1;
}

AmigaPictureJob *amiga_picture_start(const char *path, int size)
{
    struct AmigaPictureJob *job;
    struct Process *process;
    static struct Message start; /* one job at a time */
    if (strlen(path) >= sizeof(job->path)) return NULL;
    job = AllocVec(sizeof(*job),MEMF_PUBLIC|MEMF_CLEAR);
    if (!job) return NULL;
    strcpy(job->path,path);
    job->size = size;
    process = CreateNewProcTags(NP_Entry,(ULONG)worker,NP_Name,(ULONG)"DockAwesome picture",
        NP_Priority,-1,NP_StackSize,65536,NP_CopyVars,FALSE,NP_WindowPtr,(ULONG)-1,TAG_DONE);
    if (!process) { FreeVec(job); return NULL; }
    start.mn_Node.ln_Name = (char *)job;
    PutMsg(&process->pr_MsgPort,&start);
    return job;
}

int amiga_picture_done(const AmigaPictureJob *job)
{
    return job->done;
}

int amiga_picture_finish(AmigaPictureJob *job, DockImage *out)
{
    int ok;
    *out = (DockImage){0};
    while (!job->done) Delay(5);
    ok = job->ok;
    if (ok) {
        size_t bytes = (size_t)job->size*job->size*4;
        *out = (DockImage){job->size,job->size,malloc(bytes)};
        if (out->pixels) memcpy(out->pixels,job->pixels,bytes);
        else ok = 0;
    }
    FreeVec(job->pixels);
    FreeVec(job);
    return ok;
}
