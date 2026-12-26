# Plan: an analog clock as a pin in the dock

Feature id `dock-clock`. Branch `dock-clock`, to be created from fresh
`origin/main` (909cf7a = "DockAwesome 1.0", PR #16). Prepared 2026-12-25.
All anchors below were checked against that tree (the working branch
`after-1.0b6` differs from it only in `tasks/todo.md`, commit b242f5f).

The owner's request (Swedish, the binding requirement text):
"en analog klocka som ikon i Dockan. Den ska gå att slå på från
inställningarna och inte ha sekundvisare som standard. Den ska gå att dra
precis som vilken ikon som helst. Den ska vara snygg och passande samt
effektivt byggd med transparens etc."

Requirements derived from it:
- Q1 An analog clock is shown as an icon (a pin) in the dock.
- Q2 It is turned on (and off) in Settings. It is off until turned on.
- Q3 It has no second hand by default; a second hand can be turned on.
- Q4 It is dragged exactly like any other pin: reordered along the dock,
  dragged out to Remove, with the same press, hover, zoom and label.
- Q5 It looks good and fits the dock, with transparency: the dock's own
  glass language, alpha like any icon, antialiased.
- Q6 It is built efficiently: no cost while nothing changes, a small
  bounded cost when the time changes, no hover/zoom regression.

## 1. Delivery split

| PR | Scope | Must not touch | Proves it done | Model tier | Review tier |
| --- | --- | --- | --- | --- | --- |
| PR 1 (only, FINAL) | D1-D16 below: the portable dial (`dock_clock.c`), the clock pin's glue (`amiga_clock.c`), preferences keys, the two Settings checkboxes, event-loop tick, draw and drag hooks, host tests, docs, draft release notes | `main`; the zoom curves and layout; the compositor and renderer (`dock_compose.c`, `dock_renderer.c`); `cache_build`'s existing lines and the render goldens; the PiP and surface backends; the input handler; `Item`'s and `App`'s size and field offsets (D12); the Folder Stack code; press feedback (dimming only) | §4 obligations green; hardware checks §4.5 and the matched sweep §4.6 run on the booted system and recorded in `tasks/todo.md`; PR open with the evidence | `opus` | Heavy |

One PR: the feature is not demoable in parts (a dial without a pin, or a
pin without Settings, shows nothing). Heavy because of two named risks:
(a) pixels that the `input.device` handler reads through its published
snapshot are rewritten in place by the main task (a concurrency
invariant, D4/R1), and (b) the preferences file format changes (D8).

## 2. Verified current-state facts

Items and their images
- F1 `Item` (`src/amiga_app.h:71-82`) and the kinds
  `enum { PIN_PROGRAM = 1, PIN_DRAWER = 2, PIN_SHELL = 4, PIN_DOCUMENT = 8 }`
  (`:69`). `tasks/lessons.md:773` ("A field added to a struct inside App
  moved hover by 12%"): keep `Item` and `App` sizes unchanged; `App` says
  the same at `src/amiga_app.h:464-467` and `:542`.
- F2 `append_item` (`src/amiga_main.c:41`) zeroes the item, copies the
  path, takes the cache; `erase_item` (`:98`) calls `input_invalidate` and
  frees the cache; `remove_pin` (`:1869`) refuses only `temporary` items.
  A pin is movable when it is not `temporary` (`apply_gesture`, `:2082`).
  `pin_label_text` (`:666`) makes the hover label from the last part of
  `Item.path`. `item_path_index` (`src/amiga_app.h:573`) compares paths
  with `Stricmp`.
- F3 `draw` (`src/amiga_main.c:1633`): the row's caches are chosen in the
  loop at `:1653-1660` (`icons[i] = &app->items[item].cache`; the open
  stack's pin is replaced by `stack_morph`'s cache: the precedent for a
  slot whose pixels the dock makes itself); the dragged pin's image is
  taken at `:1667-1669` (`cache.image[level]`, `level` from `held_icon`
  or `placement[dragged]`).
- F4 The renderer redraws a slot when its placement, pressed state, image
  address or cache stamp changes; pixels changed in place need
  `dock_cache_restamp` (`include/dock_renderer.h`, comment above
  `dock_renderer_invalidate`; `src/dock_core.c:76`).
- F5 Every other reader of an item's `cache.image[]`: `input_hit_test`
  (`src/amiga_main.c:86-96`) and the handler's snapshot
  (`src/amiga_input_handler.c:66`, read on `input.device`'s task) use
  only `dock_image_opaque_at`, which tests alpha != 0
  (`src/dock_core.c:867`); `frame_check` (`src/amiga_surface_pip.c:301`)
  reads only width and height; `update_drag_preview`
  (`src/amiga_main.c:2331-2353`) takes `cache.image[level]` and, with
  shaped windows and Remove armed, `cache.image[0]`, and the drag float,
  drag bob and preview window keep that picture for the gesture.
- F6 The compositor uses `cache->runs[level]` when present and scans the
  pixels when it is NULL (`src/dock_compose.c:401`). Runs are read only by
  the compositor (no use in `src/amiga_input_handler.c`).
  `dock_image_runs` builds them (`src/dock_core.c:103`);
  `dock_cache_free` frees every level's pixels and runs (`:91`).
- F7 `cache_build` (`src/dock_core.c:408`): level `l` is a square of
  `level_size(s,l)` (`:34`, static); square artwork is fitted into a
  centred square of side
  `(((n*(s->base_size-2*DOCK_ICON_INSET))*fill>>8)+s->base_size/2)/s->base_size`
  at `ox = oy = (n-w)/2` (`:457-462`). Defaults (32 to 64 px, 33
  levels): artwork 28 to 56 px. `dock_cache_bytes` (`:51`).
  A 256 px supersampled source took 2.3 s to build on the 68080 and a
  33-level build from a 128 px source 0.75 s (`src/amiga_main.c:1475`,
  `tasks/todo.md` "Click pop").
- F8 The Folder Stack close button's glass (`stack_button_build`,
  `src/amiga_main.c:1482`): `SURFACE = 44` (blue 48),
  `SURFACE_ALPHA = 176`, `RIM = 132`, `RIM_ALPHA = 220`, `MARK = 212`.
  The control tone is `FOLDER_GLYPH` #dee2e9 (`DESIGN.md`).

Loop, timers, clicks, status
- F9 `live_schedule` (`src/amiga_main.c:1025`): the live timer fires every
  100 ms at rest, 33 ms with a button held, 10 ms during motion
  (`:1053`). The event loop reads it with `due = live_due(app)`
  (`:2935`). While a native menu is held the pass ends early
  (`:2751-2770`).
- F10 `TimerBase` is set in `animation_open` (`src/amiga_main.c:1228`),
  which runs after the pins are loaded and the surface is open (startup
  order `:3243-3278`), and cleared in `profile_close` (`:1435`).
  `<proto/timer.h>` is included by `src/amiga_app.h:49`.
- F11 `apply_gesture`'s launch branch (`src/amiga_main.c:2123-2159`) calls
  `launch_pin(app,item->path,1)` for every pin that is not a stack, not
  focused and not temporary (`:2148`); `launch_pin` shows "Could not
  open" on failure (`:1976-1982`). The 60 ms flash follows at `:2154`.
- F12 `open_menu` returns without a menu for a pin that has nothing to
  offer (`src/amiga_main.c:2494`).
- F13 `program_poll_schedule` (`src/amiga_status.c:845`) collects `kinds`
  from every item that is not a stack (`:867`) and copies each pin with
  `kind = stack ? 0 : kind` (`:898`); `program_poll_result` skips pins
  whose kind was not polled and that were not attributed (`:929`) and
  stacks (`:932`). The worker matches paths only for `PIN_PROGRAM`,
  `PIN_DRAWER`, `PIN_DOCUMENT` and temporary pins (`:96-104`, `:415`,
  `:441`).

Preferences
- F14 `src/dock_prefs.c`: key table and enum (`:6-12`); a key this build
  does not know is skipped with `skip_value` (`:282-287`), so 1.0 reads a
  file with new keys and keeps its pins; a known key with a bad value or
  a repeated key fails the read (`:288`, `:309`); `dock_prefs_read`
  (`:332`) applies the `sorts` and `clicks` maps by path after the whole
  object is read; `dock_prefs_write` (`:403`) writes `paths`, then the
  maps; `valid_prefs` (`:50`) requires non-empty paths.
  `sizeof(DockPrefs)` is 17184 with the Amiga compiler (checked with
  `m68k-amigaos-gcc -m68080`).
- F15 `save_config` (`src/amiga_main.c:518`) fills `prefs->paths`, `sorts`
  and `clicks` from every item that is not `temporary` (`:541-546`).
  Startup: `read_config` (`:3141`), the fit check on `app->prefs.count`
  (`:3236`), the loop that pins `app->prefs.paths[i]` with `pin_path`
  (`:3243-3262`; negative: `goto done`; zero: `incomplete_pins`), the
  startup save (`:3282-3283`).
- F16 `App.prefs` is followed directly by `char pip_dump[CONFIG_CAP]`
  (`src/amiga_app.h:402-403`, `CONFIG_CAP` 768, `:61`). `pip_dump` is
  written only after `strlen(...) >= sizeof(app->pip_dump)` is refused
  (`src/amiga_main.c:3192-3195`) and read as a string; `dump_ppm` formats
  into its own `CONFIG_CAP+32` buffer (`:182`).

Settings
- F17 `src/amiga_ui.c`: gadget ids
  `enum { GID_CANCEL = 1, GID_SIZE, GID_SCALE, GID_POSITION, GID_SAVE }`
  (`:48`); `SettingsView` (`:204-216`); `dock_ui_open_settings` (`:2895`):
  `MARGIN = 12, GAP = 6`, height `4*row+3*MARGIN+2*GAP` (`:2927`), IDCMP
  `BUTTONIDCMP|CYCLEIDCMP|SLIDERIDCMP|IDCMP_VANILLAKEY` (`:2930`), label
  column `x` (`:2938`), the Position row (`:2968-2975`), then
  `y += row+MARGIN` and Cancel/Save (`:2976-2978`); `dock_ui_set_busy`
  disables a fixed gadget list (`:2257`); `update_limits` caches the fit
  hook's answer per edge and scale (`fit_valid`, `:3276`); keys in
  `settings_key` (`:3337`: Return, Esc, p/P, s/S, a/A); `dialog_poll`
  handles gadgets at `:3391-3397`; `dock_ui_poll` returns `ui->draft`
  with every action (`:3418`).
- F18 `DockUIPrefs { int size, scale_percent, edge; }`
  (`include/amiga_ui.h:14-16`); `current_ui_prefs`
  (`src/amiga_main.c:1214`, positional initialiser); `draft_fits`
  (`:1196`) checks `dock_items_fit(s,app->count,...)` and serves both
  `ui_fit` (`:1203`) and `apply_preferences` (`:2614`).
  `apply_preferences` (`:2602`) reloads every icon by path in its resize
  loop (`:2628-2646`) and swaps caches with rollback. The event loop
  handles `DOCK_UI_SAVE` at `:2813-2816`; later in the same pass it runs
  `if (save) save_config(app)` (`:2916`) and the `recreate` reopen
  (`:2920-2927`). A removed pin uses
  `recreate = !rest_after_pin_change(app,app->count+1)` (`:2857`); an
  added one `*recreate = !rest_after_pin_change(app,before)` and
  `app->placement[added] = app->target[added]`
  (`src/amiga_status.c`, `program_poll_result`).
- F19 GadTools (`../amiga-refs/RKM_Libraries_3rd_ocr.txt:15134-15140`,
  `../amiga-refs/amigaos-3.2/Autodocs/gadtools.doc:126-134`): a
  `CHECKBOX_KIND` gadget is 26x11 unless `GTCB_Scaled` (V39); it sends
  `IDCMP_GADGETUP`; its state is `GFLG_SELECTED` in `Gadget.Flags`; a
  keyboard equivalent toggles it with `GT_SetGadgetAttrs` and
  `GTCB_Checked`; `GA_Disabled` works on it.

Repository
- F20 `Makefile`: `HOST_CORE` and `HOST_HEADERS`, `HOST_TESTS`, one
  dependency line per test with extra sources, and the `host-test`
  target's own list; the Amiga build takes `src/*.c` by wildcard.
  `HOST_FLAGS` has `-Werror -pedantic`; the Amiga build does not fail on
  warnings. There is no `.github/` (no CI). `codex` is at
  `/opt/homebrew/bin/codex`; the cross compiler is at
  `~/GitRepos/ApolloCrossDev/Compilers/GCC-6.50-Dev`.
- F21 `--profile` prints `profile_report` (`src/amiga_main.c:1262-1415`);
  `--pip-dump PREFIX` writes `PREFIX-composed.ppm` at exit (`:3319`);
  `--bench-sweep SPEED` and `--damage-check` are described in
  `docs/verification.md`. Screenshots do not show PiP; a Settings dialog
  is a real window and does show.
- F22 Local `main` (7bc0bf0) is 27 commits behind `origin/main` and has
  no commits of its own. `after-1.0b6` has one unpushed commit, b242f5f
  ("todo: 1.0 released", `tasks/todo.md` only), that is not on
  `origin/main`.
- F23 Documents that describe what this PR changes:
  `docs/architecture.md` (module table `:13-35`, the preferences
  paragraph from `:245`), `DESIGN.md:54` (the Settings bullet),
  `README.md:7-11` (feature bullets), `RELEASE_NOTES.md` (top section
  "## 1.0", released), `docs/verification.md`. `PRODUCT.md` carries the
  `impeccable` schema marker.

## 3. Locked implementation decisions (all PR 1)

D1 The clock is a pin. New kind `PIN_CLOCK = 16` in the enum of F1. Its
`Item.path` is the reserved text `DOCK_CLOCK_PATH`, defined in
`include/dock_prefs.h` as `#define DOCK_CLOCK_PATH "Clock"` (no volume,
so it is no file; it is also the hover label through `pin_label_text`).
The clock is on exactly when an item of kind `PIN_CLOCK` exists; there is
no separate flag. `Item` gets no new field. Identity is always the kind,
never the path, outside `dock_prefs.c` and the startup loop.

D2 Portable dial, new `include/dock_clock.h` and `src/dock_clock.c`
(no OS calls; 32-bit integer math only: no `int64_t`, `long long`,
`float` or `double`; no supersampling; one coverage value per pixel):

```c
/* sin of an angle in half-degrees (any integer), Q14: 16384 is 1. */
int dock_clock_sin(int half_degrees);
/* Draws the dial into dst (square; every pixel is written): a disc of
   diameter art, (dst->width-art)/2 from the left and top, with the hands
   for hour 0..23, minute 0..59 and second 0..59. second -1: no second
   hand. hour -1: the bare dial, no hands or cap. A pixel's alpha is 0
   exactly outside the disc, for every time, and no pixel inside it is
   ever written with alpha 0 on the way. */
void dock_clock_draw(DockImage *dst, int art, int hour, int minute, int second);
/* A cache for s with the bare dial at every level, sized as
   dock_cache_build sizes levels and artwork. 0 without memory or when
   dock_cache_bytes(s) exceeds s->cache_limit; out is then empty. */
int dock_clock_cache_build(DockCache *out, const DockSettings *s);
/* Redraws one level of such a cache for a time and replaces its runs
   (NULL without memory, which the compositor allows). The caller
   restamps the cache. 0 when level is out of range. */
int dock_clock_cache_show(DockCache *cache, const DockSettings *s, int level,
    int hour, int minute, int second);
```

`dock_clock_cache_build` fills `image[]`, `runs[]`, `levels`, `bytes` and
takes a stamp with `dock_cache_restamp`, so `dock_cache_free` frees it
like any cache. The sine table is 181 `uint16_t` entries (0 to 90 degrees
in half-degree steps), generated once with Python
(`round(16384*sin(radians(i/2)))`) and pasted as a literal.

D3 Core helpers, added to `include/dock_core.h` and `src/dock_core.c`
without changing any existing line of `cache_build`:

```c
/* The side of level's square box. */
int dock_level_size(const DockSettings *s, int level);
/* The side of the centred square dock_cache_build fits square artwork
   into in a box of n: (n-extent)/2 from the left and top. */
int dock_art_extent(const DockSettings *s, int n);
```

`dock_level_size` returns the static `level_size`; `dock_art_extent` is
the formula of F7 with `fill` 256. A host test holds it to what
`cache_build` does (D14).

D4 The dial's look. R is the disc radius (`art/2`, in 1/16 px), the
centre is the disc's exact centre (no optical offset). Angles are
half-degrees clockwise from 12: hour hand `(hour%12)*60+minute`, minute
hand `minute*12`, second hand `second*12`. Colours are straight RGBA.

| Part | From | To | Half-width / size | Colour | Alpha |
| --- | --- | --- | --- | --- | --- |
| Glass disc | 0 | R minus rim | | 44,44,48 | 176 |
| Rim | R minus rim | R | rim = max(1 px, R/16) | 132,132,132 | 220 |
| Quarter ticks (12, 3, 6, 9) | 190/256 R | 220/256 R | max(0.5 px, 9/256 R) | 222,226,233 | 255 |
| Minor ticks (the other eight) | 204/256 R | 220/256 R | max(0.5 px, 6/256 R) | 222,226,233 | 140, times the fade |
| Hour hand | 0 | 128/256 R | max(1 px, 14/256 R) | 222,226,233 | 255 |
| Minute hand | 0 | 195/256 R | max(0.8 px, 10/256 R) | 222,226,233 | 255 |
| Second hand | -41/256 R | 205/256 R | max(0.5 px, 5/256 R) | 255,159,10 | 255 |
| Cap | centre | | radius max(1.25 px, 19/256 R) | 222,226,233 | 255 |
| Cap dot (with a second hand) | centre | | radius max(0.75 px, 10/256 R) | 255,159,10 | 255 |

Tuned by the design pass (§4.4, 2026-12-25), the values in the code: minute
hand To 184 (it ran into the quarter ticks at :00, :15, :30, :45); least
half-widths quarter ticks 0.75 px, hour hand 1.1 px, minute hand 0.9 px,
second hand 0.7 px (grey at 32 to 36 px). T3 and T4 hold unchanged.

The minor ticks' fade is `clamp((art-32)*256/16, 0, 256)`: none at 32 px
of artwork and below, full from 48 px, so nothing pops during zoom. Ticks
and hands are capsules (round ends). Order: disc and rim, ticks, hour
hand, minute hand, cap, second hand, cap dot. Paint over glass mixes the
colour by coverage and raises alpha toward 255 by the same coverage. No
numerals, no shadow. The glass and rim values are the close button's
(F8); the hands use the control tone. The table's numbers are the only
part of the look the design pass (§4.4) may tune; the structure is fixed.

Edges are antialiased from the distance to the shape: the disc and rim
from `(d2-r2)` scaled by a precomputed reciprocal of `2r` (no square
root per pixel), a capsule from its perpendicular distance (the hand's
unit vector from `dock_clock_sin`, Q14) with an integer square root only
at its round ends. The interior of the disc is filled by row spans. Each
hand, tick and cap visits only its own bounding box. Coordinates are in
1/16 px, so every product fits 32 bits at 192 px.

D5 The pin's cache holds the dial with its hands; there is no separate
face cache. A level is redrawn from scratch (`dock_clock_cache_show`)
only when it is about to be shown and does not show the current time.
State lives in `src/amiga_clock.c` as one file-static struct (so `App`
keeps its size, F1):

```c
typedef struct {
    unsigned long stamp;      /* the pin's cache stamp after the last redraw */
    int now;                  /* the time to show, -1 before the first read */
    int seconds;              /* the second hand is on */
    int key[DOCK_MAX_LEVELS]; /* the time each level shows, -1 the bare dial */
    unsigned long renders;    /* --profile */
    uint64_t render_ticks, render_peak;
} ClockState;
```

The time key is `minute12*64 + (seconds ? 1+second : 0)`, with
`minute12 = (tv_secs % 43200)/60` from timer.device `GetSysTime` (the
system's local time; no DOS call). A cache whose stamp differs from
`stamp` is a new or swapped cache: every `key[]` is -1.

D6 `src/amiga_clock.c`, declared in `src/amiga_app.h` under its own
comment block:

```c
/* Its item index, or -1 (static inline in amiga_app.h). */
static inline int clock_index(const App *app);
/* Adds the clock pin at the end of the row: index+1, also when it is
   there already; -1 without room (dock_items_fit) or memory. */
int clock_add(App *app);
int clock_seconds(void);
/* 1 when the choice changed; the next frame shows it. */
int clock_set_seconds(int on);
/* On a live tick: 1 when the time to show changed. 0 without a clock
   pin, before timer.device is open, and while the clock pin itself is
   being dragged (its picture stays as it was picked up). */
int clock_tick(App *app);
/* Before level of the clock pin's cache is shown: redraws it if it does
   not show the current time, then restamps the cache. Reads the time
   first when none was read and timer.device is open. */
void clock_show(App *app, Item *item, int level);
/* --profile: "Clock: renders=%lu avg_us=%lu max_us=%lu seconds=%d". */
void clock_profile(const App *app);
```

`clock_add` calls `input_invalidate(app)` before `append_item(app,
DOCK_CLOCK_PATH, PIN_CLOCK, &cache)`. `clock_set_seconds` sets `now` to
-1 so the next `clock_show` reads the time in the new key form.
`clock_profile` prints only with a clock pin and is called at the end of
`profile_report`.

D7 Hooks in `src/amiga_main.c` (nothing else there changes shape):
- Event loop, right after `due = live_due(app);` (F9):
  `if (due && clock_tick(app)) redraw = 1;`
- `draw`, in the row loop (F3), for an item of kind `PIN_CLOCK` that is
  not the dragged one: `clock_show(app,&app->items[item],placement[i].level)`
  before `dock_renderer_draw`; and for the dragged pin, before its
  `icon` is taken at its `level`.
- `update_drag_preview` (F5): `clock_show` for `level`, and for level 0
  where `cache.image[0]` is taken.
- `apply_gesture`'s launch branch (F11): a `PIN_CLOCK` item launches
  nothing (no `launch_pin`, no `record_launch`); the flash and an open
  stack's closing stay as for any pin.
- `apply_preferences`' resize loop (F18): a `PIN_CLOCK` item builds its
  candidate with `dock_clock_cache_build(&swap[i],&next)` instead of
  loading an icon.
- `draft_fits`: the count is `app->count`, plus one when the draft has
  the clock and no clock pin exists, minus one when the draft has no
  clock and one exists.
- `current_ui_prefs` fills `clock` (a clock pin exists) and
  `clock_seconds`.
- `save_config`: `prefs->clock_seconds = clock_seconds();` (the clock
  pin's path goes into `prefs->paths` like any pin's).
- Startup: `clock_set_seconds(app->prefs.clock_seconds)` after
  `read_config`; in the pin loop (F15) a path equal to `DOCK_CLOCK_PATH`
  (`strcmp`) is added with `clock_add` instead of `pin_path`, and a
  negative result shows "Not enough memory for the clock." and goes to
  `done`, as a failed pin does. The fit check on `app->prefs.count`
  already counts it.
- `profile_report` ends with `clock_profile(app)`.

`src/amiga_status.c` (F13): a `PIN_CLOCK` item adds nothing to `kinds`,
goes to the worker with `kind = 0` and `running = 0`, and
`program_poll_result` skips it beside stacks.

D8 Preferences (`include/dock_prefs.h`, `src/dock_prefs.c`).
- `DockPrefs` gains one field, last: `int clock_seconds;` (the second
  hand is on).
- In memory the clock is an entry of `paths[]` equal to
  `DOCK_CLOCK_PATH`, at its place in the row. In the file it is never in
  `"paths"`.
- Two new keys (enum values `CLOCK`, `CLOCK_SECONDS`, names `"clock"`
  and `"clock_seconds"`):
  `"clock": N` (integer, N >= 0): the clock pin is on, at index N of the
  saved row (before the Nth entry of `"paths"`; N at or past their count:
  last). No key: no clock.
  `"clock_seconds": true|false`. No key: false.
- Read: `"clock"` uses `read_integer` and fails the read when negative;
  `"clock_seconds"` uses `read_boolean`. After the maps are applied
  (F14), when `"clock"` was read and `count < DOCK_MAX_ITEMS`, insert
  `DOCK_CLOCK_PATH` at `min(N,count)`, moving `paths`, `sorts` and
  `clicks` together; its own sort and click are the defaults
  (`DOCK_SORT_NAME`, `DOCK_CLICK_STACK`). With 32 paths the clock is
  dropped. The key order in the file does not matter.
- Write: entries equal to `DOCK_CLOCK_PATH` are left out of `"paths"`
  and of both maps; after the maps, `,\n  "clock": N` with N the number
  of paths written before the first such entry (only when there is one),
  then `,\n  "clock_seconds": true` when set. A file without a clock and
  without the second hand is byte for byte what 1.0 writes.
- `dock_prefs_migrate` is unchanged (an old Folder Stack still goes
  last, after the clock).
- 1.0 skips both keys (F14) and keeps every pin; its next save drops
  them.

D9 `App`'s layout. `DockPrefs` grows by `sizeof(int)`; `App.pip_dump`
(F16) becomes `char pip_dump[CONFIG_CAP-sizeof(int)]`, so every field
after it keeps its offset and `App` its size. Beside `App`:
`_Static_assert(sizeof(DockPrefs)+sizeof(((App *)0)->pip_dump) == 17952, ...)`
(17184 + 768). `Item` and `ProfileStats` are not touched.

D10 Settings (`include/amiga_ui.h`, `src/amiga_ui.c`).
- `DockUIPrefs` gains `int clock, clock_seconds;` after `edge`.
- A fifth row between Position and the buttons, on the same label
  column: a `CHECKBOX_KIND` gadget `GID_CLOCK` labelled `"_Clock"`
  (`PLACETEXT_LEFT`) at `x`, and on the same row a second one,
  `GID_SECONDS`, labelled `"Second _hand"` (`PLACETEXT_RIGHT`), its box
  `2*MARGIN` to the right of the first box. Both are the native 26x11
  box, centred in the row's height (`y+(row-11)/2`), with
  `GTCB_Checked` from the draft and `GT_Underscore`. The second is
  `GA_Disabled` while Clock is not checked.
- Ids: `GID_CLOCK` and `GID_SECONDS` are added after `GID_SAVE`.
  `SettingsView` gains `struct Gadget *clock, *seconds;`. The window's
  IDCMP adds `CHECKBOXIDCMP`. Height: `5*row+3*MARGIN+3*GAP`. The width
  guard also requires the second checkbox and its label to end at or
  before `right`.
- `dialog_poll`: on `IDCMP_GADGETUP` for either id, the draft takes
  `(g->Flags & GFLG_SELECTED) != 0`. A change of Clock enables or
  disables Second hand, clears `fit_valid` and calls
  `update_limits(ui,1)` (the row is one pin longer or shorter).
- `settings_key`: `c`/`C` toggles Clock, `h`/`H` toggles Second hand
  (only while Clock is checked), each with `GT_SetGadgetAttrs` and
  `GTCB_Checked`, with the same follow-up as a click.
- `dock_ui_set_busy` also disables and re-enables the two checkboxes
  (Second hand stays disabled afterwards while Clock is off).
- Nothing else in the dialog moves or changes.

D11 Save. `apply_preferences` keeps its transaction (only the two
changes of D7). In the event loop's `DOCK_UI_SAVE` branch (F18), after
`apply_preferences` succeeded and before `dock_ui_close_dialog`:
- draft has the clock, no clock pin: `before = app->count`; `clock_add`;
  on success `recreate = !rest_after_pin_change(app,before)`, and when
  the surface stays, `app->placement[app->count-1] =
  app->target[app->count-1]`; `save = 1`. On failure
  `message("Not enough memory for the clock.")`.
- draft has no clock, a clock pin exists: `remove_pin` on it, then
  `recreate = !rest_after_pin_change(app,app->count+1)`; `save = 1`.
- `if (clock_set_seconds(action.prefs.clock_seconds)) save = 1;`
The pass's existing `save_config` and `recreate` steps do the rest. The
new pin is the last item of the row.

D12 Dragging the clock out to Remove, or Del over it, removes the pin
through the existing `remove_pin`: the clock is then off, the saved file
has no `"clock"`, and Settings shows Clock unchecked. `"clock_seconds"`
keeps its value. Nothing new is needed for reorder, hover, zoom, label,
press dimming or the drag picture beyond D7's `clock_show` calls.

D13 `Makefile`: `build/test_clock` joins `HOST_TESTS` and the
`host-test` list, with
`build/test_clock build/test_clock_sanitize: src/dock_clock.c include/dock_clock.h`.

D14 Host tests. Expected values are written down before the code they
test (§4.2).
- New `tests/test_clock.c`:
  T1 sine: `dock_clock_sin` gives 0, 143, 8192, 11585, 14189, 16384 for
  0, 0.5, 30, 45, 60, 90 degrees, is odd and periodic (720), and
  `(sin*sin+cos*cos)/16384` is within 4 of 16384 for all 720 angles.
  T2 geometry: `dock_level_size` and `dock_art_extent` against a cache
  built by `dock_cache_build` from an opaque square source (each level's
  box side and alpha bounds), for the default settings and for 72 to
  144 px.
  T3 bare dial (`dock_clock_draw` with hour -1) for the box and artwork
  pairs (32,28), (48,42), (64,56), (127,111) and (192,168): corner alpha
  0; the centre pixel is the glass (44,44,48,176); the image equals its
  mirror images and its transpose within 2 per channel; on the vertical
  axis the pixel one row inside the disc's top (127) and two rows inside
  it (192) is the rim, exactly 132,132,132,220 (rim 3.47 and 5.25 px).
  T4 hands at (64,56), R 28, where the axis lies between pixel columns
  31 and 32 and both hands are wider than 2 px: at 3:00 the pixel
  (32, 32-17) on the minute hand and the pixel (32+10, 32) on the hour
  hand are 222,226,233,255 and the pixel (32-14, 32) is the glass; at
  6:00 the pixel (32, 32+10) is the hand. Second hand at (63,55), R
  27.5, where the axis runs through the centres of row and column 31:
  with second 15 the pixel (31+19, 31) is 255,159,10,255, with second -1
  it is the glass.
  T5 support: for every minute of twelve hours (720) without a second
  hand, and for every 37th minute with each second 0..59, at (32,28),
  (64,56) and (192,168): the set of alpha-0 pixels equals the bare
  dial's.
  T6 no residue: showing time A then time B in one cache level gives the
  bytes of a fresh cache shown at B; showing the same time twice changes
  nothing; 0:00, 12:00 and (hour 15) 3:00 against 3:00 are byte equal.
  T7 cache: `levels`, each level's size, `bytes == dock_cache_bytes(s)`,
  a nonzero stamp; a `cache_limit` below the need returns 0 and leaves
  `out` empty; after `dock_clock_cache_show` the level's runs equal
  `dock_image_runs` of its image.
  With `DOCK_CLOCK_SHEET=<file>` the test also writes a PPM contact
  sheet: the dial at 32, 48, 64, 96 and 128 px, at 10:09 without and at
  10:09:36 with the second hand, composed over a dark (86,90,98) and a
  light (200,204,210) ground. It is evidence and the design pass's
  input, not a golden.
- `tests/test_prefs.c`, new `test_clock`: a clock at index 0, in the
  middle and last survives write and read at the same place, with the
  neighbours' sorts and clicks still on their own paths; the written
  text has no `"Clock"` inside `"paths"` and has `"clock": N`; a file
  with `"clock"` before `"paths"` reads the same; `"clock": 99` puts it
  last; `"clock": -1`, `"clock": true` and a repeated `"clock"` fail the
  read; 32 paths plus `"clock"` reads 32 paths and no clock;
  `"clock_seconds"` round trips alone and with the clock; prefs without
  clock and second hand write exactly the text they wrote before this
  change (compare with a literal).
- The render goldens and every existing test stay as they are.

D15 Documents, in this PR: `docs/architecture.md` (two module rows; a
"Clock" paragraph: the pin, the lazy per-level redraw, the tick on the
live timer, the alpha invariant, the file keys; the preferences
paragraph), `DESIGN.md` (one bullet for the dial's look; the Settings
bullet names Clock and Second hand), `README.md` (one feature bullet and
one row in the Use table), `docs/verification.md` (the clock test and
the sheet), `RELEASE_NOTES.md` (a draft section "## 1.1 (draft)" on top,
only claims with a verification entry in `tasks/todo.md`; no release, no
tag), `tasks/todo.md` (a section with the checklist and results),
`tasks/lessons.md` for any correction.

D16 Not built: numerals, a digital readout, a date, alarms, a menu on
the clock pin, a click action, time zones, a smooth-sweeping second
hand, per-clock options beyond the second hand.

## 4. Quality obligations

4.1 Build. `make host-test`, `make host-sanitize`, `make amiga`: all
pass; the Amiga build's output shows no warning (read it).
`grep -nE "int64|long long|float|double" src/dock_clock.c` prints
nothing.

4.2 Expected values first. T1's six sine values, T3's and T4's pixel
positions and colours, and the prefs texts of D14 are written into the
tests before `dock_clock.c` and the prefs change exist; the code is then
made to pass them. A failing expectation is a code defect unless the
plan's own arithmetic is shown wrong (then record it as a deviation).

4.3 Going back. A scratch test outside the repository compiles
`git show v1.0:src/dock_prefs.c` (with v1.0's headers) and reads a file
written by the new `dock_prefs_write` with a clock in the middle and
the second hand on: the read succeeds and every path is there in order.
Record the command and result in `tasks/todo.md`.

4.4 Design skill. This PR adds user-facing UI. Before the review loop,
invoke the Skill tool with skill `impeccable`: first `critique`, then
`polish`, on (a) the contact sheet of D14 and a `--pip-dump` of the real
dock with the clock, and (b) a screenshot of the Settings dialog with
the new row. Its craft bar applies inside the project's rules:
`DESIGN.md`, native GadTools controls, exact centring by bounding box
(never an optical offset), press feedback by dimming only, and "never
remove an existing visual/UX element without asking". Where they
conflict, the project's rules win. It may tune the numbers in D4's table
and the checkbox row's spacing; it may not change D4's structure, add
elements, or restyle anything else. Tuned numbers are recorded in the
handover, and T3/T4 are updated to the tuned values before the code.

4.5 Hardware (Vampire, amiga MCP, 192.168.0.229), on the system that is
booted. Identify it first (`amiga_system_info`, `Version`). Test docks
run from an Execute script with `--config RAM:DockAwesome-clock.json`
(a copy of the user's file); the user's `ENVARC:DockAwesome.json` is
touched only by the installed build. Checks:
1. `--caps` equals the installed build's.
2. Settings shows the new row (screenshot). Clock checked, Save: the
   dock shows the dial with the time `Date` gives (`--pip-dump`, the
   composed image read on the host), the file has `"clock": N` and no
   `"Clock"` in `"paths"`.
3. After more than a minute a second dump shows the next minute, and the
   profile's `Clock:` line counts the redraws.
4. Second hand checked, Save: the file has `"clock_seconds": true`; a
   30 s idle run with `--profile` redraws about once a second and the
   `Damage:` share stays at the clock's slot.
5. Drag the clock to another slot: `"clock"` in the file follows. Drag
   it out to Remove: the pin is gone, the file has no `"clock"`,
   Settings shows Clock unchecked.
6. Start with the clock in the file: it is at its saved slot. A click
   on it opens nothing and shows no requester; a right-click on it shows
   no menu.
7. `--damage-check` over a run with the second hand on, a hover across
   the clock and a drag of it: `compose_mismatch=0 convert_mismatch=0`.
8. Clean Ctrl-C; RAM: cleaned; the new build installed in place and
   running with the user's own preferences (clock off until the owner
   turns it on); `Status` shows exactly one dock; note the build number.
The agent drives every gesture itself (relative `amiga_drag` and
`amiga_click`, `--profile` counters; on AmiKit XE at the doubled
coordinates of `tasks/lessons.md:594`). The one thing only the owner can
judge is how the dial looks on the monitor: ask once, at the end, with
one thing to look at, and do not wait for the answer.
Other boots (ApolloOS, Coffin, AmigaOS 3.2.3, 3.9, 3.1.4.1, AmiKit XE)
are checked only if the owner brings them up; each one not run is listed
as "Not run" and gets no claim in the release notes.

4.6 Performance (measure, do not assume). The cost this design removes
is redrawing the dial when nothing changed; what it adds is one level's
redraw (`Clock: max_us`) in a frame where the clock's level is shown
for the first time in that minute (or second). Baseline binary: v1.0
built in a separate worktree outside the repo's `build/`, uploaded to
RAM: under another name, deleted after the batch. In one session, back
to back, each from an Execute script with `--profile` and the same
RAM: config: old / new with the clock off / new with the clock and the
second hand on / old, each `--bench-sweep 8`. Pass: `render_us_avg` and
the stalled frames (`Frame pacing`) of both new runs lie within the two
old runs' spread plus 3%; `Clock: max_us` is recorded. If the clock-on
run fails: first prerender the clock's levels one per idle live tick
(beside `prebuild_label`), measure again; if the clock-off run fails,
the layout assertion of D9 is the first suspect: compare `App`'s field
offsets between the builds. A failed criterion is fixed and measured
again; it is not explained away.

4.7 Claims. Release notes and PR text state only what has a
verification entry; anything not run is listed as "Not run".

## 5. Review procedure (Heavy)

Severity: P0 crash, hang, data loss or lost preferences; P1
merge-blocking correctness defect, regression or unmet requirement; P2
concrete non-trivial defect, edge-case failure or missing test that
would let a real defect through. Style, naming, optional refactoring and
unproven theory are not findings.

Order, strictly one at a time (never two reviewers, and never a reviewer
beside a build, Codex or a hardware run; check that the previous job has
ended before starting the next):
1. One self-review of the diff against §3 and Q1-Q6 by the implementing
   session (correctness, missed requirements, regressions, missing
   tests). Fix.
2. §4.1 green, §4.3 done, §4.4 done, and an agent-driven smoke run of
   §4.5 steps 2 and 5 on the booted system.
3. Opus review: `Agent({ subagent_type: "general-purpose", model:
   "opus", prompt: <below> })`, fresh context, adversarial, P0/P1/P2 only
   with file:line and a concrete failure scenario, report capped at
   about 300 words plus tables. Fix, commit, run a new fresh Opus round;
   stop after one clean round.
4. Codex: `codex exec review --base main
   --dangerously-bypass-approvals-and-sandbox`. Fix valid P0/P1/P2
   findings, rerun only if code changed; if tokens are unavailable, skip
   and say so in the handover. Run `git status --short` afterwards.
5. §4.5 and §4.6 with the reviewed build. If hardware forces a code
   change, commit it, rerun §4.1 and run one more Opus round on that
   delta.
6. One Fable final pass: `Agent({ subagent_type: "general-purpose",
   model: "fable", prompt: <below> })`. A blocker is fixed, its
   verification rerun, and one new Fable pass run.
Never `subagent_type: "fork"` and never a model alias as
`subagent_type`. Models are named by alias only (`opus`, `fable`).

Reviewers re-derive only these claims:
- R1 the alpha invariant of D2/D4: no redraw changes which pixels have
  alpha 0 or writes a transient 0 inside the disc, so the handler's
  snapshot (F5) stays valid while the main task rewrites a level;
- R2 every path that shows a level of the clock pin's cache calls
  `clock_show` first (F3, F5: the row, the dragged pin, the drag
  preview's two levels), and a swapped or rebuilt cache never shows a
  stale or bare dial (the stamp rule of D5);
- R3 preferences (D8): no path is lost or reordered by the insert and
  the write, sorts and clicks stay with their pins, the reserved entry
  is never written into `"paths"`, 32 pins plus a clock cannot overflow;
- R4 nothing treats `DOCK_CLOCK_PATH` as a file: no `launch_pin`, no
  icon load in the resize loop, no status poll, and Save's add/remove
  (D11) leaves the row, the surface and the file consistent when
  `apply_preferences` changed size or edge in the same Save;
- R5 `dock_clock.c` stays within 32 bits at a 192 px box, and D9 keeps
  `App`'s size and offsets.

Opus prompt: "Review the diff `git diff main...dock-clock` in
/Users/reinedelwall/GitRepos/DockAwesome against tasks/plan-dock-clock.md
§3 (D1-D16) and its requirements Q1-Q6. Re-derive R1-R5 of §5 from the
code. Report only P0/P1/P2 findings (definitions in §5) with file:line
and a concrete failure scenario; no style or refactoring. You may run
`make host-test`. At most 300 words plus tables."

Fable prompt, in this order: (a) "Requirements:
/Users/reinedelwall/GitRepos/DockAwesome/tasks/plan-dock-clock.md, the
owner's request and Q1-Q6 at its top, §3 (D1-D16) and §4"; (b) the
complete output of `git diff main...dock-clock` (as a file path with the
changed-file list if it is too large to paste); (c) every Opus and Codex
finding with its resolution; then only: "Is this implementation complete
against the original requirements, and is there anything blocking
merge?"

## 6. Delivery procedure

- `git fetch`; confirm local `main` has no commits that `origin/main`
  lacks; fast-forward `main` to `origin/main`; create `dock-clock` from
  it. Never commit on `main`.
- First commits on the branch: `git cherry-pick b242f5f` (the owner's
  unpushed `tasks/todo.md` note from `after-1.0b6`, so this PR's todo
  section does not conflict with it), then this plan and the kickoff
  file as they are.
- Commit after each review round and each hardware batch; push nothing
  until §5 is clean and §4 is recorded.
- Then push once, open the PR as a draft (`gh pr create --draft --base
  main`), check `gh run list --branch dock-clock` (no workflows exist;
  expect none), and only then, as a separate command, `gh pr ready <n>`.
  If the hardware evidence (§4.5 and §4.6 on the booted system) could
  not be collected because the Amiga or the owner was unavailable, leave
  the PR a draft with a "Blocked on hardware" checklist and say so in
  the handover.
- Push and PR creation are pre-authorized by this workflow.
- Merging is not authorized - never merge, never enable auto-merge. The
  owner merges.

## 7. Standing constraints

- Repo text is English; replies to the owner are Swedish, plain words.
- A local build is "build N", never a version.
- `tasks/lessons.md` and the memory files under
  `/Users/reinedelwall/.claude/projects/-Users-reinedelwall-GitRepos-DockAwesome/memory/`
  bind all hardware work. The ones that bite here: transfers with `acp`
  (bounded wait, one file at a time); one dock at a time, also for CLI
  test docks; stop a CLI test dock by its CLI; start a dock from a
  script that ends; no rollback copies or variants on the Amiga; clean
  RAM: after each batch; one install step per call; screenshots do not
  show PiP (use `--pip-dump`); CPU-bound test programs at
  `ChangeTaskPri -30`; never `Avail FLUSH`; when an agent gesture fails,
  check `downs`/`ambiguous` and aim before blaming the build; every test
  that stops the dock ends with the dock running again; do not stop a
  dock the owner is trying out.
- One code path for every system: no per-OS branches for this feature.
- Never remove or restyle an existing UI element; this PR only adds.
- Centre by the bounding box, exactly. Press feedback is dimming only.
- Simplicity first; touch only what the decisions need.

## 8. Assumptions (owner may veto asynchronously)

- A1 The look is the dock's own smoked glass (the close button's glass
  and rim) with hands in the control tone, not a white wall-clock dial:
  "med transparens" is read as the glass showing the plate through it.
  The alternative is a change of D4's colour and alpha columns only.
- A2 The second hand is orange (255,159,10), the one accent, so it
  reads apart from the other two hands.
- A3 The second hand is a second Settings checkbox, "Second hand", off
  by default and disabled while Clock is off.
- A4 A click on the clock does nothing (the pressed dimming and flash
  show as for any pin); a right-click shows no menu.
- A5 Dragging the clock out to Remove turns it off (Clock in Settings
  is then unchecked); turning it on again puts it last in the row.
- A6 The clock shows the system's local time as timer.device gives it;
  the hour hand moves with the minutes, the minute hand steps once a
  minute, the second hand steps once a second.
- A7 The time is checked on the live timer (100 ms at rest), so a step
  can show up to 0.1 s late; no extra timer is added for it.
- A8 While the clock pin is being dragged its picture stays at the time
  it was picked up, and it stands still while a native menu is held.
- A9 Its hover label is "Clock".
- A10 Going back to 1.0 keeps every pin; the clock is gone there and
  from the file at 1.0's next save.
- A11 The draft release notes section is headed "## 1.1 (draft)"; the
  owner names the release.
- A12 The new build stays installed on the booted system after
  verification, as with earlier branches, with the clock off until the
  owner turns it on.
- A13 With 32 pins there is no room for the clock: Settings refuses the
  Save with the existing "do not fit" message.
- A14 Merging was not asked about (this preparation ran without access
  to the owner): it stays forbidden.

## 9. Handover contract

`tasks/handover-dock-clock-pr1.md`, facts only, no diary, no repeated
plan text:
- implemented scope (by D number)
- deviations from this plan, each with evidence and rationale (also any
  number of D4's table the design pass tuned)
- assumptions made during implementation
- verification commands and results (host, build, §4.3, the hardware
  checks, the old/new/new/old sweep table and `Clock: max_us`)
- Opus / Codex / Fable findings and resolutions; Codex skip reason if any
- hardware not run, and what is needed from the owner for it
- installed build on the booted system, and leftovers to delete at the
  next boot
- delivery state: one push, PR opened as draft, then ready or left
  draft (the handover is committed before the push, so the PR URL itself
  goes in the PR and the session's final report)
- "FINAL PR - no further kickoff"

## 10. Addendum: selectable faces, "7 Kromring" first (2026-12-26)

The owner, after seeing the first dial: "Vi provar med 7, men gör så att man
kan välja urtavla och att vi kan lägga in flera. Men för testet räcker det
med en." Design 7 is a sketch rendered in Python (chrome bevel ring,
recessed near-white face, black ticks and hands with a highlight, red second
hand, centre ball, drop shadow, soft reflection).

This supersedes D4 (the look), D5's "redrawn from scratch, no face cache",
D2's drawing and cache functions, D9's number, A1, A2 and T3-T7. The smoked
glass dial is removed (it is in the history). Everything else stands.

E1 Registry (`include/dock_clock.h`, `src/dock_clock.c`): `dock_clock_faces[]`
of `DockClockFace { key, name, dial, hands, second, glass }`. `key` is what the
preferences hold and never changes; `name` is what Settings shows. The first
entry is the default. A new face is one entry and its drawing functions:
Settings, preferences, caches and tests go through the table.
- `dial(image, art)` draws everything that stands still, every pixel.
- `hands(image, art, hour, minute)` draws over it.
- `second(image, art, second)` draws the second hand (none at -1) and what
  lies above all hands (the ball), over that.
- `glass`: the hands raise alpha under them, so the runs are rebuilt with
  each redraw. 0 when the dial is opaque under its hands.

E2 The alpha invariant: `dial` alone decides which pixels have alpha 0. The
drop shadow lies outside the disc, so the support covers it. Drawing hands
never makes an alpha 0 pixel visible or lowers an alpha.

E3 Three layers per level, in one allocation: `image[l].pixels` is the shown
image, followed by the still dial and by the dial with its hour and minute
hands. `dock_cache_free` and every cache swap or rollback carry all three
without knowing. The dial is drawn once, when the cache is built. A new
minute copies the dial and draws two hands; a new second copies that and
draws the second hand and the ball. No new fields in `App`, `Item` or
`DockCache`. `DockCache.bytes` still counts the shown images.

E4 While the dock idles, the hour and minute layers are brought to the
current minute, one level per live tick, now also with the second hand on
(it is drawn over them). Nothing on screen changes, so nothing is restamped.

E5 Chrome, after the sketch, with N the box side and R the disc radius
(0.983 of half the artwork extent: the sketch's 0.43 N), centred exactly on
the box:

| Part | Geometry | Colour |
| --- | --- | --- |
| Drop shadow | the disc moved (0.012, 0.04) N, soft 0.056 N, faded to 0 at the box edge | black, alpha 135 |
| Ring | 0.85 R to R; bevel turns at 0.9175 R | 255,255,255 to 80,85,95 along 45 degrees; inner half reversed |
| Face | 0 to 0.85 R | 255,255,252 to 196,200,208 along 20 degrees from vertical |
| Inner shadow | the face less itself moved (0.012, 0.035) N, soft 0.04 N | black, 140 |
| Quarter ticks | 0.62 to 0.74 R, half-width 0.04 R | 30,32,38 |
| Other ticks | 0.68 to 0.74 R, half-width 0.022 R | 30,32,38 |
| Hour, minute hand | 0 to 0.46 R, 0.66 R; half 0.058, 0.042 R | 30,32,38; highlight +70 at 0.4 of the half-width |
| Second hand | -0.16 to 0.72 R, half 0.018 R | 215,45,40; highlight +70 |
| Ball | 0.085 R | 255 to 90,90,95 along 45 degrees |
| Hand shadows | moved 0.022, 0.030, 0.042, ball 0.020 N down, 0.6 of it right | black, 120; ticks 0.008 N, 80 |
| Reflection | the face above a circle of 1.25 face radii | white, 80 fading downwards |

Least half-width 0.9 px. The reflection lies over the hands, as in the sketch.
Departures from the sketch: the disc is opaque (the sketch's face had alpha
235 to 240): the compositor copies opaque pixels and blends the others, and the
runs then never change. The dial is dithered for the overlay's RGB565, which
truncates: 8 steps of red and blue and 4 of green would show as bands.

E6 Preferences: `DockPrefs` gains `int clock_face`, last; `pip_dump` gives up
one more int, and D9's assertion keeps its sum. Key `"clock_face": "chrome"`,
written with a clock pin, or without one when the face is not the default. A
missing key, an unknown name and a value that is no string read as the
default. 1.0 skips the key and keeps every pin.

E7 Settings: one more row below Clock, a `CYCLE_KIND` gadget "_Face" with the
registry's names, disabled while Clock is off; keys f and F step it. The
rows above keep their places; the dialog is one row taller. Save swaps the
clock's cache for one with the chosen face (built first; on failure the old
face stays and a message says so).

E8 Tests, written first: T3 the opaque disc equals its mirror images at every
box from 32 to 192 px (exact centring at both parities), ring and face
colours at known points; T4 hand, highlight and second hand colours at 192
px; T5 the support and opaque sets equal the bare dial's for every time; T6
layers leave no residue; T7 the cache, runs and a second, glass face local to
the test through the same functions; T8 registry keys unique and found,
unknown is the default; T9 dithering: after truncation to 565 no flat band
of a face row is longer than without it, and the mean is within one step.
Preferences: the key's round trip, unknown, missing and wrongly typed.

E9 Hardware: 4.5 again on the new face, 4.6 with clock off, on, and on with
the second hand; banding judged on a `--pip-dump` truncated to 565, as the
dump itself is 24-bit.

## 11. Addendum: eleven faces (2026-12-26)

The owner picked the dials to have under Face, by the sketches' numbers: 6,
7, 8, 10, 11, 13, 15, 16, 17, then 22 and 24. This replaces E1's functions
per face, the `glass` flag and E5's constants; E2-E9 stand.

| No. | Sketch | Key | Name | Marks |
| --- | --- | --- | --- | --- |
| 7 | Kromring | chrome | Chrome (default) | lines |
| 6 | Glaslins | lens | Glass Lens | lines, translucent |
| 8 | Mässingsur | brass | Brass | dots |
| 10 | Svart urtavla | black | Black | lines |
| 11 | Kopparur | copper | Copper | lines |
| 13 | Racinggrön | racing | Racing Green | 12 3 6 9 |
| 15 | Fickur | pocket | Pocket Watch | XII III VI IX |
| 16 | Sportur | sport | Sport | 12 3 6 9 |
| 17 | Frostat glas | frosted | Frosted Glass | lines, translucent |
| 22 | Skogsgrön | forest | Forest Green | 12 3 6 9 |
| 24 | Fosfor | phosphor | Phosphor | lines |

F1 A face is data: `DockClockFace` holds key, name, colours, ring width,
kind of marks and the strength of inner shadow, dome light and reflection.
One painter draws every row of the table. A new face of this family is one
row and no code.

F2 Colours and strengths are the sketches'. As in E5 a face with alpha 235
or more in the sketch is opaque here. Lens and Frosted keep theirs. Colours
are laid over what is there by alpha, so a mark on glass has no fringe.

F3 No `glass` flag, no runs rebuilt. The runs are the dial's, built once.
Hands only raise alpha inside the support, so an opaque run stays opaque;
a pixel that turned opaque inside a translucent run is blended, and blending
at alpha 255 gives the source exactly. `build_runs` goes back to 1.0's code:
the clock was the reason for its change, and no longer calls it per redraw.

F4 Numerals are drawn from line segments, no font. Each is centred by its
bounding box. The cap height is the sketch's share of the radius, but at
least 6 px (Roman 5.5): at the sketch's share they would be 4 px high in a
dock at its default size. Below a radius of 23 px (a 53 px icon at Size 36) the quarter ticks of the
other faces stand in for them. No fade between the two: it was tried, and a
dock that rests at such a size showed a numeral on top of a tick.

F5 Dither: every gradient, with the step divided by the pixel's alpha on
glass. Marks and hands are drawn over the dither and stay flat.

F6 Tests, before the code: T3, T5, T6 for every face; T10 colours of ring,
face and marks against the sketches at 192 px; T11 the numerals: present at
192 px, absent at 36 px, the bounding box of 12 and 6 (XII, VI) centred on
the axis; T12 a dock drawn with the dial's runs equals one drawn by
scanning the pixels, for the glass faces at several times.

F7 Hardware: every face chosen in Settings, one dump each, judged at 565;
the sweep of 4.6 with the slowest face. The dock is left with Chrome.

F8 Change, 2026-12-26: Frosted Glass (17, key `frosted`) is removed; the
owner did not like it on the dock. Ten faces remain. The strength of the
inner shadow, which only it varied, is a constant again. A preferences file
that names it reads as Chrome, like any name this build does not know.

F9 Change, 2026-12-26: Glass Lens (key `lens`) and Racing Green (16, key
`racing`) are removed at the owner's wish. Eight faces remain, all opaque
with a lit ring, so the colours lose their alpha and the painter its
translucent plate, light spot and flat ring. Hands now paint only the opaque
disc. Both keys read as Chrome.

F10 Change, 2026-12-26, the owner's wishes. Copper is removed (reads as
Chrome). Three faces are added: Boing (`boing`), Matrix Amber
(`matrix-amber`) and Matrix Neon (`matrix-neon`). After a look at Boing on
the monitor, all analogue faces got thick, long, rimmed hands, a thicker
second hand and fewer, bolder marks, and detail now grows with the level.
This replaces the hands' thin highlight, the steel ball and F4's fixed limit
for numerals. Times are minutes of the day, for the 24-hour digits.

F11 Change, 2026-12-26: on the monitor the hands of F10 were too thick and a
little too bright. Half-widths are two thirds of that (22 and 16 of 256 of
the radius, the second hand 6, the rim 8), the lengths stay. Light hands and
rims take the soft control tone, accents are toned down, and Boing's shaded
side is a little lighter.

F12 Change, 2026-12-26, the owner's wishes. Faces with a thin frame and an
outline of their own are added: Midnight, Desert, Sea Rings, Seventies,
Colour Blocks, Neutral; and Terminal, green 24-hour digits of 7 by 7 cells
cut to whole pixels. `DockClockFace` gets an outline and a picture. Then
every face that repeated another went: Brass, Black, Forest Green and both
LED matrixes with their code. Twelve remain. The keys of removed faces read
as Chrome.

F13 Change, 2026-12-26, after the owner saw all faces in a test dock. Boing
is brighter, with slimmer hands. Terminal's digits were cut to whole pixels
at every level and so jumped in a zoom: now only the rest and the full size
are, and all edges move evenly between (test T17). The painters take the
dock's settings instead of the artwork's extent for that. Neutral, too like
Chrome, and the leaf-shaped Colour Blocks are removed. Five square Blocks
faces come instead, with the lit ring's painter for any outline, and hour
marks that gain detail with the size. Fifteen faces.

F14 Change, 2026-12-26, the owner's wishes. Phosphor is removed (reads as
Chrome). The older faces get the finish of the Blocks faces: lit bevel, inner
shadow, dome or gloss, raised marks with an inlay (`inlay` in
`DockClockFace`), minute ticks and a texture each, fading in with the size.
Midnight, too dull, keeps its key and becomes a moon over mountains, chosen
from four sketches. With it the last flat face is gone, so the thin frame's
painter, the cushion outline and the radius in whole pixels are removed: one
painter for every plate. Test T18 bounds the change from level to level.
Fourteen faces.

F15 Change, 2026-12-26, the owner's choice after the test dock. Seven faces
remain: Chrome, Pocket Watch, Sport, Boing, Terminal, Midnight, Blocks
Sunset. Desert, Sea Rings, Seventies and the other four Blocks go (they read
as Chrome), with their outlines, pictures and palettes. The round faces
showed too little at rest: they now have all twelve hours at every size
(test T19), Pocket Watch and Sport numerals too. Sport is sleeker, plates
are smooth, and Boing's studs and Terminal's prompt are gone.

F16 Change, 2026-12-26, the owner's wish: Sport becomes Dark. Graphite and
gunmetal instead of red, grey marks, one soft blue accent. Colours and name
only; the key stays `sport`.

F17 Change, 2026-12-26, the owner's wishes. The hour hand is 0.62 of the
minute hand from tip to tip (0.71 before), none is thicker (test T4).
Midnight: a thinner frame lit from above, chosen from three sketches; no
sparkles; no marks at rest, and zoomed in they follow the frame's inner edge
(test T20); a full moon with a
halo. A realistic grey one was built first; the owner then chose the warm
fairy-tale moon from four sketches: its patches are a 24 x 24 table taken from
the sketch, a little deeper in colour for the owner's monitor. Blocks Sunset, dull and
close to the others, becomes Blocks Pop (key kept): turquoise, pink, yellow
and blue in a near-white frame, dark hands, white outlined hour marks.
Its hands, too thick and plain, are thinner tapered blades with a lit and a
shaded side under a raised cap; Dark and Blocks Sunset get them too, the
others keep flat hands, which read better there. Dark: smaller numerals farther
out, on a wider hour ring, and a lighter rim. Boing: a purer red, hardly
paler at rest. Blocks Sunset: all marks light.

F18: Night Panel replaces Dark and takes its key, `sport`, after the owner's
photos of car instruments at night. (A first version replaced Midnight, by a
misunderstanding; Midnight is back, with the warm moon.) Five green numerals
round the hour hand and a fan of orange minute ticks round the minute hand move
with the time: like Terminal's digits they are drawn with the hands, over a
dial that is built once (test T15).

F19, 2026-12-26, the owner's wishes after build 634. Chrome and Pocket Watch
have only their twelve marks at 36 px; Pocket Watch's four numerals, bars at
rest, and both dials' rings come with the size (test T19). Boing's minute hand
is 9 % shorter, its hour hand still 0.62 of it. Terminal's digits are four
fifths as tall as wide (test T17).

F20, 2026-12-26, the owner's wishes after build 636. A disc looks smaller than
a square as wide, so the four round faces are 3.8 % larger and Midnight and
Blocks Pop 2 % smaller; Terminal's panel keeps its size. The shadow of a disc
fades faster towards the image's border, which is nearer now (test T23, every
level of five docks). Terminal's digits are about 0.8 as wide as tall, as high
as before, with thinner upright strokes and half as much gap again (T17).

F21, 2026-12-26: Blocks Pop's hands are marginally clearer at rest, the owner's
wish: a weaker light edge and a darker lit side, no thicker, and nothing
changes from about 56 px up (test T24). Night Panel's second hand is a third
needle, thin, hot inside, with one weak halo, in place of a pale bar with a
dark rim (test T25, a whole revolution). A new second costs 0.71 ms a level at
32-64 px, before 0.87; the other faces' take 0.98 to 1.18.

F22, 2026-12-26: Pocket Watch's hands after the owner's choice of three
sketches: a ring near the tip, through which the dial shows, a short point and a
round counterweight; same reach, slimmer, no light rim. The ring opens as the
dial grows, from a plain pointed hand at rest (test T26). Its second hand has a
counterweight too, and the hub is gold.

F23, 2026-12-26: Terminal's hours are the brighter row, its corners rounder
(0.44 of half the side, as Midnight's, in two steps from 0.20), and its digits have one width: the 1 got a
foot from edge to edge and its stem in the middle, so both rows keep the same
columns in the middle of the panel at any time (test T27). The margins
are equal (6 and 6 px at 36, 12 and 12 at 68). Build 643 had the digits 1 px to
the left at rest, at the owner's wish; it was too much, and they are back. The digits
of a pair then came closer (3 px at 36, before 4; 5 at 68, before 6), the rows a
pixel apart more, and the case lost what the pairs did: 29 by 31 px at 36, 57 by
58 at 68. An odd width has no middle between two pixels: digits and case lie half
a pixel before it together, so strokes stay whole and margins equal (T27).

The seven-clock test dock's second hands went out from about 14 to 17 s of each
minute. Its own fault, not the product's: it changes the face for each pin, and
`read_time` leaves the seconds out for Terminal. The idle work that readies the
other levels, one per 0.1 s, reaches Terminal, the fifth pin, at that time; the
next tick then read a time without seconds for all. Logged on the Amiga, 90 s
each: 21 of 123 ticks without seconds, none of 88 after the fix, none of 95 in
the product with one clock.

Night Panel's second hand is green (30,200,72) with a core in the numerals' green
(54,228,88; a light core made it look pale), from tip to tail and over the hub, at the owner's wish; shape and
halo as before (T25).

Night Panel's hours shrink with the hour hand's distance as they fade: 100, 84
and 63 % (first 86 and 72) at 0, 1 and 2 hours, centred at 0.66, 0.70 and 0.74 of the radius, their
ticks likewise, all ending on one circle (T28, every minute of 12 hours). A
numeral keeps clear of the hour hand's tip and of its tick; below about 68 px all
are a little smaller for that, and an orange five-minute tick is as short as an
hour's where an hour is lit.

Code review fixes. Settings: `dock_dialog_rows` picks normal rows, tight rows, or
normal rows without the clock's two, so it opens wherever 1.0's four rows did.
`dock_clock_draft_size` gives Size back when Clock is unchecked and refuses a
clock the row cannot take (`ui_fit` is then 0). Save writes the file once, after
the clock's choices; when they change too, a failed write leaves the new
settings in use, unsaved, as for any other pin change. Terminal's scanlines end
at the inside of the frame, round corners included (T29).
