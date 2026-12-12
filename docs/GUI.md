# IMPERIAL COMMAND CENTER (GUI)

The desktop is part of the kernel (`gui/`), drawn directly on the Limine
framebuffer. It starts with the `gui` boot option or the `gui` shell command.

![Desktop](screenshots/desktop.png)

## Structure

| File | Role |
|---|---|
| `gui/core/gui.c` | main loop thread ("command-center"), input dispatch, damage tracking, compositor, cursor, metrics, settings file |
| `gui/core/desktop_shell.c` | taskbar, launcher, toast notifications, desktop icons |
| `gui/window_manager/wm.c` | window list (z-order), focus, frames, move/minimise/maximise/close |
| `gui/widgets/widgets.c` | panels, buttons, bars, graphs, toggles, text fields, icons |
| `gui/themes/theme.c`, `logo.c` | Imperial and Vader palettes, the original emblem |
| `gui/applications/*.c` | the nine applications |

## Rendering

* Every window owns a **surface** (its client area). An application repaints
  its surface only when the window is marked dirty — on input, or from its
  `tick` callback when its data changed.
* The compositor keeps a list of **damaged rectangles** (merged when they
  touch). For each one it redraws, clipped to the rectangle: the pre-rendered
  wallpaper, desktop icons, window frames and surfaces bottom to top, the
  taskbar, the launcher, toasts and the mouse cursor, into a back buffer, then
  copies only that rectangle to the framebuffer. Moving the mouse therefore
  costs two small rectangles; typing in a terminal costs the changed rows.
* The loop wakes on input or every 33 ms; applications tick every 100 ms; the
  taskbar clock and metrics refresh once per second.
* Window-open animation (an expanding outline, 180 ms) when animations are on.

## Input

The PS/2 keyboard and mouse IRQ handlers push events into a 256-entry ring;
the GUI thread consumes them (coalescing pure mouse motion).

| Action | Keyboard | Mouse |
|---|---|---|
| Launcher | `Super`, `Ctrl+Esc` or `Alt+F1`; arrows + `Enter`; `Esc` closes | VADOS button |
| Switch window | `Alt+Tab` | click the window or its taskbar button |
| Close | `Alt+F4` | × button |
| Maximise / restore | `Alt+F10` | □ button or double-click the title bar |
| Minimise | — | _ button or click the focused taskbar button |
| Move | — | drag the title bar |
| New terminal | `Ctrl+Alt+T` | launcher / desktop icon |
| Text console | `Ctrl+Alt+F1` (back with `Ctrl+Alt+F7` or `gui`) | launcher "Text Console" |
| Desktop icons | arrows + `Enter` when no window is focused | double-click |

Keyboard focus goes to the top window; everything in every application can be
operated without a mouse.

## Applications

| App | What it does |
|---|---|
| **Imperial Terminal** | a shell on its own tty; several can be open; `exit` closes the window |
| **Fleet Operations** | live process table (PID, PPID, state, type, CPU %, memory, name); select and TERMINATE; protected tasks are refused with "ACCESS DENIED" |
| **Imperial Archives** | file manager: navigate, open files in the editor, new folder, new file, delete (with confirmation), free space of the containing filesystem |
| **Core Monitor** | CPU load graph, memory and heap usage, scheduler counters, system calls, interrupts, disk and network counters |
| **Droid Control** | start and stop the service droids, with their status and work counters |
| **Galactic Network** | interface configuration and counters, ARP cache, ping / DNS / DHCP renew (run in a worker thread) |
| **Imperial Alerts** | notification history and the kernel log, with a warnings-only filter |
| **System Configuration** | Vader Mode, animations, sound effects, mouse speed; save to `/disk/VADOS.CFG` |
| **Text Editor** | open/save files (absolute paths), line numbers, cursor movement, scrolling, `Ctrl+S`, `Ctrl+A` (save as), `Ctrl+O`, `Ctrl+N` |

Notifications posted anywhere in the kernel (`notify_post`) appear as toasts
in the top-right corner for six seconds and stay in Imperial Alerts.

## Themes

* **Imperial**: `#090B10` background, `#151923` secondary, `#1C222D` panels,
  `#E32636` imperial red, `#841B27` dark red, `#8C929E` steel, `#E8E8E8` /
  `#A1A8B3` text, `#FFB000` warning, `#FF3030` critical.
* **Vader Mode**: black backgrounds, brighter red accents, scan lines instead of
  the grid, animations off, a "VADER MODE" tag on the taskbar.

## Settings file

`/disk/VADOS.CFG`, plain text, written by System Configuration and read when
the desktop starts:

```
vader=1
animations=1
sound=0
mouse_speed=100
```

## Diagnostics

`gui windows` in any shell (including over the serial line) prints the window
list, focus, launcher state, theme and pointer position. The integration tests
use it to verify that injected keyboard and mouse input had the intended effect.

## Limitations

* Windows cannot be resized by dragging (only maximised/restored); a terminal's
  character grid keeps its size when maximised.
* No clipboard, no text selection, no wallpaper image loading.
* One screen, the resolution chosen by Limine (1280x800 in `limine.conf`).
