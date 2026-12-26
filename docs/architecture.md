# Architecture

DockAwesome separates layout, rendering, and screen output. It targets
ApolloOS on the Vampire 68080 with AMMX kernels and SAGA PiP2. The portable
core also builds on the host for tests.

```text
Workbench icons -> RGBA -> cached icon sizes
                               |
Pointer -> layout -> renderer -> frame -> native window or PiP2
```

## Modules

| Module | Role |
| --- | --- |
| `dock_core.c` | Settings, icon caches, layout, animation, and pixel conversion kernels |
| `dock_compose.c` | Compositor: plate, glass rows, and icon and overlay blending |
| `dock_geometry.c` | Bottom, left, and right geometry and hit testing |
| `dock_interaction.c` | Button pairs, drag state, and pin actions |
| `dock_renderer.c` | Pixel backend selection, damage tracking, and damaged PiP conversion |
| `dock_prefs.c` | JSON preferences |
| `dock_clock.c` | The clock pin's faces: a table of dials drawn in integer math, and the layered cache that shows them |
| `dock_sort.c` | Folder Stack orders: name, date modified, kind |
| `dock_text.c` | Text rules without OS calls: window titles that name a document, Shell quoting, text detection |
| `dock_profile.c` | Feature choice from probed capabilities, and why PiP cannot run |
| `amiga_caps.c` | CPU, chipset and OS capability probes, `--caps` |
| `amiga_main.c` | Items and icons, gestures, drawing, animation, timers, preferences, profile and the event loop |
| `amiga_surface.c` | Common surface open and close steps, and the profile |
| `amiga_surface_pip.c` | PiP backend: buffers and lease, live capture, coverage masks, conversion and present |
| `amiga_input_handler.c` | The `input.device` handler, its hit snapshots and button queue |
| `amiga_status.c` | Workbench status worker, window list, window actions and Shell targets |
| `amiga_clock.c` | The clock pin: its face and time, and which cache levels show it |
| `amiga_workbench.c` | `screennotify.library` client: release and reacquire the Workbench screen |
| `amiga_ui.c` | Menus, labels, Settings, About, and Folder Stack |
| `about_font.c` | Prerendered Vera Sans glyphs for About (generated) |
| `amiga_display.c` | Native capture and uploads for indexed and RTG screens |
| `amiga_pip.c` | PiP2 buffers, alignment, presentation, and lease |

The Amiga modules share one private header, `src/amiga_app.h`: the `App`
state, the input handler's context and snapshots, the status worker's
message, the profile counters, `SurfaceOps`, the cross-module
declarations, and the small helpers (`row_placement`, `pin_index`,
`profile_clock`, `viewport_limit` and others) as `static inline`, so each
module inlines them as the single file did. `App` keeps its field order;
`amiga_input.s` reads `VBlankState` by offset. Everything else stays
`static` in its module.

`dock_core.h` declares the caches, layout, settings, clamp helpers and
kernels; `dock_compose.h` declares the compositor (`dock_render_oriented_clip`,
`DockGlass`, `DockPanelShape`, `DockOverlay`, `dock_blend`). The private
`src/dock_pixel.h` holds the word load and store, run flag and level
lookup that the core, compositor and renderer share as static inline
helpers, so each pixel loop keeps them in its own translation unit.

`DockPixelBackend` selects C or AMMX kernels. Both use the same rounded
50% blend. Icons with partial alpha share the C compositor. The renderer
draws the overlays (running dots, the dragged icon) and the caller
presents the frame; screen memory stays in the native display layer.

## Platform capabilities

`amiga_caps.c` probes the machine once at startup into a `DockCaps`
table, and the screen depth again whenever Workbench reopens.
`dock_choose_profile` (`dock_profile.c`, host-tested in
`tests/test_profile.c`) turns the table and the requested mode into a
`DockProfile`: the backend, the pixel kernels, the UI shapes, glass and
antialiased text, and the input coordinate mode. Nothing is probed per
frame or per pixel; other code reads the stored caps and profile.

