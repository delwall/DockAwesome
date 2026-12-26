# Handover: dock clock, PR 1 of 1

FINAL PR - no further kickoff.

## Open for the owner

Accept the look of the fifteen faces on the monitor, and the speed. The PR
stays a draft until then.

Zoom sweep, build 607, average frame, 24 interleaved runs, no stall:

| | us | against 1.0 |
| --- | --- | --- |
| 1.0 | 6731 | |
| clock off | 6636 | -1.4% |
| Chrome | 6785 | +0.8% |
| Chrome, second hand | 7047 | +4.7% |

The plan's limit is 1.0 + 3%: met with Chrome, missed with
the second hand, by 0.11 ms of a 20 ms field. That was with the thin
hands of build 607. F10 made the hands thicker: a new minute then cost 3 to 4
ms a level at the default size (1.1 before) and 16 to 21 ms at 72-144 px.
The sweep was not repeated since. In build 621 a new
minute costs 1.5 to 2 ms a level (Terminal 7), and 8 to 10 ms at 72-144 px
(Terminal 29).

## Implemented

D1-D15, the addendum E1-E9 (plan section 10: selectable faces, layers) and
the addendum F1-F13 (section 11: faces as data, one painter). The
smoked glass dial of D4 is gone. D16 was not built, as planned.

Faces: Chrome (default), Pocket Watch, Sport, Phosphor, Boing, Terminal,
Midnight, Desert, Sea Rings, Seventies, Blocks Nordic, Blocks Sunset, Blocks
Pastel, Blocks Forest, Blocks Two-Tone. Others were
removed at the owner's wish (F8-F10, F12, F13); their keys read as Chrome. To add
one made of parts that exist: one row in `dock_clock_faces` (`src/dock_clock.c`), and its
expected colours in `tests/test_clock.c`. Never change a key once released.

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
  live tick; the second hand and the cap are drawn when a level is shown.
- 4.6, the sweep's limit of 1.0 + 3%, is missed with the second
  hand (table above). For the owner to accept or refuse.
- 4.4, the impeccable pass, was not run again for the faces: the owner chose
  each from a picture, and each was compared with it side by side instead.
- Tests: the mirror check of the disc (T3) covers every face, the
  dither test (T9) Chrome only, without E8's mean.
- Numerals are larger than the sketches' at dock sizes, and ticks replace
  them on small icons: at the sketches' size they were 4 px high.
- A clock's two extra image layers per level (0.6 MB at the default size)
  are outside the cache budget, which counts it as one ordinary pin.

## Verification

- `make host-test`, `make host-sanitize`, `make amiga` (no warnings): pass.
  The grep of 4.1 prints nothing. dock_compose.c, dock_renderer.c and
  amiga_input_handler.c are untouched.
- Going back to 1.0 (4.3): v1.0's reader keeps every pin, in order.
- Hardware (4.5, E9 without the sweep, F7) on ApolloOS: pass. The gestures were checked on
  build 604 and are unchanged; every face was started, dumped and chosen in
  Settings on build 607. No bands in the dumps truncated to RGB565.
- Drawing a face takes 0.6 to 1.2 s at start or Save at the default size.
- Commands and numbers: tasks/todo.md, "Dock clock" (the first dial),
  "Clock faces", "Eleven clock faces", "Frosted Glass removed" and
  "Glass Lens and Racing Green removed" and "Boing, two LED matrix faces...".

## Reviews

- The first dial: impeccable, two Opus, two Codex rounds and Fable; findings
  and answers in tasks/todo.md.
- Chrome: Opus clean, Codex, Fable. The other faces: Opus, three P2 fixed,
  then clean. Codex, both times: one P3 fixed; P2s answered in tasks/todo.md:
  a Save that changes size or edge and the clock writes the file twice; the
  extra layers above; a hand-written relative path "Clock" becomes the
  clock; Settings does not open on a 640x200 screen with a 13 px font.

## Not run

Left and right edges with the clock, Coffin, AmigaOS 3.2.3, 3.9, 3.1.4.1
and AmiKit XE. They need the owner to boot them. The dial on the monitor:
only the owner can see PiP.

## On the Amiga (ApolloOS)

Build 621 is installed; the owner's preferences have the clock on, Terminal,
no second hand. A throwaway dock with all faces may be running from RAM:
instead: quit it and start SYS:WBStartup/DockAwesome. After the next boot delete the files
`SYS:WBStartup/Disabled/DockAwesome-locked-delete*` (builds 602-618).

## Delivery

PR #17, a draft, for the decision above. Its final state is in the PR and
the session's report.
