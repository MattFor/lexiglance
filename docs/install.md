# Install

The [releases page](https://github.com/MattFor/lexiglance/releases/latest) has every package: the Windows setup and
a portable `.zip`, the AppImage, a `.deb` for Debian and Ubuntu, a `.rpm` for Fedora, a `.tar.gz` and the macOS
`.dmg`. From then on Lexiglance keeps itself up to date (**Overview -> Updates**), also in the background while the
computer is idle.

To build from source, see [CONTRIBUTING.md](../CONTRIBUTING.md#building).

## Windows

Windows 10 (1809 or later) and 11.

1. Download
   [lexiglance-windows-setup.exe](https://github.com/MattFor/lexiglance/releases/latest/download/lexiglance-windows-setup.exe).
2. Run it. Administrator permissions are not needed.
3. If Windows warns about an unknown publisher, choose **More info -> Run anyway**.

Running a newer setup updates in place. For games that run as administrator, turn on
**Overview -> Run as administrator** ([details](autostart.md#run-as-administrator-windows)).

To install the daemon and `lexiglancectl` alone, untick **Install the settings window** (`/NOGUI` with `/S`). Set it
up through `config.json`: edits take effect within two seconds. To update it, run a newer setup.

## Linux

1. Download
   [Lexiglance-x86_64.AppImage](https://github.com/MattFor/lexiglance/releases/latest/download/Lexiglance-x86_64.AppImage).
2. Make it executable (`chmod +x Lexiglance-x86_64.AppImage`).
3. Run it.

On Wayland, Hyprland, GNOME and KDE Plasma are supported (GNOME and KDE need PipeWire for native windows). Other
desktops run through XWayland. See [porting.md](porting.md#wayland).

## macOS

macOS 13.3 Ventura or later (Apple silicon and Intel).

1. Download
   [Lexiglance-macos.dmg](https://github.com/MattFor/lexiglance/releases/latest/download/Lexiglance-macos.dmg).
2. Open it and drag Lexiglance onto Applications.
3. Open Lexiglance once. It is not notarised by Apple, so macOS will not open it the first time.
4. Choose **Open Anyway** in **System Settings -> Privacy & Security**.
5. When Lexiglance asks, allow it there under Accessibility, Input Monitoring and Screen Recording (for OCR).

After an update macOS may ask for the permissions again.

## Licences

Dictionaries, OCR and translation models and recordings are downloaded separately and keep their own licences
(OPUS-MT: CC BY 4.0, FuguMT: CC BY-SA 4.0, Rikai: MIT, Hy-MT3: Apache 2.0, llama.cpp: MIT). Lexiglance includes the ONNX Runtime headers (MIT), a kanji table from
[OpenCC](https://github.com/BYVoid/OpenCC) (Apache 2.0) and
[Breeze](https://invent.kde.org/frameworks/breeze-icons) icons (LGPL 3.0).