| Field | Probe |
| --- | --- |
| `cpu_080` | exec `AttnFlags` bit 10 (`AFF_68080`) |
| `ammx` | always in the AMMX build, which runs only on a 68080 |
| `saga_core`, `saga_pip2` | SAGA register `DFF3EA`, read only in the AMMX build or on a reported 68080; PiP2 needs 11900 or newer |
| `shaped_windows` | Intuition `lib_Version` 50 with the vector at 858, and Layers V50 |
| `rgb_rastport` | graphics.library `lib_NegSize` at least `$40E` (AROS RastPort RGB tags) |
| `alpha_text` | cybergraphics.library V51 with `BltTemplateAlpha` (`lib_NegSize` `$DE`) |
| `window_action`, `status_notify` | Intuition V50 vectors 942 and 930 |
| `apollo_console` | Intuition 50.7, input.device 41.4, console.device 41.7 |
| `screen_notify` | `screennotify.library` opens |
| `screen_depth` | `BMA_DEPTH` of the Workbench bitmap |

The dock is PiP only. PiP needs AMMX, PiP2 and a 16-, 24- or 32-bit
screen; when one is missing the dock shows the first missing need and
quits, and a PiP open that fails (pixel format, alignment, PiP2 taken)
shows its `surface_error`. A Workbench reopen on such a screen leaves the
dock closed until the next Workbench change. The glass
UI needs shaped windows, RGB tags and more than 8 bits, and antialiased
text the glass and `alpha_text`. On ApolloOS R9.5 on a Vampire every probe
succeeds and the choices match the earlier scattered checks. A new target
adds probes and table rows, not checks in drawing code. `--caps` prints
both tables.

## Surface backends

The backend is a `SurfaceOps` table (`amiga_app.h`). PiP is the only one:
`select_backend` points `app->surface` at `amiga_surface_pip` while no
surface is open (at startup and on Workbench reopen), so the table that
opened a surface also closes it. The table is called at most once per frame or
event-loop wake; pixel loops never dispatch through it.

| Entry | Called | Contract |
| --- | --- | --- |
| `open(app)` | end of `open_surface` | The common steps have placed the surface (`left`, `top`, `width`, `height`, `settings.edge_padding`), opened the display layer, allocated `canvas` and `backdrop`, laid out the row and, with `--damage-check`, the reference canvas. Fill the backdrop and call `dock_renderer_backdrop_changed`, open `app->window` and `app->appwindow` on `drop_port`, and allocate what `present` needs. Return 0 on failure (optionally with `surface_error`); `close_surface` releases a partial open. |
| `close(app)` | middle of `close_surface` | After input, timers and gestures stop; before the display layer, canvas and renderer go. Release everything `open` made, including the window and AppWindow, in a safe order (PiP stops DMA before the window; regions outlive their windows). Safe after a partial open. |
| `capture(app, full_compare)` | before a whole frame (first frame, Workbench reopen, bench) | Refresh the backdrop from the screen; nonzero when the frame must be redrawn. |
| `poll(app, due, redraw)` | once per event-loop wake | Background work such as the PiP live capture and drag image. `due` is the live timer, `redraw` a pending redraw; nonzero asks for a redraw. Set `app->failed` with `surface_error` when the surface is lost; the loop then stops. |
| `present(app, frame)` | once per `draw`, the one indirect call per frame | Show the composed canvas, using `app->renderer.damage` for partial updates, and publish what depends on the shown frame (the input snapshot and the shown drop slot). |

The PiP limits live in the common code: `viewport_limit` (PiP's maximum
size and 32 px width steps), and the width alignment, keyed right tail and
spare pin room in `open_surface`. Input comes through the `input.device`
snapshots, not IDCMP buttons.

## Layout and memory

The default icon cache holds 33 RGBA levels from 32 to 64 px. Each icon uses
316,096 bytes. The 2 px resting inset grows with the artwork, which ranges
from 28 to 56 px at default zoom. Keep the source aspect ratio and alpha.

Levels are resampled once per icon with a bicubic filter (a = -0.75) on
premultiplied alpha, widened by half the ratio when shrinking. Faint dark
pixels away from solid artwork are cleared first when they connect to the
crop border (detached drop shadows); enclosed dark glass is kept. The visible
artwork is then normalized into the box. Each level also stores its visible
runs per row, split into translucent and opaque runs (about 3% of the pixel
bytes). Drawing skips transparent pixels and copies opaque runs whole.

The cache budget is a quarter of the free memory at startup, at least
16 MiB. The dock holds up to 32 items, subject to screen space. Free source
images after caching. Reuse frame, backdrop, upload, and coverage buffers.

