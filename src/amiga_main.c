/* DockAwesome: items and icons, gestures, animation and timers,
   preferences, profiling and the event loop. The input handler, Workbench
   status, Workbench client and the surface backends are separate modules
   (amiga_app.h). */
#include "amiga_capture.h"
#include "amiga_picture.h"
#include "amiga_app.h"
#include "amiga_folder.h"

#ifndef ICONCTRLA_GetARGBImageData1
/* AROS icon.library extension absent from the classic NDK. */
#define ICONCTRLA_GetARGBImageData1 (ICONA_Dummy+301)
#endif

struct IntuitionBase *IntuitionBase;
struct GfxBase *GfxBase;
struct Library *IconBase, *WorkbenchBase, *LayersBase, *UtilityBase;
struct Device *InputBase, *TimerBase;

/* libnix's read() and write() call __chkabort, which takes a pending Ctrl-C,
   prints "***Break" and exits without main's cleanup (a Break at startup
   leaked the input handler, the PiP lease and a window). Leave Ctrl-C to
   the event loop. */
void __chkabort(void) {}

/* Paired with -Wl,-u,___stkinit: libnix swaps small CLI/Workbench stacks before main. */
long __stack = 65536; /* datatypes decode pictures on this stack */

static void sync_input_ui(App *app);

static void item_free(Item *item)
{
    dock_cache_free(&item->cache);
}

static uint32_t new_pin_id(App *app)
{
    do { if (!++app->next_pin_id) ++app->next_pin_id; }
    while (pin_index(app, app->next_pin_id) >= 0);
    return app->next_pin_id;
}

Item *append_item(App *app, const char *path, int kind, DockCache *cache)
{
    Item *item = &app->items[app->count];
    uint32_t pin_id = new_pin_id(app);
    memset(item,0,sizeof(*item));
    strcpy(item->path,path);
    item->pin_id = pin_id;
    item->kind = kind;
    item->cache = *cache;
    memset(cache,0,sizeof(*cache));
    ++app->count;
    return item;
}

/* The gap in slot opens from the shown row's icon there (past the end, the
   last): hidden under it at first, it slides out as the row parts. */
static void open_gap(App *app, int slot, const DockPlacement *gap,
    const DockPlacement *row, int count)
{
    dock_gap_open(&app->gap, slot, gap, &row[slot < count ? slot : count-1]);
    show_gap(app);
}

/* Close the gap into its neighbour in the new target row. */
static void close_gap(App *app, int count)
{
    dock_gap_close(&app->gap, app->target, count);
    show_gap(app);
}

static void finish_move(App *app, int slot, const DockGestureInput *release)
{
    if (!app->moving_item) return;
    /* Preserve the animated neighbors. Only the held icon snaps into place. */
    dock_edge_layout(&app->settings, app->edge, app->count, app->width, app->height,
        release ? release->x : 0, release ? release->y : 0, release != NULL, app->target);
    memcpy(app->placement, app->moving_placement, slot*sizeof(*app->placement));
    app->placement[slot] = app->target[slot];
    memcpy(app->placement+slot+1, app->moving_placement+slot,
        (app->count-slot-1)*sizeof(*app->placement));
    app->moving_item = 0;
    end_gap(app);
    dock_animation_reset(&app->animation);
}

static int input_hit_test(const App *app, int x, int y)
{
    const DockPlacement *row = row_placement(app);
    int i;
    for (i = row_count(app)-1; i >= 0; --i) {
        int item = row_item(app,i);
        const DockPlacement *p = &row[i];
        if (dock_image_opaque_at(&app->items[item].cache.image[p->level],x-p->x,y-p->y)) return item;
    }
    return -1;
}

void erase_item(App *app, int index)
{
    Item *item = &app->items[index];
    DockPlacement *placement = &app->placement[index];
    int tail = app->count-index-1;
    input_invalidate(app);
    item_free(item);
    memmove(item,item+1,(size_t)tail*sizeof(*item));
    memmove(placement,placement+1,(size_t)tail*sizeof(*placement));
    memset(&app->items[--app->count],0,sizeof(*item));
}

void interaction_cancel_for(App *app, uint32_t token)
{
    DockGestureInput in = {0};
    DockGestureEffects effect;
    Disable();
    if (app->input_context.held && (!token || app->input_context.held_token == token))
        app->input_context.held_cancelled = 1;
    if (!token && app->input_context.external_held) {
        app->input_context.external_cancelled = 1;
        app->input_context.external_held = 0;
    }
    Enable();
    in.kind = DOCK_GESTURE_CANCEL;
    in.token = token;
    effect = dock_gesture_update(&app->gesture, &in);
    if (effect.flags & DOCK_EFFECT_REDRAW) {
        if (app->moving_item) finish_move(app, app->moving_item-1, NULL);
        app->gesture_redraw = 1;
    }
    if (app->flash_pin_id) { app->flash_pin_id = 0; app->gesture_redraw = 1; }
}

/* The running dock, for message(): while its requester is up the main loop
   does not run, and the input handler must not take presses for it. */
static App *message_app;

static void message(const char *text)
{
    struct EasyStruct req = { sizeof(req), 0, (STRPTR)"DockAwesome", (STRPTR)"%s", (STRPTR)"OK" };
    ULONG arguments[] = { (ULONG)text };
    App *app = message_app;
    if (!IntuitionBase) { puts(text); return; }
    if (app) {
        /* Presses pass through to the screen; queued ones would replay as
           launches after OK, and so would a press held now (its release
           would come unresolved and be hit-tested after OK). */
        Disable();
        app->input_context.ui_busy = 1; app->input_context.active = NULL;
        if (app->input_context.held) app->input_context.held_cancelled = 1;
        Enable();
    }
    if (app && reset_watch_mask(app)) {
        /* Wait for the answer here, so Ctrl-Amiga-Amiga is still answered:
           behind EasyRequest the reset waited ten seconds for the dock. */
        struct Window *window = BuildEasyRequestArgs(NULL, &req, 0, arguments);
        if ((ULONG)window > 1) {
            ULONG reset = reset_watch_mask(app), port = 1UL<<window->UserPort->mp_SigBit;
            for (;;) {
                ULONG signals = Wait(port|reset);
                if (signals & reset) {
                    /* The caller goes on as after OK: nothing may show
                       PiP again before the machine resets. */
                    app->resetting = 1;
                    amiga_pip_suspend(app->pip); app->pip_visible = 0;
                    amiga_float_hide(app->float_layer);
                    reset_watch_done(app);
                    break;
                }
                if (SysReqHandler(window, NULL, FALSE) != -2) break;
            }
            FreeSysRequest(window);
        }
    } else EasyRequestArgs(NULL, &req, NULL, arguments);
    if (app) {
        /* The next present publishes the snapshot again. */
        Disable(); app->input_context.ui_busy = dock_ui_holds_dock(app->ui); Enable();
        app->gesture_redraw = 1;
    }
}

static int dump_ppm(const char *prefix, const char *suffix, const DockImage *image)
{
    char path[CONFIG_CAP+32];
    unsigned char row[3*256];
    FILE *file;
    int y, start, failed = 0;
    if (!image->pixels || image->width < 1 || image->height < 1) return 0;
    snprintf(path, sizeof(path), "%s-%s.ppm", prefix, suffix);
    file = fopen(path, "wb");
    if (!file) return 0;
    if (fprintf(file, "P6\n%d %d\n255\n", image->width, image->height) < 0) failed = 1;
    for (y = 0; y < image->height && !failed; ++y) for (start = 0; start < image->width && !failed; start += 256) {
        int count = image->width-start;
        if (count > 256) count = 256;
        dock_rgba_to_rgb24_c(row, image->pixels+((size_t)y*image->width+start)*4, (unsigned long)count);
        if (fwrite(row, 3, count, file) != (size_t)count) failed = 1;
    }
    if (fclose(file)) failed = 1;
    return !failed;
}

/* --pip-dump: the Folder Stack box once each page it shows has settled
   with its icons, as prefix-folder.ppm (the latest page wins). */
static void dump_folder_box(App *app)
{
    unsigned long page = 0;
    const DockImage *box = dock_ui_folder_artwork(app->ui,&page);
    if (box && page != app->folder_dumped) {
        app->folder_dumped = page;
        dump_ppm(app->pip_dump,"folder",box);
    }
}

int canonical_path(const char *path, char *absolute)
{
    BPTR lock = Lock((STRPTR)path,ACCESS_READ);
    int ok;
    if (!lock) return 0;
    ok = NameFromLock(lock,(STRPTR)absolute,PATH_CAP);
    UnLock(lock);
    return ok;
}

static int is_shell_launcher(const App *app, const char *path)
{
    return app->shell_launcher_path[0] && path &&
        !Stricmp((STRPTR)app->shell_launcher_path,(STRPTR)path);
}

__attribute__((noinline)) int load_icon_mode(const App *app, const char *path, DockImage *out,
    int *kind, int custom_only)
{
    struct DiskObject *icon;
    const ULONG *argb = NULL;
    UBYTE *data = NULL;
    struct ColorRegister *palette = NULL;
    LONG width = 0, height = 0, colors = 0, transparent = -1;
    ULONG *rgb;
    int x, y, p;
    struct TagItem get_tags[] = {
        { ICONGETA_RemapIcon, FALSE }, { ICONGETA_GenerateImageMasks, !custom_only },
        { custom_only ? ICONGETA_FailIfUnavailable : TAG_IGNORE, TRUE },
        { TAG_DONE, 0 }
    };
    struct TagItem argb_tags[] = {
        { ICONCTRLA_GetARGBImageData1, (ULONG)&argb },
        { ICONCTRLA_GetWidth, (ULONG)&width }, { ICONCTRLA_GetHeight, (ULONG)&height },
        { TAG_DONE, 0 }
    };
    struct TagItem control[] = {
        { ICONCTRLA_GetWidth, (ULONG)&width }, { ICONCTRLA_GetHeight, (ULONG)&height },
        { ICONCTRLA_GetImageData1, (ULONG)&data }, { ICONCTRLA_GetPalette1, (ULONG)&palette },
        { ICONCTRLA_GetPaletteSize1, (ULONG)&colors },
        { ICONCTRLA_GetTransparentColor1, (ULONG)&transparent }, { TAG_DONE, 0 }
    };
    if (!strchr(path,':')) {
        /* An app without a known program file: the default tool icon. */
        struct TagItem default_tags[] = {
            { ICONGETA_RemapIcon, FALSE }, { ICONGETA_GenerateImageMasks, TRUE },
            { ICONGETA_GetDefaultType, WBTOOL }, { TAG_DONE, 0 }
        };
        icon = custom_only ? NULL : GetIconTagList(NULL, default_tags);
    } else {
        icon = GetIconTagList((STRPTR)path, get_tags);
        if (!icon && !custom_only) icon = GetDiskObjectNew((STRPTR)path);
    }
    if (!icon) return 0;
    if (kind && *kind == PIN_PROGRAM) {
        if (icon->do_Type == WBDRAWER || icon->do_Type == WBDISK || icon->do_Type == WBGARBAGE)
            *kind = PIN_DRAWER;
        else if (icon->do_Type == WBPROJECT) {
            *kind = PIN_DOCUMENT;
            if (app->shell_launcher_path[0] && icon->do_DefaultTool && icon->do_DefaultTool[0]) {
                char tool[PATH_CAP];
                if (canonical_path((const char *)icon->do_DefaultTool,tool) && is_shell_launcher(app,tool))
                    *kind = PIN_SHELL;
            }
        }
    }
    IconControlA(icon, argb_tags);
    if (argb && width > 0 && height > 0 && width <= 1024 && height <= 1024) {
        int i;
        unsigned char *dst;
        if (!image_alloc(out, width, height)) { FreeDiskObject(icon); return 0; }
        for (i = 0, dst = out->pixels; i < width*height; ++i, dst += 4) {
            ULONG pixel = argb[i];
            dst[0] = pixel>>16;
            dst[1] = pixel>>8;
            dst[2] = pixel;
            dst[3] = pixel>>24;
        }
        FreeDiskObject(icon);
        return 1;
    }
    IconControlA(icon, control);
    if (data && palette && colors > 0 && colors <= 256 && width > 0 && height > 0 &&
        width <= 1024 && height <= 1024) {
        if (!image_alloc(out, width, height)) { FreeDiskObject(icon); return 0; }
        for (y = 0; y < height; ++y) for (x = 0; x < width; ++x) {
            unsigned char *dst = out->pixels + ((size_t)y*width+x)*4;
            p = data[y*width+x];
            if (p < colors) {
                dst[0] = palette[p].red; dst[1] = palette[p].green; dst[2] = palette[p].blue;
                dst[3] = p == transparent ? 0 : 255;
            }
        }
    } else {
        /* Legacy planar Images have separate word-aligned planes, not interleaved rows. */
        struct Image *im = icon->do_Gadget.GadgetRender;
        if (!(icon->do_Gadget.Flags & GFLG_GADGIMAGE) || !im || !im->ImageData ||
            im->Depth < 0 || im->Depth > 8 || im->Width < 1 || im->Height < 1 ||
            im->Width > 1024 || im->Height > 1024 || im->NextImage) {
            FreeDiskObject(icon); return 0;
        }
        width = im->Width; height = im->Height;
        if (!app->screen) { FreeDiskObject(icon); return 0; } /* Workbench is closed. */
        rgb = calloc(256*3, sizeof(*rgb));
        if (!rgb) { FreeDiskObject(icon); return 0; }
        if (!image_alloc(out, width, height)) { free(rgb); FreeDiskObject(icon); return 0; }
        colors = app->screen->ViewPort.ColorMap->Count;
        if (colors > 256) colors = 256;
        GetRGB32(app->screen->ViewPort.ColorMap, 0, colors, rgb);
        for (y = 0; y < height; ++y) for (x = 0; x < width; ++x) {
            unsigned char *dst = out->pixels + ((size_t)y*width+x)*4;
            int bit, plane = 0, pen = 0;
            size_t row_words = (width+15)/16;
            for (bit = 0; bit < 8; ++bit) {
                if (im->PlanePick & (1<<bit)) {
                    if (plane < im->Depth && (im->ImageData[plane*row_words*height + y*row_words + x/16] & (0x8000>>(x&15)))) pen |= 1<<bit;
                    ++plane;
                } else if (im->PlaneOnOff & (1<<bit)) pen |= 1<<bit;
            }
            dst[0] = rgb[pen*3]>>24; dst[1] = rgb[pen*3+1]>>24; dst[2] = rgb[pen*3+2]>>24;
            dst[3] = pen ? 255 : 0;
        }
        free(rgb);
    }
    FreeDiskObject(icon);
    return 1;
}

/* An entry's own icon, else the one Workbench shows for it: the default
   icon for its type (DefIcons: ENV:Sys/def_lha, def_drawer, ...). Without
   DOS requesters, as the box's drawer read: a disk taken out after the
   read fails quietly. */
static int read_folder_icon(const void *context, const char *path, DockImage *icon)
{
    void *requesters = amiga_requesters_off();
    int ok = load_icon_mode(context,path,icon,NULL,0);
    amiga_requesters_restore(requesters);
    return ok;
}

static int load_stack_icon(const App *app, const char *path, DockImage *icon)
{
    return load_icon(app,path,icon,NULL) || load_icon(app,"ENV:Sys/def_drawer",icon,NULL);
}

/* A pinned drawer opens as a Folder Stack: a directory (not a link to
   one, as read_folder lists it) that is not a volume root. A disk (a
   volume root) is one only when its menu chose Show Stack (set_click). */
static int drawer_is_stack(const char *path)
{
    size_t n = strlen(path);
    BPTR lock;
    struct FileInfoBlock *fib;
    int ok;
    if (!n || path[n-1] == ':') return 0;
    lock = Lock((STRPTR)path,ACCESS_READ);
    if (!lock) return 0;
    fib = AllocDosObject(DOS_FIB,NULL);
    ok = fib && Examine(lock,fib) && fib->fib_DirEntryType > 0 &&
        fib->fib_DirEntryType != ST_SOFTLINK;
    if (fib) FreeDosObject(DOS_FIB,fib);
    UnLock(lock);
    return ok;
}

/* A stack whose left click shows its box (Show Stack), not its drawer as
   a window (Open Folder). Only these are read ahead. */
static int stack_box(const Item *item)
{
    return item->stack && item->click == DOCK_CLICK_STACK;
}

/* A disk: a drawer pin on a volume root. It is a stack only while its
   click is Show Stack (set_click), else a drawer pin with a running dot.
   Derived from the path, so Item (and App after it) keeps its size. */
static int disk_pin(const Item *item)
{
    size_t n = strlen(item->path);
    return item->kind == PIN_DRAWER && n && item->path[n-1] == ':';
}

/* A pin with the stack menu (Sort by, Click to): every stack, and a disk
   that opens as a window. */
static int stack_menu(const Item *item)
{
    return item->stack || disk_pin(item);
}

/* A pin's left click. A disk turns into a stack with Show Stack and back
   into a drawer pin with Open Folder: the running state it had belongs to
   the other kind (a stack has none; the status worker finds a disk's
   window again). A box it shows is read ahead. 1 when the stack flag
   changed. */
static int set_click(App *app, Item *item, DockClick click)
{
    int was_stack = item->stack;
    item->click = click;
    if (disk_pin(item)) item->stack = click == DOCK_CLICK_STACK;
    if (item->stack != was_stack) {
        item->running = 0;
        item->owner = NULL;
        item->lister = 0;
    }
    if (stack_box(item)) {
        item->prefetch = 1;
        item->prefetch_turns = 0;
        app->prefetch_pending = 1;
    }
    return item->stack != was_stack;
}

/* A deferred report waits until the caller has replied to its Workbench
   message and released the drop receiver. The first report is kept. */
static void pin_report(App *app, int defer, const char *text)
{
    if (!defer) message(text);
    else if (!app->notice[0]) snprintf(app->notice,sizeof(app->notice),"%s",text);
}

/* Positive: pin index plus one (also for an existing pin). Zero: unavailable
   icon/path. Negative: capacity/cache failure; startup must not save a subset. */
static int pin_path(App *app, const char *path, int defer)
{
    char clean[PATH_CAP], absolute[PATH_CAP];
    size_t n;
    int i, kind, stack;
    Item *item;
    DockImage source = {0};
    DockCache cache = {0};
    if (!path || !*path || strlen(path) >= sizeof(clean)) return 0;
    strcpy(clean, path); n = strlen(clean);
    if (n >= 5 && !Stricmp((STRPTR)(clean+n-5), (STRPTR)".info")) clean[n-5] = 0;
    if (canonical_path(clean,absolute)) strcpy(clean,absolute);
    i = item_path_index(app,clean);
    if (i >= 0) return i+1;
    if (!dock_items_fit(&app->settings,app->count+1,viewport_limit(app,app->edge))) {
        pin_report(app,defer,"No room for another pin. Remove a pin or lower Size or Scale.");
        return -1;
    }
    kind = is_shell_launcher(app,clean) ? PIN_SHELL : PIN_PROGRAM;
    if (load_icon(app, clean, &source,&kind)) stack = kind == PIN_DRAWER && drawer_is_stack(clean);
    else if (drawer_is_stack(clean) && load_icon(app,"ENV:Sys/def_drawer",&source,NULL)) {
        /* A drawer without an icon shows the one Workbench gives it. */
        kind = PIN_DRAWER; stack = 1;
    } else {
        char error[PATH_CAP+100];
        snprintf(error, sizeof(error), "Cannot read this icon:\n%s\nCheck its .info file and icon.library.", clean);
        pin_report(app,defer,error); return 0;
    }
    if (!dock_cache_build(&cache, &source, &app->settings)) {
        free(source.pixels);
        pin_report(app,defer,"Not enough memory for the icon cache. Preferences are unchanged.");
        return -1;
    }
    free(source.pixels);
    item = append_item(app,clean,kind,&cache);
    item->stack = stack;
    set_click(app,item,dock_click_default(clean));
    return (int)(item-app->items)+1;
}

static int bounded_option(const char *text, int low, int high)
{
    char *end;
    long value = strtol(text, &end, 10);
    return end != text && !*end && value >= low && value <= high ? (int)value : INT_MAX;
}

/* One preferences file into app->prefs: 1 read, 0 not there, -1 not
   readable (the defaults stay). */
static int read_prefs_file(App *app, const char *path)
{
    BPTR lock = Lock((STRPTR)path, ACCESS_READ);
    FILE *file;
    int ok, before;
    if (!lock) return IoErr() == ERROR_OBJECT_NOT_FOUND ? 0 : -1;
    file = fopen(path, "r");
    UnLock(lock);
    if (!file) return -1;
    ok = dock_prefs_read(file, &app->prefs);
    if (fclose(file)) ok = 0;
    if (!ok) { dock_prefs_defaults(&app->prefs); return -1; }
    before = app->prefs.count;
    app->prefs_migrated = dock_prefs_migrate(&app->prefs);
    /* 1-based index of a pin the migration appended; 0 when none. */
    app->migrated_pin = app->prefs.count > before ? app->prefs.count : 0;
    return 1;
}

/* The main file (1), else the previous version each save keeps in .bak:
   after a replacement interrupted between its renames (2), or when the main
   file cannot be read (3), for example cut short by a reset just after a
   save. The startup save then writes the main file again. 0: neither file
   exists; -1: no readable file, and the dock leaves both alone. */
static int read_config(App *app)
{
    char backup[CONFIG_CAP+8];
    int state = read_prefs_file(app, app->config), previous;
    if (state > 0) return 1;
    snprintf(backup, sizeof(backup), "%s.bak", app->config);
    previous = read_prefs_file(app, backup);
    if (previous > 0) return state == 0 ? 2 : 3;
    return state == 0 && previous == 0 ? 0 : -1;
}

