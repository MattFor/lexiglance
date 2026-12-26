# Porting

Everything except `src/platform` is portable C++26. `MappedFile`, `Paths`, `Process` and the IPC socket have Windows and
macOS code paths.

The portable part (core, dictionaries, lookup, `lexiglancectl`, the Qt settings application and the unit tests) builds
and passes its tests without any desktop libraries. Check it with the `portable` preset:

```sh
cmake --preset portable
cmake --build --preset portable
ctest --preset portable
```

The daemon additionally needs Cairo and Pango for the popup, libcurl for audio and Anki, and a desktop backend.

## Backends

A backend implements `lexiglance::platform::Backend` (`include/lexiglance/platform/Platform.h`) and is selected in
`src/platform/Platform.cpp`. Text capture is a `TextCapture`. OCR (`src/platform/ocr`) is shared by the backends: it
reads the screen through a `ScreenReader` each of them provides (`XGetImage` on X11, `BitBlt` on Windows), so a new
backend only brings its screenshot call (`CGWindowListCreateImage` on macOS).

| Piece               | X11 (done)                     | Windows (done)                                     | macOS (done)                                                                     | Hyprland                                                                            | GNOME (Wayland)                                                         |
|---------------------|--------------------------------|----------------------------------------------------|----------------------------------------------------------------------------------|-------------------------------------------------------------------------------------|-------------------------------------------------------------------------|
| Trigger keys        | XInput2 raw events             | Raw Input with `RIDEV_INPUTSINK` (no hooks)        | `CGEventTap` (listen-only)                                                       | `hyprland-global-shortcuts-v1`, one non-consuming Hyprland bind per key             | GlobalShortcuts portal; the release comes from XInput2 over X11 windows |
| Text under pointer  | AT-SPI                         | UI Automation `TextPattern.RangeFromPoint`         | `AXUIElementCopyElementAtPosition` + `kAXRangeForPositionParameterizedAttribute` | AT-SPI, native windows in window coordinates plus the window position from Hyprland | AT-SPI for X11 windows, OCR for native ones                             |
| Screen pixels (OCR) | `XGetImage` of the root window | `BitBlt` of the virtual screen                     | `CGWindowListCreateImage`                                                        | `wlr-screencopy`, a region of each monitor                                          | ScreenCast portal (PipeWire), open only while the trigger is on         |
| Popup window        | override-redirect              | layered `WS_EX_NOACTIVATE \| WS_EX_TOPMOST` window | borderless non-activating `NSPanel`                                              | layer-shell surface, overlay layer                                                  | override-redirect window (XWayland)                                     |
| Highlight           | shaped, click-through window   | layered window with `WS_EX_TRANSPARENT`            | ignoring-mouse `NSWindow`                                                        | layer-shell surface with an empty input region                                      | shaped, click-through window (XWayland)                                 |
| Selection lookup    | PRIMARY selection              | the clipboard                                      | the pasteboard                                                                   | primary selection through `wlr-data-control`                                        | PRIMARY selection (XWayland)                                            |
| Audio player        | ffplay, mpv, mpg123            | MCI (DirectShow), else ffplay or mpv               | afplay                                                                           | as X11                                                                              | as X11                                                                  |
| IPC                 | Unix socket                    | named pipe, this user only                         | Unix socket                                                                      | Unix socket                                                                         | Unix socket                                                             |

The length keys (`scan.longer_key`, `scan.shorter_key`) come the same way as the trigger keys, and a backend calls
`adjust_length(+1)` or `adjust_length(-1)` once per press while the trigger is held. GNOME on Wayland has none: its
portal would ask for each key again.

The X11 backend's wheel reset (`scan.wheel_lock`, off by default) maps an input-only window over the screen and unmaps
it at once. The backend does it only on an X server of its own, and the settings show the option only there.