Keep the icon baseline and plate thickness fixed during zoom. Map the pointer
between icon centers using Q8 sizes and gaps. Round each icon after layout.
Side icons stay upright. Bounds use half-open rectangles.

The default plate is 46 px thick with an 11 px radius and a 3 px screen gap.
Up to Size 32 the margin around the artwork follows the reference (31 px per
96 px); above it the margin grows by an eighth of the artwork's growth, so a
Size 72 plate is 96 px thick (12 px above and below the icons).
It follows the icon row with 8 px end padding. Icon gaps shrink from 5 to
3 px during magnification. Rounding can change the drawn gap by one pixel.
See [the panel reference](macos-panel.md).

`DockPanelShape` uses 12,804 bytes for corner masks. Rebuild them when the
radius changes. The edge uses 8 × 8 coverage samples. The interior uses bulk
blending. Tests compare cached and uncached rendering.

The renderer keeps the plate interior (the plate color mixed 50% with the
backdrop) row by row between frames. The main program calls
`dock_renderer_backdrop_changed` whenever the whole backdrop changes (a
first or forced PiP capture, a drag reference, or a snapshot); the next
frame mixes the rows again. The backdrop is copied only outside the plate
interior. On Vampire at Size 72 with 13 icons this took composition from
40.6 to 24.1 ms per frame. A live PiP capture finds the bounding box of the
changed source pixels over the whole canvas (`dock_rgb565_refresh`), copies
and decodes only that, and calls `dock_renderer_backdrop_damaged`: the next
draw redraws the box on top of its own damage and mixes only the rows it
spans.

The renderer also keeps the inputs of its last draw and redraws only the
damage: a list of up to 80 rectangles that never intersect (overlapping
ones merge into their bounding box; overflow redraws everything). A slot
changes when its placement, pressed state, image address or cache stamp
does. Every cache build takes a new stamp from one counter, because a
rebuilt cache can reuse a freed address, so freeing, rebuilding, swapping
or reordering caches needs no full redraw; the Folder Stack morph blends
into one buffer and restamps it only when its inputs change. Changed
slots add their old and new image rectangles, moved plate ends a strip that
reaches the corner radius plus one pixel inward, and running dots and the dragged icon, which the renderer now draws as
overlays, their old and new rectangles. A different canvas, backdrop,
coverage buffer, edge, centered plate, setting, item count, corner radius or
plate thickness redraws everything, as does `dock_renderer_invalidate`. Each
rectangle is drawn by `dock_render_oriented_clip`, which writes canvas and
coverage only inside it, with the bytes a full draw gives there.
`DockRenderer.damage` reports what the last draw wrote.

## Input and updates

The `input.device` bridge converts the Amiga register ABI to the GCC stack
ABI. It tracks owned button pairs and signals the main task. Keep rendering,
allocation, and Intuition calls out of the input handler.

Zoom animation ticks follow the display: a vertical-blank interrupt server
counts fields and, while a tick is armed, signals the main task, so each frame
is drawn just after a field starts (50.00 Hz measured on the 1280 × 720
screen). A free 20 ms timer drifts against the field and showed a frame for
two fields in 16% of animation frames, against 5.5% when synced; the rest are
frames over 20 ms. `--no-vsync` restores the timer for comparison. The 20 ms
timer still runs Folder Stack motion and hover-label delays, only during
motion or a pending hover label.
Entry and exit use an eight-tick cubic ease-out: a third of the change on the
first tick, all of it by the sixth. The transition ends when the row reaches
its target. Moving the pointer does not restart the curve. Schedule the next tick before uploading the current frame.
Compare current and target placements to detect completion. A subpixel step
may change no pixels.

The Workbench worker updates open items after window changes and reconciles
every eight seconds. An app is a process that owns a visible window (a
layer, not a backdrop, at least 16 × 16, with a title, close gadget, or drag
bar); background processes never appear. Each app belongs, in order, to its
earlier attribution, a pinned program with its path, the pin launched just
before it appeared (within 10 s), a temporary icon from its program file, or a
temporary default tool icon labeled with its task name. Clicking a running
icon focuses its attributed window. The main task waits for input, messages,
or timer signals.

