#!/usr/bin/env python3
"""Writes the languages of the Windows setup, from data/interface, for data/windows/installer.nsi.

  tools/installer-texts.py <NSIS folder> <output folder>

The output is languages.nsh, and a copy of NSIS's English files (German for Swiss German) for each language that
NSIS does not have: there, NSIS's own few words stay in that language.
"""

import json
import re
import sys
from pathlib import Path

from interface import FILES, RIGHT_TO_LEFT, setup_texts

# The name of NSIS's file, or the Windows language identifier where it has none. NSIS begins with the exact language of
# Windows, or else with the first of its family here: Serbian, which has several identifiers, is before Bosnian and
# Croatian, and German before Swiss German.
LANGUAGES: dict[str, str | int] = {
	"sr": "Serbian",
	"ar": "Arabic",
	"az": 1068,
	"be": "Belarusian",
	"bg": "Bulgarian",
	"bn": 1093,
	"bs": "Bosnian",
	"ca": "Catalan",
	"cs": "Czech",
	"cy": "Welsh",
	"da": "Danish",
	"de": "German",
	"de-CH": 2055,
	"el": "Greek",
	"es": "Spanish",
	"et": "Estonian",
	"fa": "Farsi",
	"fi": "Finnish",
	"fil": 1124,
	"fr": "French",
	"gl": "Galician",
	"he": "Hebrew",
	"hi": "Hindi",
	"hr": "Croatian",
	"hu": "Hungarian",
	"hy": "Armenian",
	"id": "Indonesian",
	"is": "Icelandic",
	"it": "Italian",
	"ja": "Japanese",
	"ka": "Georgian",
	"kk": 1087,
	"kn": 1099,
	"ko": "Korean",
	"ku": "Kurdish",
	"lo": 1108,
	"lt": "Lithuanian",
	"lv": "Latvian",
	"mk": "Macedonian",
	"ml": 1100,
	"mn": "Mongolian",
	"ms": "Malay",
	"my": 1109,
	"nl": "Dutch",
	"no": "Norwegian",
	"pa": 1094,
	"pl": "Polish",
	"pt": "Portuguese",
	"pt-BR": "PortugueseBR",
	"ro": "Romanian",
	"ru": "Russian",
	"sk": "Slovak",
	"sl": "Slovenian",
	"sv": "Swedish",
	"ta": 1097,
	"th": "Thai",
	"tr": "Turkish",
	"uk": "Ukrainian",
	"ur": 1056,
	"vi": "Vietnamese",
	"zh-Hans": "SimpChinese",
	"zh-Hant": "TradChinese",
}


def quoted(text: str) -> str:
	return '"' + text.replace("$", "$$").replace('"', '$\\"').replace("\n", "$\\n") + '"'


def own_files(nsis: Path, folder: Path, code: str, identifier: int, name: str, cancel: str) -> str:
	"""Writes the NSIS files of a language that NSIS does not have; returns their name."""
	file = code.replace("-", "")
	base = nsis / "Contrib" / "Language files" / ("German" if code == "de-CH" else "English")
	changes = {
		".nlf": [(r"\n\d{4}\n", f"\n{identifier}\n"), (r"\n(Cancel|Abbrechen)\n", f"\n{cancel}\n")],
		".nsh": [(r"LANGFILE .*", f'LANGFILE "{file}" = {quoted(name)} =')],
	}
	if code in RIGHT_TO_LEFT:
		changes[".nlf"].append((r"(# RTL.*\n)-\n", "\\1RTL\n"))
	for suffix, wanted in changes.items():
		text = base.with_suffix(suffix).read_text(encoding="utf-8-sig")
		for pattern, replacement in wanted:
			text, found = re.subn(pattern, replacement, text, count=1)
			if not found:
				raise SystemExit(f"{base}{suffix} has no {pattern}")
		(folder / (file + suffix)).write_text(text, encoding="utf-8-sig")
	return file


def main() -> int:
	if len(sys.argv) != 3:
		raise SystemExit(__doc__)
	folder = Path(sys.argv[2])
	folder.mkdir(parents=True, exist_ok=True)
	if unknown := {file.stem for file in FILES.glob("*.json")} ^ set(LANGUAGES):
		raise SystemExit(
			f"data/interface and tools/installer-texts.py do not have the same languages: {sorted(unknown)}"
		)
	names = {"en": "English"}
	lines = ['LangString INTERFACE_LANGUAGE ${LANG_ENGLISH} "en"']
	for code, nsis in LANGUAGES.items():
		# What pt-BR lacks, pt may have, as in the program.
		files = [FILES / f"{part}.json" for part in (code.split("-")[0], code)]
		documents = [json.loads(file.read_text(encoding="utf-8")) for file in files if file.exists()]
		texts = documents[0]["texts"] | documents[-1]["texts"]
		if isinstance(nsis, str):
			names[code] = nsis
			lines.append(f'!insertmacro MUI_LANGUAGE "{nsis}"')
		else:
			names[code] = own_files(
				Path(sys.argv[1]), folder, code, nsis, documents[-1]["name"], texts.get("Cancel", "Cancel")
			)
			lines.append(f'!insertmacro MUI_LANGUAGEEX "${{__FILEDIR__}}" "{names[code]}"')
		language = f"${{LANG_{names[code]}}}"
		lines.append(f'LangString INTERFACE_LANGUAGE {language} "{code}"')
		lines += [
			f"LangString {name} {language} {quoted(texts.get(text, text))}" for name, text in setup_texts().items()
		]
	# Makes the setup or the uninstaller begin in the language of a code; an unknown one changes nothing.
	lines.append("!macro USE_LANGUAGE code")
	for code, nsis in names.items():
		lines += [f'StrCmp "${{code}}" "{code}" 0 +2', f"StrCpy $LANGUAGE ${{LANG_{nsis}}}"]
	lines.append("!macroend")
	(folder / "languages.nsh").write_text("\n".join(lines) + "\n", encoding="utf-8-sig")
	return 0


if __name__ == "__main__":
	sys.exit(main())
