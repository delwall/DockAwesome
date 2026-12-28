#include "amiga_picture.h"
#include "jpeg_thumb.h"
#include "picture_thumb.h"
#include <cybergraphx/cybergraphics.h>
#include <datatypes/datatypesclass.h>
#include <datatypes/pictureclass.h>
#include <dos/dosextens.h>
#include <dos/dostags.h>
#include <exec/memory.h>
#include <exec/semaphores.h>
#include <graphics/rastport.h>
#include <proto/alib.h>
#include <proto/cybergraphics.h>
#include <proto/datatypes.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <proto/graphics.h>
#include <proto/intuition.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef GLOBAL /* exec/types.h has its own */
#include "jpeglib.h"
#include "jerror.h"

/* The worker runs beside the dock: exec memory and dos.library only, never
   the C library's heap or stdio. */

struct Library *DataTypesBase;
struct Library *CyberGfxBase;
/* The two bases are shared by the box's job and the thumbnail process. */
static struct SignalSemaphore datatypes_lock, thumbs_lock;
static int locks_ready;

/* Called by the dock's task only, before it starts a process. */
static void init_locks(void)
{
    if (locks_ready) return;
    InitSemaphore(&datatypes_lock);
    InitSemaphore(&thumbs_lock);
    locks_ready = 1;
}

/* MAX_BYTES: a 5 MB JPEG takes 7 s. */
enum { CORNER = 6, PICTURE_MAX = 256, MAX_SIDE = 8192, MAX_BYTES = 8*1024*1024, PATH_BYTES = 512 };

/* The thumbnails on disk: one file per picture path, rewritten when the
   picture changes. */
#define CACHE_PARENT "SYS:Storage"
#define CACHE_DRAWER "SYS:Storage/DockAwesomeThumbs"
typedef struct {
    ULONG magic, size, file_size, days, minutes, ticks;
    char path[PATH_BYTES];
} CacheHeader; /* then size*size RGB pixels */
#define CACHE_MAGIC 0x44415433UL /* "DAT3" */

struct AmigaPictureJob {
    char path[PATH_BYTES];
    int size, ok;
    struct Task *owner;
    volatile int done;
    UBYTE *pixels; /* RGB, AllocVec */
};

/* What the picture's cache entry must say; 0 when the file cannot be read
   or is too large. */
static int describe(const char *path, int size, CacheHeader *header)
{
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB,NULL);
    BPTR lock = Lock((STRPTR)path,ACCESS_READ);
    int ok = fib && lock && strlen(path) < PATH_BYTES && Examine(lock,fib) &&
        fib->fib_DirEntryType < 0 && fib->fib_Size > 0 && fib->fib_Size <= MAX_BYTES;
    if (ok) {
        memset(header,0,sizeof(*header));
        header->magic = CACHE_MAGIC;
        header->size = size;
        header->file_size = fib->fib_Size;
        header->days = fib->fib_Date.ds_Days;
        header->minutes = fib->fib_Date.ds_Minute;
        header->ticks = fib->fib_Date.ds_Tick;
        strcpy(header->path,path);
    }
    if (lock) UnLock(lock);
    if (fib) FreeDosObject(DOS_FIB,fib);
    return ok;
}

/* CACHE_DRAWER/<hash of the path>. */
static void cache_name(const char *path, char *name)
{
    ULONG hash = 2166136261UL;
    int i;
    for (; *path; ++path) hash = (hash^(UBYTE)*path)*16777619UL;
    strcpy(name,CACHE_DRAWER "/00000000");
    for (i = strlen(name)-1; hash; --i, hash >>= 4) name[i] = "0123456789abcdef"[hash&15];
}

/* A kept thumbnail's date is the day it was last wanted (AmigaDOS records no
   reading): set it to today, writing at most once a day. */
