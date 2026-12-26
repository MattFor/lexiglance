"""Draws the OCR benchmark's pictures: lines of Japanese, Russian, Korean and Greek in many fonts, at sizes from 10 to
96 px and in the styles games and videos use (outlined, shadowed, low contrast, over a busy scene), with what each
line says. Needs Pillow, NumPy and fontconfig (fc-query, fc-match).
	python3 tools/ocr-bench/gen.py <fonts directory> <pictures directory>
Writes the pictures, truth.tsv (picture, the line's box, language, font, style, size, text), quick.tsv (a fifth of
it, for trying a change) and screens.tsv: what people point at, drawn as it looks there. Chat windows as Discord's
(names, times, muted text, a mention's background, both themes, at 100, 125 and 150 % with the anti-aliasing of an LCD),
subtitles, a visual novel's text box, pixel fonts, pale text on a web page, readings over kanji and vertical speech
balloons, with short words, trailing marks, small kana, dakuten, long vowels, and names in Latin letters."""

import os
import subprocess
import sys
import zlib

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

FONTS, OUT = sys.argv[1], sys.argv[2]
# As large as the area the daemon reads around the pointer at 100% scaling.
W, H = 1056, 480
MAX_LINE = 760

SENTENCES = {
	"ja": [
		"今日はいい天気ですね。",
		"図書館で本を借りました。",
		"彼女は毎朝コーヒーを飲む。",
		"冒険者よ、武器を選べ！",
		"セーブデータを読み込みますか？",
		"夕焼けがとても綺麗だった。",
		"新しい仲間が加わりました。",
		"この道をまっすぐ進んでください。",
		"魔王を倒すために旅に出る。",
		"食べ物を残してはいけません。",
		"電車が遅れているようです。",
		"約束の時間に間に合わない。",
	],
	"ru": [
		"Сегодня очень хорошая погода.",
		"Он взял книгу в библиотеке.",
		"Выберите оружие и начните игру.",
		"Сохранить изменения перед выходом?",
		"Новый спутник присоединился к отряду.",
		"Мы должны идти дальше на север.",
		"Эта дорога ведёт к старому замку.",
		"Спасибо за вашу помощь, друзья.",
	],
	"ko": [
		"오늘은 날씨가 정말 좋네요.",
		"도서관에서 책을 빌렸습니다.",
		"새로운 동료가 합류했습니다.",
		"무기를 선택하고 모험을 떠나세요.",
		"저장된 게임을 불러오시겠습니까?",
		"이 길을 따라 곧장 가세요.",
	],
	"el": [
		"Σήμερα έχει πολύ καλό καιρό.",
		"Πήρε ένα βιβλίο από τη βιβλιοθήκη.",
		"Διάλεξε όπλο και ξεκίνα το παιχνίδι.",
		"Ο δρόμος οδηγεί στο παλιό κάστρο.",
	],
}

