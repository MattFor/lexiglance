"""Tables of what the translation benchmark translated: chrF++ (0 to 100, how much of the English reference's
letters and words the translation has) of the lines as written and as the sentence key took them off the pictures,
by language and kind of line, the median milliseconds a line took, and what the model was given in each layout
against the line itself. With a second file of results, its scores beside them.
	python3 tools/translate-bench/summary.py <lines directory> <results.tsv> [earlier results.tsv] [--lines] [--worse]
--lines shows every line with what was given and both translations, --worse the lines that came out worse than in
the earlier results. chrF++ is counted as sacreBLEU does (chrF2++, lower case, the closest of a line's references)."""

import os
import string
import sys
import unicodedata
from collections import Counter, defaultdict

VERDICTS = ["exact", "more", "part", "misread", "other language", "not translated", "nothing read"]


def grams(text):
	"""The letter 1-grams to 6-grams and the word 1-grams and 2-grams of a text, a Counter for each."""
	text = text.lower()
	letters = "".join(text.split())
	words = []
	for word in text.split():
		if len(word) > 1 and word[-1] in string.punctuation:
			words += [word[:-1], word[-1]]
		elif len(word) > 1 and word[0] in string.punctuation:
			words += [word[0], word[1:]]
		else:
			words.append(word)
	return [Counter(letters[i : i + n] for i in range(len(letters) - n + 1)) for n in range(1, 7)] + [
		Counter(tuple(words[i : i + n]) for i in range(len(words) - n + 1)) for n in (1, 2)
	]


def counts(translated, reference):
	"""For each kind of n-gram: how many the translation has, how many the reference has, how many of them match."""
	out = []
	for mine, wanted in zip(grams(translated), grams(reference), strict=True):
		out.append(
			(sum(mine.values()) if wanted else 0, sum(wanted.values()), sum(min(n, wanted[g]) for g, n in mine.items()))
		)
	return out


def score(stats):
	found = [(match / mine, match / wanted) for mine, wanted, match in stats if mine > 0 and wanted > 0]
	if not found:
		return 0.0
	precision = sum(p for p, _ in found) / len(found)
	recall = sum(r for _, r in found) / len(found)
	return 100 * 5 * precision * recall / (4 * precision + recall) if precision + recall else 0.0


def closest(translated, references):
	"""The counts against the reference the translation is closest to."""
	return max((counts(translated, reference) for reference in references), key=score)


def together(rows):
	"""The score of several lines: their counts added up, as for one long text."""
	if not rows:
		return None
	return score([tuple(map(sum, zip(*kind, strict=True))) for kind in zip(*rows, strict=True)])


def squeezed(text):
	return "".join(unicodedata.normalize("NFKC", text).lower().split())


def verdict(language, source, code, given):
	if code == "-":
		return "not translated" if given else "nothing read"
	if code != language:
		return "other language"
	a, b = squeezed(given), squeezed(source)
	if a == b:
		return "exact"
	return "more" if b in a else "part" if a and a in b else "misread"


def lines(directory):
	out = {}
	for name in sorted(os.listdir(directory)):
		with open(os.path.join(directory, name), encoding="utf-8") as file:
			for number, line in enumerate(file):
				kind, source, references = line.rstrip("\n").split("\t")
				out[f"{name.split('.')[0]}:{number}"] = (kind, source, references.split("|"))
	return out


def load(path, wanted):
	"""The rows by line: the clean one and the one read off the picture, each with its counts."""
	rows = defaultdict(dict)
	with open(path, encoding="utf-8") as file:
		for line in file:
			f = (line.rstrip("\n").split("\t") + [""] * 6)[:6]
			if f[1] in wanted:
				translated = "" if f[5].startswith("<") else f[5]
				rows[f[1]]["clean" if f[0] == "clean" else "fed"] = {
					"layout": f[0],
					"code": f[2],
					"given": f[3],
					"ms": float(f[4] or 0),
					"translated": translated,
					"counts": closest(translated, wanted[f[1]][2]),
				}
	return rows


def figure(value):
	return "     -" if value is None else f"{value:6.1f}"


def main():
	arguments = [a for a in sys.argv[1:] if not a.startswith("--")]
	wanted = lines(arguments[0])
	rows = load(arguments[1], wanted)
	earlier = load(arguments[2], wanted) if len(arguments) > 2 else None
	languages = sorted({line.split(":")[0] for line in rows})

	def scores(results, chosen, stage):
		return together([results[line][stage]["counts"] for line in chosen if stage in results.get(line, {})])

	print(
		f"{'chrF++':<14}{'lines':>6} {'clean':>6} {'read':>6}"
		+ (f" {'before':>8} {'':>6}" if earlier else "")
		+ f" {'ms':>6}"
	)
	for language in languages:
		mine = [line for line in rows if line.startswith(language + ":")]
		kinds = sorted({wanted[line][0] for line in mine})
		# A set of one kind (FLORES) needs no line of its own for it.
		for kind in ["all", *(kinds if len(kinds) > 1 else [])]:
			chosen = [line for line in mine if kind in ("all", wanted[line][0])]
			took = sorted(rows[line]["clean"]["ms"] for line in chosen if "clean" in rows[line])
			text = f"{language + ' ' + kind:<14}{len(chosen):>6} {figure(scores(rows, chosen, 'clean'))} {figure(scores(rows, chosen, 'fed'))}"
			if earlier:
				text += f"   {figure(scores(earlier, chosen, 'clean'))} {figure(scores(earlier, chosen, 'fed'))}"
			print(text + (f" {took[len(took) // 2]:6.0f}" if took else ""))

	print(f"\n{'given to the model':<20}{'lines':>6} " + " ".join(f"{name:>14}" for name in VERDICTS))
	given = defaultdict(Counter)
	for line, row in rows.items():
		if "fed" in row:
			fed = row["fed"]
			fed["verdict"] = verdict(line.split(":")[0], wanted[line][1], fed["code"], fed["given"])
			given[(line.split(":")[0], fed["layout"])][fed["verdict"]] += 1
	for key in sorted(given):
		print(
			f"{' '.join(key):<20}{sum(given[key].values()):>6} "
			+ " ".join(f"{given[key][name]:>14}" for name in VERDICTS)
		)

	for line in sorted(rows, key=lambda line: (line.split(":")[0], int(line.split(":")[1]))):
		row = rows[line]
		kind, source, references = wanted[line]
		before = earlier.get(line, {}) if earlier else {}
		fell = "fed" in row and "fed" in before and score(row["fed"]["counts"]) < score(before["fed"]["counts"]) - 5
		if "--lines" in sys.argv or ("--worse" in sys.argv and fell):
			print(f"\n{line} [{kind}] {source}\n    {'wanted':<18}{references[0]}")
			for stage, name in (("clean", "as written"), ("fed", "read")):
				for results, when in ((before, " before"), (row, "")):
					if stage in results:
						print(
							f"    {name + when:<18}{score(results[stage]['counts']):5.1f}  {results[stage]['translated']}"
						)
			if "fed" in row and row["fed"]["verdict"] != "exact":
				print(f"    {row['fed']['verdict'] + ':':<18}{row['fed']['given']}")


main()