static __attribute__((noinline)) int save_config(App *app)
{
    static char claim_name[] = "DockAwesome.SaveConfig";
    struct SignalSemaphore claim;
    char temp[CONFIG_CAP+8], backup[CONFIG_CAP+8];
    const char *error = NULL;
    DockPrefs *prefs = &app->prefs;
    BPTR existing;
    FILE *file;
    int i, failed;
    if (app->incomplete_pins) {
        message("Cannot save while pins are missing.\n"
            "Restore their volumes or icons, then restart DockAwesome.");
        return 0;
    }
    prefs->size = app->settings.base_size;
    prefs->zoom = app->settings.max_size;
    prefs->scale_percent = app->scale_percent;
    prefs->levels = app->settings.levels;
    prefs->edge = app->edge;
    prefs->pip_x_offset = app->pip_x_offset;
    prefs->pip_y_offset = app->pip_y_offset;
    prefs->clock_seconds = clock_seconds();
    prefs->clock_face = clock_face();
    prefs->count = 0;
    for (i = 0; i < app->count; ++i)
        if (!app->items[i].temporary) {
            prefs->sorts[prefs->count] = app->items[i].sort;
            prefs->clicks[prefs->count] = app->items[i].click;
            prefs->views[prefs->count] = app->items[i].view;
            strcpy(prefs->paths[prefs->count++],app->items[i].path);
        }
    snprintf(temp, sizeof(temp), "%s.new", app->config);
    snprintf(backup, sizeof(backup), "%s.bak", app->config);
    memset(&claim, 0, sizeof(claim));
    claim.ss_Link.ln_Name = claim_name;
    Forbid();
    if (FindSemaphore((STRPTR)claim_name)) {
        Permit();
        message("Another DockAwesome instance is saving. Try again.");
        return 0;
    }
    AddSemaphore(&claim);
    Permit();
    file = fopen(temp, "w");
    if (!file) { error = "Cannot save preferences. Check the path and write access."; goto finish; }
    failed = !dock_prefs_write(file, prefs);
    if (fclose(file)) failed = 1;
    if (failed) {
        DeleteFile((STRPTR)temp);
        error = "Cannot write preferences.";
        goto finish;
    }
    existing = Lock((STRPTR)app->config, ACCESS_READ);
    if (existing) {
        UnLock(existing);
        DeleteFile((STRPTR)backup);
        if (!Rename((STRPTR)app->config, (STRPTR)backup)) {
            DeleteFile((STRPTR)temp);
            error = "Cannot back up preferences.";
            goto finish;
        }
    } else if (IoErr() != ERROR_OBJECT_NOT_FOUND) {
        DeleteFile((STRPTR)temp);
        error = "Cannot access preferences.";
        goto finish;
    }
    /* existing is used only as a flag after UnLock. */
    /* The previous version stays in .bak: AmigaOS cannot flush a file, and
       a reset just after this save can leave the new one cut short. */
    if (!Rename((STRPTR)temp, (STRPTR)app->config))
        error = existing && !Rename((STRPTR)backup, (STRPTR)app->config) ?
            "Cannot replace preferences. The old file is in .bak and the new one in .new." :
            "Cannot replace preferences. Recover them from the .new file.";
finish:
    RemSemaphore(&claim);
    if (error) message(error);
    return !error;
}

/* Keep a specific surface error. Report it only after cleanup, when PiP,
   input, the drop receiver and the surface are released. */
static void fail_after_cleanup(App *app, const char *fallback)
{
    if (!app->surface_error[0]) strcpy(app->surface_error,fallback);
    app->failed = 1;
}

static int pointer_inside(App *app, int *x, int *y)
{
    DockRect popup;
    int inside;
    if (app->bench_active) {
        *x = app->bench_x; *y = app->bench_y;
        return *x >= 0 && *x < app->width && *y >= 0 && *y < app->height &&
            dock_edge_hover(&app->settings, app->edge, app->placement, app->count,
                app->width, app->height, *x, *y);
    }
    *x = app->screen->MouseX-app->left; *y = app->screen->MouseY-app->top;
    if (dock_ui_holds_dock(app->ui)) return 0;
    /* An open Folder Stack's lower edge can lie in the hover band. */
    if (dock_ui_popup_bounds(app->ui,&popup) &&
        app->screen->MouseX >= popup.left && app->screen->MouseX < popup.right &&
        app->screen->MouseY >= popup.top && app->screen->MouseY < popup.bottom) return 0;
    inside = IntuitionBase->FirstScreen == app->screen && *x >= 0 && *x < app->width && *y >= 0 && *y < app->height;
    if (!inside) return 0;
    if (!dock_edge_hover(&app->settings, app->edge, app->placement, app->count,
            app->width, app->height, *x, *y)) return 0;
    return !native_menu_held(app);
}

/* The stack pin's morph follows the Folder Stack in quarter steps:
   redrawing the dock every motion frame took the frame past one 20 ms
   field on Coffin and halved the box's frame rate. Exact quarters let the
   three blends between be kept. */
static int morph_step(int progress)
{
    return progress >= 256 ? 256 : progress <= 0 ? 0 : (progress+32)&~63;
}

static int morph_due(const App *app, int progress)
{
    return morph_step(progress) != app->morph;
}

int animation_needed(const App *app)
{
    if (morph_due(app,dock_ui_folder_progress(app->ui))) return 1;
    return (app->moving_item && app->held_icon.level != app->held_target.level) ||
        dock_gap_moving(&app->gap) ||
        memcmp(row_placement(app), app->target, sizeof(*app->placement)*row_count(app)) != 0;
}

static void reset_hover_label(App *app)
{
    if (app->label_pin_id) { app->label_pin_id = 0; app->gesture_redraw = 1; }
}

static DockRect hover_label_anchor(const App *app, int hovered)
{
    const DockPlacement *icon = &app->placement[hovered];
    DockRect anchor = {app->left+icon->x,app->top+icon->y,
        app->left+icon->x+icon->size,app->top+icon->y+icon->size};
    /* Use the fixed baseline and maximum inward growth. A wide label stays
       clear of every icon even while the hover shifts and the row moves. */
    if (app->edge == DOCK_EDGE_BOTTOM) anchor.top = anchor.bottom-app->settings.max_size;
    else if (app->edge == DOCK_EDGE_RIGHT) anchor.left = anchor.right-app->settings.max_size;
    else anchor.right = anchor.left+app->settings.max_size;
    return anchor;
}

int pin_label_text(const App *app, int index, char *label)
{
    const char *path = app->items[index].path, *first, *end;
    size_t length;
    end = path+strlen(path);
    while (end > path && (end[-1] == '/' || end[-1] == ':')) --end;
    first = end;
    while (first > path && first[-1] != '/' && first[-1] != ':') --first;
    length = end-first;
    if (!length || length >= PATH_CAP) return 0;
    memcpy(label,first,length); label[length] = 0;
    return 1;
}

static void label_slot_reset(LabelSlot *slot)
{
    free(slot->image.pixels);
    memset(slot,0,sizeof(*slot));
}

void label_slots_free(App *app)
{
    int i;
    for (i = 0; i < DOCK_MAX_ITEMS; ++i) label_slot_reset(&app->label_slot[i]);
}

static unsigned long ticks_us(const App *app, uint64_t ticks, ULONG n);

/* The slot of a pin's label, by pin so a reorder keeps it: its own, a free
   one, or one whose pin is gone. */
static LabelSlot *label_slot_for(App *app, uint32_t pin_id)
{
    LabelSlot *free_slot = NULL;
    int i, j;
    for (i = 0; i < DOCK_MAX_ITEMS; ++i) {
        LabelSlot *slot = &app->label_slot[i];
        if (slot->pin_id == pin_id) return slot;
        if (!free_slot && !slot->pin_id) free_slot = slot;
    }
    if (!free_slot) for (i = 0; i < DOCK_MAX_ITEMS && !free_slot; ++i) {
        for (j = 0; j < app->count && app->items[j].pin_id != app->label_slot[i].pin_id; ++j) ;
        if (j == app->count) free_slot = &app->label_slot[i];
    }
    if (!free_slot) free_slot = &app->label_slot[0];
    label_slot_reset(free_slot);
    free_slot->pin_id = pin_id;
    return free_slot;
}

/* (Re)makes item index's label in slot, its tip at tip (-1: the middle). */
static int build_label(App *app, LabelSlot *slot, int index, int tip)
{
    char text[PATH_CAP];
    DockImage image;
    uint64_t started = app->profile ? profile_clock() : 0;
    if (!pin_label_text(app,index,text) ||
        !dock_ui_label_image(app->ui,text,app->label_max_width,app->edge == DOCK_EDGE_BOTTOM,tip,&image))
        return 0;
    if (app->profile) {
        uint64_t ticks = profile_clock()-started;
        ++app->stats.label_builds; app->stats.label_build_ticks += ticks;
        if (ticks > app->stats.label_build_peak) app->stats.label_build_peak = ticks;
    }
    free(slot->image.pixels);
    slot->image = image;
    slot->tip = tip < 0 ? image.width/2 : tip;
    slot->stamp = ++app->label_stamp;
    return 1;
}

/* Item index's label slot with its picture made (tip in the middle), or
   NULL if it cannot be made. */
static LabelSlot *made_label(App *app, int index)
{
    LabelSlot *slot = label_slot_for(app,app->items[index].pin_id);
    if (!slot->image.pixels && !slot->tried) {
        slot->tried = 1;
        build_label(app,slot,index,-1);
    }
    return slot->image.pixels ? slot : NULL;
}

/* One label per idle tick, so a hover finds it made; 0 when all are. */
static int prebuild_label(App *app)
{
    int i;
    for (i = 0; i < app->count; ++i) {
        LabelSlot *slot = label_slot_for(app,app->items[i].pin_id);
        if (!slot->image.pixels && !slot->tried) { made_label(app,i); return 1; }
    }
    return 0;
}

/* Item index's label beside its icon p (canvas), at a fixed distance from
   the dock's edge: above it on the bottom edge with the tip on the icon's
   centre (moved only where the canvas edge pushes the label, 3 px steps),
   centred beside it on a side edge. */
static LabelSlot *place_label(App *app, int index, const DockPlacement *p, int *x, int *y)
{
    LabelSlot *slot = made_label(app,index);
    int max = app->settings.max_size, gap = DOCK_UI_LABEL_GAP;
    const DockImage *im;
    if (!slot) return NULL;
    im = &slot->image;
    if (app->edge == DOCK_EDGE_BOTTOM) {
        int center = p->x+p->size/2, tip;
        *x = dock_clamp(center-im->width/2,0,pip_visible_width(app)-im->width);
        *y = p->y+p->size-max-gap-im->height;
        tip = center-*x;
        if (tip-slot->tip >= 3 || slot->tip-tip >= 3) build_label(app,slot,index,tip);
    } else {
        *x = app->edge == DOCK_EDGE_RIGHT ? p->x+p->size-max-gap-im->width : p->x+max+gap;
        *y = dock_clamp(p->y+p->size/2-im->height/2,0,app->height-im->height);
    }
    return slot;
}

/* The pin whose label the next frame draws: the hovered one at once, none
   during gestures, menus and the Folder Stack. 1 when it changed. */
static int update_hover_label(App *app)
{
    int hovered = app->hovered;
    uint32_t pin = 0;
    if (app->label_max_width && hovered >= 0 && hovered < app->count && app->active &&
        IntuitionBase->FirstScreen == app->screen && app->pip_visible &&
        !app->gesture.active && !buttons_engaged(app,ANY_BUTTON) &&
        !amiga_drop_catcher_active(app->drop_catcher) && !dock_ui_busy(app->ui))
        pin = app->items[hovered].pin_id;
    if (pin == app->label_pin_id) return 0;
    app->label_pin_id = pin;
    return 1;
}

static int animate_row(App *app)
{
    DockPlacement *row = app->moving_item ? app->moving_placement : app->placement;
    /* The pin turns into the close button as far as the box is out, so
       both move together, opening and closing. */
    int morph = morph_step(dock_ui_folder_progress(app->ui));
    int changed = dock_edge_animate(&app->settings, app->edge, &app->animation,
        row, app->target, row_count(app));
    if (morph != app->morph) {
        app->morph = morph;
        changed = 1;
    }
    if (app->moving_item && app->held_icon.level != app->held_target.level)
        changed |= dock_animate_step(&app->settings, &app->held_animation,
            &app->held_icon, &app->held_target, 1);
    if (dock_gap_step(&app->settings, app->edge, &app->gap)) {
        show_gap(app);
        changed = 1;
    }
    return changed;
}

static void update_target(App *app)
{
    int x, y, inside;
    int catching = amiga_drop_catcher_active(app->drop_catcher);
    /* A still Folder Stack leaves the row to follow the pointer. */
    if (dock_ui_holds_dock(app->ui)) return;
    if (app->gesture.active && app->gesture.dragged && !app->gesture.cancelled) {
        DockGesture *gesture = &app->gesture;
        int count = row_count(app), zoom = !gesture->remove_armed;
        int slot = app->gesture.target_slot;
        if (app->moving_item && zoom) {
            DockPlacement gap;
            if (slot < 0) slot = app->moving_item-1;
            if (dock_edge_gap_layout(&app->settings, app->edge, count, app->width, app->height,
                    slot, gesture->x, gesture->y, zoom, app->target, &gap)) {
                app->held_target = (DockPlacement){0, app->settings.max_size-gap.size, gap.size, gap.level};
                open_gap(app, slot, &gap, app->moving_placement, count);
            }
        } else {
            dock_edge_layout(&app->settings, app->edge, count, app->width, app->height,
                gesture->x, gesture->y, zoom, app->target);
            if (app->moving_item) {
                app->held_target = (DockPlacement){0, app->settings.max_size-app->settings.base_size,
                    app->settings.base_size, 0};
                close_gap(app, count);
            }
        }
        app->hovered = -1;
        return;
    }
    if (app->snap_wait_motion) {
        if (IntuitionBase->FirstScreen == app->screen &&
            abs(app->screen->MouseX-app->snap_x) <= 4 && abs(app->screen->MouseY-app->snap_y) <= 4)
            return;
        app->snap_wait_motion = 0;
    }
    if (catching || panel_reaching(app)) {
        /* Keep the shown gap while the AppWindow message is in flight. */
        if (catching && !app->input_context.external_held && app->drop_preview_slot >= 0) return;
        /* Room only where the drop is caught: not over the label strip. */
        if (catching && app->input_context.external_held && app->input_context.external_dragged &&
            amiga_drop_catcher_contains(app->drop_catcher, app->screen->MouseX, app->screen->MouseY)) {
            int slot = dock_edge_insertion_slot(&app->settings, app->edge, app->count,
                app->width, app->height, app->screen->MouseX-app->left, app->screen->MouseY-app->top);
            DockPlacement gap;
            if (slot > app->count) slot = app->count;
            if (dock_edge_gap_layout(&app->settings, app->edge, app->count,
                    app->width, app->height, slot, 0, 0, 0, app->target, &gap)) {
                open_gap(app, slot, &gap, app->placement, app->count);
                app->drop_preview_slot = slot;
                app->hovered = -1;
                return;
            }
        }
        app->drop_preview_slot = app->displayed_drop_slot = -1;
        dock_edge_layout(&app->settings, app->edge, app->count, app->width, app->height,
            0, 0, 0, app->target);
        app->hovered = -1;
        /* The gap closes into its neighbour as the row closes up. */
        close_gap(app, app->count);
        if (animation_needed(app)) return;
        end_gap(app);
        if (catching) return;
    }
    inside = pointer_inside(app, &x, &y);
    dock_edge_layout(&app->settings, app->edge, app->count, app->width, app->height,
                x, y, inside, app->target);
    /* Hit-tests always correspond to the currently displayed frame. */
    app->hovered = inside ? input_hit_test(app, x, y) : -1;
    app->active = inside;
    /* Resolve Shell windows while the pointer rests on a running Shell pin,
       so its menu has a fresh target without a packet on the main task. */
    if (app->hovered >= 0 && app->hovered < app->count &&
        app->items[app->hovered].kind == PIN_SHELL && app->items[app->hovered].running) {
        uint64_t now = profile_clock();
        if (now >= app->shell_probe_at) {
            app->shell_probe_wanted = 1;
            app->shell_probe_at = now+app->clock_hz;
        }
    }
}

static void animation_finish(App *app)
{
    int step;
    for (step = 0; step < 64 && animation_needed(app); ++step)
        animate_row(app);
}

static void animation_profile_begin(App *app)
{
    if (app->profile && !app->settling && animation_needed(app)) {
        app->settling = 1; app->settle_started = profile_clock();
    }
}

static void animation_profile_end(App *app)
{
    if (app->profile && app->settling && !animation_needed(app)) {
        uint64_t ticks = profile_clock()-app->settle_started;
        app->settling = 0; ++app->stats.settles; app->stats.settle_ticks += ticks;
        if (ticks > app->stats.settle_peak) app->stats.settle_peak = ticks;
        if (app->stats.settle_samples < 16)
            app->stats.settle_ms[app->stats.settle_samples++] = (ULONG)(ticks*1000/app->clock_hz);
    }
}

static void animation_schedule(App *app)
{
    int flash_pending = app->flash_pin_id && profile_clock() < app->flash_deadline;
    int fast = animation_needed(app) || flash_pending || dock_ui_folder_pending(app->ui) ||
        app->redraw_due;
    /* Only Folder Stack icons to load: the next batch at once, not at the
       next field (an icon takes 15-50 ms to read). */
    int loading = dock_ui_folder_loading(app->ui) && !animation_needed(app) && !flash_pending;
    ULONG delay = loading ? 1000 : dock_ui_folder_frame_delay(app->ui);
    if (!fast) { animation_cancel(app); return; }
    if (!app->timer_open || app->timer_pending || app->vblank.armed || app->timer_failed) return;
    if (app->vblank_open) {
        /* The curves count 20 ms ticks: follow the display only while its
           fields measure 19-21 ms, so 60 Hz modes keep the timer. Checked
           every 50 fields, so a screen mode change is noticed. */
        ULONG fields = app->vblank.fields-app->vblank_check_field;
        if (fields >= 50) {
            uint64_t now = profile_clock();
            uint64_t field_us = (now-app->vblank_check_at)*1000000/app->clock_hz/fields;
            app->vblank_rate_ok = field_us >= 19000 && field_us <= 21000;
            app->vblank_check_field += fields; app->vblank_check_at = now;
        }
    }
    /* Zoom ticks and Folder Stack motion frames (timed, 4 ms requests)
       both follow the display. */
    if (fast && !loading && delay <= 20000 && app->vblank_open && app->vblank_rate_ok && !app->no_vsync) {
        /* One tick per display field. A field that passes before the read
           below only delays the tick by one field. */
        app->vblank.armed = 1;
        app->vblank_field = app->vblank.fields;
        app->vblank_armed_at = profile_clock();
        return;
    }
    app->timer_io->tr_node.io_Command = TR_ADDREQUEST;
    app->timer_io->tr_node.io_Flags = 0;
    app->timer_io->tr_time.tv_secs = 0;
    app->timer_io->tr_time.tv_micro = delay;
    SendIO((struct IORequest *)app->timer_io);
    app->timer_pending = 1;
}

void animation_cancel(App *app)
{
    app->vblank.armed = 0;
    if (!app->timer_pending) return;
    if (!CheckIO((struct IORequest *)app->timer_io)) AbortIO((struct IORequest *)app->timer_io);
    WaitIO((struct IORequest *)app->timer_io);
    app->timer_pending = 0;
    SetSignal(0, 1UL<<app->timer_port->mp_SigBit);
}

static int animation_step(App *app)
{
    LONG error = 0;
    int closed, held;
    if (app->vblank.armed && (app->vblank.fields != app->vblank_field ||
            profile_clock()-app->vblank_armed_at > app->clock_hz*3/50)) {
        /* No field for three periods: the interrupt is off; use the timer. */
        if (app->vblank.fields == app->vblank_field) app->vblank_rate_ok = 0;
        app->vblank.armed = 0;
    } else {
        if (!app->timer_pending || !CheckIO((struct IORequest *)app->timer_io)) return 0;
        error = WaitIO((struct IORequest *)app->timer_io);
        app->timer_pending = 0;
    }
    if (error) {
        app->timer_failed = 1;
        app->flash_pin_id = 0;
        dock_ui_finish_folder_motion(app->ui);
        sync_input_ui(app);
        Signal(FindTask(NULL),1UL<<app->timer_port->mp_SigBit);
        animation_finish(app);
        return 1;
    }
    if (app->profile) app->stats.field_seen = profile_clock();
    app->field_pass = 1;
    held = dock_ui_holds_dock(app->ui);
    closed = dock_ui_folder_step(app->ui);
    if (app->pip_dump[0]) dump_folder_box(app);
    /* The entrance ended: presses on the dock count again. */
    if (closed || held != dock_ui_holds_dock(app->ui)) {
        sync_input_ui(app);
        Signal(FindTask(NULL),1UL<<app->timer_port->mp_SigBit);
    }
    if (animation_needed(app)) closed |= animate_row(app);
    return closed;
}

void live_cancel(App *app)
{
    if (!app->live_pending) return;
    if (!CheckIO((struct IORequest *)app->live_io)) AbortIO((struct IORequest *)app->live_io);
    WaitIO((struct IORequest *)app->live_io);
    app->live_pending = 0;
    SetSignal(0, 1UL<<app->live_port->mp_SigBit);
}