# What people write to each other, Ukrainian among it.
CHAT = {
	"ja": [
		"そうや、、、",
		"そうやな？",
		"え、まじで？",
		"うん、、、",
		"それな。",
		"草ｗｗｗ",
		"やばっ！",
		"おつかれさまー！",
		"今日ゲームやる人いる？",
		"ちょっと待ってて、すぐ行くわ",
		"ラーメン食べたい、、、",
		"めっちゃ笑ったｗｗｗ",
		"Switchのコントローラー壊れた",
		"明日のテスト、全然勉強してない…",
		"やっぱりあのキャラ強すぎるでしょ",
		"KenさんってJLPT N2受けたことある？",
		"きっとだいじょうぶ、がんばってね",
		"じゃあ、また後でねー",
		"ぴったり合ってるじゃん！",
		"パパがバスでパンを買った",
		"ビールとピールは違うよ",
		"ベッドでペットと寝てる",
		"キャッチャーがチャンスをつかんだ",
		"しゅっちょうでとうきょうへ行った",
		"ティーカップとヴァイオリン",
		"スーパーでコーヒーとケーキを買う",
		"世界が嫌いだ、、、",
		"Steamのセールまだやってる？",
	],
	"ru": [
		"да ну?",
		"ладно))",
		"это ты писал?",
		"привет, кто сегодня играет?",
		"ну такое себе...",
		"ё-моё, опять лаги",
		"я щас приду, подождите",
		"Steam опять не работает",
		"съешь ещё этих мягких булок",
		"почему ты так поздно пришёл?",
	],
	"uk": [
		"та ні",
		"дуже дякую!",
		"привіт, хто сьогодні грає?",
		"зачекай, я зараз прийду",
		"Discord знову лагає...",
		"їжачок з'їв ґудзик",
		"чому ти ще не спиш?",
		"це найкраща гра року",
	],
	"ko": [
		"왜?",
		"ㅋㅋㅋㅋ 진짜 웃기다",
		"오늘 같이 게임할 사람?",
		"잠깐만 기다려, 금방 갈게",
		"괜찮아요, 고마워요!",
		"Steam 또 안 되네...",
		"왜 이렇게 늦었어?",
		"꽃이 활짝 폈어요",
		"닭갈비 먹고 싶다",
		"얘들아 빨리 와",
	],
	"el": [
		"ναι!",
		"γεια, ποιος παίζει σήμερα;",
		"περίμενε λίγο, έρχομαι",
		"το Discord δεν δουλεύει...",
		"ευχαριστώ πολύ!",
		"γιατί άργησες τόσο;",
	],
}
# What games, videos and novels say: at most a line of the text box.
SPOKEN = {
	"ja": [
		"俺たちは、まだ終わってない。",
		"あの日の約束、覚えてるか？",
		"……そうや、忘れとった。",
		"ごめんなさい、、、もう行かなきゃ。",
		"「おはよう、お兄ちゃん！」",
		"ちょっ、ちょっと待ってよ！",
		"ポーションを３個手に入れた！",
		"レベルが25に上がった！",
		"彼は静かに扉を閉めた。",
		"ぐっ……まだだ、まだやれる！",
	],
	"ru": [
		"Мы ещё не закончили.",
		"Ты помнишь наше обещание?",
		"— Подожди, не уходи!",
		"Получено: 3 зелья здоровья",
		"Прости... мне пора идти.",
	],
	"uk": [
		"Ми ще не закінчили.",
		"Ти пам'ятаєш нашу обіцянку?",
		"— Зачекай, не йди!",
		"Отримано: 3 зілля здоров'я",
		"Вибач... мені вже час.",
	],
	"ko": [
		"우리는 아직 끝나지 않았어.",
		"그날의 약속, 기억해?",
		"잠깐만, 가지 마!",
		"물약 3개를 얻었다!",
		"미안해... 이제 가야 해.",
	],
	"el": [
		"Δεν τελειώσαμε ακόμα.",
		"Θυμάσαι την υπόσχεσή μας;",
		"Περίμενε, μη φεύγεις!",
		"Συγγνώμη... πρέπει να φύγω.",
	],
}
# Lines with a reading over their kanji: the text, and the reading of each piece that has one.
RUBY = [
	[("彼女", "かのじょ"), ("は", ""), ("毎朝", "まいあさ"), ("コーヒーを", ""), ("飲", "の"), ("む。", "")],
	[
		("魔王", "まおう"),
		("を", ""),
		("倒", "たお"),
		("す", ""),
		("旅", "たび"),
		("に", ""),
		("出", "で"),
		("る。", ""),
	],
	[
		("約束", "やくそく"),
		("の", ""),
		("時間", "じかん"),
		("に", ""),
		("間", "ま"),
		("に", ""),
		("合", "あ"),
		("わない。", ""),
	],
	[("図書館", "としょかん"), ("で", ""), ("本", "ほん"), ("を", ""), ("借", "か"), ("りました。", "")],
]
# The fonts a program falls back on for each language: the name in the results, and what fontconfig knows it as or the
# downloaded file (the first two are close to Windows' own).
SCREEN_FONTS = {
	"ja": [
		("NotoSansJP", "Noto Sans CJK JP:style=Regular"),
		("BIZUDPGothic", "BIZUDPGothic-Regular.ttf"),
		("MPLUS1p", "MPLUS1p-Regular.ttf"),
	],
	"ru": [
		("NotoSans", "Noto Sans:style=Regular"),
		("Arial", "Arial:style=Regular"),
		("Tahoma", "Tahoma:style=Regular"),
	],
	"uk": [
		("NotoSans", "Noto Sans:style=Regular"),
		("Arial", "Arial:style=Regular"),
		("Tahoma", "Tahoma:style=Regular"),
	],
	"ko": [("NotoSansKR", "Noto Sans CJK KR:style=Regular"), ("NanumGothic", "NanumGothic-Regular.ttf")],
	"el": [
		("NotoSans", "Noto Sans:style=Regular"),
		("Arial", "Arial:style=Regular"),
		("DejaVuSans", "DejaVu Sans:style=Book"),
	],
}
# A name in the language's own letters, beside the Latin ones.
CHAT_NAMES = {"ja": "ゆうき", "ru": "Оксана", "uk": "Оксана", "ko": "지민", "el": "Νίκος"}
# A chat window's colours: the background, a message's, a name's, the time beside it.
CHAT_THEMES = {
	"chat-dark": ((49, 51, 56), (219, 222, 225), (242, 63, 67), (148, 155, 164)),
	"chat-light": ((255, 255, 255), (49, 51, 56), (32, 102, 148), (92, 94, 102)),
	"chat-muted": ((49, 51, 56), (148, 155, 164), (148, 155, 164), (128, 132, 142)),
	"chat-mention": ((68, 64, 56), (219, 222, 225), (46, 204, 113), (148, 155, 164)),
}