static void touch_entry(const char *path)
{
    char name[sizeof(CACHE_DRAWER)+16];
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB,NULL);
    struct DateStamp now;
    BPTR lock;
    int old = 0;
    cache_name(path,name);
    DateStamp(&now);
    lock = fib ? Lock((STRPTR)name,ACCESS_READ) : 0;
    if (lock) {
        old = Examine(lock,fib) && fib->fib_Date.ds_Days != now.ds_Days;
        UnLock(lock);
    }
    if (old) SetFileDate((STRPTR)name,&now);
    if (fib) FreeDosObject(DOS_FIB,fib);
}

/* The kept pixels (size*size RGB) into pixels, if they are of this file. */
static int cache_read(const CacheHeader *wanted, UBYTE *pixels)
{
    char name[sizeof(CACHE_DRAWER)+16];
    CacheHeader *found = AllocVec(sizeof(*found),MEMF_ANY);
    LONG bytes = wanted->size*wanted->size*3;
    BPTR file = 0;
    int ok = 0;
    cache_name(wanted->path,name);
    if (found && (file = Open((STRPTR)name,MODE_OLDFILE)) != 0)
        ok = Read(file,found,sizeof(*found)) == sizeof(*found) &&
            !memcmp(found,wanted,sizeof(*found)) && Read(file,pixels,bytes) == bytes;
    if (file) Close(file);
    FreeVec(found);
    return ok;
}

static void cache_write(const CacheHeader *header, const UBYTE *pixels)
{
    char name[sizeof(CACHE_DRAWER)+16];
    const char *const drawers[2] = {CACHE_PARENT, CACHE_DRAWER};
    LONG bytes = header->size*header->size*3;
    BPTR file;
    int i;
    for (i = 0; i < 2; ++i) {
        BPTR lock = Lock((STRPTR)drawers[i],ACCESS_READ);
        if (!lock) lock = CreateDir((STRPTR)drawers[i]);
        if (lock) UnLock(lock);
    }
    cache_name(header->path,name);
    file = Open((STRPTR)name,MODE_NEWFILE);
    if (!file) return;
    /* A short file is refused by cache_read and rewritten. */
    if (Write(file,(APTR)header,sizeof(*header)) == sizeof(*header))
        Write(file,(APTR)pixels,bytes);
    Close(file);
}

typedef struct {
    struct jpeg_error_mgr base;
    jmp_buf failed;
} JpegError;

static void jpeg_failed(j_common_ptr cinfo)
{
    longjmp(((JpegError *)cinfo->err)->failed,1);
}

static void jpeg_silent(j_common_ptr cinfo) { (void)cinfo; }

/* data is a whole JPEG file. It is decoded at the smallest eighth that
   still covers size, which skips most of the work. A progressive picture
   stops after its first scan, the block averages of all colours, unless
   that is too coarse for size: the later scans cost five times as much. */
static __attribute__((noinline)) int decode_jpeg(const UBYTE *data, ULONG length, UBYTE *out, int size)
{
    struct jpeg_decompress_struct c;
    JpegError error;
    UBYTE *volatile rgb = NULL;
    int side;

    c.err = jpeg_std_error(&error.base);
    error.base.error_exit = jpeg_failed;
    error.base.output_message = jpeg_silent;
    if (setjmp(error.failed)) {
        jpeg_destroy_decompress(&c);
        FreeVec(rgb);
        return 0;
    }
    jpeg_create_decompress(&c);
    jpeg_mem_src(&c,(unsigned char *)data,length);
    jpeg_read_header(&c,TRUE);
    if (c.image_width > MAX_SIDE || c.image_height > MAX_SIDE) ERREXIT(&c,JERR_IMAGE_TOO_BIG);
    c.out_color_space = JCS_RGB; /* CMYK cannot be: it keeps its icon */
    side = c.image_width < c.image_height ? c.image_width : c.image_height;
    c.scale_denom = 8;
    for (c.scale_num = 1; c.scale_num < 8 && side*(int)c.scale_num/8 < size; ++c.scale_num) ;
    c.dct_method = JDCT_IFAST;
    c.do_fancy_upsampling = FALSE;
    c.do_block_smoothing = FALSE;
    if (c.progressive_mode && c.comps_in_scan == c.num_components && c.Ss == 0 &&
        side/8 >= size)
        c.buffered_image = TRUE;
    jpeg_start_decompress(&c);
    if (c.buffered_image) jpeg_start_output(&c,1);
    rgb = AllocVec((ULONG)c.output_width*c.output_height*3,MEMF_ANY);
    if (!rgb) ERREXIT1(&c,JERR_OUT_OF_MEMORY,0);
    while (c.output_scanline < c.output_height) {
        JSAMPROW row = rgb+(size_t)c.output_scanline*c.output_width*3;
        jpeg_read_scanlines(&c,&row,1);
    }
    dock_picture_resample(rgb,c.output_width,c.output_height,out,size);
    jpeg_destroy_decompress(&c);
    FreeVec(rgb);
    return 1;
}