static void live_schedule(App *app)
{
    ULONG interval;
    int held, fast;
    if (!app->live_open) return;
    /* A button held on another screen (a game's fire button) moves nothing
       behind the dock: the fast rate would only wake the loop 60 times a
       second to find PiP hidden. */
    held = IntuitionBase->FirstScreen == app->screen &&
        buttons_engaged(app,ANY_BUTTON) && !native_menu_held(app);
    /* While a native menu that does not cover the dock is up, its
       windows are watched each field: one can open over the dock later
       (a pop-up menu, a long menu, a submenu; on AmigaOS 3.x also
       MagicMenu's boxes after the button is released). */
    fast = animation_needed(app) || (held && !app->input_context.local_motion) ||
        ((app->caps.menu_windows ? native_menu_held(app) : app->menu_decided) &&
            app->menu.hides != 1 && (app->pip_visible || app->menu.hides == 2) &&
            IntuitionBase->FirstScreen == app->screen);
    /* On Magellan, give a held button the fast capture rate once the
       backdrop moves or there is dock artwork following the gesture. */
    if (!fast && held && app->input_context.local_motion) {
        int radius = DOCK_DRAG_SAMPLE_RADIUS;
        int x = app->screen->MouseX-app->left, y = app->screen->MouseY-app->top;
        fast = app->gesture.active || app->backdrop_moving ||
            (app->input_context.external_held && app->input_context.external_dragged &&
                x >= -radius && x < app->width+radius && y >= -radius && y < app->height+radius);
    }
    if (!held) app->backdrop_moving = 0;
    interval = fast ? 10000 : held ? 33333 : 100000;
    if (app->live_pending && interval < app->live_interval) live_cancel(app);
    if (app->live_pending) return;
    app->live_io->tr_node.io_Command = TR_ADDREQUEST;
    app->live_io->tr_node.io_Flags = 0;
    app->live_io->tr_time.tv_secs = 0;
    /* timer.device rounds a request up: 10 ms gave 17 ms between motion
       polls on Coffin (20 ms gave 28.6 ms), close to one field. */
    app->live_io->tr_time.tv_micro = interval;
    app->live_interval = interval;
    app->live_fast = fast;
    SendIO((struct IORequest *)app->live_io); app->live_pending = 1;
}

static int live_due(App *app)
{
    if (!app->live_pending || !CheckIO((struct IORequest *)app->live_io)) return 0;
    app->live_pending = 0;
    if (WaitIO((struct IORequest *)app->live_io)) {
        app->failed = 1; strcpy(app->surface_error, "Live background timer failed.");
        return 0;
    }
    if (app->profile) {
        uint64_t now = profile_clock();
        if (app->live_fast && app->stats.motion_last) {
            ++app->stats.motion_polls; app->stats.motion_ticks += now-app->stats.motion_last;
        }
        app->stats.motion_last = now;
    }
    return 1;
}

static void drop_catcher_flags(App *app, unsigned int flags)
{
    if (flags & AMIGA_DROP_SCANNED) ++app->stats.desktop_scans;
    if (flags & (AMIGA_DROP_STARTED|AMIGA_DROP_RESTORED)) ++app->stats.shape_updates;
    if (flags & AMIGA_DROP_STARTED) {
        /* The receiver backfill restores the underlying pixels while
           Layers exposes the region. No app-side layer access is needed. */
        app->drag_reference = 0;
    }
    if (flags & AMIGA_DROP_ERROR) {
        app->failed = 1;
        strcpy(app->surface_error, "Cannot restore the external drop surface.");
    }
    /* The native receiver has no artwork. Reshaping it does not change
       the PiP frame. Changes to the insertion slot or drag mask redraw it. */
}

/* Where the armed receiver lies, for the input handler (empty without). */
static void publish_receiver(App *app)
{
    InputContext *input = &app->input_context;
    int left = 0, top = 0, right = 0, bottom = 0;
    if (amiga_drop_catcher_armed(app->drop_catcher))
        amiga_drop_catcher_rect(app->drop_catcher, &left, &top, &right, &bottom);
    if (input->receiver_left == left && input->receiver_top == top &&
        input->receiver_right == right && input->receiver_bottom == bottom) return;
    Disable();
    input->receiver_left = left; input->receiver_top = top;
    input->receiver_right = right; input->receiver_bottom = bottom;
    Enable();
}

static void update_drop_catcher(App *app)
{
    struct Screen *screen;
    ULONG serial, wheel;
    int x, y, held, dragged, cancelled, up_x, up_y, up_known;
    unsigned int flags;
    publish_receiver(app);
    if (!app->drop_catcher) return;
    Disable();
    serial = app->input_context.external_serial;
    screen = app->input_context.external_screen;
    x = app->input_context.external_x; y = app->input_context.external_y;
    held = app->input_context.external_held;
    dragged = app->input_context.external_dragged;
    cancelled = app->input_context.external_cancelled;
    up_known = app->input_context.external_up_known;
    up_x = app->input_context.external_up_x; up_y = app->input_context.external_up_y;
    wheel = app->input_context.wheel_serial;
    Enable();
    if (cancelled || app->gesture.active || app->input_context.held || dock_ui_busy(app->ui))
        flags = amiga_drop_catcher_cancel(app->drop_catcher);
    else {
        uint64_t now = profile_clock();
        flags = 0;
        if (wheel != app->wheel_seen && !held)
            flags = amiga_drop_catcher_wheel(app->drop_catcher, now, app->clock_hz);
        flags |= amiga_drop_catcher_update(app->drop_catcher, serial, screen, x, y, held, dragged,
            up_known, up_x, up_y, PeekQualifier(), now, app->clock_hz);
    }
    app->wheel_seen = wheel;
    drop_catcher_flags(app, flags);
    publish_receiver(app);
}

/* The main loop blocks (the status worker is waited for at exit): hide
   PiP and let input pass through. The next loop pass presents PiP again. */
void ui_blocking(void *context, int blocking)
{
    App *app = (App *)context;
    if (!blocking) return;
    interaction_cancel(app);
    amiga_pip_suspend(app->pip); app->pip_visible = 0; input_publish(app);
}

static const char *shot_drawer(const App *app);

static void hide_for_capture(void *context) { ui_blocking(context,1); }
static void show_after_capture(void *context)
{
    App *app = context;
    app->pip_visible = amiga_pip_resume(app->pip);
}

/* LAmiga+LShift+4: a screen capture, on the dock's screen. */
static void take_capture(App *app)
{
    extern volatile ULONG dock_capture_presses;
    static ULONG seen;
    const InputSnapshot *s;
    AmigaCaptureDock dock = {0};
    const char *error = NULL;
    int status, i;
    if (dock_capture_presses == seen) return;
    seen = dock_capture_presses;
    if (IntuitionBase->FirstScreen != app->screen || app->resetting) return;
    interaction_cancel(app);
    s = app->input_context.active;
    if (app->pip && app->pip_visible && s) {
        dock.pixels = amiga_pip_front_buffer(app->pip);
        dock.stride = amiga_pip_stride(app->pip);
        dock.left = app->left; dock.top = app->top;
        dock.width = app->width; dock.height = app->height;
        dock.panel = (DockRect){s->left+s->panel.left,s->top+s->panel.top,
            s->left+s->panel.right,s->top+s->panel.bottom};
        for (i = 0; i < s->count; ++i) {
            const DockImage *im = s->image[i];
            int x = s->left+s->placement[i].x, y = s->top+s->placement[i].y;
            if (x < dock.panel.left) dock.panel.left = x;
            if (y < dock.panel.top) dock.panel.top = y;
            if (x+im->width > dock.panel.right) dock.panel.right = x+im->width;
            if (y+im->height > dock.panel.bottom) dock.panel.bottom = y+im->height;
        }
        dock.hide = hide_for_capture;
        dock.show = show_after_capture;
        dock.context = app;
    }
    /* No press or menu of the dock's own while the capture has the screen. */
    input_attach_screen(app,NULL);
    status = amiga_capture_run(app->screen,&dock,app->window,shot_drawer(app),&error);
    input_attach_screen(app,app->screen);
    seen = dock_capture_presses;
    if (status < 0) message(error);
}

/* One cache level per pixel from Size to the zoom size, within limits. */
static int zoom_levels(int base_size, int max_size)
{
    int levels = max_size-base_size+1;
    return levels < 2 ? 2 : levels > DOCK_MAX_LEVELS ? DOCK_MAX_LEVELS : levels;
}

static int displayed_scale(const App *app);

/* The settings Save stores for a draft at this Size, and the scale it saves
   (0 keeps the pixel zoom). Returns 0 when the zoom exceeds 192 px. */
static int draft_settings(const App *app, const DockUIPrefs *draft, int size,
                          DockSettings *out, int *scale)
{
    const DockSettings *previous = &app->settings;
    DockSettings next = *previous;
    int percent = draft->scale_percent;
    next.base_size = size;
    next.max_size = dock_scaled_size(size,percent);
    if (!app->scale_percent && size == previous->base_size && percent == displayed_scale(app) &&
        next.max_size != previous->max_size) {
        /* Some large pixel sizes cannot be represented by a two-decimal factor. */
        next.max_size = previous->max_size;
        percent = 0;
    }
    if (next.max_size > DOCK_MAX_ICON_SIZE) return 0;
    /* Unchanged sizes keep their levels, which may come from --levels. */
    if (next.base_size != previous->base_size || next.max_size != previous->max_size)
        next.levels = zoom_levels(next.base_size,next.max_size);
    *out = next;
    if (scale) *scale = percent;
    return 1;
}

/* Whether the draft's row fits its edge and its cache fits the budget, with
   the clock pin the draft adds. One it takes away still counts: Save opens
   the surface at the new size with it, then removes it. */
static int draft_fits(const App *app, const DockUIPrefs *draft, const DockSettings *s)
{
    int count = app->count+(draft->clock && clock_index(app) < 0);
    return draft->edge >= DOCK_EDGE_BOTTOM && draft->edge <= DOCK_EDGE_RIGHT &&
        dock_items_fit(s,count,viewport_limit(app,(DockEdge)draft->edge));
}

/* The largest Size that Save accepts for the draft's Scale and edge; 0 when
   not even the least fits. */
int ui_fit(void *context, const DockUIPrefs *draft)
{
    const App *app = (const App *)context;
    DockSettings s;
    int size;
    for (size = DOCK_MAX_ICON_SIZE; size >= DOCK_MIN_ICON_SIZE; --size)
        if (draft_settings(app,draft,size,&s,NULL) && draft_fits(app,draft,&s)) return size;
    return 0;
}

/* The saved preferences as Settings shows them. */
static const char *shot_drawer(const App *app)
{
    return app->prefs.screenshots[0] ? app->prefs.screenshots : DOCK_SHOT_DRAWER;
}

DockUIPrefs current_ui_prefs(const App *app)
{
    DockUIPrefs prefs = {app->settings.base_size,displayed_scale(app),app->edge,
        clock_index(app) >= 0,clock_seconds(),clock_face(),""};
    strcpy(prefs.screenshots,shot_drawer(app));
    return prefs;
}

static int animation_open(App *app)
{
    struct EClockVal clock;
    app->timer_port = CreateMsgPort();
    if (!app->timer_port) return 0;
    app->timer_io = (struct timerequest *)CreateIORequest(app->timer_port, sizeof(struct timerequest));
    if (!app->timer_io || OpenDevice((STRPTR)TIMERNAME, UNIT_MICROHZ, (struct IORequest *)app->timer_io, 0)) return 0;
    app->timer_open = 1;
    TimerBase = app->timer_io->tr_node.io_Device;
    app->clock_hz = ReadEClock(&clock);
    app->started = ((uint64_t)clock.ev_hi<<32) | clock.ev_lo;
    app->vblank_bit = AllocSignal(-1);
    if (app->vblank_bit >= 0) {
        app->vblank.task = FindTask(NULL);
        app->vblank.mask = 1UL<<app->vblank_bit;
        app->vblank_interrupt.is_Node.ln_Type = NT_INTERRUPT;
        app->vblank_interrupt.is_Node.ln_Name = (char *)"DockAwesome vblank";
        app->vblank_interrupt.is_Data = &app->vblank;
        app->vblank_interrupt.is_Code = (void (*)())dock_vblank_entry;
        AddIntServer(INTB_VERTB,&app->vblank_interrupt);
        app->vblank_open = 1;
        amiga_pip_flip_at_vblank(app->pip,&app->vblank.flip_register,&app->vblank.flip_buffer);
        app->vblank_check_at = profile_clock(); app->vblank_check_field = app->vblank.fields;
    }
    app->stats.min_ticks = UINT64_MAX;
    {
        app->live_port = CreateMsgPort();
        if (app->live_port)
            app->live_io = (struct timerequest *)CreateIORequest(app->live_port, sizeof(struct timerequest));
        if (app->live_io && !OpenDevice((STRPTR)TIMERNAME, UNIT_MICROHZ,
                (struct IORequest *)app->live_io, 0)) app->live_open = 1;
        if (!app->live_open) return 0;
    }
    return app->clock_hz != 0;
}

/* Microseconds per event for a tick total over n events; 0 when n is 0. */
static unsigned long ticks_us(const App *app, uint64_t ticks, ULONG n)
{
    return n ? (unsigned long)(ticks*1000000/app->clock_hz/n) : 0;
}

static void profile_report(App *app)
{
    uint64_t elapsed;
    ULONG elapsed_ms, any;
    if (!app->profile || !app->timer_open || !app->clock_hz) return;
    elapsed = profile_clock()-app->started;
    elapsed_ms = (ULONG)(elapsed*1000/app->clock_hz);
    any = app->frames ? 1 : 0;
    printf("DockAwesome profile: backend=%s depth=%d canvas=%dx%d icons=%d\n"
           "elapsed_ms=%lu wakeups=%lu redraws=%lu render_us_avg=%lu min=%lu max=%lu\n"
           "compose_us_avg=%lu present_us_avg=%lu conversion_us_avg=%lu upload_us_avg=%lu\n"
           "Timing includes composition, conversion and OS upload; not CPU utilization.\n",
           app->renderer.pixels ? app->renderer.pixels->name : "none",
           amiga_display_depth(app->display), app->width, app->height, app->count,
           (unsigned long)elapsed_ms, (unsigned long)app->stats.wakes, (unsigned long)app->frames,
           ticks_us(app,app->stats.render_ticks,app->frames),
           ticks_us(app,app->stats.min_ticks,any), ticks_us(app,app->stats.max_ticks,any),
           ticks_us(app,app->stats.render_ticks-app->stats.present_ticks,app->frames),
           ticks_us(app,app->stats.present_ticks,app->frames),
           ticks_us(app,app->stats.conversion_ticks,app->frames),
           ticks_us(app,app->stats.upload_ticks,app->frames));
    fflush(stdout);
    {
        uint64_t canvas = (uint64_t)app->width*app->height;
        printf("Idle passes: count=%lu us_avg=%lu (woken, nothing drawn, no live tick)\n",
            (unsigned long)app->stats.idle_passes,
            ticks_us(app,app->stats.idle_ticks,app->stats.idle_passes));
        printf("Damage: frames=%lu full=%lu compose_pixels_avg=%lu%% conversion_pixels_avg=%lu%%\n",
            (unsigned long)app->stats.damage_frames, (unsigned long)app->stats.damage_full,
            (unsigned long)(app->stats.damage_frames && canvas ?
                app->stats.compose_pixels*100/(canvas*app->stats.damage_frames) : 0),
            (unsigned long)(app->stats.conversion_frames && canvas ?
                app->stats.conversion_pixels*100/(canvas*app->stats.conversion_frames) : 0));
    }
    printf("Frame pacing: one_field=%lu same_field=%lu stalled=%lu vsync=%d retire_waits=%lu retire_defers=%lu\n",
        (unsigned long)app->stats.pace_one, (unsigned long)app->stats.pace_same,
        (unsigned long)app->stats.pace_stall, app->vblank_open && !app->no_vsync,
        (unsigned long)app->stats.retire_waits, (unsigned long)app->stats.retire_defers);
    if (app->stats.stall_logged) {
        ULONG n;
        printf("Stalls (fields/render_us/present_us/gap_us):");
        for (n = 0; n < app->stats.stall_logged; ++n)
            printf(" %u/%u/%u/%u",app->stats.stall_log[n].fields,app->stats.stall_log[n].render_us,
                app->stats.stall_log[n].present_us,app->stats.stall_log[n].gap_us);
        printf("\n");
    }
    if (app->stats.traced) {
        ULONG n;
        printf("Frame trace (fields tick level wake_us compose_us block_us convert_us upload_us kpx done_us pass_us peak_us):\n");
        for (n = 0; n < app->stats.traced; ++n)
            printf(" %u %u %u %u %u %u %u %u %u %u %u %u\n",app->stats.trace[n].fields,app->stats.trace[n].tick,
                app->stats.trace[n].level,app->stats.trace[n].wake_us,app->stats.trace[n].compose_us,
                app->stats.trace[n].block_us,app->stats.trace[n].convert_us,app->stats.trace[n].upload_us,
                app->stats.trace[n].kpixels,app->stats.trace[n].done_us,app->stats.trace[n].pass_us,
                app->stats.trace[n].peak_us);
    }
    if (app->stats.label_builds)
        printf("Overlay labels made: %lu, us avg=%lu peak=%lu\n",(unsigned long)app->stats.label_builds,
            ticks_us(app,app->stats.label_build_ticks,app->stats.label_builds),
            ticks_us(app,app->stats.label_build_peak,1));
    if (app->stats.long_passes) {
        ULONG n;
        int k;
        printf("Long passes (total: before-input input target polls label draw after, us):\n");
        for (n = 0; n < app->stats.long_passes; ++n) {
            printf(" %u:",app->stats.long_pass[n].total_us);
            for (k = 0; k < 7; ++k) printf(" %u",app->stats.long_pass[n].seg_us[k]);
            printf("\n");
        }
    }
    printf("Dock frames during Folder Stack motion: %lu, us_avg=%lu\n",
        (unsigned long)app->stats.folder_dock_draws,
        ticks_us(app,app->stats.folder_dock_ticks,app->stats.folder_dock_draws));
    {
        int stacks = 0, pending = 0, i;
        /* Open Folder stacks show no box: not read ahead, not counted. */
        for (i = 0; i < app->count; ++i) if (stack_box(&app->items[i])) {
            ++stacks;
            pending += app->items[i].prefetch;
        }
        printf("Folder Stack prefetch: stacks=%d pending=%d reads=%lu cache=%d/%d evicted=%lu\n",
            stacks,pending,(unsigned long)app->stats.prefetch_reads,app->stats.cache_used,
            app->stats.cache_capacity,app->stats.cache_evicted);
    }

    if (app->damage_check)
        printf("Damage check: frames=%lu compose_mismatch=%lu convert_mismatch=%lu\n",
            (unsigned long)app->stats.check_frames, (unsigned long)app->stats.compose_mismatch,
            (unsigned long)app->stats.convert_mismatch);
    printf("Workbench programs: polls=%lu changes=%lu roundtrip_us_avg=%lu max=%lu native_menu_hides=%lu\n",
        (unsigned long)app->stats.program_polls, (unsigned long)app->stats.program_changes,
        ticks_us(app,app->stats.program_poll_ticks,app->stats.program_polls),
        ticks_us(app,app->stats.program_poll_peak,1), (unsigned long)app->stats.menu_suspends);
    printf("Status queries: programs=%lu drawers=%lu documents=%lu window_events=%lu native_notify=%d\n",
        (unsigned long)app->stats.program_checks,(unsigned long)app->stats.drawer_checks,
        (unsigned long)app->stats.document_checks,(unsigned long)app->stats.status_events,!!app->status_notify);
    printf("Input: downs=%lu ups=%lu right_seen=%lu right_icons=%lu right_ambiguous=%lu ambiguous_pass=%lu overflow_pass=%lu\n",
        (unsigned long)app->input_context.downs, (unsigned long)app->input_context.ups,
        (unsigned long)app->input_context.right_seen, (unsigned long)app->input_context.right_icons,
        (unsigned long)app->input_context.right_ambiguous,
        (unsigned long)app->input_context.ambiguous, (unsigned long)app->input_context.overflow);
    printf("Workbench drops: messages=%lu arguments=%lu added=%lu reordered=%lu bad_paths=%lu\n",
        (unsigned long)app->stats.drop_messages, (unsigned long)app->stats.drop_arguments,
        (unsigned long)app->stats.drop_added, (unsigned long)app->stats.drop_reordered,
        (unsigned long)app->stats.drop_bad_paths);
    printf("Workbench desktop selection scans: %lu\n",(unsigned long)app->stats.desktop_scans);
    fflush(stdout);
    {
        int sample;
        printf("Animation settle_ms: count=%lu avg=%lu max=%lu samples=",
            (unsigned long)app->stats.settles,
            (unsigned long)(app->stats.settles ? app->stats.settle_ticks*1000/app->clock_hz/app->stats.settles : 0),
            (unsigned long)(app->stats.settle_peak*1000/app->clock_hz));
        for (sample = 0; sample < app->stats.settle_samples; ++sample)
            printf("%s%lu", sample ? "," : "", (unsigned long)app->stats.settle_ms[sample]);
        puts(" (main-task target update through final present; includes retargeting)");
        fflush(stdout);
    }
    printf("PiP drag image: frames=%lu peak_pixels=%lu (painted over the dock)\n",
        (unsigned long)app->stats.drag_reveal_frames,(unsigned long)app->stats.drag_reveal_peak);
    printf("PiP popup reveal: frames=%lu\n",(unsigned long)app->stats.popup_reveal_frames);
    printf("PiP dialog reveal: frames=%lu\n",(unsigned long)app->stats.dialog_reveal_frames);
    printf("PiP2: layer_busy=%lu motion_polls=%lu motion_interval_us_avg=%lu\n",
        (unsigned long)app->stats.layer_busy,(unsigned long)app->stats.motion_polls,
        ticks_us(app,app->stats.motion_ticks,app->stats.motion_polls));
    {
        AmigaDropCatcherStats drop = amiga_drop_catcher_stats(app->drop_catcher);
        printf("PiP receiver: arms=%lu disarms=%lu presses_armed=%lu presses_unarmed=%lu\n",
            drop.arms,drop.disarms,drop.presses_armed,drop.presses_unarmed);
    }
    printf("PiP2 capture: changed=%lu us_avg=%lu unchanged=%lu us_avg=%lu\n",
        (unsigned long)app->stats.capture_changed,
        ticks_us(app,app->stats.capture_changed_ticks,app->stats.capture_changed),
        (unsigned long)(app->stats.source_polls-app->stats.capture_changed),
        ticks_us(app,app->stats.capture_ticks-app->stats.capture_changed_ticks,
            app->stats.source_polls-app->stats.capture_changed));
    printf("PiP2: polls=%lu source_changes=%lu front_requests=%lu capture_compare_us_avg=%lu decode_us_avg=%lu changed_px_avg=%lu\n",
        (unsigned long)app->stats.source_polls, (unsigned long)app->stats.source_changes,
        (unsigned long)app->stats.front_requests,
        ticks_us(app,app->stats.capture_ticks,app->stats.source_polls),
        ticks_us(app,app->stats.decode_ticks,app->stats.source_changes),
        app->stats.source_changes ? (unsigned long)(app->stats.source_pixels/app->stats.source_changes) : 0UL);
    fflush(stdout);
    printf("PiP shape: updates=%lu rects=%lu rects_peak=%lu\n",
        (unsigned long)app->stats.shape_updates, (unsigned long)app->stats.shape_rects,
        (unsigned long)app->stats.shape_rects_peak);
    fflush(stdout);
    printf("Drawn drag pin: opens=%lu places=%lu vblank_waits=%lu failures=%lu last=%ld,%ld %ldx%ld visible=%d\n",
        (unsigned long)app->stats.bob_opens, (unsigned long)app->stats.bob_places,
        (unsigned long)app->stats.bob_waits, (unsigned long)app->stats.bob_failures,
        (long)app->stats.bob_last[0], (long)app->stats.bob_last[1], (long)app->stats.bob_last[2],
        (long)app->stats.bob_last[3], pip_visible_width(app));
    fflush(stdout);
    clock_profile(app);
}

