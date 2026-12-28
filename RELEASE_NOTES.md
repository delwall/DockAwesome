# Release notes

## Unreleased

**Screen capture**
- **LAmiga + LShift + 4** freezes the screen: drag out a rectangle, or press
  **Space** and pick a window. The result is a PNG in `SYS:Screenshots`, or
  the drawer chosen with **Settings** > **Screenshots...**.

**Folder Stacks**
- **View** > **Pictures** shows a drawer as thumbnails. A click opens a
  picture, a right-click offers **Open** and **Delete...** (which removes the
  file for good after asking), and the title opens the drawer.
- Thumbnails are made ahead by a low priority task and kept in
  `SYS:Storage/DockAwesomeThumbs`.
- The box slides up out of the dock when it opens, and back when it closes.

## 1.1

Changes since 1.0. Checked on ApolloOS, Coffin, AmigaOS 3.1.4.1,
AmigaOS 3.2.3, AmigaOS 3.9 and AmiKit XE.

**Clock**
- An analog clock can sit in the dock. Turn it on with **Settings** >
  **Clock**; **Second hand** adds one. Both are off until you turn them on.
- **Face** chooses between seven dials: Chrome, Pocket Watch, Night
  Panel (instruments at night), Boing (a checkered ball), Terminal (green
  24-hour digits; it shows no seconds), Midnight (a moon over mountains) and
  Blocks Pop (four blocks of colour).
- A dial is clear at rest and gains finer marks and texture as the icon
  grows.
- It is a pin like any other: drag it along the dock, or out to
  **Remove** to turn it off. A click on it opens nothing.
- DockAwesome 1.0 can read the new preferences and keeps every pin; it does
  not show the clock.

## 1.0

Changes since 1.0 beta 6. Checked on ApolloOS, Coffin, AmigaOS 3.1.4.1,
AmigaOS 3.2.3, AmigaOS 3.9 and AmiKit XE.

**Folder Stacks**
- A pinned disk can now be a Folder Stack. Right-click it and choose
  **Click to** > **Show Stack**: a click then opens its contents above
  the dock. **Open Folder** (a window, as before) is still the default.
  A disk that is taken out shows "Cannot read drawer" instead of an
  "insert volume" requester.

**Fixes**
- A right-click menu over the dock shows the dock's icons through its
  glass, not only the desktop.
- A right-click on the desktop or in a window no longer hides the dock
  for a moment. The dock steps aside only when a menu opens over it.
- With MagicMenu (AmiKit XE, Coffin), a pop-up menu just above the dock
  no longer disappears under it.
- Only one dock runs at a time. Starting it again while it runs does
  nothing; from the Shell it says "DockAwesome is already running."
  Before, the second copy said "PiP2 is already in use." and AmiKit XE
  could crash.
- The previous preferences are kept in `DockAwesome.json.bak`. If
  `DockAwesome.json` cannot be read, for example after a reset just
  after a change, the dock starts with the previous preferences instead
  of refusing to start.
- On a system that is too old, such as AmigaOS 3.1, the dock says which
  AmigaOS versions it needs instead of seeming to hang in the Shell.

**Other**
- About names the author as ZyBeR and links to the project page.

## 1.0 beta 6

Changes since 1.0 beta 5. Checked on ApolloOS, Coffin, AmigaOS 3.2.3,
AmigaOS 3.9, AmigaOS 3.1.4.1 and AmiKit XE.

**Folder Stacks**
- Every drawer you pin is a Folder Stack: a click opens its contents above
  the dock. Disks stay ordinary pins that open a window.
- Stacks move and are removed like any other pin. A click on another stack
  closes the open one and opens the one you clicked.
- Right-click a stack to choose what a click on it does: **Show Stack**
  (the default) or **Open Folder** (its drawer as a window, as in 1.0
  beta 5; a Directory Opus lister on AmiKit).
- Right-click a stack to sort it by **Name**, **Date Modified** (newest
  first) or **Kind** (drawers first, then by file type).
- Both choices are saved per stack and kept when the stack is moved.
- Stacks show no running dot.
- In a stack's box, the **Open Folder** tile is quieter, the button back
  to the parent drawer shows a return arrow so it no longer looks like
  the page-back button, and the buttons are drawn exactly centred.
- The Folder Stack setting is gone from **Settings**. A Folder Stack set
  in 1.0 beta 5 becomes the last pin on the first start.
- The divider before the last icon is gone: all icons are evenly spaced.
- While the dock idles, it reads the first page of every stack ahead, so
  the first opening is quick.

**Fixes**
- With a Folder Stack open, a quick click on another pin closes the stack
  and starts that pin. Before, only the stack closed.
- The zoom no longer stutters after one late frame.
- AmiKit: disk pins and Open Folder open a Directory Opus lister again,
  instead of an empty lister saying "device (or volume) is not mounted".
- A Ctrl-C (Break) while the dock starts no longer leaves the mouse
  frozen and PiP2 "already in use" until a reboot.

