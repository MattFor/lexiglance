"""Draws the translation benchmark's pictures: its lines as a game shows them, so the text the sentence key hands to
the model can be compared with the line itself. Chat lines stand five to a picture behind a player's name, as
Counter-Strike 2 draws its chat; spoken lines are wrapped in a visual novel's text box under the speaker's name, or run as one long
subtitle wider than the area read at first; interface lines sit in a dialog with its title and buttons. Needs Pillow,
NumPy and fontconfig (fc-match).
	python3 tools/translate-bench/gen.py <lines directory> <pictures directory>
Writes the pictures and truth.tsv (picture, where to point, the line as language:number, the layout)."""

import os
import subprocess
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

LINES, OUT = sys.argv[1], sys.argv[2]
W, H = 1280, 720

FONT = {"ja": "Noto Sans CJK JP:bold", "ko": "Noto Sans CJK KR:bold"}
# A game's narrow letters, where the language has them.
NARROW = {**FONT, "*": "Noto Sans:bold:width=75"}
NICKS = {
	"ru": ["h3adshot", "Вася_Пупкин", "xX_DarkLord_Xx", "Серёга", "n0Sc0pe", "Mr.Кот"],
	"uk": ["h3adshot", "Тарас_Бульба", "xX_DarkLord_Xx", "Оксана", "n0Sc0pe", "Mr.Кіт"],
	"ja": ["たろう", "Sakura", "ねこ丸", "xXShadowXx"],
	"ko": ["민수", "Striker", "xXShadowXx"],
	"el": ["Νίκος", "aimb0y", "xXShadowXx"],
	"de": ["h3adshot", "Jürgen", "xXShadowXx", "Brot_mit_Käse"],
	"pl": ["n0Sc0pe", "Paweł", "xXShadowXx", "Wielki_Żubr"],
}
# What stands before the name: to everyone, or to the team with the place on the map. A dot in the player's colour
# follows the channel; the name has the team's colour.
CHANNELS = ["[ALL]", "[T]", "[CT]"]
PLACES = ["Mid", "Side Hall", "T Start", "Long A", "B Site"]
DOTS = [(240, 140, 50), (200, 90, 220), (120, 190, 255), (240, 220, 60), (90, 200, 120)]
TEAMS = [(234, 220, 140), (150, 185, 255)]
SPEAKER = {"ru": "Алиса", "uk": "Оксана", "ja": "先輩", "ko": "민수", "el": "Ελένη", "de": "Käthe", "pl": "Zośka"}
DIALOG = {
	"ru": ("Система", "Да", "Нет"),
	"uk": ("Система", "Так", "Ні"),
	"ja": ("システム", "はい", "いいえ"),
	"ko": ("시스템", "예", "아니요"),
	"el": ("Σύστημα", "Ναι", "Όχι"),
	"de": ("System", "Ja", "Nein"),
	"pl": ("System", "Tak", "Nie"),
}


def font(lang, size, fonts=FONT):
	found = subprocess.run(
		["fc-match", "-f", "%{file}|%{index}", fonts.get(lang, fonts.get("*", "Noto Sans:bold"))],
		capture_output=True,
		text=True,
		check=True,
	).stdout
	path, _, index = found.rpartition("|")
	return ImageFont.truetype(path, size, index=int(index))


