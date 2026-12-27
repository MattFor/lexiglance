# Lexiglance

[![CI](https://github.com/MattFor/lexiglance/actions/workflows/ci.yml/badge.svg)](https://github.com/MattFor/lexiglance/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/MattFor/lexiglance)](https://github.com/MattFor/lexiglance/releases/latest)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![AppImageHub](https://img.shields.io/badge/AppImageHub-Lexiglance-blue?logo=appimage)](https://appimage.github.io/Lexiglance/)

System-wide pop-up dictionary for Linux (X11, and Hyprland, GNOME and KDE Plasma on Wayland), Windows and macOS.

![Popups with readings and definitions over a Japanese text, a Russian PDF, a Korean note and a picture, where the sentence is also translated](docs/images/showcase.gif)

## Features

- Works in every program: hold a key combination and point at a word in text, a game or a video (OCR).
- Reads Japanese, Russian, Ukrainian, Korean, Greek, German and Polish.
  [Other languages](docs/languages.md) are add-ons.
- Translates whole sentences into English offline, or with [another model or a server](docs/translation.md).
- Looks words up in [Yomitan](https://yomitan.wiki/) format dictionaries, with audio and Anki cards.
- Shows its window, popup and messages in 63 languages. [Another one](docs/interface.md) is one file.
- Injects no input and does not access other processes ([anti-cheat](docs/anticheat.md)).

## Install

```sh
curl -LO https://github.com/MattFor/lexiglance/releases/latest/download/Lexiglance-x86_64.AppImage
chmod +x Lexiglance-x86_64.AppImage
./Lexiglance-x86_64.AppImage
```

For Windows, run
[lexiglance-windows-setup.exe](https://github.com/MattFor/lexiglance/releases/latest/download/lexiglance-windows-setup.exe).
For macOS, open
[Lexiglance-macos.dmg](https://github.com/MattFor/lexiglance/releases/latest/download/Lexiglance-macos.dmg).
[docs/install.md](docs/install.md) has the requirements, first-start prompts and other packages.

## Usage

1. Open **Dictionaries -> Get recommended dictionaries**, pick a language and install.
2. Hold **Super + Left Alt** (Windows: **Win + Left Alt**, macOS: **Command + Left Option**) and point at a word.
3. Hold **Left Shift** as well to see the sentence in English.

More: [usage](docs/usage.md), [OCR models](docs/models.md), [themes](docs/themes.md), [autostart](docs/autostart.md),
[problem reports](docs/debugging.md).

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md), which also has the build steps. Report security problems privately through
[GitHub security advisories](https://github.com/MattFor/lexiglance/security/advisories/new).

## License

MIT, see [LICENSE](LICENSE). By [MattFor](https://github.com/MattFor).

Downloaded dictionaries, models and recordings keep their own [licences](docs/install.md#licences).
