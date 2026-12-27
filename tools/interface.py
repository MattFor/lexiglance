#!/usr/bin/env python3
"""Checks, sorts and rewrites the translations of the interface (data/interface/CODE.json).

The English text in the source is the key. In C++ these mark one: tr( "..." ), both( "..." ), fail( "..." ),
mark( "..." ) and QT_TR_NOOP( "..." ). In data/windows/installer.nsi it is LangString NAME ${LANG_ENGLISH} "...". The
names of the languages in data/languages, and what they say of their dictionaries, are texts too.

  tools/interface.py                 checks every file, puts its texts in source order, drops those no longer in the
                                     source; exits with 1 when something was wrong
  tools/interface.py --missing CODE  prints the texts that CODE.json lacks, as a JSON list
"""

import argparse
import json
import re
import sys
import unicodedata
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FILES = ROOT / "data" / "interface"
MARKERS = {"tr", "both", "fail", "mark", "QT_TR_NOOP"}

# Numbers first: the ' in 1'000 opens no character.
TOKEN = re.compile(
	r"""//[^\n]*|/\*.*?\*/
	|(?P<raw>\b(?:u8|[uUL])?R"(?P<delimiter>[^()\\\s]*)\((?P<body>.*?)\)(?P=delimiter)")
	|(?P<text>(?:\b(?:u8|[uUL]))?"(?P<quoted>(?:\\.|[^"\\\n])*)")
	|'(?:\\.|[^'\\\n])+'
	|\b\d[\w.']*
	|(?P<word>[A-Za-z_]\w*)
	|(?P<sign>[^\s\w])""",
	re.DOTALL | re.VERBOSE,
)
ESCAPE = re.compile(r"\\(?:x([0-9a-fA-F]+)|u([0-9a-fA-F]{4})|U([0-9a-fA-F]{8})|([0-7]{1,3})|(.))", re.DOTALL)
SIMPLE = {"n": "\n", "t": "\t", "r": "\r", "a": "\a", "b": "\b", "f": "\f", "v": "\v"}

# As in src/core/Text.cpp: {} {:x} {0} {name} of std::format, %1 %L1 %n of Qt, and tags.
FIELD = re.compile(r"\{\{|\}\}|\{([^{}:]*)(:[^{}]*)?\}|[{}]|%(?:L?\d{1,2}|n)")
TAG = re.compile(r"<[A-Za-z/!][^>]*>?")

SETUP_TEXT = re.compile(r'^LangString (\w+) \$\{LANG_ENGLISH\} "(.*)"$', re.MULTILINE)

RIGHT_TO_LEFT = {"ar", "fa", "he", "ur"}
DIRECTION_MARK = re.compile("[\u200e\u200f\u2066-\u2069]")


def unescaped(literal: str) -> str:
	def character(match: re.Match[str]) -> str:
		code = match[1] or match[2] or match[3]
		if code:
			return chr(int(code, 16))
		return chr(int(match[4], 8)) if match[4] else SIMPLE.get(match[5], match[5])

	return ESCAPE.sub(character, literal)


def marked(source: str) -> list[str]:
	"""The texts marked in C++ source, in their order."""
	found = []
	# What the last tokens make: 0 nothing, 1 a marker's name, 2 its bracket, and the literals after it.
	state, parts = 0, []
	for token in TOKEN.finditer(source):
		kind = token.lastgroup
		if kind is None:
			continue
		if token["word"]:
			state = 1 if token["word"] in MARKERS else 0
		elif state == 1 and token["sign"] == "(":
			state, parts = 2, []
		elif state == 2 and token["raw"]:
			parts.append(token["body"])
		elif state == 2 and token["text"]:
			parts.append(unescaped(token["quoted"]))
		else:
			if state == 2 and parts and token["sign"] in {",", ")"}:
				found.append("".join(parts))
			state = 0
	return found


def setup_texts() -> dict[str, str]:
	"""The texts of the Windows setup, by their names in it."""
	script = (ROOT / "data" / "windows" / "installer.nsi").read_text(encoding="utf-8")
	found = {name: text.replace("$\\n", "\n") for name, text in SETUP_TEXT.findall(script)}
	if unfit := [name for name, text in found.items() if "$" in text]:
		raise SystemExit(f'installer.nsi: a text with another "$" than $\\n: {unfit}')
	return found


def texts() -> list[str]:
	"""Every text of the interface, in source order."""
	found = []
	for folder in ("include", "src", "apps"):
		for file in sorted((ROOT / folder).rglob("*")):
			if file.suffix in {".h", ".cpp", ".mm"}:
				found += marked(file.read_text(encoding="utf-8"))
	found += setup_texts().values()
	for file in sorted((ROOT / "data" / "languages").glob("*.json")):
		language = json.loads(file.read_text(encoding="utf-8"))
		found.append(language["name"])
		found += [
			item[key] for item in language.get("dictionaries", []) for key in ("category", "description") if key in item
		]
	# One of placeholders alone, such as "{}: {}", has nothing to translate.
	return [text for text in dict.fromkeys(found) if re.search(r"[^\W\d_]", TAG.sub("", FIELD.sub("", text)))]


