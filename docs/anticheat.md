# Anti-cheat safety

Lexiglance is designed not to look like, or behave like, cheating software. Anti-cheat systems flag programs that
touch a game's process, its memory or its input stream. Lexiglance does none of that.

## What doesn't do

- It never opens, reads, writes, traces (`ptrace`) or injects into another process, and never uses `LD_PRELOAD`.
- It never hooks graphics APIs, Vulkan layers or overlays inside other programs.
- It never synthesises input (no XTest, `uinput` or `SendInput`) and never grabs keys or the pointer. The one exception
  is the mouse wheel while the trigger is held (see the tables below), which can be turned off; on Windows and macOS
  that one has to be turned on first. The optional wheel reset on X11 grabs nothing and synthesises nothing (see its
  row).
- It never reads `/dev/input`, and needs no root. It asks for no extra permissions, except where the desktop requires the user to
  allow something: macOS, and GNOME and KDE Plasma on Wayland (see below).
- It never records the screen. Only OCR looks at pixels: a region around the pointer (about 1000 × 500 pixels, cut to
  the window under it), only while the trigger is held, kept in memory and never saved. On GNOME on Wayland that
  region comes from a screen stream GNOME or KDE has the user allow, open only while the trigger is on (on KDE also for 2 s
  after the last lookup).

## What it does

| Need                                                               | Mechanism                                                                                                                                                                                                                                                                        | Why it is safe                                                                                                                                                                                                                                                                                                                                                           |
|--------------------------------------------------------------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| Know when the trigger, the sentence key or a length key is pressed | XInput2 raw events on the root window                                                                                                                                                                                                                                            | Passive observation. Every key still reaches the focused application.                                                                                                                                                                                                                                                                                                    |
| Pointer position                                                   | `XQueryPointer`, only while the trigger is held                                                                                                                                                                                                                                  | A standard, read-only query.                                                                                                                                                                                                                                                                                                                                             |
| Text under the pointer                                             | AT-SPI (desktop accessibility bus)                                                                                                                                                                                                                                               | The application exports its text itself; games expose nothing.                                                                                                                                                                                                                                                                                                           |
| Text in games, images and video                                    | OCR of the root window (`XGetImage`)                                                                                                                                                                                                                                             | The same request every screenshot tool makes, to the X server rather than the game.                                                                                                                                                                                                                                                                                      |
| Show the popup                                                     | An ordinary override-redirect window                                                                                                                                                                                                                                             | It never takes keyboard focus, and the highlight overlay is click-through.                                                                                                                                                                                                                                                                                               |
| Wheel changes the looked-up length                                 | A grab of mouse buttons 4 and 5 only, from the trigger press until the trigger is let go. A second grab of the same two buttons, on the mouse itself, once a program that holds the pointer has got a turn                                                                       | The ordinary X11 button grabs hotkey tools use, at the X server; both go with the trigger, or with the daemon's connection if it dies. For the instant of a notch the second one takes, the server detaches the mouse from the pointer; the press and release come together. **Scanning -> The scroll wheel selects more or fewer characters** off means no grab at all. |
| Wheel reset (optional)                                             | An invisible input-only window over the screen, mapped and unmapped at once when the trigger goes down. Over a program that holds the pointer, also when a turn gets past the grab and at each notch after it. Only with **Scanning -> Try to stop games from scrolling too** on | No grab and no synthesised input. The window under the pointer gets the pointer's leave and enter events, as when any window opens over it, and drops the turn it read. Off by default.                                                                                                                                                                                  |
| Selections (optional)                                              | The X11 PRIMARY selection                                                                                                                                                                                                                                                        | Standard clipboard protocol.                                                                                                                                                                                                                                                                                                                                             |

## On Windows

The same rules, with Windows' own means. Nothing is grabbed unless the user turns it on: by default the wheel is only
observed, so the window under the pointer still scrolls while it changes the looked-up length.

