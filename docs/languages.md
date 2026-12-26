# Languages

Lexiglance reads Japanese, Russian, Ukrainian, Korean, Greek, German and Polish, and any language that is
[added](#adding-a-language). It picks the language from the script of the text under the pointer, so there is nothing to
set up. Every installed dictionary is searched, whatever the language.

**Scanning -> Languages** turns off languages you do not read. Their text is then ignored. OCR models are only
downloaded and loaded for languages that are turned on and have dictionaries installed.

When languages share a script, like Russian and Ukrainian, the first one listed handles the text unless you turn it off.
Dictionaries of both are still searched.

### German and Polish

German and Polish use the letters of English, and English is on nearly every screen. That is why they are off until
they are chosen: in the first-run setup, in **Scanning -> Languages**, or by installing a dictionary of theirs.

- A word is not looked up when its sentence has more English words than German or Polish ones.
- A sentence is only translated when enough of its words are clearly German or Polish. Very short lines, such as a
  button with one word, often have no such word.
- When both are on, the sentence tells which of them a word is in. A word without a sentence is looked up in both.
- Words are also found when they are typed without the letters a keyboard lacks: `schoen` and `Strasse`, `ksiazka`.
- The two parts of a separable verb are looked up on their own: `ruft ... an` finds `rufen`, not `anrufen`.

## Adding a language

Everything is under **Scanning -> Languages**. A language works as soon as it is added, without a restart.

### Make one

1. Click **New language...**.
2. Type the name of the language, or its code. The code and the alphabet are filled in.
3. Under **Special letters**, type letters that only this language has, such as `ñ`. This can stay empty.
4. Read what the form says about the dictionary and OCR, then click **Create**.
5. Click **Get dictionaries**. Without a dictionary no words are found. If there is none to download, import a Yomitan
   dictionary of the language on the **Dictionaries** page.

What works depends on the alphabet:

- **Latin, Cyrillic, Greek, Devanagari, Thai, Tamil, Telugu, Korean and Chinese characters:** everything. Some need an
  OCR model of about 10 MB, offered under **Scanning -> OCR**.
- **Arabic and Hebrew:** search, selected text and the popup work. Pointing at a word often finds nothing, and OCR reads
  the letters in reverse order, so words in games and videos are not found.
- **Other alphabets:** no OCR with PaddleOCR. Words are found in programs that share their text, such as browsers.

### Share one

1. Select the language and click **Share...**.
2. Choose whether its OCR and translation models go into the file. They make it large.
3. Save the `.zip` file and send it.

Dictionaries are not in the file. The language says where to download them.

### Install one

Drop the file on the window, or click **Install from file...**. Lexiglance first shows what is in it, what it replaces
and where its dictionaries and models would be downloaded from. Nothing changes before **Install** is clicked.

Install a language with an OCR or translation model only from someone trusted: Lexiglance runs these models.

**Remove...** deletes an added language and its models. If it took the place of a built-in language, the built-in one is
back. Its dictionaries stay unless the box for them is ticked.

The same from a terminal:

```sh
lexiglancectl language list
lexiglancectl language install spanish.zip
lexiglancectl language export es spanish.zip
lexiglancectl language remove es
```

### What is in the file

A shared language is a `.zip` with these files, at the top or in one folder. Only `language.json` is required, and a
language without the others can be shared as the bare `.json` file.

| File                 | What it is                                                                                                                                   |
|----------------------|----------------------------------------------------------------------------------------------------------------------------------------------|
| `language.json`      | The language, as described below.                                                                                                            |
| `recogniser.onnx`    | A PaddleOCR recognition model with its characters in its metadata, as [RapidOCR](https://www.modelscope.cn/models/RapidAI/RapidOCR) has them |
| `translation/`       | A Marian model as ONNX, with the file names of Xenova's exports on Hugging Face, and `source.spm`                                            |
| `dictionaries/*.zip` | Yomitan dictionaries, imported when the language is installed                                                                                |

Other files are left out. The limits are 256 MB for `recogniser.onnx`, 512 MB for a dictionary, and 4 GB for all files.

## The language file

A language is a JSON file. The form writes one, and it can be edited to add what the form does not ask for. No code is
needed.

- Added languages are in the `languages` folder next to the dictionaries. **About -> Files -> Languages** opens it. A
  file put or changed there by hand is read when the **Scanning** page opens.
- To ship a language with Lexiglance, add its file to [data/languages](../data/languages) and open a pull request.

A file with the same code as a built-in language replaces it. A file with a mistake is not used, and the list under
**Scanning -> Languages** says what the mistake is.

Example, Belarusian:

```json
{
  "code": "be",
  "name": "Belarusian",
  "script": ["0400-052F"],
  "word_characters": "-'’",
  "sample_text": "У Іўі худы жвавы чорт у зялёнай камізэльцы пабег пад'есці фаршыраваных яек",
  "sample_words": ["мова", "хлеб"],
  "commons_prefix": "Be",
  "ocr": {
    "paddle": "PP-OCRv5/rec/eslav_PP-OCRv5_rec_mobile.onnx",
    "tesseract": "bel"
  },
  "dictionaries": [
    {
      "name": "Wiktionary Belarusian-English",
      "category": "Terms",
      "title": "wty-be-en",
      "description": "Belarusian-English dictionary built from Wiktionary.",
      "homepage": "https://github.com/yomidevs/wiktionary-to-yomitan",
      "download": "https://huggingface.co/datasets/daxida/wty-release/resolve/main/latest/dict/be/en/wty-be-en.zip"
    }
  ]
}
```

| Field                           | Meaning                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
|---------------------------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| `code`, `name`                  | The ISO 639-1 code and the English name. Required.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          |
| `author`, `version`, `homepage` | Who made the language, which version it is and its web page (`https`). Shown before it is installed.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| `script`                        | Unicode ranges, in hexadecimal, of the letters the language is written in. Text starting with one of them is looked up in this language. Required.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          |
| `word_characters`               | Other characters that can be part of a word, such as hyphens and apostrophes.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               |
| `spaces`                        | Whether spaces separate the words. Taken from `script` when missing: `false` for a language whose script is written without them (kana, Chinese characters, Thai, Lao, Tibetan, Myanmar, Khmer), `true` otherwise. Where they do separate words, pointing anywhere in a word looks up the whole word.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       |
| `folds`                         | Letters that are also searched as another letter, such as `{"ё": "е"}`. Use this for accents that are often left out. They apply to the dictionaries of every language, and to those imported from then on.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |
| `spellings`                     | Letters typed for one that a keyboard lacks, such as `{"ae": "ä", "ss": "ß"}`. A word that is not found as written is looked up with them replaced.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| `sample_text`                   | A line of text, used to check that a font can show the language.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
| `sample_words`                  | Common words that any dictionary has, used by the health check and the previews.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
| `example_sentence`              | An everyday sentence, used to test translation (Health) and to try the popup on in the first-run setup; `sample_text` when missing.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| `commons_prefix`                | The prefix of the language's recordings on Wikimedia Commons, `Be` for `Be-мова.ogg`.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       |
| `ocr`                           | `paddle` is a PaddleOCR recognition model from [RapidOCR](https://www.modelscope.cn/models/RapidAI/RapidOCR), needed for scripts other than Chinese, Japanese and Latin. `replaces` is the file of an older model in `ocr/paddle`, which reads until this one is downloaded. `tesseract` and `tesseract_vertical` are Tesseract's names for the language.                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
| `translation`                   | The model sentences are translated into English with (OPUS-MT or another Marian model): the Hugging Face `model` holding its ONNX export (as Xenova's do), the `revision` (a commit) to download, and its `size` and `full_size` in bytes (quantized, and with full weights; without `full_size` the model comes compact only). `sha256` gives the SHA-256 of each file by its name, and a file that differs is not kept. A file without one is not checked. `vocabulary` (`model` and `revision`) names another repository for `source.spm` when the model's has none. `replaces` lists older models (same keys): one that is downloaded translates until this one is, and is deleted after. `credit` and `homepage` credit the model on the Translation page (default: OPUS-MT by Helsinki-NLP). Languages can share one. |
| `distinctive_letters`           | Letters only this language uses among those sharing its script, such as `іїєґ` for Ukrainian, so a sentence is translated with the right language's model. For a language in Latin letters, all the letters it has beyond A to Z: a word with any other letter is taken for a foreign one.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
| `distinctive_words`             | Common words only this language has among those sharing its script, lower case with spaces between, such as `що це вже` for Ukrainian: they tell a sentence without a distinctive letter from the other language's. A language in Latin letters needs them, a few hundred at best: they also tell its sentences from English, so none may be an English word. Without them, any text is taken for the language unless a third of its words are common English ones.                                                                                                                                                                                                                                                                                                                                                         |
| `off_until_chosen`              | `true` for a language that stays off until it is turned on or a dictionary of it is installed. Only for a built-in one: a language that is added is on.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| `rules`, `minimum_stem`         | Rules for inflected words, see below.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       |
| `dictionaries`                  | What **Get recommended dictionaries** offers. `title`, or `title_prefix`, is the name the dictionary gives itself, so an installed one is recognised.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       |

[wty](https://github.com/yomidevs/wiktionary-to-yomitan) has Wiktionary dictionaries for most languages. They list
every inflected form of a word, so most languages need no rules.

### Rules

```json
"minimum_stem": 2,
"rules": [
  {
    "inflected": "ами",
    "dictionary": "а",
    "class": "n",
    "form": "instrumental plural"
  }
]
```

A rule replaces the ending `inflected` with `dictionary`. It only matches dictionary entries with the part of speech
`class` (`n`, `v`, `adj`, or empty for any). The popup shows `form`. A rule with `after` applies to a word another rule
produced with that class. `minimum_stem` is how many letters must stay before the ending.

## Languages written in code

Japanese and Russian need more than a file can hold (kana, furigana, generated rules), so they are C++ classes in
[src/language](../src/language). Their files in [data/languages](../data/languages) only hold their dictionaries. A new
class derives from `lang::Language` or `lang::AlphabeticLanguage` in
[Language.h](../include/lexiglance/language/Language.h) and is added in `load()` in
[Language.cpp](../src/language/Language.cpp).
