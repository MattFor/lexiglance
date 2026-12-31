# Lexiglance

[![CI](https://github.com/MattFor/lexiglance/actions/workflows/ci.yml/badge.svg)](https://github.com/MattFor/lexiglance/actions/workflows/ci.yml)
[![Website](https://img.shields.io/badge/website-lexiglance.mattfor.com-blue)](https://lexiglance.mattfor.com)
[![Release](https://img.shields.io/github/v/release/MattFor/lexiglance)](https://github.com/MattFor/lexiglance/releases/latest)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![AppImageHub](https://img.shields.io/badge/AppImageHub-Lexiglance-blue?logo=appimage)](https://appimage.github.io/Lexiglance/)
![|](https://img.shields.io/badge/-6e7681?style=flat)
[![Discord](https://img.shields.io/badge/Discord-5865F2?logo=discord&logoColor=white)](https://discord.gg/T2yNra8A9x)
[![Ko-fi](https://img.shields.io/badge/Ko--fi-FF5E5B?logo=kofi&logoColor=white)](https://ko-fi.com/mattfor)

System-wide popup dictionary for Linux, Windows and macOS.

![Popups with readings and definitions over a Japanese text, a Russian PDF, a Korean note and a picture, where the sentence is also translated](docs/images/showcase.gif)

## Features

- Shows the meaning of the word under the pointer in any program, game or video.
- Reads Japanese, Russian, Ukrainian, Korean, Greek, German and Polish. [Other languages](docs/languages.md) are add-ons.
- Translates sentences into English [offline](docs/translation.md).
- Uses [Yomitan](https://yomitan.wiki/) dictionaries, plays audio and makes Anki cards.
- Has an interface in [63 languages](docs/interface.md).
- Injects no input and accesses no other process ([anti-cheat](docs/anticheat.md)).

## Install

Linux:

```sh
curl -LO https://github.com/MattFor/lexiglance/releases/latest/download/Lexiglance-x86_64.AppImage
chmod +x Lexiglance-x86_64.AppImage
./Lexiglance-x86_64.AppImage
```

- Windows: [lexiglance-windows-setup.exe](https://github.com/MattFor/lexiglance/releases/latest/download/lexiglance-windows-setup.exe)
- macOS: [Lexiglance-macos.dmg](https://github.com/MattFor/lexiglance/releases/latest/download/Lexiglance-macos.dmg)
- Other packages and requirements: [docs/install.md](docs/install.md)

## Usage

1. Open **Dictionaries -> Get recommended dictionaries** and install a language.
2. Point at a word and hold the trigger.
3. Hold **Left Shift** too to translate the sentence.

| System  | Trigger                   |
|---------|---------------------------|
| Linux   | **Super + Left Alt**      |
| Windows | **Win + Left Alt**        |
| macOS   | **Command + Left Option** |

Guides: [usage](docs/usage.md), [OCR models](docs/models.md), [themes](docs/themes.md), [autostart](docs/autostart.md),
[problem reports](docs/debugging.md).

## Contributing

[CONTRIBUTING.md](CONTRIBUTING.md) has the build steps. Report security problems
[privately](https://github.com/MattFor/lexiglance/security/advisories/new).

## License

MIT, see [LICENSE](LICENSE). By [MattFor](https://github.com/MattFor).

Dictionaries, models and recordings keep their own [licences](docs/install.md#licences).