static void profile_close(App *app)
{
    animation_cancel(app);
    if (app->vblank_open) {
        /* The server must be gone before the task and App go away. */
        amiga_pip_flip_at_vblank(app->pip,NULL,NULL);
        RemIntServer(INTB_VERTB,&app->vblank_interrupt);
        app->vblank_open = 0;
    }
    if (app->vblank_bit >= 0) { FreeSignal(app->vblank_bit); app->vblank_bit = -1; }
    live_cancel(app);
    if (app->live_open) CloseDevice((struct IORequest *)app->live_io);
    if (app->live_io) DeleteIORequest((struct IORequest *)app->live_io);
    if (app->live_port) DeleteMsgPort(app->live_port);
    app->live_open = 0;
    if (app->timer_open) CloseDevice((struct IORequest *)app->timer_io);
    if (app->timer_io) DeleteIORequest((struct IORequest *)app->timer_io);
    if (app->timer_port) DeleteMsgPort(app->timer_port);
    TimerBase = NULL;
}

static DockOverlay running_dot(const App *app, const DockPlacement *icon)
{
    #define DOT(a) 175,179,188,a
    static unsigned char pixels[] = {
        DOT(32), DOT(210), DOT(32),
        DOT(210), DOT(255), DOT(210),
        DOT(32), DOT(210), DOT(32)
    };
    #undef DOT
    static const DockImage dot = {3,3,pixels};
    int inset = (app->settings.base_size-2*DOCK_ICON_INSET+4)/9;
    int x = icon->x+icon->size/2-dot.width/2;
    int y = icon->y+icon->size/2-dot.height/2;
    if (inset < 2) inset = 2;
    inset += DOCK_DESKTOP_GAP+app->settings.edge_padding;
    if (app->edge == DOCK_EDGE_BOTTOM) y = app->height-1-inset-dot.height/2;
    else if (app->edge == DOCK_EDGE_RIGHT) x = app->width-1-inset-dot.width/2;
    else x = inset-dot.width/2;
    return (DockOverlay){&dot,x,y,0};
}

/* A capsule from (ax,ay) to (bx,by) with radius r contains (x,y); no
   division: the perpendicular test compares cross^2 with r^2*length^2. */
static int in_capsule(int x, int y, int ax, int ay, int bx, int by, int r)
{
    long dx = bx-ax, dy = by-ay, px = x-ax, py = y-ay;
    long dot = px*dx+py*dy, length = dx*dx+dy*dy, cross = px*dy-py*dx;
    if (dot <= 0) return px*px+py*py <= (long)r*r;
    if (dot >= length) { px = x-bx; py = y-by; return px*px+py*py <= (long)r*r; }
    return (int64_t)cross*cross <= (int64_t)r*r*length;
}

/* While the Folder Stack is open its pin becomes a close button, as in the
   macOS Dock: smoked glass a little smaller than an icon (the cache scales
   it to 90%, since it fits any artwork to the box), with a light rim and a
   thin, soft white chevron toward the screen edge. It is drawn at the zoom
   size with 4x4 samples per pixel and built into a cache like any icon, so
   it zooms and filters like the others. Built with the surface: a 256 px
   source took 2.3 s on the 68080 and stalled the first Folder Stack
   opening. Each surface opening reuses it while the icon sizes, cache
   limit and edge it was built for are unchanged, and frees it when no pin
   is a stack. */
void stack_button_build(App *app)
{
    enum { SURFACE = 44, SURFACE_ALPHA = 176, RIM = 132, RIM_ALPHA = 220, MARK = 212 };
    int n = app->settings.max_size, s16 = n*8; /* positions in 1/8 px */
    int radius = s16*22/100, rim = s16/40 > 8 ? s16/40 : 8, stroke = s16*26/1000;
    /* The chevron for a bottom dock ("v"), as percentages of the size. */
    int ax = 36, ay = 44, bx = 50, by = 58, cx = 64, cy = 44, x, y, ok;
    DockImage source = {n,n,NULL};
    const DockSettings *built = &app->button_settings, *now = &app->settings;
    for (x = 0; x < app->count && !app->items[x].stack; ++x) {}
    if (x == app->count) { dock_cache_free(&app->stack_button); return; }
    if (app->stack_button.levels && app->button_edge == app->edge &&
        built->base_size == now->base_size && built->max_size == now->max_size &&
        built->levels == now->levels && built->cache_limit == now->cache_limit) return;
    dock_cache_free(&app->stack_button);
    if (app->edge != DOCK_EDGE_BOTTOM) {
        /* ">" for a right dock, "<" for a left one: transpose, then mirror. */
        int t;
        t = ax; ax = ay; ay = t; t = bx; bx = by; by = t; t = cx; cx = cy; cy = t;
        if (app->edge == DOCK_EDGE_LEFT) { ax = 100-ax; bx = 100-bx; cx = 100-cx; }
    }
    ax = ax*s16/100; ay = ay*s16/100; bx = bx*s16/100; by = by*s16/100; cx = cx*s16/100; cy = cy*s16/100;
    if (!(source.pixels = malloc((size_t)n*n*4))) return;
    for (y = 0; y < n; ++y) for (x = 0; x < n; ++x) {
        unsigned char *p = source.pixels+((size_t)y*n+x)*4;
        int square = 0, inner = 0, mark = 0, sx, sy, c;
        unsigned int alpha;
        for (sy = 0; sy < 4; ++sy) for (sx = 0; sx < 4; ++sx) {
            int px = x*8+1+2*sx, py = y*8+1+2*sy, k;
            for (k = 0; k < 2; ++k) {
                /* The rounded square, then the same inset by the rim. */
                int edge = k ? rim : 0, far = s16-edge, r = radius-edge;
                int dx = px < edge+r ? edge+r-px : px >= far-r ? px-(far-r) : 0;
                int dy = py < edge+r ? edge+r-py : py >= far-r ? py-(far-r) : 0;
                if (px >= edge && py >= edge && px < far && py < far &&
                    dx*dx+dy*dy <= r*r) { if (k) ++inner; else ++square; }
            }
            mark += in_capsule(px,py,ax,ay,bx,by,stroke) || in_capsule(px,py,bx,by,cx,cy,stroke);
        }
        /* Premultiplied: glass, its rim, then the opaque mark over both. */
        alpha = (SURFACE_ALPHA*inner+RIM_ALPHA*(square-inner))*(16-mark)/16+255*mark;
        for (c = 0; c < 3; ++c) {
            unsigned int base = SURFACE+(c == 2 ? 4 : 0), value;
            value = (base*SURFACE_ALPHA*inner+RIM*RIM_ALPHA*(square-inner))*(16-mark)/16+
                MARK*255*mark;
            p[c] = (unsigned char)(alpha ? (value+alpha/2)/alpha : 0);
        }
        p[3] = (unsigned char)((alpha+8)/16);
    }
    ok = dock_cache_build_scaled(&app->stack_button,&source,&app->settings,230);
    free(source.pixels);
    if (!ok) dock_cache_free(&app->stack_button);
    else { app->button_settings = app->settings; app->button_edge = app->edge; }
}

/* The open stack pin's image t/256 of the way from its icon to the close
   button (t a quarter step): alpha weighted, so soft edges do not darken.
   Full progress uses the button. */
static const DockCache *stack_morph(App *app, const DockCache *icon, int level, int t)
{
    const DockImage *a, *b;
    MorphSlot *slot;
    int i, n;
    /* Without a blend, show whichever image is nearer. */
    const DockCache *nearer = t >= 128 ? &app->stack_button : icon;
    if (t <= 0 || t >= 256 || (t&63) || level < 0 || level >= icon->levels ||
        level >= app->stack_button.levels) return nearer;
    a = &icon->image[level]; b = &app->stack_button.image[level];
    if (a->width != b->width || a->height != b->height ||
        a->width > DOCK_MAX_ICON_SIZE || a->height > DOCK_MAX_ICON_SIZE) return nearer;
    slot = &app->morph_slot[t/64-1];
    /* Kept from an earlier opening or redraw: its unchanged stamp leaves
       the pin's slot undamaged when nothing else changed. */
    if (slot->cache.stamp && slot->level == level &&
        slot->icon == icon->stamp && slot->button == app->stack_button.stamp)
        return &slot->cache;
    if (!slot->pixels && !(slot->pixels = malloc((size_t)DOCK_MAX_ICON_SIZE*DOCK_MAX_ICON_SIZE*4)))
        return nearer;
    if (slot->cache.levels) free(slot->cache.runs[slot->cache.levels-1]);
    memset(&slot->cache,0,sizeof(slot->cache));
    {
        /* Whole words (RGBA, big-endian), two channels per multiply. The
           colour weight of a, wa/(wa+wb) in 1/256, depends only on the two
           alphas: one divide per alpha pair, kept while the next pixel has
           the same pair (the button's glass is one alpha almost everywhere).
           Bytes and three divides per pixel took 5 ms for a 68 px pin on
           the 68080 and cost the Folder Stack's entrance a frame. */
        const uint32_t *pa = (const uint32_t *)a->pixels, *pb = (const uint32_t *)b->pixels;
        uint32_t *po = (uint32_t *)slot->pixels;
        unsigned int last = ~0u, weight = 256;
        n = a->width*a->height;
        for (i = 0; i < n; ++i) {
            uint32_t p = pa[i], q = pb[i], rb, g;
            unsigned int alpha_p = p&255, alpha_q = q&255, w, alpha;
            if ((alpha_p&alpha_q) == 255) { w = 256-t; alpha = 255; }
            else {
                unsigned int wa = alpha_p*(256-t), wb = alpha_q*t, sum = wa+wb, pair;
                if (!sum) { po[i] = 0; continue; }
                pair = alpha_p<<8|alpha_q;
                if (pair != last) { weight = (wa*256+sum/2)/sum; last = pair; }
                w = weight; alpha = (sum+128)>>8;
            }
            /* R and B in one word (0x00RR00BB), G alone. */
            rb = (((p>>8)&0x00ff00ffu)*w+((q>>8)&0x00ff00ffu)*(256-w)+0x00800080u)&0xff00ff00u;
            g = ((p>>16)&255)*w+((q>>16)&255)*(256-w)+128;
            po[i] = rb|((g&0xff00u)<<8)|alpha;
        }
    }
    slot->cache.image[level] = (DockImage){a->width,a->height,slot->pixels};
    slot->cache.levels = level+1;
    /* Runs skip the clear corners and copy opaque spans, as for any icon;
       without them the compositor scans every pixel. */
    slot->cache.runs[level] = dock_image_runs(&slot->cache.image[level]);
    slot->level = level; slot->icon = icon->stamp; slot->button = app->stack_button.stamp;
    dock_cache_restamp(&slot->cache);
    return &slot->cache;
}

static void free_morph_slots(App *app)
{
    int i;
    for (i = 0; i < 3; ++i) {
        MorphSlot *slot = &app->morph_slot[i];
        if (slot->cache.levels) free(slot->cache.runs[slot->cache.levels-1]);
        free(slot->pixels);
        memset(slot,0,sizeof(*slot));
    }
}

/* Tell the input handler where the close button is while it is shown. */
static void publish_close_button(App *app, const DockPlacement *placement, int count)
{
    int i, valid = 0, left = 0, top = 0, right = 0, bottom = 0;
    if (app->stack_button_shown && !app->moving_item)
        for (i = 0; i < count; ++i) if (app->items[row_item(app,i)].pin_id == app->open_stack_pin) {
            left = app->left+placement[i].x; top = app->top+placement[i].y;
            right = left+placement[i].size; bottom = top+placement[i].size;
            valid = 1;
        }
    Disable();
    app->input_context.close_left = left; app->input_context.close_top = top;
    app->input_context.close_right = right; app->input_context.close_bottom = bottom;
    app->input_context.close_valid = valid;
    Enable();
}

/* A trace time in us, capped to its 16 bits. */
static UWORD trace_us(const App *app, uint64_t ticks, ULONG n)
{
    unsigned long us = ticks_us(app,ticks,n);
    return (UWORD)(us > 65535 ? 65535 : us);
}

static void draw(App *app)
{
    uint64_t started = app->profile ? profile_clock() : 0, presented;
    const DockCache *icons[DOCK_MAX_ITEMS];
    DockOverlay overlays[DOCK_MAX_OVERLAYS];
    const DockPlacement *placement = row_placement(app);
    int i, count = row_count(app), overlay_count = 0;
    int dragged = app->gesture.active && app->gesture.dragged && !app->gesture.cancelled ?
        pin_index(app, app->gesture.pin_id) : -1;
    uint32_t selected = dock_gesture_pressed(&app->gesture);
    if (!selected) selected = app->flash_pin_id;
    app->renderer.pressed_item = 0;
    app->stack_button_shown = dock_ui_folder_open(app->ui);
    publish_close_button(app,placement,count);
    /* The open stack's tip points at the pin as the row zooms (before this
       frame, so PiP's cut-out for the box follows it too). */
    if (app->stack_button_shown && !app->moving_item)
        for (i = 0; i < count; ++i) if (app->items[row_item(app,i)].pin_id == app->open_stack_pin)
            dock_ui_point_folder_tip(app->ui,app->left+placement[i].x+placement[i].size/2,
                app->top+placement[i].y+placement[i].size/2);
    for (i = 0; i < count; ++i) {
        int item = row_item(app,i);
        icons[i] = item == dragged ? NULL : &app->items[item].cache;
        if (icons[i] && app->items[item].kind == PIN_CLOCK)
            clock_show(app,&app->items[item],placement[i].level);
        if (app->items[item].pin_id == app->open_stack_pin && icons[i] && app->stack_button.levels &&
            app->morph)
            icons[i] = stack_morph(app,icons[i],placement[i].level,app->morph);
        if (selected && selected == app->items[item].pin_id) app->renderer.pressed_item = i+1;
    }
    /* Running dots in slot order, then the dragged icon. */
    for (i = 0; i < count; ++i)
        if (icons[i] && app->items[row_item(app,i)].running)
            overlays[overlay_count++] = running_dot(app,&placement[i]);
    /* Drawn on the screen, the pin is left out of the dock's surface: the
       dock draws it there, with Remove armed too. */
    if (dragged >= 0 && (!app->gesture.remove_armed || app->drag_bob)) {
        int level = app->moving_item ? app->held_icon.level : app->placement[dragged].level;
        const DockImage *icon = &app->items[dragged].cache.image[level];
        int x = app->gesture.x-icon->width/2, y = app->gesture.y-icon->height/2;
        /* With a preview window past the surface, its picture where the
           window is: the two halves of the icon stay one picture. */
        const DockImage *shown = amiga_drag_preview_icon(app->drag_preview,&x,&y);
        if (app->items[dragged].kind == PIN_CLOCK) clock_show(app,&app->items[dragged],level);
        unsigned long stamp = shown ? amiga_drag_preview_stamp(app->drag_preview) : 0;
        if (shown) { icon = shown; x -= app->left; y -= app->top; }
        app->drag_overlay_icon = icon; app->drag_overlay_x = x; app->drag_overlay_y = y;
        /* Drawn on the screen, the dock shows the same whole picture on its
           surface (with the Remove pill: only the icon cut the pill). */
        if (app->drag_bob && drag_bob_picture(app,icon))
            overlays[overlay_count++] = (DockOverlay){&app->drag_bob_picture,
                x-(app->drag_bob_picture.width-icon->width)/2, y, app->drag_bob_stamp};
        else overlays[overlay_count++] = (DockOverlay){icon, x, y, stamp};
    } else app->drag_overlay_icon = NULL;
    /* The hover label, last. */
    if (app->label_max_width && app->label_pin_id) for (i = 0; i < count; ++i) {
        int item = row_item(app,i), x, y;
        const LabelSlot *label;
        if (app->items[item].pin_id != app->label_pin_id) continue;
        if ((label = place_label(app,item,&placement[i],&x,&y)))
            overlays[overlay_count++] = (DockOverlay){&label->image,x,y,label->stamp};
        break;
    }
    app->renderer.overlays = overlays; app->renderer.overlay_count = overlay_count;
    dock_renderer_draw(&app->renderer, &app->canvas, &app->backdrop,
        icons, placement, count, &app->settings);
    if (app->check_canvas.pixels) {
        /* A second renderer that starts over every frame is the reference. */
        DockRenderer *check = &app->check_renderer;
        check->pressed_item = app->renderer.pressed_item;
        check->panel_include = app->renderer.panel_include;
        check->edge = app->renderer.edge;
        check->overlays = overlays; check->overlay_count = overlay_count;
        dock_renderer_backdrop_changed(check);
        dock_renderer_draw(check, &app->check_canvas, &app->backdrop,
            icons, placement, count, &app->settings);
        check->overlays = NULL; check->overlay_count = 0;
        ++app->stats.check_frames;
        if (memcmp(app->check_canvas.pixels, app->canvas.pixels, (size_t)app->width*app->height*4) ||
            (app->coverage && memcmp(app->check_coverage, app->coverage, (size_t)app->width*app->height)))
            ++app->stats.compose_mismatch;
    }
    app->renderer.overlays = NULL; app->renderer.overlay_count = 0;
    if (app->profile) {
        const DockDamage *damage = &app->renderer.damage;
        ++app->stats.damage_frames;
        if (damage->full) {
            ++app->stats.damage_full;
            app->stats.compose_pixels += (uint64_t)app->width*app->height;
        } else for (i = 0; i < damage->count; ++i)
            app->stats.compose_pixels += (uint64_t)(damage->rect[i].right-damage->rect[i].left)*
                (uint64_t)(damage->rect[i].bottom-damage->rect[i].top);
    }
    /* The one indirect call per frame. */
    presented = app->profile ? profile_clock() : 0;
    app->stats.last_block = app->stats.last_convert = app->stats.last_upload = 0;
    app->stats.last_pixels = 0;
    app->surface->present(app, &app->canvas);
    if (app->profile && app->stats.traced < 512 && (animation_needed(app) || app->stats.frame_continues)) {
        uint64_t now = profile_clock();
        int top = 0;
        ULONG n = app->stats.traced++;
        for (i = 0; i < count; ++i) if (placement[i].level > top) top = placement[i].level;
        app->stats.trace[n].fields = (UWORD)(app->vblank.fields-app->stats.pace_field);
        app->stats.trace[n].tick = (UWORD)app->animation.tick;
        app->stats.trace[n].level = (UWORD)top;
        app->stats.trace[n].wake_us = trace_us(app,started-app->stats.field_seen,1);
        app->stats.trace[n].compose_us = trace_us(app,presented-started,1);
        app->stats.trace[n].block_us = trace_us(app,app->stats.last_block,1);
        app->stats.trace[n].convert_us = trace_us(app,app->stats.last_convert,1);
        app->stats.trace[n].upload_us = trace_us(app,app->stats.last_upload,1);
        app->stats.trace[n].kpixels = (UWORD)(app->stats.last_pixels/1000);
        app->stats.trace[n].done_us = trace_us(app,now-app->stats.field_seen,1);
        app->stats.trace[n].pass_us = trace_us(app,started-app->stats.pass_started,1);
        app->stats.trace[n].peak_us = trace_us(app,app->stats.pass_peak,1);
        app->stats.pass_peak = 0;
    }
    if (app->profile && app->vblank_open) {
        /* Consecutive frames of one motion: at most five fields apart. */
        ULONG field = app->vblank.fields, fields = field-app->stats.pace_field;
        /* Only frames that continue a motion: a new one starting a field
           or two after the last ended is no stall. */
        if (app->frames && fields <= 5 && app->stats.frame_continues) {
            if (fields == 1) ++app->stats.pace_one;
            else if (!fields) ++app->stats.pace_same;
            else {
                ++app->stats.pace_stall;
                if (app->stats.stall_logged < 24) {
                    uint64_t now = profile_clock();
                    ULONG n = app->stats.stall_logged++;
                    app->stats.stall_log[n].fields = (UWORD)fields;
                    app->stats.stall_log[n].render_us = trace_us(app,now-started,1);
                    app->stats.stall_log[n].present_us = trace_us(app,now-presented,1);
                    app->stats.stall_log[n].gap_us = trace_us(app,started-app->stats.frame_end,1);
                }
            }
        }
        app->stats.pace_field = field;
    }
    if (app->profile) {
        uint64_t ticks = profile_clock()-started;
        app->stats.frame_end = started+ticks;
        app->stats.frame_continues = animation_needed(app) || dock_ui_folder_moving(app->ui);
        if (dock_ui_folder_moving(app->ui)) {
            ++app->stats.folder_dock_draws;
            app->stats.folder_dock_ticks += ticks;
        }
        ++app->frames;
        app->stats.render_ticks += ticks;
        if (ticks < app->stats.min_ticks) app->stats.min_ticks = ticks;
        if (ticks > app->stats.max_ticks) app->stats.max_ticks = ticks;
    }
}