# Ordinary fonts of the system, to tell a change that helps odd fonts from one that harms plain ones: the name in the
# results, what fontconfig knows the font as, its languages, and a pixel font's own size (0: not one). Those not
# installed are left out.
SYSTEM = [
	("NotoSansJP", "Noto Sans CJK JP:style=Regular", "ja", 0),
	("NotoSansJP-Bold", "Noto Sans CJK JP:style=Bold", "ja", 0),
	("NotoSansJP-Thin", "Noto Sans CJK JP:style=Thin", "ja", 0),
	("NotoSerifJP", "Noto Serif CJK JP:style=Regular", "ja", 0),
	("NotoSerifJP-Black", "Noto Serif CJK JP:style=Black", "ja", 0),
	("NotoSansKR", "Noto Sans CJK KR:style=Regular", "ko", 0),
	("NotoSerifKR", "Noto Serif CJK KR:style=Regular", "ko", 0),
	("DejaVuSans", "DejaVu Sans:style=Book", "ru el", 0),
	("LiberationSerif", "Liberation Serif:style=Regular", "ru el", 0),
	("ComicSans", "Comic Sans MS:style=Regular", "ru el", 0),
	("Impact", "Impact:style=Regular", "ru el", 0),
	("CourierNew", "Courier New:style=Regular", "ru el", 0),
	("Z003", "Z003", "ru", 0),
	("Monocraft", "Monocraft", "ru", 8),
]
# Pixel fonts among the downloaded ones, and the size they are drawn at before being enlarged without smoothing.
PIXEL = {"DotGothic16-Regular": 16, "PressStart2P-Regular": 8}

SIZES = [10, 12, 14, 16, 20, 24, 32, 48, 64, 96]
STYLES = ["dark", "outline", "shadow", "lowcontrast", "panel", "colour"]
STYLE_SIZES = [20, 36]
FILL = {
	"plain": (30, 30, 30),
	"dark": (230, 230, 230),
	"lowcontrast": (165, 165, 165),
	"colour": (255, 214, 80),
	"shadow": (255, 255, 255),
	"panel": (240, 240, 240),
	"outline": (255, 255, 255),
}


def system_font(pattern):
	"""The file and face fontconfig has for a font, or nothing when it would hand out another one instead."""
	found = subprocess.run(
		["fc-match", "-f", "%{family}|%{file}|%{index}", pattern], capture_output=True, text=True, check=False
	).stdout
	family, _, rest = found.partition("|")
	path, _, index = rest.rpartition("|")
	return (path, int(index)) if pattern.split(":")[0] in family.split(",") else None