def fields(text: str) -> set[str]:
	"""The placeholders of a text; {} {} are {0} {1}, so a translation can change their order."""
	found = set()
	automatic = 0
	for match in FIELD.finditer(text):
		if match[0] in {"{{", "}}"}:
			continue
		if match[1] == "":
			found.add(f"{{{automatic}{match[2] or ''}}}")
			automatic += 1
		else:
			found.add(match[0])
	return found


def fault(english: str, translation: object) -> str:
	"""What is wrong with a translation, "" when nothing is."""
	if not isinstance(translation, str) or not translation.strip():
		return "is empty"
	if fields(english) != fields(translation):
		return f"has the placeholders {sorted(fields(translation))}, not {sorted(fields(english))}"
	if re.search(r"\{(:[^{}]*)?\}", translation) and re.search(r"\{\d", translation):
		return "mixes {} and {0}"
	if Counter(TAG.findall(english)) != Counter(TAG.findall(translation)):
		return "has other tags"
	if english.count("\n") != translation.count("\n"):
		return "has other line breaks"
	if (english[0].isspace(), english[-1].isspace()) != (translation[0].isspace(), translation[-1].isspace()):
		return "starts or ends with another space"
	for ending in (("…", "..."), (":", "\uff1a")):
		if english.endswith(ending) != translation.endswith(ending):
			return f"must end with {ending[0]} as in English" if english.endswith(ending) else f"ends with {ending[0]}"
	return ""


def directed(text: str) -> str:
	"""A right-to-left text with the marks that keep its order around the paths, names and Latin words in it."""
	text = DIRECTION_MARK.sub("", text)
	if FIELD.fullmatch(text):
		return text
	parts, end = [], 0
	for tag in [*TAG.finditer(text), None]:
		plain = text[end : tag.start() if tag else None]
		parts.append(
			FIELD.sub(lambda field: field[0] if field[0] in ("{{", "}}") else f"\u2068{field[0]}\u2069", plain)
		)
		if tag:
			parts.append(tag[0])
			end = tag.end()
	sides = [unicodedata.bidirectional(c) for c in FIELD.sub("", TAG.sub("", text))]
	strong = [side for side in sides if side in ("L", "R", "AL")]
	starts_left = len(set(strong)) > 1 and strong[0] == "L"
	return ("\u200f" if starts_left else "") + "".join(parts)


def check(file: Path, wanted: list[str]) -> list[str]:
	"""Rewrites a file with its texts in source order, and says what was wrong with it."""
	before = file.read_text(encoding="utf-8")
	document = json.loads(before)
	have = document["texts"]
	faults = [f"no {key}" for key in ("name", "english") if not document.get(key)]
	faults += [f"removed, no longer in the source: {text!r}" for text in have if text not in wanted]
	faults += [f"{text!r} {wrong}" for text in wanted if text in have and (wrong := fault(text, have[text]))]
	document["texts"] = {text: have[text] for text in wanted if text in have}
	if file.stem in RIGHT_TO_LEFT:
		document["texts"] = {text: directed(translation) for text, translation in document["texts"].items()}
	after = json.dumps(document, ensure_ascii=False, indent=2) + "\n"
	after = DIRECTION_MARK.sub(lambda mark: f"\\u{ord(mark[0]):04x}", after)
	if after != before:
		file.write_text(after, encoding="utf-8", newline="\n")
	return faults


def main() -> int:
	parser = argparse.ArgumentParser(
		description=__doc__.split("\n", 1)[0], epilog="Without options: checks and rewrites every file."
	)
	parser.add_argument("--missing", metavar="CODE", help="print the texts that CODE.json lacks, as a JSON list")
	arguments = parser.parse_args()
	wanted = texts()
	if arguments.missing:
		file = FILES / f"{arguments.missing}.json"
		have = json.loads(file.read_text(encoding="utf-8"))["texts"] if file.exists() else {}
		print(json.dumps([text for text in wanted if text not in have], ensure_ascii=False, indent=1))
		return 0
	failed = False
	for file in sorted(FILES.glob("*.json")):
		faults = check(file, wanted)
		have = len(json.loads(file.read_text(encoding="utf-8"))["texts"])
		print(f"{file.stem}: {have} of {len(wanted)} texts" + "".join(f"\n  {line}" for line in faults))
		failed = failed or bool(faults)
	return 1 if failed else 0


if __name__ == "__main__":
	sys.exit(main())