/* The thumbnail decoder where the picture is one it takes, else libjpeg. */
static int decode_jpeg_thumb(const UBYTE *data, ULONG length, UBYTE *out, int size)
{
    size_t need = dock_jpeg_thumb_work(data,length,size);
    void *work = need ? AllocVec(need,MEMF_ANY) : NULL;
    const unsigned char *rgb;
    int side, ok = 0;
    if (work && dock_jpeg_thumb(data,length,size,work,&rgb,&side)) {
        dock_picture_resample(rgb,side,side,out,size);
        ok = 1;
    }
    FreeVec(work);
    return ok || decode_jpeg(data,length,out,size);
}

/* A PNG, GIF, ILBM or BMP by the dock's own decoders; 0 leaves it to the
   datatypes. */
static int decode_other(const UBYTE *data, ULONG length, UBYTE *out, int size)
{
    size_t need = dock_picture_thumb_work(data,length,size);
    void *work = need ? AllocVec(need,MEMF_ANY) : NULL;
    const unsigned char *rgb;
    int side, ok = 0;
    if (work && dock_picture_thumb(data,length,size,work,&rgb,&side)) {
        dock_picture_resample(rgb,side,side,out,size);
        ok = 1;
    }
    FreeVec(work);
    return ok;
}

/* The picture through datatypes, its centre square read from the bitmap
   they laid it out in. -1 when that is not truecolor (a paletted picture
   without remapping). (PDTM_READPIXELARRAY returns nothing on ApolloOS.) */
static int read_picture(const char *path, struct Screen *screen, UBYTE *out, int size)
{
    struct BitMapHeader *header = NULL;
    struct BitMap *bitmap = NULL;
    struct gpLayout layout;
    Object *object;
    int result = 0;

    object = NewDTObject((APTR)path,DTA_GroupID,GID_PICTURE,PDTA_DestMode,PMODE_V43,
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
                UBYTE *rgb = AllocVec((ULONG)side*side*3,MEMF_ANY);
                struct RastPort source;
                InitRastPort(&source);
                source.BitMap = bitmap;
                if (rgb && ReadPixelArray(rgb,0,0,side*3,&source,(width-side)/2,
                        (height-side)/2,side,side,RECTFMT_RGB)) {
                    dock_picture_resample(rgb,side,side,out,size);
                    result = 1;
                }
                FreeVec(rgb);
            }
        }
    }
    DisposeDTObject(object);
    return result;
}

static int decode_datatypes(const char *path, UBYTE *out, int size)
{
    int result = 0;
    ObtainSemaphore(&datatypes_lock);
    DataTypesBase = OpenLibrary((STRPTR)"datatypes.library",39);
    CyberGfxBase = OpenLibrary((STRPTR)"cybergraphics.library",40);
    if (DataTypesBase && CyberGfxBase) {
        /* Without remapping first: it costs more than the decoding, and only
           paletted pictures need it, mapped to the screen's colours. */
        result = read_picture(path,NULL,out,size);
        if (result < 0) {
            struct Screen *screen = LockPubScreen(NULL);
            result = screen ? read_picture(path,screen,out,size) : 0;
            if (screen) UnlockPubScreen(NULL,screen);
        }
    }
    if (CyberGfxBase) CloseLibrary(CyberGfxBase);
    if (DataTypesBase) CloseLibrary(DataTypesBase);
    ReleaseSemaphore(&datatypes_lock);
    return result > 0;
}