/* Retain the current surface while it can still support the zoom layout.
   The empty Dock has a different viewport length. */
int rest_after_pin_change(App *app, int before)
{
    if (!before || !app->count) return 0;
    if (app->count > before && app->settings.max_size > app->settings.base_size) {
        int needed = dock_viewport_length(&app->settings,app->count), limit = viewport_limit(app,app->edge);
        int length = app->edge == DOCK_EDGE_BOTTOM ? app->width : app->height;
        if (needed > limit) needed = limit;
        if (length < needed) return 0;
    }
    if (!dock_edge_layout(&app->settings, app->edge, app->count,
            app->width, app->height, 0, 0, 0, app->target)) return 0;
    end_gap(app);
    dock_animation_reset(&app->animation);
    return 1;
}

static __attribute__((noinline)) int accept_drops(App *app, int *recreate)
{
    struct AppMessage *msg;
    int changed = 0;
    while ((msg = (struct AppMessage *)GetMsg(app->drop_port))) {
        int slot;
        /* Relative to the receiver, wherever it lay (without shapes it
           moves), unless held across a surface rebuild (screen). */
        if (app->held_drops) --app->held_drops;
        else { msg->am_MouseX += app->window->LeftEdge; msg->am_MouseY += app->window->TopEdge; }
        msg->am_MouseX -= app->left; msg->am_MouseY -= app->top;
        slot = dock_edge_insertion_slot(&app->settings, app->edge, app->count,
            app->width, app->height, msg->am_MouseX, msg->am_MouseY);
        int i, in_slot = slot >= 0;
        int snap = in_slot && amiga_drop_catcher_active(app->drop_catcher);
        if (app->gesture.active && !app->gesture.cancelled)
            interaction_cancel_for(app, app->gesture.token);
        ++app->stats.drop_messages;
        if (snap && app->displayed_drop_slot >= 0) slot = app->displayed_drop_slot;
        if (slot < 0 || slot > app->count) slot = app->count;
        for (i = 0; i < msg->am_NumArgs; ++i) {
            const struct WBArg *arg = &msg->am_ArgList[i];
            char path[PATH_CAP];
            ++app->stats.drop_arguments;
            /* No lock: an AppIcon (Directory Opus sends its name alone, as
               for the GlobalTrash icon on AmiKit). It names no file, and
               NameFromLock on a zero lock took the machine down. */
            if (arg->wa_Lock && NameFromLock(arg->wa_Lock, (STRPTR)path, sizeof(path)) &&
                (!arg->wa_Name || !arg->wa_Name[0] || AddPart((STRPTR)path, arg->wa_Name, sizeof(path)))) {
                int before = app->count, index = pin_path(app,path,1)-1;
                int added = app->count != before;
                int target = slot;
                if (index < 0 || (!added && !in_slot)) continue;
                if (!added && index < target) --target;
                if (target >= app->count) target = app->count-1;
                slot = target+1;
                if (app->items[index].temporary) {
                    app->items[index].temporary = 0;
                    changed = 1;
                }
                if (!added && index == target) continue;
                input_invalidate(app);
                dock_reorder(app->items,sizeof(Item),app->count,index,target);
                if (!*recreate && rest_after_pin_change(app,before)) {
                    app->placement[index] = app->target[target];
                    dock_reorder(app->placement,sizeof(*app->placement),app->count,index,target);
                } else *recreate = 1;
                changed = 1;
                if (added) {
                    ++app->stats.drop_added;
                    /* The first stack needs its close button (else a no-op). */
                    stack_button_build(app);
                } else ++app->stats.drop_reordered;
                if (snap) {
                    app->snap_wait_motion = 1;
                    app->snap_x = app->left+msg->am_MouseX;
                    app->snap_y = app->top+msg->am_MouseY;
                }
            } else ++app->stats.drop_bad_paths;
        }
        ReplyMsg((struct Message *)msg);
        drop_catcher_flags(app, amiga_drop_catcher_accepted(app->drop_catcher));
        app->drop_preview_slot = app->displayed_drop_slot = -1;
    }
    return changed;
}

static int remove_pin(App *app, uint32_t pin_id)
{
    int index = pin_index(app, pin_id);
    if (index < 0 || app->items[index].temporary) return 0;
    app->stack_next_pin = 0;
    /* The open box goes with its stack. */
    if (pin_id == app->open_stack_pin && dock_ui_folder_open(app->ui)) {
        dock_ui_dismiss_popup(app->ui);
        if (app->timer_failed) dock_ui_finish_folder_motion(app->ui);
    }
    interaction_cancel(app);
    dock_gesture_reset(&app->gesture);
    erase_item(app,index);
    app->snap_wait_motion = 0;
    app->hovered = -1;
    return 1; /* Only the pin/cache is removed. Its filesystem object is untouched. */
}

static DockGestureInput gesture_point(App *app, int kind, uint32_t token,
    uint32_t pin_id, uint32_t hit_id, int x, int y, unsigned int flags)
{
    DockGestureInput in = {0};
    in.kind = kind; in.token = token; in.pin_id = pin_id; in.hit_id = hit_id;
    in.x = x; in.y = y; in.flags = flags; in.target_slot = -1;
    if (kind != DOCK_GESTURE_DOWN && (flags & DOCK_INPUT_VALID) == DOCK_INPUT_VALID &&
        !(flags & DOCK_INPUT_CANCELLED)) {
        if (app->count > 1)
            in.target_slot = dock_edge_insertion_slot(&app->settings, app->edge, app->count-1,
                app->width, app->height, x, y);
        if (in.target_slot >= app->count) in.target_slot = app->count-1;
        /* Near what is shown: the row as it moves and the plate over the
           gap. The frozen row from the press, zoomed there, reached ~77 px
           past the plate a removal shows, so a pin far off the left end
           already opened a gap (IMG_2595). */
        in.outside = in.target_slot < 0 &&
            dock_edge_outside(&app->settings, app->edge, row_placement(app), row_count(app),
            app->width, app->height, &app->renderer.panel_include, x, y, 24);
        /* Not a removal, but off the row (above the plate where the zoomed
           icons reach, or past an end): the slot still follows the pointer.
           Kept from the row, the gap and the drop went to where the pin
           last left it (ApolloOS, IMG_2593). */
        if (!in.outside && in.target_slot < 0 && app->count > 1) {
            in.target_slot = dock_edge_row_slot(&app->settings, app->edge, app->count-1,
                app->width, app->height, x, y);
            if (in.target_slot >= app->count) in.target_slot = app->count-1;
        }
    }
    return in;
}

static unsigned int current_input_flags(App *app, UWORD qualifier)
{
    unsigned int flags = DOCK_INPUT_COORDS_VALID;
    if (IntuitionBase->FirstScreen == app->screen) flags |= DOCK_INPUT_SAME_SCREEN;
    if (qualifier & IEQUALIFIER_RBUTTON) flags |= DOCK_INPUT_CANCELLED;
    return flags;
}

/* Apps that appear within LAUNCH_SECONDS belong to this pin. */
static void record_launch(App *app, uint32_t pin_id)
{
    if (app->launch_count == LAUNCH_SLOTS) {
        memmove(app->launches,app->launches+1,sizeof(app->launches[0])*(LAUNCH_SLOTS-1));
        --app->launch_count;
    }
    app->launches[app->launch_count].pin_id = pin_id;
    app->launches[app->launch_count++].at = profile_clock();
}

/* Whether tool is the one of the plain project icon. Without DefIcons
   (AmigaOS 3.1.4) a picture gets that icon, and its tool is for anything
   (C:Mount there), not for pictures. */
static int generic_tool(const char *tool)
{
    struct DiskObject *plain = GetDefDiskObject(WBPROJECT);
    int same = plain && plain->do_DefaultTool &&
        !Stricmp((STRPTR)plain->do_DefaultTool,(STRPTR)tool);
    if (plain) FreeDiskObject(plain);
    return same;
}

/* Opens a pin through Workbench, or starts it the way Workbench would when
   another desktop (Directory Opus on AmiKit) runs instead. A failure names
   the path and the reason dos reports. */
static int launch_pin(App *app, const char *path, int pinned)
{
    LONG default_icon = FALSE, error = 0;
    struct TagItem get[] = {
        { ICONGETA_FailIfUnavailable, FALSE },
        { ICONGETA_IsDefaultIcon, (ULONG)&default_icon },
        { TAG_DONE, 0 }
    };
    struct DiskObject *icon = NULL;
    int opened = launch_script(path,pinned,&error);
    if (opened >= 0) {
        /* A script without its own icon runs; Workbench would open it in
           an editor through its default text icon. */
    } else if (self_launching(app)) {
        opened = launch_object(app,path,&error);
        icon = NULL;
    } else if (!(icon = GetIconTagList((STRPTR)path,get))) {
        if (!(opened = OpenWorkbenchObjectA((STRPTR)path,NULL))) error = IoErr();
    } else {
        const char *tool = NULL;
        if (icon->do_Type == WBPROJECT) {
            const char *own = icon->do_DefaultTool && icon->do_DefaultTool[0] ?
                (const char *)icon->do_DefaultTool : NULL;
            /* A document with a default image has no .info on disk. */
            if (default_icon) tool = own;
            if ((!own || (default_icon && generic_tool(own))) && amiga_picture_file(path))
                tool = "SYS:Utilities/MultiView";
        }
        if (tool) {
            /* Pass the tool the parent lock and name as a Workbench arg. */
            BPTR file = Lock((STRPTR)path,ACCESS_READ);
            BPTR parent = file ? ParentDir(file) : 0;
            struct TagItem args[] = {
                { WBOPENA_ArgLock, parent },
                { WBOPENA_ArgName, (ULONG)FilePart((STRPTR)path) },
                { TAG_DONE, 0 }
            };
            opened = parent && OpenWorkbenchObjectA((STRPTR)tool,args);
            if (!opened) error = IoErr();
            if (parent) UnLock(parent);
            if (file) UnLock(file);
        } else if (!(opened = OpenWorkbenchObjectA((STRPTR)path,NULL))) error = IoErr();
    }
    if (icon) FreeDiskObject(icon);
    if (!opened) {
        char text[PATH_CAP+128], why[96];
        why[0] = 0;
        if (error) Fault(error,NULL,(STRPTR)why,sizeof(why));
        snprintf(text,sizeof(text),"Could not open\n%s%s%s",path,why[0] ? "\n" : "",why);
        message(text);
    }
    return opened;
}

/* Where the Folder Stack box of item index opens: its icon's dock side. */
static void stack_anchor(const App *app, int index, int *x, int *y)
{
    DockRect icon = hover_label_anchor(app,index);
    *x = app->edge == DOCK_EDGE_LEFT ? icon.right : app->edge == DOCK_EDGE_RIGHT ?
        icon.left : (icon.left+icon.right)/2;
    *y = app->edge == DOCK_EDGE_BOTTOM ? icon.top : (icon.top+icon.bottom)/2;
}

/* Read every stack's first page ahead again (a new stack, new settings). */
static void arm_prefetch(App *app)
{
    int i;
    for (i = 0; i < app->count; ++i) if (stack_box(&app->items[i])) {
        app->items[i].prefetch = 1;
        app->items[i].prefetch_turns = 0;
        app->prefetch_pending = 1;
    }
}

/* The thumbnail process looks through every pinned drawer. */
static void watch_drawers(App *app)
{
    const char *paths[DOCK_MAX_ITEMS];
    int i;
    for (i = 0; i < app->count; ++i) paths[i] = app->items[i].path;
    amiga_thumbs_set(paths,app->count);
}

/* One idle read-ahead step, round robin over the stacks still pending
   (fewest turns first; ties to the stack nearest the pointer along the
   dock). 1 while any stack is pending. */
static int prefetch_stack_icons(App *app)
{
    DockPlacement rest[DOCK_MAX_ITEMS];
    int i, best = -1, best_distance = 0, x, y, pending = 0;
    int pointer = app->edge == DOCK_EDGE_BOTTOM ? app->screen->MouseX-app->left :
        app->screen->MouseY-app->top;
    if (!dock_edge_layout(&app->settings,app->edge,app->count,app->width,app->height,0,0,0,rest))
        memcpy(rest,app->placement,(size_t)app->count*sizeof(*rest));
    for (i = 0; i < app->count; ++i) {
        const Item *item = &app->items[i];
        int centre, distance;
        /* Pictures are the thumbnail process's (watch_drawers). */
        if (item->view == DOCK_VIEW_PICTURES) app->items[i].prefetch = 0;
        if (!stack_box(item) || !item->prefetch) continue;
        centre = (app->edge == DOCK_EDGE_BOTTOM ? rest[i].x : rest[i].y)+rest[i].size/2;
        distance = abs(centre-pointer);
        if (best < 0 || item->prefetch_turns < app->items[best].prefetch_turns ||
            (item->prefetch_turns == app->items[best].prefetch_turns && distance < best_distance)) {
            best = i; best_distance = distance;
        }
    }
    if (best >= 0) {
        stack_anchor(app,best,&x,&y);
        ++app->items[best].prefetch_turns;
        ++app->stats.prefetch_reads;
        if (!dock_ui_prefetch_folder(app->ui,best,app->edge,x,y,app->items[best].path,
                app->items[best].sort,app->items[best].view,app->settings.base_size,read_folder_icon,app))
            app->items[best].prefetch = 0;
    }
    for (i = 0; i < app->count; ++i) pending += stack_box(&app->items[i]) && app->items[i].prefetch;
    return pending > 0;
}

static void open_stack_view(App *app, int index)
{
    uint64_t started = app->profile ? profile_clock() : 0;
    int x, y;
    stack_anchor(app,index,&x,&y);
    reset_hover_label(app);
    interaction_cancel(app);
    if (dock_ui_open_folder(app->ui,app->edge,x,y,app->items[index].path,app->items[index].sort,
            app->items[index].view,
            app->settings.base_size,read_folder_icon,app,app->profile)) {
        app->open_stack_pin = app->items[index].pin_id;
        if (app->timer_failed) dock_ui_finish_folder_motion(app->ui);
        if (app->profile && app->clock_hz) {
            printf("Folder Stack first paint: %lu us\n",
                (unsigned long)((profile_clock()-started)*1000000/app->clock_hz));
            fflush(stdout);
        }
        memcpy(app->target,app->placement,(size_t)app->count*sizeof(*app->placement));
        dock_animation_reset(&app->animation);
        /* The pin's three blends before the box moves: made during the
           motion, each one took that field past 20 ms with the box's frame. */
        if (app->stack_button.levels) {
            int t;
            for (t = 64; t < 256; t += 64)
                stack_morph(app,&app->items[index].cache,app->placement[index].level,t);
        }
    } else message("Cannot open the Folder Stack.");
    sync_input_ui(app);
}

static void apply_gesture(App *app, const DockGestureInput *in, int *redraw, int *save, int *recreate)
{
    int was_active = app->gesture.active;
    DockGestureEffects effect = dock_gesture_update(&app->gesture, in);
    int index = pin_index(app, effect.pin_id);
    /* Decide at the press whether it closes the stack. In native modes the
       press activates the dock window, which closes the stack, sometimes
       at once (no backdrop) or before the release arrives; the button the
       user pressed is the one last drawn. */
    if (!was_active && app->gesture.active) {
        app->stack_close_press = app->stack_button_shown ||
            dock_ui_folder_open(app->ui) || dock_ui_folder_moving(app->ui);
        app->stack_next_pin = 0; /* a new press replaces a stack waiting to open */
    }
    int movable = index >= 0 && !app->items[index].temporary;
    int commit = (effect.flags & DOCK_EFFECT_REORDER) && movable &&
        effect.target_slot >= 0 && effect.target_slot < app->count;
    if (effect.flags & DOCK_EFFECT_REDRAW) *redraw = 1;
    if (effect.flags & DOCK_EFFECT_FOCUS) {
        if (app->label_pin_id) reset_hover_label(app);
        app->flash_pin_id = 0;
        ActivateWindow(app->window);
    }
    if (!app->moving_item && movable && app->count > 1 &&
        (commit || (app->gesture.active && app->gesture.dragged && !app->gesture.cancelled))) {
        memcpy(app->moving_placement, app->placement, index*sizeof(*app->placement));
        memcpy(app->moving_placement+index, app->placement+index+1,
            (app->count-index-1)*sizeof(*app->placement));
        app->held_icon = app->placement[index];
        app->held_icon.x = 0;
        app->held_icon.y = app->settings.max_size-app->held_icon.size;
        app->held_target = app->held_icon;
        dock_animation_reset(&app->held_animation);
        /* The gap starts as the pin, where it was: the first frame stays. */
        dock_gap_reset(&app->gap);
        dock_gap_open(&app->gap, index, &app->placement[index], &app->placement[index]);
        show_gap(app);
        app->moving_item = index+1;
        app->snap_wait_motion = 0;
    }
    if (app->moving_item && (!app->gesture.active || app->gesture.cancelled))
        finish_move(app, commit ? effect.target_slot : app->moving_item-1, commit ? in : NULL);
    if (commit) {
        app->snap_wait_motion = 1;
        app->snap_x = app->left+in->x; app->snap_y = app->top+in->y;
        if (effect.target_slot != index) {
            input_invalidate(app);
            dock_reorder(app->items, sizeof(Item), app->count, index, effect.target_slot);
            *save = 1;
        }
    }
    if ((effect.flags & DOCK_EFFECT_REMOVE_PIN) && remove_pin(app, effect.pin_id)) {
        *recreate = !rest_after_pin_change(app,app->count+1);
        *redraw = *save = 1;
    }
    if ((effect.flags & DOCK_EFFECT_LAUNCH) && index >= 0) {
        Item *item = &app->items[index];
        int box = stack_box(item);
        int focused = item->running && (item->kind == PIN_PROGRAM || item->owner) &&
            item_window_action(app,item,WINDOW_FOCUS);
        /* A click on the open stack's close button (native modes; PiP
           consumes it in the handler) closes it rather than reopening. A
           click on another stack while a box is open or moving closes that
           box, and the event loop opens this one once it is gone. */
        if (box && app->stack_close_press) {
            dock_ui_dismiss_popup(app->ui);
            if (item->pin_id != app->open_stack_pin) app->stack_next_pin = item->pin_id;
        } else if (box) open_stack_view(app,index);
        /* A click on another pin closes the open stack, as on the Mac. */
        else if (dock_ui_folder_open(app->ui)) {
            dock_ui_dismiss_popup(app->ui);
            if (app->timer_failed) dock_ui_finish_folder_motion(app->ui);
            sync_input_ui(app);
        }
        /* An Open Folder stack opens its drawer as a window (a lister under
           Directory Opus), as a drawer pin did in 1.0 beta 5. It has no
           running state (no dot), so no launch is recorded for an app to
           claim. */
        if (item->stack && !box) {
            if (launch_pin(app,item->path,1)) status_changed(app);
        } else if (!item->stack && !focused && !item->temporary && item->kind != PIN_CLOCK) {
            if (launch_pin(app,item->path,1)) {
                record_launch(app,item->pin_id);
                status_changed(app);
            }
        }
        if (!app->timer_failed) {
            app->flash_pin_id = effect.pin_id;
            app->flash_deadline = profile_clock()+(uint64_t)app->clock_hz*60/1000;
        }
        *redraw = 1;
    }
}

/* The dragged pin's picture: the icon, with the Remove label under it once
   armed (*remove is cleared without a label). The label is the hover
   labels' own: drawn apart, on ApolloOS it was a flat box in the screen's
   pens with plain text. The caller frees it. */