The clock is a pin of kind `PIN_CLOCK` with the reserved path "Clock"
(`DOCK_CLOCK_PATH`), which is never treated as a file: a click launches
nothing and the status worker is not asked about it. It is on while that
pin exists. Its dials are the table `dock_clock_faces` in `dock_clock.c`,
each a row of data: a key for the preferences, a name for Settings, colours,
ring width, kind of marks, strength of its reflection, outline and picture.
`inside_dial` gives the distance to an outline; frame, marks, support and
shadow all follow from it. To add a face made of parts that exist, add a
row; Settings, the preferences, the cache and the tests go through the table. Numerals are drawn from line
segments, no font. `detail` fades each finer part in from a dial radius of
its own, so ticks stand in for numerals on small icons and nothing pops up
during a zoom.

Each zoom level's allocation holds three images: the one shown
(`DockCache.image`), the dial, and the dial with hour and minute hands.
Freeing or swapping the cache carries all three. The cache budget counts the
clock as one ordinary pin, so its other two images come on top of it (0.6 MB
at the default size). The dial is drawn once, when
the cache is built. `clock_tick` reads timer.device's time on the live timer
and asks for a frame only when the minute (or, with the second hand, the
second) has changed. `clock_show` brings a level to that time just before it
is shown and restamps the cache so the renderer sees it. While the dock idles,
`clock_prebuild` draws one more level's hour and minute hands per live tick,
off screen, so a hover only adds the second hand and the cap. The terminal draws
its digits in the hands' place and ignores seconds. `whole_terminal` lays
them out on whole pixels for the rest and the full size, and `place_terminal`
moves every edge evenly between those two. A cache swapped
in by Settings has another stamp, so all its levels are drawn as they are
shown. The input handler hit-tests these pixels while the main task rewrites
them. It reads only whether alpha is 0, which the still dial alone decides.
The dial's runs are built once: hands paint only opaque
pixels and leave every alpha as it is. The dragged clock
keeps the time it was picked up with. The state is static in
`amiga_clock.c`, so `App` keeps its size and field offsets.

As a `screennotify.library` Workbench client, the dock releases its windows,
UI, PiP, and screen lock before Workbench resets and reopens afterwards.


## Native output

PiP uses a small RGB565 overlay and an empty idle AppWindow shape. Pixels
outside the artwork and plate use SAGA's source key. The native display code
locks the source bitmap for each read. Equal source bytes skip decoding and
drawing. Poll at 100 ms when idle and ask for 10 ms during motion (about 17 ms between polls). See [PiP](pip-backend.md).

A menu is a real window whose glass is a capture of the screen bitmap at
its rectangle, tinted (a quarter of the backdrop through the surface
colour). The screen bitmap never holds the PiP overlay, and PiP cuts the
menu's shape out of the dock, so where a menu lies over the row the
capture alone showed only the desktop (1.0 beta 6 and older). Before the
tint, the UI's under hook (`menu_under`) copies the dock's covered canvas
pixels into the capture with `dock_overlay_onto_capture` (host-tested):
what PiP shows there, the dock already blended over the desktop. It runs
once per opening, never per dock frame; `open_menu` first draws the frame
that stays under the menu (without the hover label). The row holds still
while a menu is open (`update_target` returns while the UI holds the
dock), so the glass is a snapshot: a running dot that changes under an
open menu, or the plate mixing in the menu window from the live capture,
stays hidden by PiP's cut-out until the menu closes. The Folder Stack box
ends 3 px above the row's full zoom height and does not call the hook.
Without RGB glass (screens of 8 bits or fewer) menus keep their opaque
pens. `--pip-dump` writes each menu as `prefix-popup.ppm` (its window read
back from the screen), `-popupglass.ppm`, `-popupdesk.ppm` (the capture
before the dock's pixels) and `-popupdock.ppm` (the canvas, magenta where
PiP shows the screen), and prints both positions.

Workbench drops use a temporary receiver. Capture a clean backdrop before
Workbench locks the layers. Reuse it until the drop or release is complete.
Window regions must outlive their windows. See [Hardware](hardware.md) for
the input and layer ABI notes.