/* The dock's own decoders first. A JPEG never goes to the datatypes:
   ApolloOS's never finishes a progressive one. */
/* 1 decoded, 0 not a picture it can decode, -1 not read (try again). */
static int decode(const char *path, ULONG length, UBYTE *out, int size)
{
    UBYTE *data = AllocVec(length,MEMF_ANY);
    BPTR file = data ? Open((STRPTR)path,MODE_OLDFILE) : 0;
    int ok = 0, jpeg = 0, whole = file && Read(file,data,length) == (LONG)length;
    if (whole) {
        jpeg = length >= 2 && data[0] == 0xff && data[1] == 0xd8;
        ok = jpeg ? decode_jpeg_thumb(data,length,out,size) : decode_other(data,length,out,size);
    }
    if (file) Close(file);
    FreeVec(data);
    if (!whole) return -1;
    return ok || (!jpeg && decode_datatypes(path,out,size));
}

static void worker(void)
{
    struct Process *self = (struct Process *)FindTask(NULL);
    struct AmigaPictureJob *job;
    CacheHeader *header;
    WaitPort(&self->pr_MsgPort);
    job = (struct AmigaPictureJob *)((struct Message *)GetMsg(&self->pr_MsgPort))->mn_Node.ln_Name;
    header = AllocVec(sizeof(*header),MEMF_ANY);
    job->pixels = AllocVec((ULONG)job->size*job->size*3,MEMF_ANY);
    if (header && job->pixels && describe(job->path,job->size,header)) {
        job->ok = decode(job->path,header->file_size,job->pixels,job->size) > 0;
        if (job->ok) cache_write(header,job->pixels);
    }
    FreeVec(header);
    Forbid(); /* gone before the dock can unload this code */
    Signal(job->owner,AMIGA_PICTURE_SIGNAL); /* it runs after this task */
    job->done = 1;
}

AmigaPictureJob *amiga_picture_start(const char *path, int size)
{
    struct AmigaPictureJob *job;
    struct Process *process;
    static struct Message start; /* one job at a time */
    if (strlen(path) >= sizeof(job->path) || size < 1 || size > PICTURE_MAX) return NULL;
    job = AllocVec(sizeof(*job),MEMF_PUBLIC|MEMF_CLEAR);
    if (!job) return NULL;
    strcpy(job->path,path);
    job->size = size;
    job->owner = FindTask(NULL);
    init_locks();
    process = CreateNewProcTags(NP_Entry,(ULONG)worker,NP_Name,(ULONG)"DockAwesome picture",
        NP_Priority,(ULONG)-25,NP_StackSize,65536,NP_CopyVars,FALSE,NP_WindowPtr,(ULONG)-1,TAG_DONE);
    if (!process) { FreeVec(job); return NULL; }
    start.mn_Node.ln_Name = (char *)job;
    PutMsg(&process->pr_MsgPort,&start);
    return job;
}

int amiga_picture_done(const AmigaPictureJob *job)
{
    return job->done;
}

/* The tile from kept or decoded RGB pixels: opaque, with its corners cut to
   a quarter circle of CORNER px, antialiased by 4x4 samples per pixel. */
static int make_tile(const UBYTE *rgb, int size, DockImage *out)
{
    int i, x, y, sx, sy;
    *out = (DockImage){size,size,malloc((size_t)size*size*4)};
    if (!out->pixels) return 0;
    for (i = 0; i < size*size; ++i) {
        memcpy(out->pixels+(size_t)i*4,rgb+(size_t)i*3,3);
        out->pixels[(size_t)i*4+3] = 255;
    }
    for (y = 0; y < CORNER; ++y) for (x = 0; x < CORNER; ++x) {
        int inside = 0, corner;
        for (sy = 0; sy < 4; ++sy) for (sx = 0; sx < 4; ++sx) {
            int dx = CORNER*8-(x*8+1+2*sx), dy = CORNER*8-(y*8+1+2*sy);
            inside += dx*dx+dy*dy <= CORNER*CORNER*64;
        }
        for (corner = 0; corner < 4; ++corner) {
            int px = corner&1 ? size-1-x : x, py = corner&2 ? size-1-y : y;
            out->pixels[((size_t)py*size+px)*4+3] = inside*255/16;
        }
    }
    return 1;
}