| Need                                             | Mechanism                                                                       | Why it is safe                                                                                                                           |
|--------------------------------------------------|---------------------------------------------------------------------------------|------------------------------------------------------------------------------------------------------------------------------------------|
| Know when the trigger is held                    | Raw Input with `RIDEV_INPUTSINK`                                                | Passive observation: no hook (`SetWindowsHookEx`) and no `RIDEV_NOLEGACY`, so every key and click still reaches the focused application. |
| Keyboard state after a lock screen or UAC prompt | `GetAsyncKeyState`                                                              | A read-only query.                                                                                                                       |
| Pointer position                                 | `GetCursorPos`                                                                  | A read-only query.                                                                                                                       |
| Text under the pointer                           | UI Automation (`TextPattern`)                                                   | The application exports its text itself; games expose nothing.                                                                           |
| Text in games, images and video                  | `BitBlt` of the screen                                                          | What every screenshot tool does, through the desktop compositor rather than the game.                                                    |
| Show the popup                                   | Layered windows with `WS_EX_NOACTIVATE`, the highlight also `WS_EX_TRANSPARENT` | They never take the focus, and the highlight lets every click through.                                                                   |
| Copied text (optional)                           | `AddClipboardFormatListener`                                                    | The clipboard's own change notification.                                                                                                 |

### Run as administrator