Settings use GadTools. The Size slider stops at the largest size that fits
the draft's edge and scale, using the same check as Save.
Build candidate caches before swapping them in; the dialog shows progress and
disables its controls meanwhile. Restore the previous settings and caches if
saving or opening the surface fails. The JSON file stores the edge. A missing
edge defaults to bottom. A `"folder"` key from 1.0 beta 5 and older is read,
moved to the end of `"paths"` (`dock_prefs_migrate`) and never written again.
`"sorts"` maps a stack's path to its order (`"date"` or `"kind"`); stacks
sorted by name are not listed, and a key or path this build does not know
reads as name. `"clicks"` maps a pin's path to `"stack"` or `"folder"` the same way
(the same reader and writer for both maps), but only when the click is not
the path's default (`dock_click_default`): Show Stack for a drawer, Open
Folder for a disk (a path ending in `:`). So a drawer is listed only as
`"folder"` and a disk only as `"stack"`; a value this build does not know
reads as the path's default. 1.0 beta 5 skips both keys. 1.0 beta 6 reads
`"stack"` for a disk (its disks are never stacks, so it opens a window)
and drops it at its next save; every path is kept (checked on the host
with both tags' readers). Both follow the pin's `Item` through reorder, removal and
`save_config`, and are matched by path, not by position.

`"clock"` is the clock pin's place in the row (before that entry of
`"paths"`; at or past the end: last) and is written only while the clock is
on. In memory the clock is an entry of `paths`; in the file it never is, so
1.0 skips the key and keeps every pin. `"clock_seconds": true` turns its
second hand on, and `"clock_face"` holds the key of its dial (written with a
clock pin, or when it is not the default; a name this build does not know
reads as the default). A row that already has 32 paths drops the clock. Save in
Settings first applies size, scale and position, then adds the clock last
in the row or removes it.

Every pinned drawer that is a directory and not a volume root is a Folder
Stack: a click opens its box, and the pin moves and is removed like any
other, without a running dot. A disk (a drawer pin whose path ends in `:`,
`disk_pin`) is a stack only while its click is Show Stack: `set_click` sets
`Item.stack` from the click and, when the flag changes, clears the running
state that belonged to the other kind (`running`, `owner`, `lister`); the
status worker ignores a reply for a pin that became a stack while it ran,
and finds an Open Folder disk's window again on its next poll
(`status_changed`). Becoming a stack builds the close button
(`stack_button_build`) and arms that disk's read-ahead; with Open Folder,
its default, it is the drawer pin of 1.0 beta 6 (window, dot, Close, no
read-ahead, so idle reads never touch a disk's root by default). Its menu
(`stack_menu`) is the stack menu in both modes, with Close after a
separator while its window is open. The box's read of a disk's root, the
read-ahead and the icon reads (`read_folder_icon`) run without DOS
requesters (`pr_WindowPtr` -1): a disk taken out shows "Cannot read
drawer" in the box at once. While the dock idles with the pointer off it,
the event loop reads one more icon of a stack's first page per live tick,
round robin over the stacks from the one nearest the pointer, into a
512-entry icon cache that this read-ahead never evicts from.

Each stack has its own order, chosen in its menu: Name, Date Modified or
Kind (`dock_sort.c`, host-tested). `amiga_folder_read` reads the whole
drawer as before, sorts it by name to pair icons with their entries, then
in the stack's order; the box, the drawers opened inside it and the
read-ahead all use that order, so the page read ahead is the page shown.
A new choice is saved at once and reads that stack's first page again.

Each stack also chooses what a left click does ("Click to" in its menu):
Show Stack opens the box; Open Folder opens the drawer through
`launch_pin`, as a drawer pin did in 1.0 beta 5 (a Workbench window, a
Directory Opus lister when Directory Opus is the desktop). An Open Folder
stack keeps the stack menu, has no running dot and no Close row (it goes to
the status worker as kind 0 like every stack), records no launch for an app
to claim, and is not read ahead (`stack_box`); the profile's `stacks=`
counts only Show Stack stacks. Choosing Show Stack again reads its first
page ahead.

The box ends every page with an Open Folder tile that opens the shown
drawer the same way. It is drawn in the muted heading colour
(`FOLDER_MUTED`): a ring about 72% of the icon size (`folder_open_radius`)
at the icon's centre, with the ring weight it had at full size
(`folder_open_weight`), and a one-line label. `folder_grid` makes every cell
wide enough for "Open Folder" and "Workbench 0", so the label never wraps
and the box has no extra row for it. `--pip-dump` also writes the settled
box as `prefix-folder.ppm`, since screenshots do not show PiP.

## References

- Local Amiga RKM Libraries and Devices manuals in `../amiga-refs/`
- Apollo 68080 Programmer's Reference Manual for LOAD, PAVGB, STORE, and VPERM
- Amiga NDK and CyberGraphX SDK headers