void amiga_picture_forget(const char *path)
{
    char name[sizeof(CACHE_DRAWER)+16];
    cache_name(path,name);
    DeleteFile((STRPTR)name);
}

int amiga_picture_kept(const char *path, int size)
{
    char name[sizeof(CACHE_DRAWER)+16];
    CacheHeader *wanted = AllocVec(sizeof(*wanted),MEMF_ANY);
    CacheHeader *found = AllocVec(sizeof(*found),MEMF_ANY);
    BPTR file = 0;
    int ok = 0;
    if (wanted && found && describe(path,size,wanted)) {
        cache_name(path,name);
        if ((file = Open((STRPTR)name,MODE_OLDFILE)) != 0)
            ok = Read(file,found,sizeof(*found)) == sizeof(*found) &&
                !memcmp(found,wanted,sizeof(*found));
    }
    if (file) Close(file);
    FreeVec(wanted);
    FreeVec(found);
    return ok;
}

int amiga_picture_cached(const char *path, int size, DockImage *out)
{
    CacheHeader *header = AllocVec(sizeof(*header),MEMF_ANY);
    UBYTE *rgb = AllocVec((ULONG)size*size*3,MEMF_ANY);
    int ok;
    *out = (DockImage){0};
    ok = header && rgb && describe(path,size,header) && cache_read(header,rgb) &&
        make_tile(rgb,size,out);
    if (ok) touch_entry(path);
    FreeVec(header);
    FreeVec(rgb);
    return ok;
}

int amiga_picture_finish(AmigaPictureJob *job, DockImage *out)
{
    int ok;
    *out = (DockImage){0};
    while (!job->done) Delay(5);
    ok = job->ok && make_tile(job->pixels,job->size,out);
    FreeVec(job->pixels);
    FreeVec(job);
    return ok;
}

enum { THUMB_DRAWERS = DOCK_MAX_ITEMS, THUMB_NAME = 108, THUMB_FILES = 1024,
    THUMB_LOOK_TICKS = 150 };
typedef struct {
    char path[PATH_BYTES];
    struct DateStamp seen, done;
    int tries;
} ThumbDrawer;
static char thumb_paths[THUMB_DRAWERS][PATH_BYTES]; /* under thumbs_lock */
static struct Task *thumb_owner;
static struct Process *thumb_process;
static volatile int thumb_stop, thumb_gone;

/* The names in a drawer (files only), THUMB_NAME bytes each; the count. The
   lock is not held while they are worked on. */
static int list_files(const char *path, char *names, int skip, int cap, struct DateStamp *date)
{
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB,NULL);
    BPTR lock = Lock((STRPTR)path,ACCESS_READ);
    int count = 0;
    if (fib && lock && Examine(lock,fib) && fib->fib_DirEntryType > 0) {
        if (date) *date = fib->fib_Date;
        while (names && count < cap && !thumb_stop && ExNext(lock,fib))
            if (fib->fib_DirEntryType < 0) {
                if (skip) { --skip; continue; }
                strncpy(names+(size_t)count*THUMB_NAME,(const char *)fib->fib_FileName,THUMB_NAME-1);
                names[(size_t)count*THUMB_NAME+THUMB_NAME-1] = 0;
                ++count;
            }
    } else count = -1;
    if (lock) UnLock(lock);
    if (fib) FreeDosObject(DOS_FIB,fib);
    return count;
}

/* By its first bytes: a scan must not hand every file to the datatypes.
   -1 while another has the file (a copy in progress). */
