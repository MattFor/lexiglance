# Usage

## Features

- Hold a key combination and point at a word in any application to see its definitions.
- Text is read through the accessibility interfaces (AT-SPI, UI Automation, macOS Accessibility). In games, images
  and videos it is read with OCR (PaddleOCR, Tesseract).
- Japanese, Russian, Ukrainian, Korean, Greek, German and Polish are built in. Other
  [languages](languages.md) can be added.
- Dictionaries use the same format as [Yomitan](https://yomitan.wiki/) and are compiled into memory-mapped indexes.
  Recommended dictionaries for each language can be installed from the settings application.
- Deinflection: 食べさせられなかった finds 食べる, книгами finds книга, angerufen finds anrufen.
- Whole sentences are translated into English on the computer. The models are
  [OPUS-MT](https://github.com/Helsinki-NLP/Opus-MT) by Helsinki-NLP at the University of Helsinki, and
  [FuguMT](https://huggingface.co/staka/fugumt-ja-en) by staka for Japanese. Some have a full precision version. They
  run offline, so no text that is read is sent anywhere. A language model on the computer, or a server, can
  translate instead ([translation.md](translation.md)).
- Pronunciation audio, and Anki cards through AnkiConnect.
- Configurable popup designs, colour schemes and highlight styles ([themes.md](themes.md)).
- A health check diagnoses common setup problems, with a quick fix button.
- Statistics: the words looked up, in which languages and on which days, kept on the computer only.
- No input injection and no access to other processes, so no anti-cheat is triggered ([anticheat.md](anticheat.md)).

## Looking up words

1. Open **Dictionaries -> Get recommended dictionaries**, pick a language and install.
2. Hold **Super + Left Alt** (on Windows **Win + Left Alt**, on macOS **Command + Left Option**) and point at a word.
3. Keep holding the keys and use the scroll wheel to select more characters (or fewer). The popup goes when the keys
   are let go. To use it, move onto it first. Left-click an entry to copy it, or right-click and select text within it.
4. Hold **Left Shift** as well to see the sentence in English, or only the selected characters. Selected text can be
   translated too. The **Translation** page downloads the models (compact or full precision, per language) and sets
   the key.

For games, videos and other programs that expose no text, click **Scanning -> Download PaddleOCR** once. Another
recognition model can take its place: see [models.md](models.md). On Linux, Chromium and Electron apps need
`--force-renderer-accessibility`.

## Tray and settings window

- The tray icon (the menu bar icon on macOS) pauses scanning and lists the recent lookups. It also turns scanning off
  in the program of the last lookup.
- **Search** looks up typed or copied text. It plays, copies or sends each entry to Anki.
- To import dictionaries, drop their zips anywhere on the settings window.
- To move the settings to another computer, use **Overview -> Settings -> Export**.

## Problems

**Overview -> Health -> Report a problem** saves a report on the computer and opens a GitHub issue,
filled in, in the browser. Nothing is sent until the issue is posted there. The report is attached by hand. See [debugging.md](debugging.md).
