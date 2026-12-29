# DockAwesome

![DockAwesome on ApolloOS over the live desktop](docs/images/dock.png)

A macOS-style dock for the Vampire V4, with live transparency through SAGA PiP.

- Hover to magnify icons and see their names.
- Drop Workbench icons on the dock to pin them. Drag a pin off to remove it.
- Running programs get a dot under their pin, or a temporary icon.
- Every pinned drawer opens as a **Folder Stack** that browses it straight from the dock.
  A pinned disk opens its window, or, chosen in its menu, works as a stack too.
- A stack can show its drawer as pictures, to open or delete them.
- **LAmiga + LShift + 4** captures part of the screen or a window.
- An analog clock can sit in the dock like any other pin, with or without a second hand, or as a green 24-hour terminal.

![A large magnified icon under the pointer](docs/images/dock-zoom.png)

![Folder Stack open over the dock](docs/images/folder-stack.png)

![A screenshots drawer shown as pictures](docs/images/pictures-stack.png)

![Deleting a picture asks first](docs/images/delete-picture.png)

![Settings, with the screen capture keys](docs/images/settings.png)

## Requirements

- A Vampire V4 (68080 with AMMX), Apollo core 11900 or newer.
- ApolloOS R9.5, AmigaOS 3.2.3, AmigaOS 3.9, AmigaOS 3.1.4.1, Coffin or AmiKit XE.
- A 16-, 24- or 32-bit Workbench screen. The dock is a SAGA PiP overlay; when
  it cannot run, it says why and quits.

## Install

Download the `.lha` from [Releases](https://github.com/delwall/DockAwesome/releases).
Copy `DockAwesome` and `DockAwesome.info` to `SYS:WBStartup` and reboot, or
double-click `DockAwesome`. If you use WBDock, move it to
`SYS:WBStartup/Disabled` so only one dock starts.

## Use

| Action | Result |
| --- | --- |
| Click an icon | Open it |
| Drag a pin along the dock | Reorder it |
| Drag a pin out to **Remove** | Remove it |
| Right-click the dock | **Settings**, **About** or **Quit** |
| Right-click a running program | **Quit**, **Close** or **Keep in Dock** |
| Right-click the Shell pin | **New Shell**; while a Shell is open, **Show Shell** and **Quit** |
| Right-click a Folder Stack | **Sort by** Name, Date Modified or Kind; **Click to** **Show Stack** or **Open Folder** |
| Right-click a Folder Stack, **View** | **Icons** or **Pictures** (thumbnails without names) |
| In a Pictures stack | Click a picture to open it, right-click it for **Open** and **Delete...**, click the title to open the drawer |
| **LAmiga + LShift + 4** | Capture part of the screen; **Space** switches to picking a window, **Esc** or the right button cancels |
| Right-click a disk | The same as a Folder Stack (**Open Folder** by default), and **Close** while its window is open |
| **Settings** > **Clock** | Show the clock; **Second hand** adds one, **Face** chooses the dial. **Terminal** has no hands, so **Second hand** does nothing on it. Drag the clock out to **Remove** to turn it off |

**Delete...** asks first and then removes the file for good; there is no
Trashcan step. Captures are PNG files in `SYS:Screenshots`, or the drawer
chosen with **Settings** > **Screenshots...**. A picture that
has no program of its own goes to `SYS:Utilities/MultiView`. Thumbnails are kept in
`SYS:Storage/DockAwesomeThumbs`, about 28 KB a picture; a low priority task
makes them for the pinned drawers, and removes those whose picture is gone
or, at start, that nothing has used for 30 days.

**Settings** sets the icon size, the zoom, the screen edge and the clock. Pins and
settings are saved in `ENVARC:DockAwesome.json`; the version before the
last change stays in `DockAwesome.json.bak`. Only one dock runs at a time.

Found a bug? Include the version from **About** and the output of
`DockAwesome --caps`. What changed in each release is in
[Release notes](RELEASE_NOTES.md).

## Build

```sh
make host-test host-sanitize   # tests on the host
make                           # build/DockAwesome for the 68080
make release RELEASE="1.2"
```

The default toolchain is `~/GitRepos/ApolloCrossDev/Compilers/GCC-6.50-Dev`;
set `TOOLCHAIN` to change it. More in [Architecture](docs/architecture.md),
[Hardware](docs/hardware.md), [PiP](docs/pip-backend.md) and
[Verification](docs/verification.md).