static int looks_like_picture(const char *path)
{
    UBYTE head[12];
    BPTR file = Open((STRPTR)path,MODE_OLDFILE);
    int got;
    if (!file) return IoErr() == ERROR_OBJECT_IN_USE ? -1 : 0;
    got = Read(file,head,sizeof(head));
    Close(file);
    if (got < 12) return 0;
    return (head[0] == 0xff && head[1] == 0xd8) || !memcmp(head,"\x89PNG",4) ||
        !memcmp(head,"GIF8",4) || !memcmp(head,"BM",2) ||
        !memcmp(head,"II*\0",4) || !memcmp(head,"MM\0*",4) ||
        (!memcmp(head,"FORM",4) && !memcmp(head+8,"ILBM",4));
}

/* One file's thumbnail, unless it is there. A picture that cannot be decoded
   leaves its header alone, so it is not tried again until it changes. 0 when
   the file could not be had now. */
static int keep_thumb(const char *path, CacheHeader *header, UBYTE *pixels)
{
    int kind, decoded;
    if (amiga_picture_kept(path,AMIGA_PICTURE_TILE)) { touch_entry(path); return 1; }
    kind = looks_like_picture(path);
    if (kind <= 0) return !kind;
    if (!describe(path,AMIGA_PICTURE_TILE,header)) return 1;
    decoded = decode(path,header->file_size,pixels,AMIGA_PICTURE_TILE);
    if (decoded < 0) return 0;
    if (decoded) cache_write(header,pixels);
    else {
        char name[sizeof(CACHE_DRAWER)+16];
        BPTR file;
        cache_name(path,name);
        if ((file = Open((STRPTR)name,MODE_NEWFILE)) != 0) {
            Write(file,header,sizeof(*header));
            Close(file);
        }
    }
    return 1;
}

/* Days a thumbnail nothing has wanted is kept. */
enum { THUMB_DAYS = 30 };

/* Whether a kept thumbnail has gone unused for THUMB_DAYS. */
static int entry_unused(const char *name)
{
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB,NULL);
    BPTR lock = fib ? Lock((STRPTR)name,ACCESS_READ) : 0;
    struct DateStamp now;
    int unused;
    DateStamp(&now);
    unused = lock && Examine(lock,fib) && now.ds_Days-fib->fib_Date.ds_Days > THUMB_DAYS;
    if (lock) UnLock(lock);
    if (fib) FreeDosObject(DOS_FIB,fib);
    return unused;
}

/* Delete kept thumbnails of another size or kind, those whose picture is
   gone (one on an absent disk is left) and, when aged, those unused. */
static void drop_stale(char *names, CacheHeader *header, int aged)
{
    int i, count, skip = 0;
    do {
        int dropped = 0;
        count = list_files(CACHE_DRAWER,names,skip,THUMB_FILES,NULL);
        for (i = 0; i < count && !thumb_stop; ++i) {
            const char *entry = names+(size_t)i*THUMB_NAME;
            char name[sizeof(CACHE_DRAWER)+16];
            BPTR file, lock;
            int stale;
            if (strlen(entry) != 8) continue;
            strcpy(name,CACHE_DRAWER "/");
            strcat(name,entry);
            file = Open((STRPTR)name,MODE_OLDFILE);
            if (!file) continue; /* being written */
            stale = Read(file,header,sizeof(*header)) != sizeof(*header) ||
                header->magic != CACHE_MAGIC || header->size != AMIGA_PICTURE_TILE;
            Close(file);
            if (!stale) {
                header->path[PATH_BYTES-1] = 0;
                lock = Lock((STRPTR)header->path,ACCESS_READ);
                stale = !lock && IoErr() == ERROR_OBJECT_NOT_FOUND;
                if (lock) UnLock(lock);
            }
            if (!stale && aged) stale = entry_unused(name);
            if (stale && DeleteFile((STRPTR)name)) ++dropped;
        }
        skip += count-dropped;
    } while (count == THUMB_FILES && !thumb_stop);
}