## 1.0 beta 5

Changes since 1.0 beta 4.

**Fixes**
- A program started from the dock no longer brings up a Recoverable Alert
  8700000E when it quits (AmigaOS 3.2.3, AmiKit XE).
- AmiKit with Directory Opus Magellan as the desktop: the pointer moves
  smoothly again while the dock runs.

Thanks to an AmiKit XE user for tracking these down and sending the
patch.

## 1.0 beta 4

Changes since 1.0 beta 3.

**Dropping icons on the dock**
- An icon dropped on the dock where a drawer lies under it goes to the
  dock, not into the drawer (AmigaOS 3.2.3 started copying a dropped disk
  into the drawer).
- Dropping an icon on the desktop no longer makes icons beside the dock
  and in its glass blink (ApolloOS).
- Clicking the dock between icons leaves your window active.
- AmiKit: icons dropped from the Directory Opus desktop are caught without
  disturbing the desktop, and an AppIcon such as GlobalTrash dropped on
  the dock no longer crashes the machine.
- No stray window border is painted over the dock's icons while you drag
  a desktop icon (AmigaOS 3.2.3), and no border under the dock flips
  colour at the press (ApolloOS).

**Windows under the dock**
- ApolloOS: a window dragged or scrolled under the dock shows through the
  glass as it moves.
- A drawer scrolled with the wheel under the dock shows its new icons
  there at once (AmigaOS 3.2.3).
- No noise in the glass over a window under the dock after it was moved
  (AmigaOS 3.9).

**Rearranging pins**
- The gap follows the pointer also off the row, and opens and closes with
  the same slide as the icons; the end of the plate moves with it instead
  of jumping.
- The gap opens where the dock is drawn, not up to about 77 px past it
  with large magnification.
- The Remove label under a pin dragged off the dock is the same glass
  label as the name labels, on every system.

**Fixes**
- ApolloOS: a dock on the left edge lines up with the screen; windows
  under it looked shifted a few pixels.

## 1.0 beta 3

Changes since 1.0 beta 2.

**More systems**
- Runs on AmiKit XE, AmigaOS 3.9 and AmigaOS 3.1.4.1 on the Vampire.
- Works with Directory Opus Magellan II as the desktop (AmiKit): icons
  from the desktop and from listers can be dropped on the dock.

**Look and feel**
- Name labels appear at once when you point at an icon and follow it as it
  zooms, like the macOS Dock. They are drawn in the dock itself, on every
  system and on every edge.
- Moving along the dock no longer stutters: each label used to cost the
  dock a frame or two.
- The row keeps its pace when the zoom ends and follows the pointer more
  closely.
- The dock keeps zooming while a Folder Stack is open, and the stack's tip
  follows its pin.
- The Folder Stack opens more smoothly, with a frame every field and no
  hitch just before it is fully open.

**PiP only**
- The dock always uses SAGA PiP. When PiP cannot run (screen depth, core,
  PiP already in use), it says why and quits, instead of switching quietly
  to a static background that hid parts of windows behind the dock.
  `--snapshot` and `--opaque` are gone; `--pip` is still accepted.
- On a CPU other than the 68080 the dock says so instead of crashing with
  an illegal instruction.

**Fixes**
- On 24-bit screens the dock spends about half as much time watching the
  background while it rests.
- No old strip left over a window that closes next to the dock (seen on
  AmigaOS 3.9).
- A running program's dot goes away when it quits, also without Workbench.
- A dragged icon no longer blinks over the dock.
- A selection box drawn across the dock stays visible.

## 1.0 beta 2

Changes since 1.0 beta 1.

**More systems**
- Runs on AmigaOS 3.2.3 and AmigaOS 3.9 on the Vampire, with live PiP
  transparency, as well as on ApolloOS.
- When another desktop replaces Workbench, the dock starts pins itself the
  way Workbench does: Start from Shell and ARexx icons, `$STACK` and
  `TOOLPRI`.

**Look and feel**
- A zoom wave like the macOS Dock, paced by the display. Size goes up to
  72 px, Scale up to 2.50× and the zoom up to 128 px.
- Round, antialiased name labels.
- Folder Stack grows out of its pin and fades in, with round glass buttons
  and default icons for files without their own.
- Folder Stack icons load faster: the first opening went from 0.9 s to
  0.13 s, and later openings take about 0.01 s.

**Fixes**
- Dragging a pin out of the dock is smooth on every system, without
  tearing or a box around the pin.
- Right-clicking a pin with nothing to offer shows no menu.
- The dock steps aside only for a menu that could reach it.
- No old dock picture after a reboot or a switch to another OS.
- Less drawing work: only the changed parts of the dock are redrawn and
  uploaded.

**New**
- About links to the releases page. A click opens it in the browser when
  OpenURL is installed.
- `DockAwesome --caps` lists what the dock found on your machine. Add it to
  bug reports.