static int drag_picture(App *app, const DockImage *icon, int *remove, DockImage *image)
{
    DockImage pill = {0};
    int width, height, row;
    if (*remove && !dock_ui_label_image(app->ui,"Remove",app->screen->Width/2,0,-1,&pill) &&
        !dock_ui_pill_image(app->ui,"Remove",&pill)) *remove = 0;
    width = *remove && pill.width > icon->width ? pill.width : icon->width;
    height = icon->height+(*remove ? 4+pill.height : 0);
    *image = (DockImage){width,height,calloc((size_t)width*height,4)};
    if (!image->pixels) { free(pill.pixels); return 0; }
    for (row = 0; row < icon->height; ++row)
        memcpy(image->pixels+((size_t)row*width+(width-icon->width)/2)*4,
            icon->pixels+(size_t)row*icon->width*4,(size_t)icon->width*4);
    for (row = 0; *remove && row < pill.height; ++row)
        memcpy(image->pixels+((size_t)(icon->height+4+row)*width+(width-pill.width)/2)*4,
            pill.pixels+(size_t)row*pill.width*4,(size_t)pill.width*4);
    free(pill.pixels);
    return 1;
}

/* The dragged pin in PiP1. Returns 0 when PiP1 is not available. */
static int show_drag_float(App *app, const DockImage *icon, int remove, int x, int y)
{
    DockImage image;
    int ok;
    if (!drag_picture(app,icon,&remove,&image)) return 0;
    ok = amiga_float_show(app->float_layer,&image,x-image.width/2,y-icon->height/2);
    free(image.pixels);
    if (ok) {
        app->drag_float_remove = remove;
        app->drag_float_width = image.width; app->drag_float_icon_height = icon->height;
    }
    return ok;
}

void drag_bob_close(App *app)
{
    amiga_drag_bob_close(app->drag_bob);
    app->drag_bob = NULL;
    free(app->drag_bob_picture.pixels);
    app->drag_bob_picture = (DockImage){0};
    app->drag_bob_icon = NULL;
    app->drag_bob_due = 0;
}

/* Without shapes and PiP1 on an RTG screen: the pin drawn straight on the
   screen (amiga_drag_bob.h), placed after the frame (drag_bob_present).
   Returns -1 to use the window preview instead (--window-drag, or drawing
   failed in this gesture). Leaving the surface again after coming back in
   draws again: one try per gesture had handed that to the window. */
static int update_drag_bob(App *app, const DockImage *icon, int x, int y)
{
    DockGesture *gesture = &app->gesture;
    int remove = gesture->remove_armed;
    if (app->window_drag) return -1;
    if (!icon) {
        if (!app->drag_bob) return -1;
        drag_bob_close(app);
        return 1;
    }
    if (app->bob_failed == gesture->token) return -1;
    if (!app->drag_bob) {
        app->drag_bob = amiga_drag_bob_open(app->screen);
        if (!app->drag_bob) { ++app->stats.bob_failures; app->bob_failed = gesture->token; return -1; }
        ++app->stats.bob_opens;
        {
            int visible = pip_visible_width(app);
            amiga_drag_bob_set_exclude(app->drag_bob,
                (DockRect){app->left,app->top,app->left+visible,app->top+app->height});
        }
    }
    (void)remove;
    app->drag_bob_due = 1;
    /* The dock draws the pin's part on its surface and the place for the
       screen: a move needs a frame, also once Remove is armed (the frame
       did not follow the pointer there, and the drawn pin stayed behind). */
    if (x == app->drag_bob_gx && y == app->drag_bob_gy) return 0;
    app->drag_bob_gx = x; app->drag_bob_gy = y;
    return 1;
}

/* The drawn pin's picture for icon and the Remove state, rebuilt on a
   change. Returns 0 without memory. */
int drag_bob_picture(App *app, const DockImage *icon)
{
    int remove = app->gesture.remove_armed;
    DockImage picture;
    if (icon == app->drag_bob_icon && remove == app->drag_bob_remove && app->drag_bob_picture.pixels)
        return 1;
    app->drag_bob_remove = remove;
    if (!drag_picture(app,icon,&remove,&picture)) return 0;
    free(app->drag_bob_picture.pixels);
    app->drag_bob_picture = picture;
    ++app->drag_bob_stamp;
    app->drag_bob_icon = icon;
    app->drag_bob_new = 1;
    return 1;
}

/* The PiP front buffer as RGB (the key colour stays magenta), with
   --pip-dump while a pin is drawn: what PiP showed beside it. */
static void dump_pip_front(App *app)
{
    const unsigned char *front = amiga_pip_front_buffer(app->pip);
    int stride = amiga_pip_stride(app->pip), x, y;
    DockImage image;
    if (!front || stride < 2) return;
    image = (DockImage){stride/2,app->height,malloc((size_t)stride/2*app->height*4)};
    if (!image.pixels) return;
    for (y = 0; y < image.height; ++y) for (x = 0; x < image.width; ++x) {
        unsigned int v = (front[(size_t)y*stride+x*2]<<8)|front[(size_t)y*stride+x*2+1];
        unsigned char *p = image.pixels+((size_t)y*image.width+x)*4;
        p[0] = (unsigned char)((v>>8)&0xf8); p[1] = (unsigned char)((v>>3)&0xfc);
        p[2] = (unsigned char)((v<<3)&0xf8); p[3] = 255;
    }
    dump_ppm(app->pip_dump,"pipfront",&image);
    free(image.pixels);
}

/* After the frame is presented, so the screen and PiP change together.
   The picture and place come from the dragged pin's overlay in that frame
   (draw): taken before the animation step, they could be a zoom level and
   a few pixels off the dock's half. */
static void drag_bob_present(App *app)
{
    const DockImage *icon = app->drag_overlay_icon;
    int x, y;
    if (!app->drag_bob || !app->drag_bob_due || !icon) return;
    if (!drag_bob_picture(app,icon)) {
        app->bob_failed = app->gesture.token;
        drag_bob_close(app);
        app->gesture_redraw = 1;
        return;
    }
    x = app->left+app->drag_overlay_x-(app->drag_bob_picture.width-icon->width)/2;
    y = app->top+app->drag_overlay_y;
    /* Only a move or a new picture is drawn again. */
    if (!app->drag_bob_new && x == app->drag_bob_x && y == app->drag_bob_y) { app->drag_bob_due = 0; return; }
    app->drag_bob_x = x; app->drag_bob_y = y;
    app->drag_bob_due = 0;
    /* The PiP frame just presented shows from the next field: draw then,
       so the dock's half and this one change together. */
    if (app->vblank.flip_buffer) { WaitTOF(); ++app->stats.bob_waits; }
    ++app->stats.bob_places;
    app->stats.bob_last[0] = app->drag_bob_x; app->stats.bob_last[1] = app->drag_bob_y;
    app->stats.bob_last[2] = app->drag_bob_picture.width; app->stats.bob_last[3] = app->drag_bob_picture.height;
    if (!amiga_drag_bob_place(app->drag_bob,app->drag_bob_new ? &app->drag_bob_picture : NULL,
            app->drag_bob_x,app->drag_bob_y)) {
        ++app->stats.bob_failures;
        app->bob_failed = app->gesture.token;
        drag_bob_close(app); /* the window preview takes over */
        app->gesture_redraw = 1;
        return;
    }
    app->drag_bob_new = 0;
}

/* What carries a dragged pin beyond the dock's surface.
   With PiP1 (no shapes), PiP1 shows the icon for the whole drag in the
   size the dock draws it, redrawn on each size change. PiP2 lies over
   PiP1, so on its surface the dock's own icon shows; beyond it, PiP1's.
   Both are the same picture, so there is no seam at the surface's edge.
   Otherwise a window opens as soon as the icon reaches past the surface,
   the same picture under the dock's own. "Remove" shows once the pin
   would be removed; shaped (ApolloOS), with the icon at rest size. */
static int update_drag_preview(App *app)
{
    DockGesture *gesture = &app->gesture;
    int shaped = app->caps.shaped_windows;
    int index = gesture->active && gesture->dragged && !gesture->cancelled ?
        pin_index(app,gesture->pin_id) : -1;
    int x = app->left+gesture->x, y = app->top+gesture->y;
    const DockImage *icon = NULL;
    int inside = 0; /* the dock itself can draw the icon */
    if (index >= 0 && !app->items[index].temporary) {
        int level = app->moving_item ? app->held_icon.level : app->placement[index].level;
        int visible = pip_visible_width(app);
        int left = gesture->x-app->items[index].cache.image[level].width/2;
        int top = gesture->y-app->items[index].cache.image[level].height/2;
        if (app->items[index].kind == PIN_CLOCK) {
            clock_show(app,&app->items[index],level);
            if (shaped && gesture->remove_armed) clock_show(app,&app->items[index],0);
        }
        icon = &app->items[index].cache.image[level];
        /* The side on the screen's edge does not count: past it the icon
           is off the screen, where no window can show it either (a
           preview opened there stayed behind at the start). */
        inside = !gesture->remove_armed && top >= 0 &&
            (left >= 0 || app->edge == DOCK_EDGE_LEFT) &&
            (left+icon->width <= visible || app->edge == DOCK_EDGE_RIGHT) &&
            (top+icon->height <= app->height || app->edge == DOCK_EDGE_BOTTOM);
        if (shaped && gesture->remove_armed) icon = &app->items[index].cache.image[0];
    }
    if (app->float_layer && !shaped) {
        /* PiP1: no window, no save-under; a move writes two registers. */
        int shown = app->drag_float;
        if (!icon) {
            if (!shown) return 0;
            amiga_float_hide(app->float_layer); app->drag_float = 0;
            return 1;
        }
        if (shown && app->drag_float_token == gesture->token && app->drag_float_icon == icon &&
            app->drag_float_remove == gesture->remove_armed) {
            amiga_float_move(app->float_layer,x-app->drag_float_width/2,y-app->drag_float_icon_height/2);
            return 0;
        }
        app->drag_float = show_drag_float(app,icon,gesture->remove_armed,x,y);
        app->drag_float_token = gesture->token;
        app->drag_float_icon = app->drag_float ? icon : NULL;
        if (app->drag_float) return 0;
        /* PiP1 is taken: the window preview below. */
    }
    if (inside) icon = NULL;
    if (!shaped && !app->drag_preview) {
        int bob = update_drag_bob(app,icon,x,y);
        if (bob >= 0) return bob;
    }
    /* The window shows one picture: it reopens when Remove arms or
       disarms, not on each size change (that flickered). */
    if (!icon || (app->drag_preview && app->drag_preview_remove != gesture->remove_armed)) {
        int closed = app->drag_preview != NULL;
        app->preview_attempt = 0;
        amiga_drag_preview_close(app->drag_preview); app->drag_preview = NULL;
        if (!icon) return closed;
    }
    if (app->drag_preview) return amiga_drag_preview_move(app->drag_preview,x,y);
    if (app->preview_attempt == gesture->token) return 0;
    app->preview_attempt = gesture->token;
    {
        int remove = gesture->remove_armed;
        DockImage picture;
        if (!drag_picture(app,icon,&remove,&picture)) return 0;
        app->drag_preview = amiga_drag_preview_open(app->screen,icon,&picture,shaped,x,y);
        free(picture.pixels);
    }
    app->drag_preview_remove = gesture->remove_armed;
    return app->drag_preview != NULL;
}

static void sync_input_ui(App *app)
{
    DockRect bounds, pictures = {0,0,0,0};
    int open = dock_ui_pictures_bounds(app->ui,&pictures);
    Disable();
    app->input_context.pictures_open = open;
    app->input_context.pictures_left = pictures.left;
    app->input_context.pictures_top = pictures.top;
    app->input_context.pictures_right = pictures.right;
    app->input_context.pictures_bottom = pictures.bottom;
    app->input_context.popup_open = dock_ui_popup_bounds(app->ui,&bounds);
    app->input_context.ui_busy = dock_ui_holds_dock(app->ui);
    if (app->input_context.ui_busy) app->input_context.active = NULL;
    Enable();
}

/* --pip-dump: the dock's canvas as PiP shows it, magenta where it shows
   the screen (coverage 0, or past the visible columns). */
static void dump_keyed_canvas(App *app, const char *suffix)
{
    DockImage keyed = {app->width,app->height,malloc((size_t)app->width*app->height*4)};
    int visible = pip_visible_width(app), x, y;
    if (!keyed.pixels || !app->canvas.pixels) { free(keyed.pixels); return; }
    for (y = 0; y < app->height; ++y) for (x = 0; x < app->width; ++x) {
        size_t i = (size_t)y*app->width+x;
        static const unsigned char key[4] = {255,0,255,255};
        memcpy(keyed.pixels+i*4,x < visible && (!app->coverage || app->coverage[i]) ?
            app->canvas.pixels+i*4 : key,4);
    }
    dump_ppm(app->pip_dump,suffix,&keyed);
    free(keyed.pixels);
}

/* The UI's hook for a menu's glass: capture is the screen bitmap at
   (left,top), which never holds the PiP overlay, and PiP cuts the menu out
   of the dock, so the glass gets the dock's pixels from the canvas as PiP
   shows them (open_menu has drawn the frame shown under the menu). Once
   per opening: the row holds still while a menu is open. */
void menu_under(void *context, DockImage *capture, int left, int top)
{
    App *app = context;
    unsigned long replaced = 0;
    if (app->pip_dump[0]) dump_ppm(app->pip_dump,"popupdesk",capture);
    if (app->pip_visible && app->canvas.pixels)
        replaced = dock_overlay_onto_capture(capture,left,top,&app->canvas,app->coverage,
            pip_visible_width(app),app->left,app->top);
    if (app->pip_dump[0]) {
        dump_keyed_canvas(app,"popupdock");
        printf("Menu dump: popup %d,%d %dx%d, dock %d,%d %dx%d visible %d shown %d, dock pixels %lu\n",
            left,top,capture->width,capture->height,app->left,app->top,app->width,app->height,
            pip_visible_width(app),app->pip_visible,replaced);
        fflush(stdout);
    }
}

/* --pip-dump: the open menu's glass and its window as the screen shows it. */
static void dump_menu(App *app)
{
    DockImage shown;
    const DockImage *glass = dock_ui_menu_glass(app->ui);
    if (glass) dump_ppm(app->pip_dump,"popupglass",glass);
    if (dock_ui_menu_pixels(app->ui,&shown)) {
        dump_ppm(app->pip_dump,"popup",&shown);
        free(shown.pixels);
    }
}

/* pending: the loop pass already has a frame to draw. */
static void open_menu(App *app, int x, int y, uint32_t pin_id, int pending)
{
    int opened, can_keep = 0, stack = 0, action = DOCK_UI_NONE, sort = DOCK_SORT_NAME;
    int click = DOCK_CLICK_STACK, view = DOCK_VIEW_ICONS;
    app->stack_next_pin = 0;
    if (pin_id) {
        int index = pin_index(app,pin_id);
        const Item *item;
        if (index < 0) return;
        item = &app->items[index];
        stack = stack_menu(item);
        sort = item->sort;
        click = item->click;
        view = item->view;
        /* Only an app with a program file can become a pin. */
        can_keep = item->temporary && strchr(item->path,':') != NULL;
        if (item->kind == PIN_SHELL) {
            app->menu_shell = item->running ? shell_menu_target(app) : (ShellTarget){0};
            action = item->running ? DOCK_UI_SHOW_SHELL : DOCK_UI_NEW_SHELL;
            /* Quit closes a window: offer it only for a target probed in the
               last 2 s, so a reused Window address cannot be closed. */
            if (app->menu_shell.cooked && apollo_console_close_handler(app) &&
                profile_clock()-app->shells_at <= 2*app->clock_hz)
                action = DOCK_UI_QUIT_SHELL;
        } else if (item->running) {
            if (item->kind == PIN_DRAWER) action = DOCK_UI_CLOSE_ITEM;
            else if (item_window_action(app,item,WINDOW_CHECK))
                action = item->kind == PIN_DOCUMENT ? DOCK_UI_CLOSE_ITEM : DOCK_UI_QUIT_ITEM;
        }
        /* A pin with nothing to offer here (not running, or no window
           with a close gadget) shows no menu: the dock's own menu over
           an icon was confusing. It stays on the plate between icons. */
        if (!action && !can_keep && !stack) return;
    }
    reset_hover_label(app);
    interaction_cancel(app);
    drop_catcher_flags(app,amiga_drop_catcher_cancel(app->drop_catcher));
    Disable();
    app->input_context.popup_open = app->input_context.ui_busy = 1;
    app->input_context.active = NULL;
    Enable();
    /* The menu's glass takes the dock's pixels from the canvas: draw the
       frame that stays under the menu first (without the hover label, with
       a new running dot or a field-deferred zoom step). Once per opening,
       outside the field pacing: it may wait up to a field for a retired
       PiP buffer before the menu appears. */
    if (pending || app->gesture_redraw || app->redraw_due) {
        app->gesture_redraw = app->redraw_due = 0;
        draw(app);
    }
    opened = dock_ui_open_popup(app->ui,app->edge,x,y,NULL,
        action,can_keep,stack,sort,click,view);
    sync_input_ui(app);
    if (opened) {
        if (app->pip_dump[0]) dump_menu(app);
        app->menu_pin_id = pin_id;
        memcpy(app->target,app->placement,(size_t)app->count*sizeof(*app->placement));
        dock_animation_reset(&app->animation);
    } else message("Cannot open the Dock menu.");
}

static void close_menu_item(App *app)
{
    int index = pin_index(app,app->menu_pin_id);
    const Item *item;
    if (index < 0) return;
    item = &app->items[index];
    if (!item->running) return;
    if (item->kind == PIN_DRAWER && !self_launching(app)) CloseWorkbenchObjectA((STRPTR)item->path,NULL);
    else if (item->kind == PIN_DRAWER) { if (item->lister) dopus_close_lister(app,item->lister); }
    else item_window_action(app,item,WINDOW_CLOSE);
    status_changed(app);
}

/* The menu's choice for its stack: saved at once, and its first page read
   ahead again in the new order. The menu shares the box's window, so no
   box is open now; the next opening shows the new order. */
static void sort_menu_item(App *app, DockSort sort)
{
    int index = pin_index(app,app->menu_pin_id);
    Item *item;
    DockSort previous;
    if (index < 0 || !stack_menu(&app->items[index]) || app->items[index].sort == sort) return;
    item = &app->items[index];
    previous = item->sort;
    item->sort = sort;
    if (!item->temporary && !save_config(app)) { item->sort = previous; return; }
    item->prefetch = 1;
    item->prefetch_turns = 0;
    app->prefetch_pending = 1;
}

/* The menu's "Click to" choice for its stack or disk, saved at once
   (reverted if the save fails). Show Stack reads its first page ahead
   again; Open Folder needs no read-ahead. The menu shares the box's
   window, so no box is open. A disk that became a stack needs the close
   button and loses its dot; one that became a drawer pin again shows its
   window's dot after the next status poll. */
static void click_menu_item(App *app, DockClick click)
{
    int index = pin_index(app,app->menu_pin_id);
    Item *item;
    DockClick previous;
    if (index < 0 || !stack_menu(&app->items[index]) || app->items[index].click == (short)click) return;
    item = &app->items[index];
    previous = item->click;
    item->click = click;
    if (!item->temporary && !save_config(app)) { item->click = previous; return; }
    if (set_click(app,item,click)) {
        if (item->stack) stack_button_build(app);
        status_changed(app);
    }
}

/* The menu's View choice for its stack, saved at once. */
static void view_menu_item(App *app, DockView view)
{
    int index = pin_index(app,app->menu_pin_id);
    Item *item;
    DockView previous;
    if (index < 0 || !stack_menu(&app->items[index]) || app->items[index].view == (short)view) return;
    item = &app->items[index];
    previous = item->view;
    item->view = view;
    if (!item->temporary && !save_config(app)) { item->view = previous; return; }
    item->prefetch = 1;
    item->prefetch_turns = 0;
    app->prefetch_pending = 1;
}

static void keep_menu_item(App *app)
{
    int index = pin_index(app,app->menu_pin_id);
    if (index < 0 || !app->items[index].temporary || !strchr(app->items[index].path,':')) return;
    app->items[index].temporary = 0;
    if (!save_config(app)) app->items[index].temporary = 1;
}

static void shell_menu_action(App *app, int action)
{
    int index = pin_index(app,app->menu_pin_id);
    if (index < 0 || app->items[index].kind != PIN_SHELL) return;
    if (action == DOCK_UI_SHOW_SHELL) {
        if (!show_shell_window(app,&app->menu_shell)) message("No Shell window to show.");
    } else if (action == DOCK_UI_QUIT_SHELL) {
        if (quit_shell_window(app)) status_changed(app);
        else message("Could not close the selected Shell.");
    } else if (launch_pin(app,app->items[index].path,1)) status_changed(app);
}

static int displayed_scale(const App *app)
{
    return app->scale_percent ? app->scale_percent :
        (app->settings.max_size*DOCK_SCALE_ONE+app->settings.base_size/2)/app->settings.base_size;
}

static const char *no_clock_room(const App *app)
{
    return app->count >= DOCK_MAX_ITEMS ? "The dock is full.\nRemove a pin to make room for the clock." :
        "The dock has no room for the clock.\nRemove a pin, or lower Size or Scale.";
}

/* All but the clock's own choices. save: write the preferences, and undo
   everything if that fails; 0: the caller has more to change first. */