KDE Plasma on Wayland runs the X11 backend with the ScreenCast portal added: see [KDE Plasma](#kde-plasma-on-wayland).
Every other Wayland desktop runs the X11 backend through XWayland. See [Wayland](#wayland).

## Windows

`src/platform/windows` holds the backend: `WindowsBackend` (Raw Input, the popup and highlight windows, the clipboard,
the window under the pointer, the desktop's scale and colour mode), `UiaCapture` (text through UI Automation) and
`GdiScreen` (screen pixels for OCR). It runs on Windows 10 1809 or later and on Windows 11, like Qt 6.

### Building

Natively with [MSYS2](https://www.msys2.org) (UCRT64), which has GCC, Qt, Cairo, Pango and libcurl:

```sh
pacman -S mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf,zlib,cairo,pango,curl,qt6-base}
cmake --preset release
cmake --build --preset release
ctest --preset release
cmake --install build/release --prefix dist   # the programs with the DLLs and Qt plugins they load
```

`cpack -G ZIP` in the build directory makes the `.zip`. The installer is built with NSIS from an install prefix:
`cmake --install build/release --prefix stage`, then `.github/scripts/windows-installer.ps1 build/release stage dist`.
`.github/scripts/smoke-test-windows.ps1 <package>` checks either with nothing but Windows on PATH (CI runs it on every
change). The MinGW-w64 cross build (`cmake/toolchains/mingw-w64.cmake`) covers the portable part, linked
statically and tested under wine.

### How it behaves

- Settings live in `%APPDATA%\Lexiglance\config`; dictionaries and OCR models, which are large, stay on the machine in
  `%LOCALAPPDATA%\Lexiglance\data`, and the log is in `%LOCALAPPDATA%\Lexiglance\state`.
- The daemon and the settings application open no console window; started from a terminal, they print to it.
- The default trigger, Win + Left Alt, never opens the Start menu. Letting go of Left Alt while Win is still held counts
  as a tap of Alt in the application below, which then shows its menu or key tips (Notepad on Windows 11); letting go
  of Win first does not. A passive backend cannot hide that tap, which would take a synthesised key.
- UI Automation reads the applications that implement its text pattern: Office and WordPad, browsers, Qt, WPF and WinUI
  applications, Windows Terminal. The classic Win32 edit control (Notepad on Windows 10) has none; OCR reads it.
- Selection lookup becomes lookup of copied text: Windows has no selection of its own, and text hookers copy what they
  read to the clipboard.
- The wheel changes the looked-up length while the trigger is held, and by default the window under the pointer scrolls
  too, since taking the wheel from it needs a low-level mouse hook. **Scanning -> Stop the window underneath from
  scrolling too** installs one while the trigger is held over a popup; it is off by default, and
  [anticheat.md](anticheat.md) explains when to leave it that way.
- Pronunciations play through MCI (MP3 and WAV); other formats need ffplay or mpv on PATH. HTTPS uses Windows'
  certificate store.
- The settings application downloads PaddleOCR with ONNX Runtime for Windows; Tesseract is used when it is installed
  (the UB Mannheim installer puts it in `Program Files\Tesseract-OCR`).
- [Run as administrator](autostart.md#run-as-administrator-windows) (`apps/daemon/Elevation.h`) starts a protected copy
  of the daemon from `%ProgramFiles%`. That daemon is guarded (`process::guard()`): `process::run()` and
  `process::startDetached()` refuse, and ONNX Runtime loads from beside the copy (`paths::onnxRuntimeDir()`). New code
  in the daemon that starts a program or loads a library has to go through these. `LEXIGLANCE_HOME` does not reach the
  copy, so a daemon with a home of its own does not use the option.
- Windows cannot delete or replace a file that is mapped. A dictionary removed or updated while the daemon has it open
  is renamed aside and deleted once nothing maps it any more.
- Pango's Windows font map takes a single family, not a list: the popup uses the first installed family of its list (Yu
  Gothic UI unless Noto Sans CJK JP is installed).
- Windows 11 rounds the corners of windows; the popup and highlight opt out and draw their own.

## macOS

`src/platform/macos` holds the backend: `MacBackend` (a listen-only event tap, the popup and highlight panels, the
pasteboard, the screen's scale and appearance), `AxCapture` (text through the accessibility API) and `CgScreen` (screen
pixels for OCR). The release is one universal app (Apple silicon and Intel) for macOS 13.3 or later, the first whose
libc++ formats floating-point numbers (`std::format`; `CMAKE_OSX_DEPLOYMENT_TARGET`). Its Pango, Cairo, HarfBuzz, GLib
and the rest are built for that by `.github/scripts/macos-deps.sh`, drawing with Core Text and Quartz (no FreeType,
Fontconfig or X11): Homebrew's and MacPorts' builds need the macOS they were built on.

### Building

With Xcode's command line tools (`xcode-select --install`), CMake 3.30+, Ninja, Meson and Qt's own universal build
(Qt's online installer, or [aqtinstall](https://github.com/miurahr/aqtinstall)):

```sh
pipx install cmake ninja meson
bash .github/scripts/macos-deps.sh ~/lexiglance-deps   # Pango, Cairo and theirs for macOS 13.3, a few minutes
pipx run --spec aqtinstall aqt install-qt mac desktop 6.11.3 clang_64 -O ~/Qt
cmake --preset release -DCMAKE_PREFIX_PATH="$HOME/Qt/6.11.3/macos;$HOME/lexiglance-deps"
cmake --build --preset release
ctest --preset release
```

`cmake --install` makes `Lexiglance.app`: the settings application is its program, with `lexiglancectl` beside it in
`Contents/MacOS`, and the daemon is a helper app without a Dock icon, `Contents/Helpers/lexiglanced.app` (in
`Contents/MacOS`, LaunchServices would take it for Lexiglance.app itself). `.github/scripts/macos-package.sh` turns a
build into the disk image the release has:

```sh
bash .github/scripts/macos-package.sh bundle build/release build/arm64/Lexiglance.app   # Qt and libraries copied in
bash .github/scripts/macos-package.sh dmg build/dist build/arm64/Lexiglance.app         # signed ad hoc, in a .dmg
bash .github/scripts/macos-package.sh test build/dist/Lexiglance-macos.dmg              # as a user gets it
```

`dmg` merges the apps of several architectures into one universal app (CI builds each on a Mac of its own, and caches
the `macos-deps.sh` prefix until that file changes), and `test` checks that the programs start, load nothing from
outside the app and the system, and that every program and library runs on the app's `LSMinimumSystemVersion`. A
build against Homebrew's or MacPorts' Pango works on the Mac that built it but fails that last check.

### How it behaves

- Settings, dictionaries, models and the logs live in `~/Library/Application Support/Lexiglance`, caches in
  `~/Library/Caches/Lexiglance`.
- macOS asks for three permissions, which Lexiglance requests once and its health check reports: Input Monitoring for
  the trigger keys, Accessibility for the text under the pointer, Screen Recording for OCR (System Settings -> Privacy &
  Security).
- The release is signed ad hoc, as there is no Developer ID: the first start needs **Open Anyway** in System Settings ->
  Privacy & Security, and since every build's signature differs, macOS may ask for the permissions again after an
  update.
- The default trigger is Command + Left Option.
- Input Monitoring and Screen Recording take effect only in a new process: after allowing them, restart Lexiglance
  (the health check's **Restart** button).
- **Scanning -> Stop the window underneath from scrolling too** works as on Windows and needs Accessibility
  ([anticheat.md](anticheat.md#on-macos)).
- Pango lays the popup out with Core Text, so it finds the fonts macOS has without fontconfig.
- Pronunciations play through `afplay`.

## Wayland

Hyprland has a native backend in `src/platform/linux/wayland`. GNOME and KDE Plasma run the X11 backend through XWayland
and ask the desktop portals for what XWayland cannot give. Other Wayland desktops, Sway among them, run the X11 backend
through XWayland too: there Lexiglance sees only XWayland windows, and the health check says so. `LEXIGLANCE_BACKEND=x11` runs the X11 backend on
Hyprland as well, for tests.

### Building

The Hyprland backend needs `wayland-client` and `wayland-scanner` (`libwayland-dev` on Debian and Ubuntu,
`wayland-devel` on Fedora, `wayland` on Arch). It builds against libwayland 1.20. Without them, or with
`-DLEXIGLANCE_WITH_WAYLAND=OFF`, it is left out and nothing else changes. The protocol files are in
`third_party/wayland-protocols/`.

The GNOME and KDE screen needs the PipeWire headers (`libpipewire-0.3-dev`, `pipewire-devel`). Lexiglance loads PipeWire with
`dlopen` and never links it, so a build or a system without it still runs. Without the headers CMake says so and builds
the rest, and the health check says that this build has no PipeWire support.

### Hyprland

- The backend reads `hyprland.lua` (Hyprland 0.55 and later) or `hyprland.conf` (up to 0.56; 0.57 reads only the Lua
  file). It was run on Hyprland 0.57.2 with Lua and on 0.54.3 with `hyprland.conf`. Other versions are not tested. A
  Hyprland without either route runs the X11 backend, and the health check says why.
- The trigger keys are global shortcuts of Hyprland (`hyprland-global-shortcuts-v1`). The daemon adds one bind per key
  over Hyprland's request socket, marked so that the key still reaches the focused program. It adds them again after a
  config reload and removes the ones of a daemon that crashed at its next start.
- With Lua the binds go when the daemon stops. With `hyprland.conf` Hyprland cannot remove one bind without the others
  on the same key, so they stay until Hyprland reloads its configuration. They do nothing without the daemon.
- While the trigger is held, the wheel binds keep the wheel from the window underneath, and
  `binds.scroll_event_delay` is 0 so that every notch counts. Releasing the trigger restores both. If the daemon dies
  meanwhile, Hyprland restores them itself within about half a second. With `hyprland.conf` the wheel binds sit in a
  submap called `lexiglance`, which a status bar can show.
- The length keys are bound like the trigger keys, all the time, so that quick presses are not lost while a bind is
  made.
- The pointer position comes from Hyprland's socket, only while the trigger is held.
- The popup and the highlight are layer-shell surfaces: sharp at any scale, over fullscreen windows and on every
  monitor. The highlight takes no pointer input.
- GTK and Firefox windows are read through AT-SPI, other windows with OCR through `wlr-screencopy`. When every
  monitor has the same scale above 1, OCR reads device pixels; with mixed scales it reads logical pixels.
- Selections come from the primary selection through `wlr-data-control`.
- Limits: the screen capture can hold the mouse cursor, which OCR mostly reads past. The pointer shape over the popup is
  whatever it was before. GTK 4 at fractional scales hit-tests a few pixels off, so the underline can be a little
  short. With `ecosystem.enforce_permissions` on, Hyprland may ask once to allow the capture (not tested). Compositors
  that have only the `ext-` capture and clipboard protocols are not served.

### GNOME on Wayland

- **Keys.** The trigger and the sentence key are global shortcuts (`org.freedesktop.portal.GlobalShortcuts`). GNOME
  asks once which keys to give, and again when they change. While an X11 window has the keyboard, the release still
  comes from XInput2, so the trigger is held as on X11. While a native window has it, a trigger of modifier keys only
  gets no release, so it is a switch: press it to start, press it again to stop. Super + Shift translates the
  sentence. The last key of the chord no longer reaches applications.
- **Pointer and pixels.** The ScreenCast portal, opened while the trigger is on and closed when it turns off. GNOME
  asks once, keeps the answer (`screencast-token` in the state folder) and shows its sharing indicator. Frames stay in
  memory.
- **Text.** AT-SPI for X11 windows. GNOME tells no client where a native window is, so native windows are read with
  OCR. With OCR off they read nothing.
- **Wheel.** GNOME uses Super + wheel to switch workspaces, so a trigger with Super gets no wheel: use a trigger without
  Super, or the switch. **Scanning -> Stop the window underneath from scrolling too** puts a transparent window of
  Lexiglance over the screen, below the popup, while the popup is open over a native window. It takes the wheel and
  also a click, which then only closes the popup.
- It was run on GNOME 51. GNOME 46 has no GlobalShortcuts portal, and its XWayland passed no keys to other clients
  in the tests: the trigger does nothing on a Wayland session there. Choose the Xorg session at login.
- Limits: a selection lookup over a native window puts the popup at XWayland's last pointer position, not at the
  word. **Ignored windows** does not see native windows. Over an X11 window that it names, the screen stays unshared. XWayland
  keeps the last X11 pointer position after the pointer goes onto a native window, so native windows are read again only
  after the pointer crosses another X11 window. The first scan waits for GNOME's screen dialog. Changing the
  trigger makes GNOME ask again.

### KDE Plasma on Wayland

The X11 backend runs through XWayland and adds the ScreenCast portal for native Wayland windows. It was run on Plasma
6.8.4.

- **Keys.** XInput2, as on X11. KWin's **Legacy X11 App Support** passes them on to X11 programs while a native window
  has the keyboard. Its default ("As above, plus any key pressed while the Control, Alt, or Meta key is also pressed")
  passes the trigger and the sentence key. `KwinKeys.h` reads the setting from `kwinrc`, and the health check names the
  setting when it keeps keys back.
- **Pointer and pixels.** The ScreenCast portal's cursor metadata and frames. KDE asks once to share the screen and
  shows its sharing indicator while the stream is open: while the trigger is held and `scan.cast_linger_ms` (2000 ms
  by default, 0 to 10000, in `config.json` only) after the last lookup. With 0 the stream closes with the trigger, and
  quick presses give no popup. The first press waits for the first frame, 0.1 to 0.4 s.
- **Native or X11.** Over a native window the child that `XQueryPointer` names has no `WM_STATE`.
- **Text.** AT-SPI over X11 windows, OCR of the frames over native ones.
- **Popup and highlight.** The X11 override-redirect windows.
- **Wheel.** XInput2 over X11 windows. KWin binds Meta + Alt + wheel to desktop switching: use Ctrl + Alt for the wheel.
  Over native windows the wheel works only with **Stop the window underneath from scrolling too**.
- **Ignored windows** does not see native windows. Over an X11 window that it names, the stream stays closed.
- Limits: selection lookup over a native window works only after an X11 window had the keyboard. One monitor only. A
  press let go of before the first frame shows no popup.

### Sway

Sway runs the X11 backend through XWayland. Over native Wayland windows the trigger is not seen and the pointer
position is out of date, so only X11 applications work there. The health check says so.

Keep every backend passive (see [anticheat.md](anticheat.md)): observe input, never synthesise or grab it.
