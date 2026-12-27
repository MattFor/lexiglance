#!/usr/bin/env python3
"""Fill the pages of https://lexiglance.mattfor.com into site/, from layout.html, pages/ and words/."""

import datetime
import html
import json
import pathlib
import re

HERE = pathlib.Path(__file__).resolve().parent
REPO = HERE.parent.parent
SITE = REPO / "site"
HOME = "https://lexiglance.mattfor.com"

# code: name, source, translation, model that made it (unedited), the word that is shown first
TEXTS = {
	"ja": (
		"日本語",
		"Natsume Sōseki, I Am a Cat, 1905",
		"I am a cat. I have no name yet. I have no idea where I was born.",
		"Rikai 0.8B",
		6,
	),
	"ko": (
		"한국어",
		"Yun Dong-ju, Prologue, 1941",
		"Until the day of my death, may there be no trace of shame toward the sky; even in the breeze on the leaves, I suffered greatly.",
		"Hy-MT3 1.8B",
		3,
	),
	"ru": (
		"Русский",
		"Leo Tolstoy, Anna Karenina, 1878",
		"All happy families are alike, while every unhappy family is unhappy in its own way.",
		"Hy-MT3 1.8B",
		1,
	),
	"uk": (
		"Українська",
		"Taras Shevchenko, The Cherry Orchard by the House, 1847",
		"A cherry orchard near the house; locusts buzz over the cherries.",
		"Hy-MT3 1.8B",
		4,
	),
	"el": (
		"Ελληνικά",
		"C. P. Cavafy, Ithaca, 1911",
		"When you set off on the journey to Ithaca, wish that the road be long.",
		"Hy-MT3 1.8B",
		0,
	),
	"de": (
		"Deutsch",
		"Franz Kafka, The Metamorphosis, 1915",
		"When Gregor Samsa woke one morning from restless dreams, he found himself transformed into an enormous vermin in his bed.",
		"Hy-MT3 1.8B",
		4,
	),
	"pl": (
		"Polski",
		"Adam Mickiewicz, Pan Tadeusz, 1834",
		"Litwa, my homeland, you are like health; how much you must be valued, he will only know who has lost you.",
		"OPUS-MT",
		0,
	),
}

LEARNERS = "learners of Japanese, Korean, Russian, Ukrainian, Greek, German and Polish"
# file, path, title, description, title and description for a shared link
PAGES = [
	(
		"index",
		"/",
		"Lexiglance: system-wide popup dictionary for films, games and web pages",
		f"Free system-wide popup dictionary for {LEARNERS}. Shows what the word under the pointer means in any program on Windows, Linux and macOS.",
		"Lexiglance",
		f"System-wide popup dictionary for Linux, Windows and macOS. For {LEARNERS}.",
	),
	(
		"anti-cheat",
		"/anti-cheat/",
		"Lexiglance and anti-cheat systems",
		"How Lexiglance reads games on Windows, Linux and macOS without touching their memory, files or input, and how to keep it out of a game.",
		None,
		None,
	),
	(
		"privacy",
		"/privacy/",
		"Privacy of Lexiglance",
		"Every case in which Lexiglance goes online, what it sends, how to turn it off, and what stays on the computer.",
		None,
		None,
	),
	(
		"safety",
		"/safety/",
		"Safe download of Lexiglance",
		"Why Windows and macOS show a warning, how to open Lexiglance, and how to check a downloaded file.",
		None,
		None,
	),
]

APP = {
	"@context": "https://schema.org",
	"@type": "SoftwareApplication",
	"name": "Lexiglance",
	"url": HOME + "/",
	"description": "System-wide popup dictionary for Linux, Windows and macOS.",
	"applicationCategory": "EducationalApplication",
	"operatingSystem": "Windows, Linux, macOS",
	"offers": {"@type": "Offer", "price": "0", "priceCurrency": "USD"},
	"license": "https://opensource.org/license/mit",
	"downloadUrl": "https://github.com/MattFor/lexiglance/releases/latest",
	"image": HOME + "/img/share.png",
}


def spoken(word):
	"""What a screen reader says for a popup: the headword, its reading, the meaning and the form."""
	meaning = re.sub(r"\s+", " ", " ".join(line for line in word["g"] if "Kaikki" not in line)).replace("•", "").strip()
	reading = "" if word["r"] == word["e"] else f" ({word['r']})"
	form = f". Form: {word['f'].replace('«', '')[:80].strip()}" if word["f"] else ""
	return re.sub(" +", " ", word["e"] + reading + ": " + meaning[:140] + form)