static void thumbs_worker(void)
{
    ThumbDrawer *drawers = AllocVec(sizeof(*drawers)*THUMB_DRAWERS,MEMF_ANY|MEMF_CLEAR);
    char *names = AllocVec((ULONG)THUMB_FILES*THUMB_NAME,MEMF_ANY);
    CacheHeader *header = AllocVec(sizeof(*header),MEMF_ANY);
    char *path = AllocVec(PATH_BYTES,MEMF_ANY);
    UBYTE *pixels = AllocVec((ULONG)AMIGA_PICTURE_TILE*AMIGA_PICTURE_TILE*3,MEMF_ANY);
    int i, f, ticks, looks = 0, aged = 0;
    while (drawers && names && header && path && pixels && !thumb_stop) {
        int changed = 0, waiting = 0;
        for (i = 0; i < THUMB_DRAWERS && !thumb_stop; ++i) {
            ThumbDrawer *drawer = &drawers[i];
            struct DateStamp date;
            int count, all = 1;
            ObtainSemaphore(&thumbs_lock);
            if (strcmp(drawer->path,thumb_paths[i])) {
                memset(drawer,0,sizeof(*drawer));
                strcpy(drawer->path,thumb_paths[i]);
            }
            ReleaseSemaphore(&thumbs_lock);
            if (!drawer->path[0] || list_files(drawer->path,NULL,0,0,&date) < 0) continue;
            if (CompareDates(&date,&drawer->done)) ++waiting;
            /* A changed date is scanned once it holds still for a look, so a
               picture being saved is left to finish. */
            if (CompareDates(&date,&drawer->seen)) { drawer->seen = date; drawer->tries = 0; continue; }
            if (!CompareDates(&date,&drawer->done)) continue;
            count = list_files(drawer->path,names,0,THUMB_FILES,NULL);
            for (f = 0; f < count && !thumb_stop; ++f) {
                strcpy(path,drawer->path);
                if (AddPart((STRPTR)path,(STRPTR)(names+(size_t)f*THUMB_NAME),PATH_BYTES))
                    all &= keep_thumb(path,header,pixels);
            }
            /* Not for ever: a file may be unreadable for good. */
            if (!all && ++drawer->tries < 20) continue;
            drawer->done = date;
            --waiting;
            changed = 1;
        }
        /* Once a run, when every drawer has been through and has stamped
           what it holds, the unused ones go too. */
        if (!aged && looks && !waiting && !thumb_stop) {
            drop_stale(names,header,1);
            aged = 1;
        } else if (changed && !thumb_stop) drop_stale(names,header,0);
        looks = 1;
        for (ticks = 0; ticks < THUMB_LOOK_TICKS && !thumb_stop; ticks += 10) Delay(10);
    }
    FreeVec(drawers);
    FreeVec(names);
    FreeVec(header);
    FreeVec(path);
    FreeVec(pixels);
    Forbid(); /* gone before the dock can unload this code */
    thumb_gone = 1;
    Signal(thumb_owner,AMIGA_PICTURE_SIGNAL);
}

void amiga_thumbs_set(const char *const *paths, int count)
{
    int i;
    init_locks();
    ObtainSemaphore(&thumbs_lock);
    for (i = 0; i < THUMB_DRAWERS; ++i) {
        const char *path = i < count && strlen(paths[i]) < PATH_BYTES ? paths[i] : "";
        if (strcmp(thumb_paths[i],path)) strcpy(thumb_paths[i],path);
    }
    ReleaseSemaphore(&thumbs_lock);
    if (thumb_process || thumb_stop) return;
    thumb_owner = FindTask(NULL);
    thumb_process = CreateNewProcTags(NP_Entry,(ULONG)thumbs_worker,
        NP_Name,(ULONG)"DockAwesome thumbnails",NP_Priority,(ULONG)-26,NP_StackSize,65536,
        NP_CopyVars,FALSE,NP_WindowPtr,(ULONG)-1,TAG_DONE);
}

void amiga_thumbs_stop(void)
{
    thumb_stop = 1;
    if (thumb_process) while (!thumb_gone) Delay(5);
    thumb_process = NULL;
}
