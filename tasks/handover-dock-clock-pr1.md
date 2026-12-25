# Handover: dock clock, PR 1 of 1

FINAL PR - no further kickoff.

## Open decision for the owner

The plan's speed limit (4.6: within 1.0's runs + 3%) is not met with the
clock on. Clock off: met. Build 602, render_us_avg in the zoom sweep: 1.0
6509 and 6529; clock off 6489; clock 6784 (+4%); clock with second hand
7277 (+11%, about 0.75 ms of a 20 ms field). No run stalled a frame.
Against 1.0 with an ordinary 16th pin (6615) the clock is +2.6% and the
second hand +10%. What is left is the longer row, blending the glass, and
with the second hand redrawing each level the zoom passes for the current
second (D5). Going lower needs a change of D4, D5 or the compositor.

## Implemented

D1-D15. D16 was not built, as planned.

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
- D5: with the second hand off, levels are also redrawn one per idle live
  tick (`clock_prebuild`), the remedy 4.6 names. With it on they are not: 33
  levels at ten a second outlast the second.
- `build_runs` (dock_core.c) loads each alpha once; its output is unchanged.
  It was half the cost of a redraw.
- D4: From and To include a stroke's round ends.
- D4 numbers tuned by the design pass: minute hand To 195 to 184; least
  half-widths quarter ticks 0.5 to 0.75, hour hand 1 to 1.1, minute hand
  0.8 to 0.9, second hand 0.5 to 0.7 px. T3 and T4 hold unchanged.

## Verification

- `make host-test`, `make host-sanitize`, `make amiga` (no warnings): pass.
  The grep of 4.1 prints nothing. dock_compose.c, dock_renderer.c and
  amiga_input_handler.c are untouched.
- Going back to 1.0 (4.3): v1.0's reader keeps every pin, in order.
- Hardware (4.5) on ApolloOS: all eight checks pass. Clock: max_us 2369 in
  the sweep, 1119 at rest.
- Commands, numbers and all four sweep sessions: tasks/todo.md, "Dock clock".

## Reviews

- impeccable: a separate critique, then polish; two dial findings fixed.
- Opus round 1: clean. Round 2, after the speedup: one P1, the speed limit
  above.
- Codex, two rounds: the speed limit as P1, three P2 and one P3. No code
  change; the reasons are in tasks/todo.md. The P2s: Save writes the file
  twice when a size or edge change and a clock change come together (.bak
  then holds the state between them); a hand-written relative path "Clock"
  in "paths" becomes the clock; Settings does not open on a 320 px screen
  with a 12 px wide font.
- Fable: complete, no code defect blocking merge; the speed limit blocks
  until the owner accepts it. It advises a reboot of the Amiga before more
  test runs, because of the stray write below.

## Not run

Left and right edges with the clock, Coffin, AmigaOS 3.2.3, 3.9, 3.1.4.1
and AmiKit XE. They need the owner to boot them. The dial on the monitor:
only the owner can see PiP.

## On the Amiga (ApolloOS)

Build 602 is installed and running, clock off. Delete
`SYS:WBStartup/Disabled/DockAwesome-locked-delete` (build 591) after the
next boot. During the timing work a test program of mine wrote about 8 KB
to a wrong address; the free list showed it was unused memory, and nothing
has misbehaved since.

## Delivery

One push; the PR is opened as a draft and left as one, for the open
decision above. Its URL and final state are in the
PR and the session's report.