int apply_preferences(App *app, const DockUIPrefs *prefs, int save)
{
    DockSettings previous = app->settings, next;
    DockEdge previous_edge = app->edge;
    DockCache *swap = NULL;
    int i, changed_sizes, ok, old_count = app->count;
    int previous_scale = app->scale_percent, scale, face = prefs->clock_face;
    /* The same rules as the Settings Size slider (ui_fit). */
    if (!draft_settings(app,prefs,prefs->size,&next,&scale)) {
        message("Zoom exceeds 192 px. Lower Size or Scale.");
        return 0;
    }
    if (!draft_fits(app,prefs,&next)) {
        DockUIPrefs without = *prefs;
        without.clock = 0;
        message(draft_fits(app,&without,&next) ? no_clock_room(app) :
            "The icons do not fit the screen or cache. Lower Size or Scale.");
        return 0;
    }
    changed_sizes = next.base_size != previous.base_size || next.max_size != previous.max_size;
    if (!changed_sizes && prefs->edge == (int)app->edge) {
        app->scale_percent = scale;
        ok = !save || save_config(app);
        if (!ok) app->scale_percent = previous_scale;
        return ok;
    }
    if (changed_sizes) {
        swap = calloc((size_t)(app->count ? app->count : 1),sizeof(*swap));
        if (!swap) { message("Not enough memory to apply settings."); return 0; }
        for (i = 0; i < app->count; ++i) {
            DockImage image = {0};
            char status[64];
            /* Rebuilding takes seconds at large sizes: show progress. */
            snprintf(status,sizeof(status),"Resizing icons %d/%d...",i+1,app->count);
            dock_ui_set_busy(app->ui,status);
            if (app->items[i].kind == PIN_CLOCK) ok = clock_build(&swap[i],&next,face);
            else ok = (app->items[i].stack && !disk_pin(&app->items[i]) ?
                load_stack_icon(app,app->items[i].path,&image) :
                load_icon(app,app->items[i].path,&image,NULL)) && dock_cache_build(&swap[i],&image,&next);
            free(image.pixels);
            if (!ok) {
                int j;
                for (j = 0; j <= i; ++j) dock_cache_free(&swap[j]);
                free(swap);
                dock_ui_set_busy(app->ui,NULL);
                message("Cannot resize the icons. Settings are unchanged.");
                return 0;
            }
        }
    }
    dock_ui_set_busy(app->ui,"Opening the dock...");
    close_surface(app);
    if (swap) for (i = 0; i < app->count; ++i) {
        DockCache old = app->items[i].cache; app->items[i].cache = swap[i]; swap[i] = old;
    }
    if (swap) face = clock_swap_face(face);
    app->settings = next; app->edge = (DockEdge)prefs->edge;
    app->scale_percent = scale;
    ok = open_surface(app);
    if (ok && save && !save_config(app)) ok = 0;
    if (!ok) {
        close_surface(app);
        if (swap) for (i = 0; i < app->count; ++i) {
            DockCache failed = app->items[i].cache; app->items[i].cache = swap[i]; swap[i] = failed;
        }
        if (swap) clock_swap_face(face);
        app->settings = previous; app->edge = previous_edge;
        app->scale_percent = previous_scale;
        if (!open_surface(app))
            fail_after_cleanup(app,"Cannot restore the dock surface. Check graphics memory and screen size.");
        else message("Cannot apply settings. Previous settings restored.");
    } else arm_prefetch(app);
    if (swap) {
        for (i = 0; i < old_count; ++i) dock_cache_free(&swap[i]);
        free(swap);
    }
    dock_ui_set_busy(app->ui,NULL);
    return ok;
}

static int clock_differs(const App *app, const DockUIPrefs *prefs)
{
    return (prefs->clock != 0) != (clock_index(app) >= 0) || (prefs->clock_seconds != 0) != clock_seconds() ||
        prefs->clock_face != clock_face();
}

/* Save's clock choices, once its other settings are applied: the pin is
   added last in the row or removed. */
static void apply_clock(App *app, const DockUIPrefs *prefs, int *recreate)
{
    int index = clock_index(app);
    if (!prefs->clock && index >= 0 && remove_pin(app,app->items[index].pin_id)) {
        *recreate = !rest_after_pin_change(app,app->count+1);
    }
    /* After a removal, before an addition: one cache built at most. It takes
       0.7 s at the default size, seconds at large ones. */
    if (prefs->clock && (index < 0 || prefs->clock_face != clock_face()))
        dock_ui_set_busy(app->ui,"Drawing the clock...");
    if (clock_set_face(app,prefs->clock_face) < 0) message("Not enough memory for the clock's face.");
    if (prefs->clock && index < 0) {
        int before = app->count;
        if (clock_add(app) > 0) {
            *recreate = !rest_after_pin_change(app,before);
            if (!*recreate) app->placement[app->count-1] = app->target[app->count-1];
        } else message("Not enough memory for the clock.");
    }
    dock_ui_set_busy(app->ui,NULL);
    clock_set_seconds(prefs->clock_seconds);
}

/* Retarget and draw everything; 0 when the dock has failed. */
static int full_frame(App *app)
{
    update_target(app);
    app->surface->capture(app,1);
    if (app->failed) return 0;
    draw(app);
    animation_schedule(app); live_schedule(app);
    return 1;
}

static __attribute__((noinline)) void event_loop(App *app)
{
    int running = 1;
    update_target(app);
    animation_profile_begin(app);
    app->surface->capture(app,1);
    if (app->failed) return; /* main reports after cleanup. */
    draw(app);
    animation_profile_end(app);
    animation_schedule(app); live_schedule(app);
    ULONG deferred = 0;
    while (running && !app->resetting) {
        ULONG workbench = app->workbench_port ? 1UL<<app->workbench_port->mp_SigBit : 0;
        if (app->profile && app->stats.pass_started) {
            uint64_t now = profile_clock(), pass = now-app->stats.pass_started;
            if (pass > app->stats.pass_peak) app->stats.pass_peak = pass;
            if (pass > app->clock_hz*18/1000 && app->stats.long_passes < 64) {
                ULONG n = app->stats.long_passes++;
                int k;
                app->stats.mark[7] = now;
                app->stats.long_pass[n].total_us = trace_us(app,pass,1);
                for (k = 1; k < 8; ++k) {
                    if (app->stats.mark[k] < app->stats.mark[k-1]) app->stats.mark[k] = app->stats.mark[k-1];
                    app->stats.long_pass[n].seg_us[k-1] = trace_us(app,app->stats.mark[k]-app->stats.mark[k-1],1);
                }
            }
        }
        if (app->workbench_closed) {
            /* Nothing is on screen: wait for Workbench to open again. */
            ULONG closed_signals = Wait(workbench|reset_watch_mask(app)|SIGBREAKF_CTRL_C);
            if (closed_signals & SIGBREAKF_CTRL_C) break;
            if (closed_signals & reset_watch_mask(app)) { reset_watch_done(app); break; }
            if (workbench_notify_poll(app) && !full_frame(app)) break;
            continue;
        }
        ULONG signals = Wait(workbench | (1UL<<app->window->UserPort->mp_SigBit) |
            (1UL<<app->drop_port->mp_SigBit) | (1UL<<app->timer_port->mp_SigBit) |
            (app->live_port ? (1UL<<app->live_port->mp_SigBit) : 0) |
            (app->vblank_open ? app->vblank.mask : 0) |
            (app->program_replies ? (1UL<<app->program_replies->mp_SigBit) : 0) |
            (app->launch_port ? (1UL<<app->launch_port->mp_SigBit) : 0) |
            (app->status_notify ? (1UL<<app->status_notify_bit) : 0) |
            app->input_context.signal | dock_ui_signal_mask(app->ui) | reset_watch_mask(app) |
            AMIGA_PICTURE_SIGNAL | SIGBREAKF_CTRL_C);
        struct IntuiMessage *msg;
        DockUIAction action;
        int redraw = app->gesture_redraw, recreate = 0, save = 0, due;
        int dismiss_popup;
        uint64_t pass_started = app->profile ? profile_clock() : 0;
        app->stats.pass_started = pass_started;
        app->field_pass = 0;
        if (app->profile) { int k; for (k = 0; k < 7; ++k) app->stats.mark[k] = pass_started; }
        ++app->stats.wakes; app->gesture_redraw = 0;
        if (signals & SIGBREAKF_CTRL_C) break;
        if (signals & reset_watch_mask(app)) {
            /* Ctrl-Amiga-Amiga: the handler turned PiP off, but it may have
               interrupted a present that then turned it on again. Turn it
               off from here too, then let the reset go on. */
            app->resetting = 1;
            amiga_pip_suspend(app->pip); app->pip_visible = 0;
            amiga_float_hide(app->float_layer);
            reset_watch_done(app);
            break;
        }
        if (native_menu_held(app) || (native_menu_up(app) && app->menu.hides)) {
            /* MagicMenu holds IntuitionBase's lock while its menu is up:
               the status polls and the drop catcher would wait on it (the
               dock froze, deaf to Ctrl-C). Only decide whether PiP steps
               aside for the menu, then wait for it to close, also while a
               sticky or select pop-up that hid the dock stays open after
               the release. One that leaves the dock shown runs the normal
               pass, as before (AmiKit: no lock held), which draws PiP again
               after the pointer rule's guess was undone. */
            pip_menu_check(app);
            interaction_cancel(app);
            /* Wait() cleared what woke this pass: keep it for the pass
               after the menu, and keep the 100 ms tick running so that
               pass comes without a mouse event. */
            deferred |= signals & (workbench |
                (app->status_notify ? (1UL<<app->status_notify_bit) : 0));
            if (redraw) app->gesture_redraw = 1;
            live_due(app); live_schedule(app);
            continue;
        }
        signals |= deferred; deferred = 0;
        {
            extern volatile ULONG dock_capture_presses;
            static ULONG taken;
            if (dock_capture_presses != taken) { take_capture(app); taken = dock_capture_presses; redraw = 1; }
        }
        if (amiga_drag_preview_settle(app->drag_preview)) redraw = 1;
        if (launch_reap(app)) { redraw = 1; status_changed(app); }
        if ((signals & workbench) && (workbench_notify_poll(app) || app->workbench_closed)) {
            if (app->workbench_closed) continue;
            if (!full_frame(app)) break;
            continue;
        }
        if (app->status_notify && (signals & (1UL<<app->status_notify_bit)))
            status_observe_windows(app);
        if (IntuitionBase->FirstScreen != app->screen || native_menu_up(app))
            interaction_cancel(app);
        Disable();
        dismiss_popup = app->input_context.popup_dismiss;
        app->input_context.popup_dismiss = 0;
        if (dismiss_popup) app->input_context.popup_open = 0;
        Enable();
        if (dismiss_popup) {
            dock_ui_dismiss_popup(app->ui);
            if (app->timer_failed) dock_ui_finish_folder_motion(app->ui);
            redraw = 1;
        }
        update_drop_catcher(app);
        while (dock_ui_poll(app->ui,&action)) {
            if (action.type == DOCK_UI_SETTINGS) {
                DockUIPrefs initial = current_ui_prefs(app);
                if (!dock_ui_open_settings(app->ui,&initial)) message("Cannot open Settings on this screen.");
            } else if (action.type == DOCK_UI_ABOUT) {
                if (!dock_ui_open_about(app->ui)) message("Cannot open About.");
            } else if (action.type == DOCK_UI_QUIT) running = 0;
            else if (action.type == DOCK_UI_CLOSE_ITEM || action.type == DOCK_UI_QUIT_ITEM)
                close_menu_item(app);
            else if (action.type == DOCK_UI_OPEN_PATH) {
                if (launch_pin(app,action.path,0)) status_changed(app);
            }
            else if (action.type >= DOCK_UI_SORT_NAME && action.type <= DOCK_UI_SORT_KIND)
                sort_menu_item(app,(DockSort)(action.type-DOCK_UI_SORT_NAME));
            else if (action.type == DOCK_UI_CLICK_STACK || action.type == DOCK_UI_CLICK_FOLDER)
                click_menu_item(app,(DockClick)(action.type-DOCK_UI_CLICK_STACK));
            else if (action.type == DOCK_UI_VIEW_ICONS || action.type == DOCK_UI_VIEW_PICTURES)
                view_menu_item(app,(DockView)(action.type-DOCK_UI_VIEW_ICONS));
            else if (action.type == DOCK_UI_KEEP_ITEM) keep_menu_item(app);
            else if (action.type == DOCK_UI_NO_CLOCK) message(no_clock_room(app));
            else if (action.type >= DOCK_UI_NEW_SHELL && action.type <= DOCK_UI_QUIT_SHELL)
                shell_menu_action(app,action.type);
            else if (action.type == DOCK_UI_SAVE) {
                /* One save with everything in it: .bak then holds the
                   preferences as they were before. */
                int clock = clock_differs(app,&action.prefs);
                char drawer[DOCK_SHOT_CAP];
                memcpy(drawer,app->prefs.screenshots,sizeof(drawer));
                strcpy(app->prefs.screenshots,strcmp(action.prefs.screenshots,DOCK_SHOT_DRAWER) ?
                    action.prefs.screenshots : "");
                if (apply_preferences(app,&action.prefs,!clock)) {
                    if (clock) { apply_clock(app,&action.prefs,&recreate); save_config(app); }
                    dock_ui_close_dialog(app->ui);
                } else memcpy(app->prefs.screenshots,drawer,sizeof(drawer));
                if (app->failed) running = 0;
            }
            if (app->timer_failed) dock_ui_finish_folder_motion(app->ui);
            redraw = 1;
            if (!running) break;
        }
        {
            ULONG serial;
            uint32_t pin_id;
            int x,y,cancelled;
            struct Screen *screen;
            Disable(); serial = app->input_context.menu_serial;
            x = app->input_context.menu_x; y = app->input_context.menu_y;
            pin_id = app->input_context.menu_pin_id;
            cancelled = app->input_context.menu_cancelled;
            screen = app->input_context.menu_screen; Enable();
            if (serial != app->menu_seen) {
                app->menu_seen = serial;
                /* recreate: Save added or took the clock pin, and the row waits
                   for its new surface. */
                if (!cancelled && !recreate && screen == app->screen && IntuitionBase->FirstScreen == app->screen &&
                    !dock_ui_busy(app->ui) && !app->gesture.active) { open_menu(app,x,y,pin_id,redraw); redraw = 1; }
            }
        }
        sync_input_ui(app);
        if (!running) break;
        if (app->profile) app->stats.mark[1] = profile_clock();
        if (accept_drops(app,&recreate)) redraw = save = 1;
        while ((msg = (struct IntuiMessage *)GetMsg(app->window->UserPort))) {
            ULONG cls = msg->Class;
            UWORD code = msg->Code;
            ReplyMsg((struct Message *)msg);
            if (recreate && !(cls == IDCMP_RAWKEY && code == 0x45)) continue;
            if (cls == IDCMP_INACTIVEWINDOW && app->gesture.active) {
                /* An older inactive message must not cancel a newer queued DOWN. */
                interaction_cancel_for(app, app->gesture.token);
            } else if (cls == IDCMP_RAWKEY && !(code & IECODE_UP_PREFIX)) {
                if (code == 0x45) { running = 0; break; }
                else if (code == 0x46) {
                    /* The window rests at 0,0 where it has no shape: take
                       the pointer from the screen, not from the message. */
                    int hit = input_hit_test(app, app->screen->MouseX-app->left,
                        app->screen->MouseY-app->top);
                    if (hit >= 0 && remove_pin(app, app->items[hit].pin_id)) {
                        recreate = !rest_after_pin_change(app,app->count+1);
                        redraw = save = 1;
                    }
                } else if (code == 0x13) recreate = 1;
            }
        }
        if (!recreate && running) {
            InputButton button = {0};
            while (input_pop(app, &button)) {
                DockGestureInput in;
                unsigned int flags = button.flags;
                if (button.code == SELECTDOWN && (button.generation != app->input_generation ||
                    pin_index(app, button.pin_id) < 0)) continue;
                if (IntuitionBase->FirstScreen != app->screen || (PeekQualifier() & IEQUALIFIER_RBUTTON) || !app->pip_visible)
                    flags |= DOCK_INPUT_CANCELLED;
                if (flags & INPUT_HIT_UNRESOLVED) {
                    /* A quick click on another pin while a Folder Stack is
                       open: the box began closing at the press and took
                       the handler's snapshot, so the release still needs
                       its pin to launch or open that pin. */
                    flags &= ~INPUT_HIT_UNRESOLVED;
                    if (button.generation == app->input_generation && !(flags & DOCK_INPUT_CANCELLED)) {
                        int hit = input_hit_test(app, button.x, button.y);
                        if (hit >= 0) button.hit_id = app->items[hit].pin_id;
                    }
                }
                in = gesture_point(app, button.code == SELECTDOWN ? DOCK_GESTURE_DOWN : DOCK_GESTURE_UP,
                    button.token, button.pin_id, button.hit_id, button.x, button.y, flags);
                apply_gesture(app, &in, &redraw, &save, &recreate);
                if (recreate) break;
            }
        }
        if (!recreate && running && app->gesture.active &&
            app->input_context.held) {
            DockGestureInput in;
            int x, y;
            unsigned int flags;
            Disable();
            x = app->screen->MouseX-app->left; y = app->screen->MouseY-app->top;
            flags = current_input_flags(app, PeekQualifier());
            if (app->input_context.held_token == app->gesture.token) {
                if (app->input_context.held_dragged) flags |= DOCK_INPUT_DRAGGED;
                if (app->input_context.held_cancelled) flags |= DOCK_INPUT_CANCELLED;
            }
            Enable();
            in = gesture_point(app, DOCK_GESTURE_MOVE, app->gesture.token, app->gesture.pin_id, 0, x, y, flags);
            apply_gesture(app, &in, &redraw, &save, &recreate);
        }
        if (update_drag_preview(app)) redraw = 1;
        /* A stack clicked while another stack's box was open or moving
           opens once that box has gone. */
        if (app->stack_next_pin && !recreate && running && !app->gesture.active &&
            !dock_ui_busy(app->ui) && !dock_ui_folder_pending(app->ui)) {
            int index = pin_index(app,app->stack_next_pin);
            app->stack_next_pin = 0;
            if (index >= 0 && stack_box(&app->items[index])) { open_stack_view(app,index); redraw = 1; }
        }
        /* The Folder Stack pin swaps to its close button and back. */
        if (dock_ui_folder_open(app->ui) != app->stack_button_shown) redraw = 1;
        if (save) save_config(app);
        if (!running) break;
        if (program_poll_result(app,&recreate)) redraw = 1;
        if (app->profile) app->stats.mark[2] = profile_clock();
        if (recreate) {
            close_surface(app);
            if (!open_surface(app)) {
                fail_after_cleanup(app,"Cannot reopen dock surface. Check graphics memory and screen size.");
                break;
            }
            redraw = 1;
        }
        update_target(app); animation_profile_begin(app);
        if (animation_step(app)) redraw = 1;
        if (app->profile) app->stats.mark[3] = profile_clock();
        if (app->timer_failed && animation_needed(app)) { animation_finish(app); redraw = 1; }
        if (app->flash_pin_id && profile_clock() >= app->flash_deadline) {
            app->flash_pin_id = 0; redraw = 1;
        }
        due = live_due(app);
        if (due && clock_tick(app)) redraw = 1;
        if (due) program_poll_schedule(app);
        /* A background poll while nothing moves and the pointer is off the
           dock: read one more Folder Stack icon ahead of its opening. */
        if (signals & AMIGA_PICTURE_SIGNAL) {
            const char *unsaved = amiga_capture_failed();
            if (unsaved) {
                char text[700];
                snprintf(text,sizeof(text),"Cannot save the screen capture to\n%s",unsaved);
                message(text);
            }
        }
        if ((due || (signals & AMIGA_PICTURE_SIGNAL)) && !app->active && !app->gesture.active &&
            !animation_needed(app)) {
            if (due) watch_drawers(app);
            /* The labels first: each is wanted at the first hover. */
            if (!(app->label_max_width && prebuild_label(app)) && !clock_prebuild(app) &&
                app->prefetch_pending)
                app->prefetch_pending = prefetch_stack_icons(app);
        }
        /* The backend's background poll (PiP: live capture and drag image).
           Only a backend sets failed here; every other failure has already
           left the loop. */
        if (app->surface->poll(app,due,redraw)) redraw = 1;
        if (app->profile) app->stats.mark[4] = profile_clock();
        if (app->failed) { interaction_cancel(app); input_invalidate(app); break; }
        if (app->gesture_redraw) { redraw = 1; app->gesture_redraw = 0; }
        if (update_hover_label(app)) redraw = 1;
        if (app->profile) app->stats.mark[5] = profile_clock();
        /* One present per field, at the field's start: a second one in a
           field waited for the next inside the present (13-41 ms of this
           loop), and one started late in a field ran into the next. With
           the display pacing the dock, a redraw asked for between fields
           is drawn at the next one. */
        if (app->redraw_due && app->field_pass) { redraw = 1; app->redraw_due = 0; }
        if (redraw && app->vblank_open && app->vblank_rate_ok && !app->no_vsync && !app->timer_failed) {
            if (!app->field_pass) { app->redraw_due = 1; redraw = 0; }
            /* The last present crossed into this field (a frame that ran
               late): its flip waits for the next field, and so would this
               frame's conversion, in WaitTOF. Each later frame then started
               on its field's already pending signal and waited again, up to
               30 ms a frame for as long as the row moved. Draw at the next
               field instead (once; the wait stays the safeguard). */
            else if (!app->retire_deferred && amiga_pip_back_busy(app->pip)) {
                app->retire_deferred = app->redraw_due = 1; redraw = 0;
                ++app->stats.retire_defers;
            }
        }
        if (redraw) app->retire_deferred = 0;
        animation_schedule(app); live_schedule(app);
        if (redraw) draw(app);
        else if (app->profile && !due) {
            ++app->stats.idle_passes; app->stats.idle_ticks += profile_clock()-pass_started;
        }
        if (app->profile) app->stats.mark[6] = profile_clock();
        drag_bob_present(app);
        /* --pip-dump: what PiP shows during a drag, frame by frame. */
        if (redraw && app->pip_dump[0] && app->pip && app->gesture.active && app->gesture.dragged)
            dump_pip_front(app);
        animation_profile_end(app);
        if (app->notice[0]) {
            /* The drop was replied and its receiver released before this frame. */
            char text[sizeof(app->notice)];
            strcpy(text,app->notice); app->notice[0] = 0;
            message(text);
        }
    }
    animation_cancel(app); live_cancel(app);
}

