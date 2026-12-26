# DockAwesome visual design

Use the recorded [macOS Dock](docs/macos-reference.md) as the motion reference.
Keep the original Workbench artwork, aspect ratio, and alpha.

## Layout and motion

- Float the plate 3 px from any screen edge. Use four rounded corners, a thin
  rim, and 8 px of end padding.
- Use 32 px resting icon boxes and up to 64 px at the default zoom. Center the
  resting boxes on the plate. Zoom toward the desktop from a fixed baseline.
- Keep the plate thickness fixed during zoom. Follow the icon row at both ends.
- Use a 5 px resting gap. Narrow it by up to 2 px as neighbors grow.
- Track the pointer across icon centers and gaps. Round each box separately so
  distant icons stay steady.
- Use a 160 ms entry and exit at 50 Hz. Moving the pointer should not restart
  the transition. Stop the animation timer when the layout settles.

## Interaction

- Darken a pressed icon. Open it on a valid release.
- Show an insertion gap for reordering and Workbench drops.
- Show **Remove** beyond the drag boundary. Dropping there removes only the pin.
- Put the hover label on the desktop side of the icon.
- Use a compact dark context menu. Match the dock's glass and thin rim.
  Its glass shows whatever lies behind it, the dock's own icons, running dots
  and plate included.
- A Folder Stack's menu follows the macOS Dock's: a muted **Sort by**
  heading, **Name**, **Date Modified** and **Kind** with a check mark on the
  active one, a hairline separator, then a muted **Click to** heading,
  **Show Stack** and **Open Folder** with a check mark on what a left click
  does. All its labels start past the check column.
- A pinned disk has the same menu, with **Open Folder** checked until
  **Show Stack** is chosen. While its window is open the menu ends with a
  second hairline and **Close**, last as the Mac's **Quit**, its label in
  the same column. A disk's box is titled with the volume name without
  its colon, as its hover label.
- A Folder Stack box ends each page with an **Open Folder** tile below
  the real icons: a ring about 72% of the icon size at the icon's centre,
  ring and one-line label in the muted heading tone.
- A box's page buttons show **<** and **>** in a faint disc 5/6 of the
  button (its click area stays the full button); inside a drawer, the
  header's button to the parent drawer shows a return arrow in the same
  disc (a stem up from the bottom right turning left into an arrowhead,
  one-pixel lines).
- Centre every control glyph exactly by its bounding box: the chevrons and
  the return arrow on their disc, the Open Folder ring and arrow on the
  tile's icon box. Never shift a glyph for optical balance.
- One tone for every control in a box (FOLDER_GLYPH #dee2e9, the menu
  text a little faded): the buttons' glyphs, the Open Folder ring, arrow
  and label, the title, the page count and the empty/error notice. File
  names under the icons keep the menu text colour; the buttons' disc keeps
  its faint tint of the menu text.
- The clock's hands come first: at every size they are long, bold, of strong
  contrast to their dial, and clearly on top. Light hands and rims are the
  soft control tone, never pure white. A rim, dark round
  light hands and light round dark ones, parts them from what is behind. The
  minute hand reaches the plate's edge, the hour hand 0.62 of that from tip to
  tip, so that they are told apart at once. No hand gets thicker. On Midnight and
  Blocks Pop they are tapered blades, one side of the ridge lit and the
  other in shade, under a raised cap; elsewhere flat, for contrast. The second hand and the cap are each dial's one accent.
- Detail grows with the icon and fades in, only where it can be seen. At
  rest: hands and bold marks; the round dials show all twelve hours, for four
  dashes alone look empty, but nothing else: twelve clean marks, the quarters
  stronger, no numerals, rings or minutes. From about 50 px: the other dials' hours, a stronger checker, the terminal's scanlines. From about 75 px: a line along
  the hands, then minute dots.
- Every face has the same finish: a lit bevel, a set-in plate with an inner
  shadow, gloss and cast shadows. Zoomed in, the hour marks become raised,
  with minute ticks between, and the plate gains a texture of its own; at rest it is
  plain. Boing and Terminal have this in their own form.
- Sizes are balanced for the eye: a disc looks smaller than a square as wide,
  so the round faces are 3.8 % larger and Midnight and Blocks Pop 2 % smaller.
  No shadow may be cut off at the image's border.
- The round faces: **Chrome** (default; a darker ring for the hours),
  **Pocket Watch** (gold numerals, a warm middle in a gold line; slim blue hands
  with a round counterweight, an open ring near the tip and a short point, plain
  at rest; a thin red second hand with its own counterweight; a gold hub). Their plates
  are smooth: fine texture reads as scratches or dirt. **Boing** is a
  bright, saturated red and white checkered ball, shaded from the top left, with slimmer,
  shorter hands parted from it by their rim and no marks.
- **Night Panel** (key `sport`): an instrument at night. Near-black, hardly
  any bezel; only what the hands point at is lit. Five thin green numerals with
  their ticks, and dots between, round the hour hand; orange minute ticks round
  the minute hand. The hours fade steeply, 100, 45 and 12 %, and shrink, 100, 84 and 63 %, the
  smaller nearer the edge (0.66, 0.70 and 0.74 of the radius), evenly from minute to minute; their ticks
  shrink too and end on one circle. The outermost are
  barely visible, the owner's wish; judged as drawn, not as the monitor lifts it. Orange tapered needles,
  hot inside, bloom the most; the second hand is the thinnest needle, in
  a deeper green (30,200,72) with a core in the numerals' and less bloom; the hub is a dark hole in a warm ring. Halos lie
  under crisp edges. At rest: needles and ticks only. What moves with the time
  is drawn with the hands, so the dial is built once.
- The squares with soft corners: **Midnight** (a thin gold frame, bright along
  the top and dark along the bottom; a warm full moon with a halo over two
  ranges of mountains; no marks at rest; zoomed in, a few calm stars, and marks
  that follow the frame all the way round with a narrow gap, the minutes' a
  little wider) and **Blocks Pop** (turquoise, pink, yellow and blue, softly domed, in a glossy near-white
  frame; dark hands with a light edge, weaker at rest; every hour mark white with a dark
  outline, which reads on all four; minutes are dark dots). The moon is the owner's
  choice from sketches: pale yellow, in shade towards the lower right, soft tan
  patches and a few small craters, a little deeper than the sketch because the
  owner's monitor lifts light tones.
- **Terminal** is a dark panel, a little narrower than high, with digits close
  together (3 px of 36, both ways) and on whole pixels at rest and at
  full zoom, growing evenly between the two, in the exact middle, hours over
  minutes, 24 hours, no seconds, digits about 0.8 as wide as tall, as a classic
  terminal's, each as wide as the others (the 1 has a foot from edge to edge),
  a slashed zero, a soft glow, and a green
  bevel. Its greens
  are pure and saturated: hours the brighter (0,210,20), minutes (0,132,12), ground
  (0,16,2).
- No two faces may look alike. A new one must differ from all others in
  outline, colour or picture at 36 px.
- Nothing may jump in a zoom: snap to whole pixels at rest and at full zoom
  only.
- All are opaque and centred exactly in the icon box; only the drop shadow
  falls down and to the right. Gradients are dithered for the overlay's RGB565.
- Keep **Size**, **Scale**, position, **Clock**, **Second hand** and **Face**
  in a compact native window: the clock's two as GadTools check boxes on one
  row, its face as a cycle gadget below. **Second hand** and **Face** are
  disabled while **Clock** is off. **Save** applies the draft. **Cancel** discards it.
- Keep side icons upright. Use the same zoom and input rules on all edges.