A game that runs as administrator keeps its keys and clicks from programs that do not, so Lexiglance never sees the
trigger over it. **Overview -> Run as administrator** (off by default) starts the daemon at the same level as such a
game ([how](autostart.md#run-as-administrator-windows)). It does nothing more there: the same passive means as in the
table above, no hook and no input made. Windows only passes it the keys that it already sees over every other window.
With the option off or on, Lexiglance asks Windows for the level of the program in front, to name such a game in Health
and not to record its keys (`PROCESS_QUERY_LIMITED_INFORMATION`, which gives no access to its memory or input).

An anti-cheat sees a program in `%ProgramFiles%\Lexiglance as administrator`, at high integrity but without the rights
of an administrator: it has no privileges to debug or change another program, loads libraries only from its own folder
and from Windows, and starts no program.

### Keeping the wheel from the window underneath

X11 can take just the two wheel buttons with an ordinary button grab, though programs that read smooth scrolling
(SDL 3, Qt 6, GTK, Chromium) can still get the wheel, or its first notch. Windows has no equivalent, only
`SetWindowsHookEx(WH_MOUSE_LL, ...)` — a global low-level mouse hook, which is exactly the mechanism some anti-cheat
systems treat as suspicious in its own right, whatever it is used for.

So it is off by default and Lexiglance installs no hook at all. Turning on **Scanning -> Stop the window underneath
from scrolling too** installs one, and only while the trigger is held over an open popup; it comes down again the
moment the trigger is let go. It swallows the wheel and nothing else, and it never synthesises input. Even then the
trigger keys stay passive, because low-level hooks do not gate Raw Input — which is also how Lexiglance still sees the
turn it has taken away from the other window.

Leave this off for any game with kernel-level anti-cheat.

## On macOS

The same rules again. macOS asks the user to allow each of these (System Settings -> Privacy & Security), so every
one of them is visible there and can be withdrawn.

| Need                            | Mechanism                                                   | Why it is safe                                                                   |
|---------------------------------|-------------------------------------------------------------|----------------------------------------------------------------------------------|
| Know when the trigger is held   | A listen-only `CGEventTap` (Input Monitoring)               | It receives copies of events; it cannot change, delay or drop them.              |
| Keyboard state after a sleep    | `CGEventSourceFlagsState`, `CGEventSourceKeyState`          | Read-only queries.                                                               |
| Text under the pointer          | The accessibility API, `AXUIElement` (Accessibility)        | The application exports its text itself, as for VoiceOver; games expose nothing. |
| Text in games, images and video | `CGWindowListCreateImage` of the screen (Screen Recording)  | What every screenshot tool does, through the window server rather than the game. |
| Show the popup                  | Non-activating `NSPanel`s, the highlight ignoring the mouse | They never take the focus, and the highlight lets every click through.           |
| Copied text (optional)          | The pasteboard's change count, read every 200 ms            | A read-only query.                                                               |

**Scanning -> Stop the window underneath from scrolling too** is off by default here too. Turned on, it adds an
active event tap that takes wheel events and nothing else, only while the trigger is held over an open popup; macOS
allows that only with the Accessibility permission. As on Windows, leave it off for any game with kernel-level
anti-cheat.

## On Wayland

The X11, Windows and macOS rules above are unchanged. Wayland desktops other than the three below run the X11 backend
through XWayland, with the X11 rules.

### On Hyprland

The same rules, with Hyprland's own means. Nothing reads `/dev/input` and nothing needs root.

| Need                                                               | Mechanism                                                                                                                                                                                     | Why it is safe                                                                                                                                    |
|--------------------------------------------------------------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|---------------------------------------------------------------------------------------------------------------------------------------------------|
| Know when the trigger, the sentence key or a length key is pressed | A Hyprland global shortcut for each trigger key, the sentence key and the two length keys, bound as non-consuming. While a popup is open, also the mouse buttons and the wheel, non-consuming | Hyprland tells Lexiglance about each press and release and still gives every key to the focused program.                                          |
| Pointer position                                                   | Hyprland's `cursorpos` request, only while the trigger is held                                                                                                                                | A read-only query to the compositor.                                                                                                              |
| Text under the pointer                                             | AT-SPI                                                                                                                                                                                        | As on X11.                                                                                                                                        |
| Text in games, images and video                                    | `wlr-screencopy` of the region around the pointer, only while the trigger is held                                                                                                             | The request screenshot tools such as grim make, to the compositor rather than the game. Kept in memory, never saved.                              |
| Show the popup                                                     | A layer-shell surface without keyboard input                                                                                                                                                  | It never takes focus, and the highlight takes no pointer input at all.                                                                            |
| Wheel changes the looked-up length                                 | Two wheel binds that keep the wheel, only while the trigger is held                                                                                                                           | Hyprland's own binds, removed with the trigger. **Scanning -> The scroll wheel selects more or fewer characters** off means the binds only watch. |
| Selections (optional)                                              | The primary selection through `wlr-data-control`                                                                                                                                              | Standard clipboard protocol.                                                                                                                      |

Lexiglance adds these binds to Hyprland while it runs. With `hyprland.lua` it removes them when it stops, and Hyprland
removes the wheel binds itself within about half a second if Lexiglance dies. With `hyprland.conf` (Hyprland up to
0.56) a bind cannot be removed on its own: the binds stay until Hyprland reloads its configuration, and do nothing
while Lexiglance is not running. No user bind is changed or removed.

Lexiglance asks Hyprland to run a little code of its own, only to clean up after a daemon that is gone:

- With `hyprland.lua` the binds are made by a few lines of Lua that Lexiglance sends to Hyprland. They define one global
  function, `lexiglance_drop`, which removes the binds of a daemon that no longer runs. While the wheel is kept, a
  Lua timer runs every 250 ms and opens `/proc/PID/comm` of the Lexiglance daemon, to see that it is still there. If it
  is not, the timer removes the wheel binds and puts the scroll delay back. At its start Lexiglance also lists the
  names of the running processes (`/proc/*/comm`, no memory and no files of them) to find the leftovers of a daemon
  that crashed.
- With `hyprland.conf` the wheel binds sit in the `lexiglance` submap. Each trigger key there has a bind that runs a
  short command through Hyprland when the key is let go: it runs `pgrep`, which reads the process list, for the Lexiglance daemon and, if there is
  none, `hyprctl` puts the scroll delay back. It is the same cleanup, run at the next trigger release because
  `hyprland.conf` has no timer.

While the wheel is kept, Hyprland's `binds.scroll_event_delay` is 0 so that every notch counts, and the value from
before comes back when the trigger is let go. With `hyprland.conf` the wheel binds sit in a submap called `lexiglance`,
entered only while the trigger is held. The user's own binds do not fire meanwhile. The kept wheel was
checked with browsers, including one under XWayland, and not yet with a game.

### On KDE Plasma

The same passive means as on X11, through XWayland, plus the screen sharing that KDE asks for once.

| Need                                                               | Mechanism                                                                                                                                                                            | Why it is safe                                                                                                                                                           |
|--------------------------------------------------------------------|--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|--------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| Know when the trigger, the sentence key or a length key is pressed | XInput2 raw events through XWayland, as KWin's Legacy X11 App Support allows                                                                                                         | Passive observation. KWin decides which keys X11 programs see, and every key still reaches the game.                                                                     |
| Pointer position, screen pixels                                    | The ScreenCast portal, after the user shares the screen once in KDE's dialog                                                                                                         | KDE shows its sharing indicator while it is open: while the trigger is held and for `scan.cast_linger_ms` (2 s by default) after the last lookup. Frames stay in memory. |
| Text under the pointer                                             | AT-SPI over X11 windows, OCR of the shared frames over native ones                                                                                                                   | As on X11.                                                                                                                                                               |
| Show the popup                                                     | X11 override-redirect windows                                                                                                                                                        | As on X11.                                                                                                                                                               |
| Wheel changes the looked-up length                                 | XInput2 over X11 windows. Over native windows only with **Stop the window underneath from scrolling too**, which puts a transparent window under the pointer while the popup is open | Off by default. Leave it off with kernel-level anti-cheat.                                                                                                               |

KWin binds Meta + Alt + wheel to desktop switching, so a trigger with Meta and Alt gets no wheel: choose Ctrl + Alt for
the wheel. The health check says so. Over an X11 window that **Ignored windows** names, the screen is not shared at
all. Native Wayland windows have no class that Lexiglance can see, so patterns do not apply to them.

### On Sway

Sway runs the X11 backend through XWayland, with the X11 rules. Over native Wayland windows the trigger is not seen
and the pointer position is out of date, so nothing is looked up there: only X11 applications work, and the health check
says so.

### On GNOME

GNOME lets no application watch the keyboard or read the screen on its own. Lexiglance asks GNOME for two things
through the desktop portals, and GNOME asks the user first:

- **The trigger is a GNOME shortcut.** GNOME shows a dialog with the keys once. From then on it tells Lexiglance when
  they are pressed. As with any shortcut, the last key of the chord no longer reaches the game: choose a chord the
  game does not use. Over native windows a chord of modifier keys is a switch.
- **The screen is shared with Lexiglance while the trigger is on.** GNOME shows a second dialog once, and its sharing
  indicator in the top bar is on while the trigger is. Lexiglance reads the pointer position and, for OCR, a region
  around it. Nothing is saved or sent. Turning the trigger off ends the sharing.
- **Keeping the wheel from the window underneath** (off by default) puts a transparent window over the screen while
  the popup is open over a native Wayland window. It takes the wheel and clicks for that time, and a click only closes
  the popup. It synthesises nothing. For X11 windows the X11 grabs above apply.
- **The length keys** (Right Shift and Right Ctrl) do not work there: the portal would ask for each key again.

Nothing else changes: no input synthesis, no remote-desktop portal, no `/dev/input`, no root, nothing opened in
another process. If the user refuses the screen dialog, X11 windows are still read through accessibility, and native windows
are not read at all.

## Excluding games completely

**Scanning -> Ignored windows** takes window class patterns such as `steam_app_*`. While such a window is under the
pointer, Lexiglance does nothing at all. On GNOME and KDE Plasma on Wayland the screen is not shared while such an X11
window is under the pointer. On GNOME, XWayland keeps the last X11 pointer position after the pointer goes onto a
native window, so native windows are read again only after the pointer crosses another X11 window. **Pause scanning** in the tray menu stops scanning everywhere, and
**Scanning -> Use OCR -> Off** disables screen reading entirely.