def charset(path):
	out = subprocess.run(
		["fc-query", "--format", "%{charset}\n", path], capture_output=True, text=True, check=False
	).stdout
	ranges = []
	for part in out.split():
		a, _, b = part.partition("-")
		ranges.append((int(a, 16), int(b or a, 16)))
	return ranges


def covers(ranges, text):
	return all(any(a <= ord(c) <= b for a, b in ranges) for c in text if c != " ")


def busy(seed):
	"""A scene of blurred colours, as behind a game's text."""
	rng = np.random.default_rng(seed)
	coarse = Image.fromarray(rng.integers(30, 226, (H // 60 + 2, W // 60 + 2, 3), dtype=np.uint8)).resize(
		(W, H), Image.BICUBIC
	)
	fine = Image.fromarray(rng.integers(0, 256, (H // 10 + 2, W // 10 + 2, 3), dtype=np.uint8)).resize(
		(W, H), Image.BICUBIC
	)
	return Image.blend(coarse, fine, 0.25)


def background(style, seed):
	if style == "plain":
		return Image.new("RGB", (W, H), (245, 245, 245))
	if style == "dark":
		return Image.new("RGB", (W, H), (24, 26, 31))
	if style == "lowcontrast":
		return Image.new("RGB", (W, H), (120, 120, 120))
	if style == "colour":
		return Image.new("RGB", (W, H), (88, 28, 28))
	if style == "shadow":
		ramp = np.linspace(0.0, 1.0, H)[:, None, None]
		top, bottom = np.array([40, 70, 140]), np.array([90, 140, 200])
		return Image.fromarray(np.broadcast_to(top + (bottom - top) * ramp, (H, W, 3)).astype(np.uint8))
	scene = busy(seed)
	# A text box over the scene, as visual novels have.
	return Image.blend(scene, Image.new("RGB", (W, H), (10, 10, 20)), 0.65) if style == "panel" else scene


def mask_of(text, path, index, size, native):
	"""The text's coverage; a pixel font is drawn at its own size and enlarged without smoothing."""
	scale = size // native if native and size % native == 0 else 1
	font = ImageFont.truetype(path, size // scale, index=index)
	left, top, right, bottom = font.getbbox(text)
	image = Image.new("L", (right - left + 4, bottom - top + 4), 0)
	draw = ImageDraw.Draw(image)
	if native:
		draw.fontmode = "1"
	draw.text((2 - left, 2 - top), text, font=font, fill=255)
	return image.resize((image.width * scale, image.height * scale), Image.NEAREST) if scale > 1 else image


def fit(text, lang, path, index, size, native):
	"""The text, cut short at a word (a character in Japanese) until it fits the line; its end mark is kept."""
	mark, body = text[-1], text[:-1]
	while True:
		mask = mask_of(body + mark, path, index, size, native)
		if mask.width <= MAX_LINE or len(body) <= 2:
			return body + mark, mask
		body = body[:-1] if lang == "ja" or " " not in body else body.rsplit(" ", 1)[0]


def paint(canvas, mask, x, y, style, size):
	if style == "outline":
		reach = max(1, size // 12)
		canvas.paste((0, 0, 0), (x, y), mask.filter(ImageFilter.MaxFilter(2 * reach + 1)))
	if style == "shadow":
		offset = max(1, size // 14)
		canvas.paste((10, 10, 30), (x + offset, y + offset), mask)
	canvas.paste(FILL[style], (x, y), mask)


def fonts():
	"""Name: file, face, languages, own size and the characters it has (None: all that its languages need)."""
	found = {}
	for name, pattern, langs, native in SYSTEM:
		if at := system_font(pattern):
			found[name] = (*at, langs, native, None)
	for folder, _, names in sorted(os.walk(FONTS)):
		for name in sorted(names):
			path = os.path.join(folder, name)
			ranges = charset(path)
			langs = [lang for lang, lines in SENTENCES.items() if sum(covers(ranges, line) for line in lines) >= 3]
			# A Japanese or Korean font's Cyrillic and Greek are full-width extras nobody sets text in.
			langs = ["ja"] if "ja" in langs else ["ko"] if "ko" in langs else langs
			key = os.path.splitext(name)[0]
			if langs:
				found[key] = (path, 0, " ".join(langs), PIXEL.get(key, 0), ranges)
	return found


def lcd_text(canvas, text, path, index, size, x, baseline, colour):
	"""Text as ClearType and FreeType draw it for an LCD: each colour's coverage a third of a pixel apart, filtered.
	Returns the box of its ink."""
	font = ImageFont.truetype(path, size * 3, index=index)
	left, top, right, bottom = font.getbbox(text, anchor="ls")
	pad = 6
	x0, y0 = (left // 3) - pad, (top // 3) - pad
	width, height = (right // 3) - x0 + pad, (bottom // 3) - y0 + pad
	image = Image.new("L", (width * 3, height * 3), 0)
	ImageDraw.Draw(image).text((-x0 * 3, -y0 * 3), text, font=font, fill=255, anchor="ls")
	rows = np.asarray(image, dtype=np.float32).reshape(height, 3, width * 3).mean(axis=1) / 255.0
	spread = np.pad(rows, ((0, 0), (2, 2)))
	filtered = sum(w * spread[:, i : i + width * 3] for i, w in enumerate((0.03, 0.3, 0.34, 0.3, 0.03)))
	coverage = filtered.reshape(height, width, 3)
	x, y = x + x0, baseline + y0
	area = np.asarray(canvas.crop((x, y, x + width, y + height)), dtype=np.float32)
	mixed = area * (1.0 - coverage) + np.array(colour, dtype=np.float32) * coverage
	canvas.paste(Image.fromarray(np.clip(mixed + 0.5, 0, 255).astype(np.uint8)), (x, y))
	return ink(coverage.max(axis=2) > 0.2, x, y)


def ink(marked, x, y):
	down, across = np.flatnonzero(marked.any(axis=1)), np.flatnonzero(marked.any(axis=0))
	return x + int(across[0]), y + int(down[0]), int(across[-1] - across[0]) + 1, int(down[-1] - down[0]) + 1


def screen_fonts(lang):
	for key, at in SCREEN_FONTS[lang]:
		if at.endswith(".ttf"):
			path = os.path.join(FONTS, at)
			if os.path.exists(path):
				yield key, path, 0
		elif found := system_font(at):
			yield key, *found


def taken(lines, start, count):
	return [lines[(start + i) % len(lines)] for i in range(count)]


def chat(style, percent, lang, lines, path, index):
	"""A chat window's messages, each under its writer's name and the time."""
	ground, body, name, time = CHAT_THEMES[style]
	canvas = Image.new("RGB", (W, H), ground)
	draw = ImageDraw.Draw(canvas)
	latin = system_font("Noto Sans:style=Bold") or (path, index)
	own = CHAT_NAMES[lang]
	size, small, step = 16 * percent // 100, 12 * percent // 100, 66 * percent // 100
	at = []
	for row, text in enumerate(lines):
		y = 12 + row * step
		draw.ellipse((16, y, 16 + 40 * percent // 100, y + 40 * percent // 100), fill=name)
		x = 72 * percent // 100
		writer = ("Some Long Name", own, "Kotik", "yuki_03")[row % 4]
		face = (path, index) if writer == own else latin
		left, _, wide, _ = lcd_text(canvas, writer, *face, size, x, y + 16 * percent // 100, name)
		when = (f"23/12/2026, 0{row}:39", f"0{row}:39", f"Yesterday at {row + 1}:39 AM")[row % 3]
		lcd_text(canvas, when, *latin, small, left + wide + 8 * percent // 100, y + 16 * percent // 100, time)
		at.append((lcd_text(canvas, text, path, index, size, x, y + 40 * percent // 100, body), text))
	return canvas, at


def subtitle(style, seed, size, text, path, index):
	"""A line of dialogue low over the picture: outlined over a video, or in a visual novel's box."""
	scene = busy(seed)
	colour = (255, 236, 100) if style == "subtitle" and seed % 3 == 0 else (255, 255, 255)
	mask = mask_of(text, path, index, size, 0)
	x, y = (W - mask.width) // 2 if style == "subtitle" else 120, 360
	if style == "novel":
		box = Image.blend(scene, Image.new("RGB", (W, H), (20, 24, 48)), 0.75)
		scene.paste(box.crop((60, 280, W - 60, H - 20)), (60, 280))
		ImageDraw.Draw(scene).rectangle((60, 280, W - 60, H - 20), outline=(200, 200, 230), width=2)
		scene.paste((0, 0, 0), (x + 2, y + 2), mask)
	else:
		scene.paste((0, 0, 0), (x, y), mask.filter(ImageFilter.MaxFilter(5)))
	scene.paste(colour, (x, y), mask)
	box = mask.getbbox()
	return scene, [((x + box[0], y + box[1], box[2] - box[0], box[3] - box[1]), text)]


def web(lines, size, path, index):
	"""Pale grey text on white, as captions and hints of web pages are."""
	canvas = Image.new("RGB", (W, H), (255, 255, 255))
	return canvas, [
		(lcd_text(canvas, text, path, index, size, 60, 70 + row * 100, (150, 150, 150)), text)
		for row, text in enumerate(lines)
	]


def pixels(lines, scale, path, native):
	"""A pixel font in a game's dark text box, at its own size or enlarged without smoothing."""
	canvas = Image.new("RGB", (W, H), (16, 16, 48))
	at = []
	for row, text in enumerate(lines):
		mask = mask_of(text, path, 0, native * scale, native)
		x, y = 60, 40 + row * 110
		canvas.paste((248, 248, 248), (x, y), mask)
		box = mask.getbbox()
		at.append(((x + box[0], y + box[1], box[2] - box[0], box[3] - box[1]), text))
	return canvas, at


def ruby(size, path, index):
	"""Lines with the readings over their kanji: the readings are not part of what the line says."""
	canvas = Image.new("RGB", (W, H), (250, 250, 248))
	draw = ImageDraw.Draw(canvas)
	font, small = ImageFont.truetype(path, size, index=index), ImageFont.truetype(path, size // 2, index=index)
	at = []
	for row, pieces in enumerate(RUBY):
		left = x = 60
		baseline = 80 + row * 110
		for text, reading in pieces:
			width = int(font.getlength(text))
			draw.text((x, baseline), text, font=font, fill=(30, 30, 30), anchor="ls")
			if reading:
				draw.text((x + width // 2, baseline - size), reading, font=small, fill=(30, 30, 30), anchor="ms")
			x += width
		at.append(((left, baseline - size + size // 8, x - left, size), "".join(text for text, _ in pieces)))
	return canvas, at


def balloons(lines, size, path, index):
	"""Vertical lines, each in a speech balloon of its own over a page's grey."""
	canvas = Image.new("RGB", (W, H), (190, 190, 190))
	draw = ImageDraw.Draw(canvas)
	font = ImageFont.truetype(path, size, index=index)
	at = []
	for column, line in enumerate(lines):
		text = line
		x = 130 + column * 260
		while font.getlength(text, direction="ttb") > H - 90:
			text = text[:-2] + text[-1]
		long = int(font.getlength(text, direction="ttb"))
		y = (H - long) // 2
		draw.ellipse(
			(x - 2 * size - 20, y - 60, x + 2 * size + 20, y + long + 60),
			fill=(255, 255, 255),
			outline=(0, 0, 0),
			width=2,
		)
		draw.text((x, y), text, font=font, fill=(0, 0, 0), direction="ttb", anchor="mt", language="ja")
		at.append(((x - size // 2, y, size, long), text))
	return canvas, at


def screens():
	"""Every picture of screens.tsv: its name, itself, language, font, style, size and its lines with their boxes."""
	for lang in CHAT:
		for key, path, index in screen_fonts(lang):
			for style in CHAT_THEMES:
				for percent in (100, 125, 150):
					size, name = 16 * percent // 100, f"{key}_{style}_{percent}_{lang}"
					count = min(len(CHAT[lang]), H * 100 // (66 * percent))
					for part in range(-(-len(CHAT[lang]) // count) if lang == "ja" else 1):
						yield (
							f"{name}_{part}",
							chat(
								style,
								percent,
								lang,
								taken(
									CHAT[lang], part * count + (0 if lang == "ja" else zlib.crc32(name.encode())), count
								),
								path,
								index,
							),
							lang,
							key,
							style,
							size,
						)
			for style, sizes in (("subtitle", (28, 40)), ("novel", (24, 32))):
				for size in sizes:
					for line, text in enumerate(SPOKEN[lang]):
						name = f"{key}_{style}_{size}_{lang}_{line}"
						yield (
							name,
							subtitle(style, zlib.crc32(name.encode()), size, text, path, index),
							lang,
							key,
							style,
							size,
						)
			for size in (12, 14, 18):
				yield (
					f"{key}_web_{size}_{lang}",
					web(taken(CHAT[lang], size, 4), size, path, index),
					lang,
					key,
					"web",
					size,
				)
	pixel = os.path.join(FONTS, "DotGothic16-Regular.ttf")
	for scale in (1, 2):
		for part in range(0, len(SPOKEN["ja"]), 4):
			yield (
				f"DotGothic16_pixel_{16 * scale}_ja_{part}",
				pixels(SPOKEN["ja"][part : part + 4], scale, pixel, 16),
				"ja",
				"DotGothic16",
				"pixel",
				16 * scale,
			)
	for key, path, index in screen_fonts("ja"):
		for size in (20, 28, 36):
			yield f"{key}_ruby_{size}_ja", ruby(size, path, index), "ja", key, "ruby", size
		for size in (18, 24, 32):
			for part in range(0, 8, 4):
				yield (
					f"{key}_vertical_{size}_ja_{part}",
					balloons(SPOKEN["ja"][part : part + 4], size, path, index),
					"ja",
					key,
					"vertical",
					size,
				)


def draw_screens():
	rows = []
	for name, (canvas, lines), *kind in screens():
		canvas.save(os.path.join(OUT, name + ".png"), compress_level=1)
		rows += [[name + ".png", *box, *kind, text] for box, text in lines]
	with open(os.path.join(OUT, "screens.tsv"), "w", encoding="utf-8") as out:
		out.writelines("\t".join(map(str, row)) + "\n" for row in rows)
	print(f"{len({row[0] for row in rows})} pictures of screens, {len(rows)} lines")


def main():
	os.makedirs(OUT, exist_ok=True)
	draw_screens()
	rows = []
	pictures = 0
	for key, (path, index, langs, native, ranges) in fonts().items():
		for lang in langs.split():
			lines = [s for s in SENTENCES[lang] if ranges is None or covers(ranges, s)]
			jobs = [("plain", size) for size in SIZES] + [(style, size) for style in STYLES for size in STYLE_SIZES]
			for style, size in jobs:
				if native and size < native:
					continue
				name = f"{key}_{style}_{size}_{lang}.png"
				seed = zlib.crc32(name.encode())
				canvas = background(style, seed)
				# Far enough apart that no line is taken for the next one's continuation.
				count = 3 if size <= 36 else 2 if size <= 64 else 1
				pitch = H // count
				for row in range(count):
					text, mask = fit(lines[(seed + row) % len(lines)], lang, path, index, size, native)
					box = mask.getbbox()
					if box is None:
						continue
					x, y = 40, row * pitch + (pitch - mask.height) // 2
					paint(canvas, mask, x, y, style, size)
					rows.append(
						(
							seed,
							[
								name,
								x + box[0],
								y + box[1],
								box[2] - box[0],
								box[3] - box[1],
								lang,
								key,
								style,
								size,
								text,
							],
						)
					)
				canvas.save(os.path.join(OUT, name), compress_level=1)
				pictures += 1
	for file, keep in (("truth.tsv", lambda _: True), ("quick.tsv", lambda seed: seed % 5 == 0)):
		with open(os.path.join(OUT, file), "w", encoding="utf-8") as out:
			out.writelines("\t".join(map(str, row)) + "\n" for seed, row in rows if keep(seed))
	print(f"{pictures} pictures, {len(rows)} lines in {len({row[6] for _, row in rows})} fonts")


main()
