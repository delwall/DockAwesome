# Handover: dock clock, PR 1 of 1

FINAL PR - no further kickoff.

## Open for the owner

Accept the look of the Chrome face on the monitor, and the speed. The PR
stays a draft until then.

Zoom sweep, build 604, average frame: 1.0 7547 us, clock off 6944, clock
7077, clock with second hand 7337. The plan's limit (1.0 + 3%) is met.
Against the same build with the clock off, the clock costs 1.9% and the
second hand 5.7% (0.39 ms of a 20 ms field). Why 1.0 is slower than clock
off here, when they were equal the day before, is not explained; claim no
gain from it.

## Implemented

D1-D15, then the addendum E1-E9 (plan section 10), which replaces the
smoked glass dial of D4 with a table of faces and its first entry, Chrome.
D16 was not built, as planned.

To add a face: one entry in `dock_clock_faces` (`src/dock_clock.c`) and its
three drawing functions. Never change a key once released. A throwaway
build with a second entry proved it: nothing else was touched.

## Deviations

- D7 `draft_fits`: a clock being removed still counts. Save opens the
  surface with the clock in the row, and dock_layout returns 0 for a row
  that does not fit. Effect: a Size that fits only without the clock needs
  a second Save.
- `item_path_index` skips the clock pin: an unnamed program whose task is
  "Clock" gets that text as its path and would have matched it.
- `open_menu` waits while `recreate` is set, as Save can now set it earlier
  in the same pass.
- `bench_sweep` calls `clock_tick` and starts with the levels prebuilt, as
  an idle dock has them: it has no live timer.
- `clock_prebuild` draws the hour and minute layer of one level per idle
  live tick; the second hand and the ball are drawn when a level is shown.
- `build_runs` (dock_core.c) loads each alpha once; its output is unchanged.
  It was half the cost of a redraw.
- 4.4, the impeccable pass, was not run again for the Chrome face: the owner
  chose the design from a picture, and the dial was compared with that
  picture side by side instead. The Face row was checked in screenshots.
- A clock's two extra image layers per level (0.6 MB at the default size)
  are outside the cache budget, which counts it as one ordinary pin.

## Verification

- `make host-test`, `make host-sanitize`, `make amiga` (no warnings): pass.
  The grep of 4.1 prints nothing. dock_compose.c, dock_renderer.c and
  amiga_input_handler.c are untouched.
- Going back to 1.0 (4.3): v1.0's reader keeps every pin, in order.
- Hardware (4.5, E9) on ApolloOS: pass. No bands in a dump truncated to
  RGB565. A clock redraw in the sweep: 0.3 ms, 0.9 ms with the second hand.
- Commands and numbers: tasks/todo.md, "Dock clock" (the first dial) and
  "Clock faces".

## Reviews

- The first dial: impeccable, two Opus, two Codex rounds and Fable; findings
  and answers in tasks/todo.md.
- The faces: Opus clean. Codex: one P3 fixed; P2s answered in tasks/todo.md:
  a Save that changes size or edge and the clock writes the file twice; the
  extra layers above; a hand-written relative path "Clock" becomes the
  clock; Settings does not open on a 640x200 screen with a 13 px font.

## Not run

Left and right edges with the clock, Coffin, AmigaOS 3.2.3, 3.9, 3.1.4.1
and AmiKit XE. They need the owner to boot them. The dial on the monitor:
only the owner can see PiP.

## On the Amiga (ApolloOS)

Build 604 is installed and running on the owner's preferences: clock on,
Chrome, and the second hand on, which the owner had turned on. Delete
`SYS:WBStartup/Disabled/DockAwesome-locked-delete` (build 602) after the
next boot.

## Delivery

PR #17, a draft, for the decision above. Its final state is in the PR and
the session's report.
