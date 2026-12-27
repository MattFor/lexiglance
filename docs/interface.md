# Languages of the interface

Lexiglance shows its windows, its popup and its messages in 63 languages. It follows the language of the system.
The list at the top of **Overview**, **Appearance -> Interface language** and the first page of the setup choose
another one. A change shows at once.

The Windows installer asks for the language first and passes another choice than that of Windows on to the program. A
silent install (`/S`) asks nothing and changes no setting.

The translations are made by a language model and checked by a program, not by native speakers. The log, the problem
report, `lexiglancectl` and the content of dictionaries stay English.

## Correcting a translation

A correction for everybody goes into `data/interface/CODE.json` of the repository. For one computer, a file of the same
form in the folder `interface` beside `config.json` does it (on Linux `~/.config/lexiglance/interface/de.json`):

```json
{
  "name": "Deutsch",
  "english": "German",
  "texts": {
    "Look up copied text": "Kopierten Text nachschlagen"
  }
}
```

- `texts` holds the English text and its translation. A text that is not there keeps the built-in translation, or stays
  English.
- A code that Lexiglance does not know, such as `eo`, adds a language. `name` is its name in the language itself,
  `english` the one in English.
- A file named `pt-BR.json` falls back to `pt.json`.
- A translation counts only when it has the same placeholders (`{}`, `%1`) and the same tags (`<b>`) as the English text.
  To change the order of several `{}`, number them: `{1}` and then `{0}`.
- A changed file is read when Lexiglance starts, or when the language is chosen again.

## For developers

The English text is the key. In C++ these mark one:

| Marker                                   | For                                                                                   |
|------------------------------------------|---------------------------------------------------------------------------------------|
| `tr( "…" )`                              | the settings window: Qt's own `tr`, with `%1`; `gui::tr` in functions without a class |
| `text::tr( "…", x )`                     | the daemon and the libraries, with `{}`: the text as the interface shows it           |
| `text::both( "…", x )`                   | a text that also goes into the log or the problem report: `.english` and `.shown()`   |
| `fail( "…", x )`                         | an error, which has both                                                              |
| `text::mark( "…" )`, `QT_TR_NOOP( "…" )` | a text in a table; `text::known()` or `tr()` translates it when it is shown           |

`text::english( shown )` gives the English of a text that only the window had, for a line in the log.

In `data/windows/installer.nsi`, `LangString NAME ${LANG_ENGLISH} "…"` marks a text of the Windows installer.
`tools/installer-texts.py` writes the other languages when the installer is built. A new language needs a line in it.

A marked text is a whole sentence that is right for every number ("Files to download: %1"), and it is translated when it
is shown, never in a static initialiser.

`tools/interface.py` reads the texts from the source. It checks every file in `data/interface`, sorts it and drops the
texts that are gone. In languages written from right to left it puts the invisible marks around placeholders that keep
paths and numbers in order. `tools/interface.py --missing de` lists what a file lacks. The build packs the files into
the program; only the chosen language is unpacked.

Qt's own texts that the window can show ("Cancel", "Host %1 not found") are listed in
`apps/gui/InterfaceLanguage.cpp` and translated with the others. The packages bring no translation files of Qt.
