/* The clock pin: when its dial is redrawn. A cache level is redrawn only
   when it is about to be shown and does not show the current time. While
   the dock idles the other levels follow, one per live tick, so a hover
   finds them ready; not with the second hand, which outruns them. */
#include "amiga_app.h"
#include "dock_clock.h"

/* Times are keys: minute of the twelve hours * 64, plus 1+second with the
   second hand. -1: none (the bare dial). Static here, so App keeps its
   size. */
typedef struct {
    unsigned long stamp;      /* the pin's cache stamp after the last redraw */
    int now;                  /* the time to show, -1 before the first read */
    int seconds;              /* the second hand is on */
    int key[DOCK_MAX_LEVELS]; /* the time each level shows, -1 the bare dial */
    unsigned long renders;    /* --profile */
    uint64_t render_ticks, render_peak;
} ClockState;

static ClockState state = {.now = -1};

/* The system's local time from timer.device: no DOS call. */
static int read_time(void)
{
    struct timeval now;
    GetSysTime(&now);
    return (int)(now.tv_secs%43200/60)*64+(state.seconds ? 1+(int)(now.tv_secs%60) : 0);
}

int clock_add(App *app)
{
    DockCache cache;
    int index = clock_index(app);
    if (index >= 0) return index+1;
    if (!dock_items_fit(&app->settings,app->count+1,viewport_limit(app,app->edge)) ||
        !dock_clock_cache_build(&cache,&app->settings)) return -1;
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

void clock_show(App *app, Item *item, int level)
{
    DockCache *cache = &item->cache;
    uint64_t started;
    int i;
    if (level < 0 || level >= cache->levels) return;
    if (cache->stamp != state.stamp) {
        /* A new cache, or one swapped in: every level is the bare dial, or
           shows a time this state no longer knows. */
        for (i = 0; i < DOCK_MAX_LEVELS; ++i) state.key[i] = -1;
        state.stamp = cache->stamp;
    }
    if (state.now < 0) {
        if (!TimerBase) return;
        state.now = read_time();
    }
    if (state.key[level] == state.now) return;
    started = app->profile ? profile_clock() : 0;
    dock_clock_cache_show(cache,&app->settings,level,state.now/(64*60),state.now/64%60,state.now%64-1);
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
    if (index < 0 || state.seconds || state.now < 0) return 0;
    for (level = 0; level < app->items[index].cache.levels; ++level)
        if (state.key[level] != state.now || app->items[index].cache.stamp != state.stamp) {
            clock_show(app,&app->items[index],level);
            return 1;
        }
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
