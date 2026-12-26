/* The clock pin: its face, and when its dial is redrawn. A cache level is
   redrawn only when it is about to be shown and does not show the current
   time. While the dock idles, the other levels' hour and minute hands
   follow, one level per live tick, so a hover finds them ready. */
#include "amiga_app.h"
#include "dock_clock.h"

/* Times are keys: minute of the day * 64, plus 1+second with a second
   hand (the matrix faces have none). -1: none (the bare dial). Static here, so App keeps its
   size. */
typedef struct {
    unsigned long stamp;         /* the pin's cache stamp after the last redraw */
    int now;                     /* the time to show, -1 before the first read */
    int seconds;                 /* the second hand is on */
    int face;                    /* in dock_clock_faces */
    int key[DOCK_MAX_LEVELS];    /* the time each level shows */
    int minute[DOCK_MAX_LEVELS]; /* the minute (key/64) its hands layer has */
    unsigned long renders;       /* --profile */
    uint64_t render_ticks, render_peak;
} ClockState;

static ClockState state = {.now = -1};

static const DockClockFace *face(void)
{
    return &dock_clock_faces[state.face];
}

/* The system's local time from timer.device: no DOS call. */
static int read_time(void)
{
    struct timeval now;
    GetSysTime(&now);
    return (int)(now.tv_secs%86400/60)*64+(state.seconds && face()->marks != DOCK_CLOCK_MATRIX ? 1+(int)(now.tv_secs%60) : 0);
}

int clock_build(DockCache *cache, const DockSettings *settings, int choice)
{
    return dock_clock_cache_build(cache,&dock_clock_faces[choice],settings);
}

int clock_add(App *app)
{
    DockCache cache;
    int index = clock_index(app);
    if (index >= 0) return index+1;
    if (!dock_items_fit(&app->settings,app->count+1,viewport_limit(app,app->edge)) ||
        !clock_build(&cache,&app->settings,state.face)) return -1;
    input_invalidate(app);
    append_item(app,DOCK_CLOCK_PATH,PIN_CLOCK,&cache);
    return app->count;
}

int clock_seconds(void)
{
    return state.seconds;
}

int clock_set_seconds(int on)
{
    on = !!on;
    if (on == state.seconds) return 0;
    state.seconds = on;
    state.now = -1;
    return 1;
}

int clock_face(void)
{
    return state.face;
}

int clock_swap_face(int choice)
{
    int old = state.face;
    state.face = choice;
    return old;
}

int clock_set_face(App *app, int choice)
{
    int index = clock_index(app);
    if (choice < 0 || choice >= dock_clock_face_count || choice == state.face) return 0;
    if (index >= 0) {
        DockCache cache;
        if (!clock_build(&cache,&app->settings,choice)) return -1;
        /* Its own stamp: every level is drawn before it is shown. */
        input_invalidate(app);
        dock_cache_free(&app->items[index].cache);
        app->items[index].cache = cache;
        state.now = -1; /* the next live tick draws it */
    }
    state.face = choice;
    return 1;
}

int clock_tick(App *app)
{
    int index = clock_index(app), now;
    if (index < 0 || !TimerBase) return 0;
    if (app->gesture.active && app->gesture.dragged && !app->gesture.cancelled &&
        app->gesture.pin_id == app->items[index].pin_id) return 0;
    now = read_time();
    if (now == state.now) return 0;
    state.now = now;
    return 1;
}

/* A cache with another stamp is new or was swapped in: its levels show the
   bare dial, or a time this state no longer knows. */
static void know_cache(const DockCache *cache)
{
    int i;
    if (cache->stamp == state.stamp) return;
    for (i = 0; i < DOCK_MAX_LEVELS; ++i) state.key[i] = state.minute[i] = -1;
    state.stamp = cache->stamp;
}

/* Bring a level's hands layer to the current minute; it is not shown. */
static int draw_hands(App *app, DockCache *cache, int level)
{
    int minute = state.now/64;
    if (state.minute[level] == minute) return 0;
    dock_clock_cache_hands(cache,face(),&app->settings,level,minute/60,minute%60);
    state.minute[level] = minute;
    return 1;
}

void clock_show(App *app, Item *item, int level)
{
    DockCache *cache = &item->cache;
    uint64_t started;
    if (level < 0 || level >= cache->levels) return;
    know_cache(cache);
    if (state.now < 0) {
        if (!TimerBase) return;
        state.now = read_time();
    }
    if (state.key[level] == state.now) return;
    started = app->profile ? profile_clock() : 0;
    draw_hands(app,cache,level);
    dock_clock_cache_show(cache,face(),&app->settings,level,state.now%64-1);
    dock_cache_restamp(cache);
    state.stamp = cache->stamp;
    state.key[level] = state.now;
    if (app->profile) {
        uint64_t ticks = profile_clock()-started;
        ++state.renders; state.render_ticks += ticks;
        if (ticks > state.render_peak) state.render_peak = ticks;
    }
}

int clock_prebuild(App *app)
{
    int index = clock_index(app), level;
    DockCache *cache;
    if (index < 0 || state.now < 0) return 0;
    cache = &app->items[index].cache;
    know_cache(cache);
    for (level = 0; level < cache->levels; ++level) if (draw_hands(app,cache,level)) return 1;
    return 0;
}

void clock_profile(const App *app)
{
    if (clock_index(app) < 0) return;
    printf("Clock: renders=%lu avg_us=%lu max_us=%lu seconds=%d\n",state.renders,
        state.renders ? (unsigned long)(state.render_ticks*1000000/app->clock_hz/state.renders) : 0UL,
        (unsigned long)(state.render_peak*1000000/app->clock_hz),state.seconds);
    fflush(stdout);
}