def scene(seed, dark):
	"""A scene of blurred colours, as behind a game's text."""
	rng = np.random.default_rng(seed)
	coarse = Image.fromarray(rng.integers(30, 226, (H // 60 + 2, W // 60 + 2, 3), dtype=np.uint8)).resize(
		(W, H), Image.BICUBIC
	)
	fine = Image.fromarray(rng.integers(0, 256, (H // 10 + 2, W // 10 + 2, 3), dtype=np.uint8)).resize(
		(W, H), Image.BICUBIC
	)
	return Image.blend(Image.blend(coarse, fine, 0.25), Image.new("RGB", (W, H), (12, 14, 20)), dark)


def write(draw, at, text, face, fill):
	"""Text with the dark edge games give it; returns where it ends."""
	x, y = at
	draw.text((x + 1, y + 1), text, font=face, fill=(0, 0, 0))
	draw.text((x, y), text, font=face, fill=fill)
	return x + draw.textlength(text, font=face)


def wrap(draw, text, face, width, spaced):
	"""The text in lines no wider than `width`, broken at spaces, or anywhere in a language written without them but
	before a closing mark, which stays at the end of its line as in Japanese typesetting."""
	lines, line = [], ""
	for piece in text.split(" ") if spaced else text:
		joined = (line + " " + piece) if spaced and line else line + piece
		if line and draw.textlength(joined, font=face) > width and piece not in "。、！？」』）…":
			lines.append(line)
			line = piece
		else:
			line = joined
	return [*lines, line]


def chat(lang, group, seed):
	canvas = scene(seed, 0.35)
	# An open chat stands on a dark panel, a closed one on the scene.
	if seed % 2:
		canvas.paste(
			Image.blend(canvas.crop((20, 388, 660, 560)), Image.new("RGB", (640, 172), (0, 0, 0)), 0.6), (20, 388)
		)
	draw = ImageDraw.Draw(canvas)
	face, small = font(lang, 24, NARROW), font(lang, 17, NARROW)
	write(draw, (600, 24), "0:45", font(lang, 26), (255, 255, 255))
	write(draw, (40, 660), "100", font(lang, 34), (255, 255, 255))
	write(draw, (1120, 660), "30 / 90", font(lang, 34), (255, 255, 255))
	points = []
	for row, (number, text) in enumerate(group):
		nick = NICKS[lang][(number + row) % len(NICKS[lang])]
		channel = CHANNELS[number % len(CHANNELS)]
		y = 396 + row * 31
		x = write(draw, (36, y), channel, face, (235, 230, 215)) + 8
		draw.ellipse((x, y + 9, x + 15, y + 24), fill=DOTS[(number + seed) % len(DOTS)])
		x = write(draw, (x + 22, y), nick, face, TEAMS[channel == "[CT]" or (channel == "[ALL]" and number % 2)])
		if channel != "[ALL]":
			x = write(draw, (x + 3, y + 5), "@", small, (150, 200, 140))
			x = write(draw, (x + 3, y), PLACES[(number + row) % len(PLACES)], face, (110, 220, 90))
		x = write(draw, (x, y), ": ", face, (235, 235, 235))
		end = write(draw, (x, y), text, face, (240, 240, 240))
		points.append((number, int(x + (end - x) * 0.4), y + 16))
	return canvas, points


def box(lang, number, text, seed):
	canvas = scene(seed, 0.2)
	canvas.paste(
		Image.blend(canvas.crop((40, 500, 1240, 700)), Image.new("RGB", (1200, 200), (10, 10, 20)), 0.75), (40, 500)
	)
	draw = ImageDraw.Draw(canvas)
	face = font(lang, 30)
	write(draw, (80, 512), SPEAKER[lang], font(lang, 24), (255, 200, 120))
	write(draw, (1000, 668), "Auto   Skip   Log", font(lang, 18), (200, 200, 200))
	lines = wrap(draw, text, face, 520, lang != "ja")
	for row, line in enumerate(lines):
		write(draw, (80, 552 + row * 40), line, face, (255, 255, 255))
	# The last line with a few letters: the sentence began on the ones above it.
	last = len(lines) - 1 if len(lines[-1]) > 2 or len(lines) == 1 else len(lines) - 2
	return canvas, [(number, int(80 + draw.textlength(lines[last], font=face) * 0.5), 552 + last * 40 + 20)]


def subtitle(lang, number, text, seed):
	canvas = scene(seed, 0.1)
	draw = ImageDraw.Draw(canvas)
	face = font(lang, 34)
	width = draw.textlength(text, font=face)
	while width > W - 40:
		face = font(lang, face.size - 2)
		width = draw.textlength(text, font=face)
	x = int((W - width) / 2)
	write(draw, (x, 620), text, face, (255, 255, 255))
	# Near its end: a long line begins outside the area read at first.
	return canvas, [(number, int(x + width * 0.85), 620 + face.size // 2 + 4)]


def dialog(lang, number, text, seed):
	canvas = scene(seed, 0.3)
	canvas.paste(Image.new("RGB", (760, 300), (28, 30, 38)), (260, 200))
	draw = ImageDraw.Draw(canvas)
	title, yes, no = DIALOG[lang]
	face = font(lang, 26)
	write(draw, (300, 220), title, font(lang, 22), (160, 190, 255))
	lines = wrap(draw, text, face, 660, lang != "ja")
	for row, line in enumerate(lines):
		write(draw, (300, 280 + row * 36), line, face, (255, 255, 255))
	write(draw, (420, 440), yes, face, (255, 255, 255))
	write(draw, (760, 440), no, face, (255, 255, 255))
	return canvas, [(number, int(300 + draw.textlength(lines[0], font=face) * 0.4), 280 + 18)]


def main():
	os.makedirs(OUT, exist_ok=True)
	truth = []
	for name in sorted(os.listdir(LINES)):
		lang = name.split(".")[0]
		with open(os.path.join(LINES, name), encoding="utf-8") as file:
			rows = [line.rstrip("\n").split("\t") for line in file if line.strip()]
		pictures = []
		chats = [(number, row[1]) for number, row in enumerate(rows) if row[0] == "chat"]
		for at in range(0, len(chats), 5):
			pictures.append(("chat", *chat(lang, chats[at : at + 5], len(pictures))))
		for number, row in enumerate(rows):
			if row[0] == "talk":
				layout = "box" if number % 2 else "subtitle"
				pictures.append((layout, *(box if number % 2 else subtitle)(lang, number, row[1], len(pictures))))
			elif row[0] == "game":
				pictures.append(("dialog", *dialog(lang, number, row[1], len(pictures))))
		for index, (layout, canvas, points) in enumerate(pictures):
			file = f"{lang}-{index:02d}.png"
			canvas.save(os.path.join(OUT, file))
			truth += [f"{file}\t{x}\t{y}\t{lang}:{number}\t{layout}" for number, x, y in points]
	with open(os.path.join(OUT, "truth.tsv"), "w", encoding="utf-8") as file:
		file.write("\n".join(truth) + "\n")


main()