/* --bench-sweep: after the first frame, move a synthetic pointer along the
   icon centre line from the first plate end to the other and back at speed
   pixels per frame, leave the dock, and run until the row settles. WaitTOF
   paces each frame, so a retired PiP buffer is always free. The backdrop is
   not polled: this measures frame cost, not capture. */
static void bench_sweep(App *app)
{
    DockRect plate;
    int bottom = app->edge == DOCK_EDGE_BOTTOM, start, end, along, centre, phase = 0;
    update_target(app);
    app->surface->capture(app,1);
    if (app->failed) return;
    /* As an idle dock has it: the clock's levels are ready. */
    clock_tick(app);
    while (clock_prebuild(app)) {}
    draw(app);
    app->frames = 0;
    app->stats.render_ticks = app->stats.present_ticks = 0;
    app->stats.conversion_ticks = app->stats.upload_ticks = 0;
    app->stats.min_ticks = UINT64_MAX; app->stats.max_ticks = 0;
    app->stats.damage_frames = app->stats.damage_full = app->stats.conversion_frames = 0;
    app->stats.compose_pixels = app->stats.conversion_pixels = 0;
    if (!app->count || !dock_edge_panel_rect(&app->settings,app->edge,app->placement,app->count,
            app->width,app->height,&plate)) return;
    start = bottom ? plate.left : plate.top;
    end = (bottom ? plate.right : plate.bottom)-1;
    centre = bottom ? app->placement[0].y+app->placement[0].size/2 :
        app->placement[0].x+app->placement[0].size/2;
    along = start;
    app->bench_active = 1;
    while (!(SetSignal(0,SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C)) {
        int changed = 0;
        if (phase < 2) {
            app->bench_x = bottom ? along : centre;
            app->bench_y = bottom ? centre : along;
            if (!phase && (along += app->bench_speed) > end) { along = end; phase = 1; }
            else if (phase == 1 && (along -= app->bench_speed) < start) phase = 2;
        } else app->bench_x = app->bench_y = -1;
        update_target(app); animation_profile_begin(app);
        if (animation_needed(app)) changed = animate_row(app);
        /* No live timer here: the clock steps as it does in the event loop. */
        if (clock_tick(app)) changed = 1;
        if (phase == 2 && !changed && !animation_needed(app)) break;
        WaitTOF();
        if (changed) draw(app);
        animation_profile_end(app);
    }
    app->bench_active = 0;
}

static void usage(void)
{
    puts("DockAwesome [--config file] [--size pixels] [--zoom pixels] [--levels n]\n"
         "            [--profile]\n"
         "            [--pip-dump prefix] [--pip-x-offset n] [--pip-y-offset n]\n"
         "            [--bench-sweep speed] [--damage-check] [--no-vsync]\n"
         "            [--self-launch] [--window-drag] [--pip1] [--pip-off] [Workbench paths...]\n"
         "            [--version] [--caps]\n"
         "Drop Workbench icons to pin them. Click a pin to open it.\n"
         "Drag to reorder. Drag out or press Delete to remove a pin.\n"
         "R refreshes the background. Esc or Ctrl-C quits.\n"
         "Default preferences: " DEFAULT_CONFIG "\n"
         "The dock is a SAGA PiP overlay: it needs a Vampire 68080, Apollo core\n"
         "11900 or newer and a 16-, 24- or 32-bit Workbench screen.\n"
         "--ammx and --pip are accepted for compatibility: both are always on.\n"
         "--pip-x-offset and --pip-y-offset set alignment from -128 to 128.\n"
         "--pip-dump writes prefix-source.ppm and prefix-composed.ppm on exit,\n"
         "prefix-folder.ppm when a Folder Stack box has opened, and for each\n"
         "menu prefix-popup.ppm (its window on the screen), -popupglass.ppm,\n"
         "-popupdesk.ppm (the screen under it) and -popupdock.ppm (the dock).\n"
         "--bench-sweep 1..64 sweeps a synthetic pointer at that many pixels per\n"
         "frame, prints the profile and exits. --damage-check compares every\n"
         "frame with a full composition and PiP conversion and reports mismatches.\n"
         "--no-vsync paces zoom animation with the 20 ms timer instead of the display.\n"
         "--self-launch starts pins the way Workbench does without asking it, as\n"
         "the dock does when another desktop replaces Workbench.\n"
         "--pip-off turns SAGA PiP off and exits: run it early in S:User-Startup,\n"
         "as PiP stays on through a reboot.\n"
         "--pip1 shows labels and dragged pins in SAGA's PiP1 beside a narrow PiP\n"
         "dock without window shapes (it glitched the dock on some setups).\n"
         "--window-drag carries a pin dragged out of the dock in a window, as\n"
         "before, instead of drawing it on the screen (RTG without window shapes).\n"
         "--caps prints the probed CPU, chipset and OS features and whether PiP\n"
         "can run, then exits. Include it in bug reports.");
}

#define OLD_SYSTEM "DockAwesome needs AmigaOS 3.1.4, 3.2, 3.5 or newer:\n" \
    "icon.library and workbench.library V44."

/* A start that fails before the dock shows: a Shell gets a line, Workbench
   a requester. */
static void start_failure(int argc, const char *text)
{
    if (argc) puts(text);
    else message(text);
}

/* Before the libraries are open. A Workbench start has no console. */
static void early_message(int argc, const char *text)
{
    if (argc) puts(text);
    else if ((IntuitionBase = (struct IntuitionBase *)OpenLibrary((STRPTR)"intuition.library", 39))) {
        message(text);
        CloseLibrary((struct Library *)IntuitionBase);
        IntuitionBase = NULL;
    }
}

static int dock_main(int argc, char **argv)
{
    App *app = calloc(1, sizeof(*app));
    int i, status = 20, initial_count, config_state;
    int caps_only = 0;
    if (!app) return 20;
#ifdef DOCK_AMMX
    /* The CPU check has passed: this is a 68080. */
    dock_apollo_bit();
#endif
    app->settings = dock_settings_default(); app->input_bit = app->vblank_bit = -1;
    dock_gap_reset(&app->gap);
    app->reset.bit = -1;
    {
        /* The icon cache may use a quarter of the free memory, at least the
           portable 16 MB default; a fixed budget refused sizes that fit. */
        size_t budget = (size_t)AvailMem(MEMF_ANY)/4;
        if (budget > app->settings.cache_limit) app->settings.cache_limit = budget;
    }
    strcpy(app->config, DEFAULT_CONFIG);
    for (i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--help")) { usage(); free(app); return 0; }
        if (!strcmp(argv[i], "--version")) {
            puts(dock_build_tag+sizeof(DOCK_BUILD_TAG_PREFIX)-1);
            free(app);
            return 0;
        }
        if (!strcmp(argv[i], "--config")) {
            if (i+1 >= argc) { puts("--config requires a path."); free(app); return 20; }
            if (strlen(argv[++i]) >= sizeof(app->config)) { free(app); return 20; }
            strcpy(app->config, argv[i]);
        }
        else if (!strcmp(argv[i], "--caps")) caps_only = 1;
        else if (!strcmp(argv[i], "--pip-off")) {
            /* For S:User-Startup: before any dock runs, clear the PiP a
               previous system left on through the reboot. */
            amiga_pip_off_if_free();
            free(app); return 0;
        }
    }
    /* SAGA keeps PiP on through a reboot: what the previous system's dock
       showed stayed up until this one presented its first frame. */
    if (!caps_only) amiga_pip_off_if_free();
    dock_prefs_defaults(&app->prefs);
    config_state = read_config(app);
    if (config_state < 0) {
        char error[CONFIG_CAP+48];
        snprintf(error, sizeof(error), "Cannot read JSON preferences from %s.", app->config);
        early_message(argc, error);
        free(app); return 20;
    }
    if (config_state == 3) {
        char notice[2*CONFIG_CAP+96];
        snprintf(notice, sizeof(notice), "%s could not be read.\n"
            "DockAwesome uses the previous preferences from %s.bak.", app->config, app->config);
        early_message(argc, notice);
    }
    app->settings.base_size = app->prefs.size;
    app->settings.max_size = app->prefs.zoom;
    app->scale_percent = app->prefs.scale_percent;
    clock_set_seconds(app->prefs.clock_seconds);
    clock_set_face(app,app->prefs.clock_face);
    app->settings.levels = app->prefs.levels;
    app->edge = app->prefs.edge;
    app->pip_x_offset = app->prefs.pip_x_offset;
    app->pip_y_offset = app->prefs.pip_y_offset;
    for (i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--config") && i+1 < argc) ++i;
        else if (!strcmp(argv[i], "--size"))
            app->settings.base_size = i+1 < argc ?
                bounded_option(argv[++i],DOCK_MIN_ICON_SIZE,DOCK_MAX_ICON_SIZE) : INT_MAX;
        else if (!strcmp(argv[i], "--zoom")) {
            app->settings.max_size = i+1 < argc ?
                bounded_option(argv[++i],DOCK_MIN_ICON_SIZE,DOCK_MAX_ICON_SIZE) : INT_MAX;
            app->scale_percent = 0;
        }
        else if (!strcmp(argv[i], "--levels"))
            app->settings.levels = i+1 < argc ? bounded_option(argv[++i],2,DOCK_MAX_LEVELS) : INT_MAX;
        else if (!strcmp(argv[i], "--ammx")) app->use_ammx = 1;
        else if (!strcmp(argv[i], "--profile")) app->profile = 1;
        else if (!strcmp(argv[i], "--damage-check")) app->damage_check = app->profile = 1;
        else if (!strcmp(argv[i], "--no-vsync")) app->no_vsync = 1;
        else if (!strcmp(argv[i], "--self-launch")) app->self_launch = 1;
        else if (!strcmp(argv[i], "--window-drag")) app->window_drag = 1;
        else if (!strcmp(argv[i], "--pip1")) app->use_pip1 = 1;
        else if (!strcmp(argv[i], "--bench-sweep")) {
            app->bench_speed = i+1 < argc ? bounded_option(argv[++i],1,64) : INT_MAX;
            if (app->bench_speed == INT_MAX) { puts("--bench-sweep needs a speed from 1 to 64."); free(app); return 20; }
            app->profile = 1;
        }
        else if (!strcmp(argv[i], "--pip-x-offset") || !strcmp(argv[i], "--pip-y-offset")) {
            int is_x = !strcmp(argv[i], "--pip-x-offset");
            if (i+1 >= argc) { puts("PiP alignment needs an integer from -128 to 128."); free(app); return 20; }
            if (is_x) app->pip_x_offset = bounded_option(argv[++i],-128,128);
            else app->pip_y_offset = bounded_option(argv[++i],-128,128);
        }
        else if (!strcmp(argv[i], "--pip-dump")) {
            if (i+1 >= argc || strlen(argv[i+1]) >= sizeof(app->pip_dump)) {
                puts("--pip-dump requires a valid output prefix."); free(app); return 20;
            }
            strcpy(app->pip_dump, argv[++i]);
        }
    }
    if (app->scale_percent)
        app->settings.max_size = dock_scaled_size(app->settings.base_size,app->scale_percent);
    if (!dock_settings_valid(&app->settings)) { puts("Invalid size/zoom/levels. Use --help."); free(app); return 20; }
    if (app->pip_x_offset == INT_MAX || app->pip_y_offset == INT_MAX) {
        puts("PiP alignment must be an integer from -128 to 128."); free(app); return 20;
    }
#ifndef DOCK_AMMX
    if (app->use_ammx) { puts("Use the DockAwesome080 build for --ammx."); free(app); return 20; }
#endif
    IntuitionBase = (struct IntuitionBase *)OpenLibrary((STRPTR)"intuition.library", 39);
    GfxBase = (struct GfxBase *)OpenLibrary((STRPTR)"graphics.library", 39);
    IconBase = OpenLibrary((STRPTR)"icon.library", 44);
    WorkbenchBase = OpenLibrary((STRPTR)"workbench.library", 44);
    LayersBase = OpenLibrary((STRPTR)"layers.library", 39);
    UtilityBase = OpenLibrary((STRPTR)"utility.library", 37);
    /* AmigaOS 3.1 has icon and workbench V40. --caps still reports what it
       finds there; the reason goes to the Shell, where a requester on the
       Workbench screen looked like a hang. */
    if (!IntuitionBase || !GfxBase || !LayersBase || !UtilityBase ||
        (!caps_only && (!IconBase || !WorkbenchBase))) {
        start_failure(argc, OLD_SYSTEM); goto done;
    }
    app->screen = LockPubScreen(NULL);
    if (!app->screen) { start_failure(argc, "Cannot access the Workbench screen."); goto done; }
    amiga_caps_probe(&app->caps,app->screen);
    select_backend(app);
    if (caps_only) {
        amiga_caps_print(&app->caps,&app->features);
        if (!IconBase || !WorkbenchBase) puts(OLD_SYSTEM);
        status = 0; goto done;
    }
    if (app->features.error) { message(dock_profile_error_text(app->features.error)); goto done; }
    app->ui = create_ui(app);
    if (!app->ui) { message("Cannot set up the dock controls."); goto done; }
    dock_ui_set_fit_hook(app->ui,ui_fit,app);
    dock_ui_set_under_hook(app->ui,menu_under,app);
    if (app->profile) dock_ui_set_field_counter(app->ui,&app->vblank.fields);
    use_pixel_backend(app);
    if (!dock_items_fit(&app->settings,app->prefs.count,viewport_limit(app,app->edge))) {
        const char *error = "The saved pins do not fit the screen or cache.\n"
            "Use smaller icons or less zoom. Preferences are unchanged.";
        start_failure(argc, error);
        goto done;
    }
    if (!canonical_path("SYS:System/CLI",app->shell_launcher_path)) app->shell_launcher_path[0] = 0;
    for (i = 0; i < app->prefs.count; ++i) {
        int loaded;
        if (app->migrated_pin == i+1) {
            /* The old Folder Stack drawer is gone: drop it, as 1.0 beta 5
               did, and the save below removes it from the file. */
            BPTR lock = Lock((STRPTR)app->prefs.paths[i],ACCESS_READ);
            if (!lock) continue;
            UnLock(lock);
        }
        if (!strcmp(app->prefs.paths[i],DOCK_CLOCK_PATH)) {
            if (clock_add(app) < 0) { message("Not enough memory for the clock."); goto done; }
            continue;
        }
        loaded = pin_path(app,app->prefs.paths[i],0);
        if (loaded < 0) goto done;
        if (!loaded) app->incomplete_pins = 1;
        else {
            app->items[loaded-1].sort = app->prefs.sorts[i];
            app->items[loaded-1].view = app->prefs.views[i];
            /* A click chosen in the file. pin_path already gave the pin
               its own path's default, which can differ from the file's
               path's default (an assign such as "C:" pins a drawer). */
            if (app->prefs.clicks[i] != dock_click_default(app->prefs.paths[i]))
                set_click(app,&app->items[loaded-1],app->prefs.clicks[i]);
        }
    }
    initial_count = app->count;
    for (i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--config") || !strcmp(argv[i], "--size") || !strcmp(argv[i], "--zoom") || !strcmp(argv[i], "--levels") || !strcmp(argv[i], "--pip-dump") || !strcmp(argv[i], "--pip-x-offset") || !strcmp(argv[i], "--pip-y-offset") || !strcmp(argv[i], "--bench-sweep")) { ++i; continue; }
        if (!strncmp(argv[i], "--", 2)) continue;
        pin_path(app, argv[i], 0);
    }
    app->drop_port = CreateMsgPort();
    if (!app->drop_port) { message("Cannot open the Workbench drop port."); goto done; }
    i = open_surface(app);
    /* A partly opened surface can hold the PiP lease: report after cleanup. */
    if (!i) {
        fail_after_cleanup(app,"Cannot open the dock's PiP overlay."); goto done;
    }
    if (!animation_open(app)) { fail_after_cleanup(app,"Cannot open timer.device for dock animation."); goto done; }
    if (!install_input(app)) { fail_after_cleanup(app,"Cannot install pointer observer in input.device."); goto done; }
    reset_watch_open(app);
    /* A migrated file loses "folder" at once, unless a pin is missing
       (saving then would drop it). */
    if (app->count != initial_count || config_state != 1 ||
        (app->prefs_migrated && !app->incomplete_pins)) save_config(app);
    struct Task *self = FindTask(NULL);
    int priority = self->tc_Node.ln_Pri, desktop_priority = priority;
    struct MsgPort *desktop;
    Forbid();
    desktop = FindPort((STRPTR)"WORKBENCH");
    if (desktop && desktop->mp_SigTask && ((struct Task *)desktop->mp_SigTask)->tc_Node.ln_Pri <= 2)
        desktop_priority = ((struct Task *)desktop->mp_SigTask)->tc_Node.ln_Pri;
    Permit();
    /* Workbench runs at +1 on the audited target and its drag loop can
       starve a priority 0 receiver. Share its priority; never busy-poll. */
    if (desktop_priority > priority) {
        app->saved_priority = SetTaskPri(self, desktop_priority);
        app->priority_changed = 1;
    }
    launch_open(app);
    program_poll_open(app);
    workbench_notify_open(app);
    if (app->bench_speed) bench_sweep(app);
    else { message_app = app; event_loop(app); message_app = NULL; }
    /* The status worker is waited for below: nothing of the dock stays on
       screen, and no press is taken for it, meanwhile. */
    if (app->pip) ui_blocking(app,1);
    amiga_float_hide(app->float_layer);
    workbench_notify_close(app);
    program_poll_close(app);
    status = app->failed ? 20 : 0;
done:
    app->input_context.popup_open = 0;
    /* The icon cache goes with the UI: keep its counts for the report. */
    dock_ui_folder_cache_stats(app->ui,&app->stats.cache_used,&app->stats.cache_capacity,
        &app->stats.cache_evicted);
    dock_ui_destroy(app->ui); app->ui = NULL;
    app->input_context.ui_busy = 0;
    remove_input(app);
    amiga_capture_finish(); /* its process runs this program's code */
    amiga_thumbs_stop(); /* and so does this one */
    reset_watch_close(app);
    if (app->pip_dump[0] && app->source_valid && app->canvas.pixels) {
        int source_ok = dump_ppm(app->pip_dump, "source", &app->backdrop);
        int composed_ok = dump_ppm(app->pip_dump, "composed", &app->canvas);
        if (!source_ok || !composed_ok) {
            puts("Cannot write the PiP dump."); status = 20;
        }
    }
    profile_report(app);
    profile_close(app);
    close_surface(app);
    launch_close(app);
    if (app->drop_port) {
        /* The AppWindow is gone. Reply to drops that were never handled. */
        struct Message *msg;
        while ((msg = GetMsg(app->drop_port))) ReplyMsg(msg);
        DeleteMsgPort(app->drop_port);
    }
    for (i = 0; i < app->count; ++i) item_free(&app->items[i]);
    dock_cache_free(&app->stack_button);
    free_morph_slots(app);
    /* PiP, input, the drop receiver and the surface are released. */
    if (app->failed && app->surface_error[0]) message(app->surface_error);
    if (app->screen) UnlockPubScreen(NULL, app->screen);
    if (UtilityBase) CloseLibrary(UtilityBase);
    if (LayersBase) CloseLibrary(LayersBase);
    if (WorkbenchBase) CloseLibrary(WorkbenchBase);
    if (IconBase) CloseLibrary(IconBase);
    if (GfxBase) CloseLibrary((struct Library *)GfxBase);
    if (IntuitionBase) CloseLibrary((struct Library *)IntuitionBase);
    if (app->priority_changed) SetTaskPri(FindTask(NULL), app->saved_priority);
    free(app);
    /* A Break the loop never took is the dock's, not the next command's. */
    SetSignal(0, SIGBREAKF_CTRL_C);
    return status;
}

/* One dock at a time. The PiP2 lease alone let a second start load every
   icon before "PiP2 is already in use." (AmiKit crashed after OK), and the
   lease is free while Settings or a screen change rebuild the surface. This
   claim lasts the dock's whole life and is taken before anything else, so a
   second start ends quietly: a requester would be a window the running
   dock takes for a program. --help, --version, --caps and --pip-off do not
   start a dock and skip it. */
static int starts_dock(int argc, char **argv)
{
    int i;
    for (i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--config")) { ++i; continue; }
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "--version") ||
            !strcmp(argv[i], "--caps") || !strcmp(argv[i], "--pip-off")) return 0;
    }
    return 1;
}

int main(int argc, char **argv)
{
    static char instance_name[] = "DockAwesome";
    static struct SignalSemaphore instance;
    int status, running = 0;
    if (!starts_dock(argc, argv)) return dock_main(argc, argv);
    instance.ss_Link.ln_Name = instance_name;
    Forbid();
    if (FindSemaphore((STRPTR)instance_name)) running = 1;
    else AddSemaphore(&instance);
    Permit();
    if (running) {
        if (argc) puts("DockAwesome is already running.");
        return RETURN_WARN;
    }
    status = dock_main(argc, argv);
    Forbid();
    RemSemaphore(&instance);
    Permit();
    return status;
}