def sample(code, hidden):
	_, source, english, model, first = TEXTS[code]
	out = ""
	for part in json.loads((HERE / "words" / f"{code}.json").read_text()):
		if "br" in part:
			out = out.rstrip(" ") + ("<br>" if code == "ja" else " <br>")
		elif part.get("p"):
			start = " data-first" if part["p"] == f"{code}-{first}" else ""
			out += f'<button type="button" data-n="{part["n"]}" data-p="{part["p"]}" data-alt="{html.escape(spoken(part))}"{start}>{html.escape(part["t"])}</button>'
		else:
			for piece in re.findall(r"[\w-]+|\s+|[^\w\s]+", part["t"]):
				out += piece if piece.isspace() else f"<span>{html.escape(piece)}</span>"
	return (
		f'      <figure class="sample" id="{code}"{" hidden" if hidden else ""} data-en="{html.escape(english)}" data-model="{model}">\n'
		f'        <blockquote lang="{code}">{out}</blockquote>\n        <figcaption>{html.escape(source)}</figcaption>\n      </figure>'
	)


def clip(number, name, themes, x, label):
	file = name + ("-dark" if themes else "")
	return (
		f'      <video class="{"" if number else "on"}" data-clip="{name}"{" data-themes" if themes else ""} style="object-position: {x} 50%" '
		f'poster="/media/{file}.webp" preload="none" muted playsinline aria-label="{html.escape(label)}"></video>'
	)


def icon(name):
	return (
		'<svg viewBox="0 0 24 24" aria-hidden="true">'
		+ "".join(re.findall(r"<path[^>]*/>", (HERE / "icons" / f"{name}.svg").read_text()))
		+ "</svg>"
	)


def logo():
	text = re.sub(r"\s*<title>.*?</title>\s*|\n\s*", "", (SITE / "img/lexiglance.svg").read_text())
	text = text.replace("#F5F1E8", "currentColor").replace("<svg ", '<svg aria-hidden="true" ')
	return re.sub(r'(<path fill="#F5A524" d="M118,124[^>]*/><path fill=)"currentColor"', r'\1"#F5F1E8"', text)


def eye():
	lids = re.findall(r'<path fill="#F5F1E8" d="(M[^"]+)"', (REPO / "docs/brand/svg/symbol-reversed.svg").read_text())[
		:2
	]
	return (
		'<svg viewBox="17 55 222 146" fill="currentColor">' + "".join(f'<path d="{lid}"/>' for lid in lids) + "</svg>"
	)


def labelled(table):
	"""Give each cell the name of its column, which a phone shows in front of it."""
	names = re.findall(r"<th>(.*?)</th>", table[1])[1:]

	def row(match):
		name = iter(names)
		return re.sub("<td>", lambda _: f'<td data-of="{next(name)}">', match[0])

	return table[1] + re.sub(r"<tr>.*?</tr>", row, table[2], flags=re.DOTALL)


def main():
	parts = {
		"langs": "\n".join(
			f'    <button type="button" lang="{c}" data-for="{c}" aria-pressed="{"false" if i else "true"}">{t[0]}</button>'
			for i, (c, t) in enumerate(TEXTS.items())
		),
		"samples": "\n".join(sample(code, i > 0) for i, code in enumerate(TEXTS)),
		"clips": "\n".join(clip(i, *c) for i, c in enumerate(json.loads((HERE / "clips.json").read_text()))),
		"logo": logo(),
		"eye": eye(),
		"cup": icon("kofi"),
		"windows": icon("windows"),
		"linux": icon("linux"),
		"apple": icon("apple"),
		"credits": (HERE / "credits.html").read_text().strip(),
	}
	for name, path, title, description, shared, shared_text in PAGES:
		body = (HERE / "pages" / f"{name}.html").read_text().rstrip()
		if name != "index":
			body = re.sub(r"(<thead>.*?</thead>)(.*?</table>)", labelled, body, flags=re.DOTALL)
		head = '<script type="application/ld+json">' + json.dumps(APP) + "</script>\n" if name == "index" else ""
		text = (HERE / "layout.html").read_text().replace("{{main}}", body)
		for key, value in {
			**parts,
			"title": title,
			"description": description,
			"path": path,
			"og": shared or title,
			"ogd": shared_text or description,
			"head": head,
		}.items():
			text = text.replace("{{" + key + "}}", value)
		if path != "/":
			text = text.replace(f'    <a href="{path}">', f'    <a href="{path}" aria-current="page">', 1)
		assert "{{" not in text, re.findall(r"\{\{.*?\}\}", text)
		out = SITE / path.strip("/") / "index.html"
		out.parent.mkdir(exist_ok=True)
		out.write_text(text)
	today = datetime.date.today().isoformat()
	urls = "".join(f"  <url><loc>{HOME}{page[1]}</loc><lastmod>{today}</lastmod></url>\n" for page in PAGES)
	(SITE / "sitemap.xml").write_text(
		f'<?xml version="1.0" encoding="UTF-8"?>\n<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">\n{urls}</urlset>\n'
	)


if __name__ == "__main__":
	main()
