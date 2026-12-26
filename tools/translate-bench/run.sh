#!/usr/bin/env bash
# Measures how well a build translates what the sentence key gives it. The lines (lines/<language>.tsv: the kind of
# line, the line, its English with other ways to say it after |) are a shooter's chat with its slang, what is said in
# a visual novel and a game's interface, written for this benchmark. Each is translated twice: as it is written, and
# as the sentence key takes it off a picture of a game (gen.py): chat behind a player's name among other players'
# lines, a text box that wraps, a subtitle wider than the area read at first, a dialog with a title and buttons.
# chrF++ says how close each comes to the English. What the second loses against the first is lost before the model:
# in the reading, in which sentence is taken, in the language it is taken for. For telling whether a change helps: run
# it before and after.
#   bash tools/translate-bench/run.sh <build directory> <label> [earlier label]
# The build is one configured with -DLEXIGLANCE_BUILD_TOOLS=ON. The results go to <label>.tsv, and are shown beside
# those of the earlier label when one is given (summary.py shows more: --lines, --worse).
#   LANGUAGES=ja,ru,uk    the languages read, the preferred one first (default: all with lines)
#   PRECISION=full        the weights to translate with when both are downloaded (default: compact)
#   THREADS=4             how many threads translate
#   FLORES=150            also translates that many lines of FLORES-200 devtest (news and encyclopedia text,
#                         CC-BY-SA-4.0, by Meta), scored beside the lines here as <language>-flores; it is downloaded
#                         (25 MB) into the work directory, never into the repository
#   TRANSLATE_BENCH_DIR=build/translate-bench    where the pictures, the models and the results are kept
# It translates with the models installed for this user and downloads those that are not (110 to 370 MB each), with
# each model's source.spm, and reads with the PaddleOCR installed for this user as tools/ocr-bench does. Needs Python
# with Pillow and NumPy, fontconfig with Noto Sans and Noto Sans CJK, and curl. A minute or two.
set -euo pipefail

repository="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build="${1:?usage: run.sh <build directory> <label> [earlier label]}"
label="${2:?usage: run.sh <build directory> <label> [earlier label]}"
earlier="${3:-}"
languages="${LANGUAGES:-ja,ru,uk,ko,el,de,pl}"
precision="${PRECISION:-compact}"
threads="${THREADS:-4}"
work="${TRANSLATE_BENCH_DIR:-$repository/build/translate-bench}"
bench="$repository/tools/translate-bench"
driver="$build/tools/translatebench"
if [ ! -x "$driver" ]; then
    echo "no $driver: configure the build with -DLEXIGLANCE_BUILD_TOOLS=ON" >&2
    exit 2
fi

mkdir -p "$work/results"
truth="$work/pictures/truth.tsv"
if [ ! -s "$truth" ] || [ -n "$(find "$bench/lines" "$bench/gen.py" -newer "$truth" -print -quit)" ]; then
    rm -rf "$work/pictures"
    python3 "$bench/gen.py" "$bench/lines" "$work/pictures"
fi

# The models as the daemon keeps them: the installed ones, and from where the settings application gets them
# (apps/gui/TranslationInstall.cpp) what is not installed. Nothing of the user's is written to.
installed="${XDG_DATA_HOME:-$HOME/.local/share}/lexiglance/translation"
fetch() {
    if [ ! -s "$1" ]; then
        echo "downloading ${1#"$work/models/"}"
        curl -fsSL --retry 3 --retry-all-errors -o "$1" "$2" || {
            rm -f "$1"
            echo "not downloaded: $2" >&2
        }
    fi
}
# The language's model: its directory, its address, the address of its source.spm (another repository's when it
# names one) and the weights to fetch ("_quantized" unless full ones are asked for and the model has them).
model() {
    python3 -c 'import json, sys
model = json.load(open(sys.argv[1], encoding="utf-8"))["translation"]
vocabulary = model.get("vocabulary", model)
address = "https://huggingface.co/{}/resolve/{}"
weights = "" if sys.argv[2] == "full" and "full_size" in model else "_quantized"
print(model["model"].rsplit("/", 1)[-1], address.format(model["model"], model["revision"]), address.format(vocabulary["model"], vocabulary.get("revision", "main")), weights)' \
        "$repository/data/languages/$1.json" "$precision"
}
directory() {
    model "$1" | cut -d " " -f 1
}
for language in ${languages//,/ }; do
    read -r name address vocabulary weights < <(model "$language")
    model="$work/models/$name"
    mkdir -p "$model"
    for file in "$installed/${model##*/}"/*; do
        if [ -e "$file" ]; then
            ln -sfn "$file" "$model/"
        fi
    done
    if [ ! -e "$model/encoder_model.onnx" ] && [ ! -e "$model/encoder_model_quantized.onnx" ]; then
        fetch "$model/encoder_model$weights.onnx" "$address/onnx/encoder_model$weights.onnx"
        fetch "$model/decoder_model_merged$weights.onnx" "$address/onnx/decoder_model_merged$weights.onnx"
    fi
    for file in config.json tokenizer.json; do
        fetch "$model/$file" "$address/$file"
    done
    fetch "$model/source.spm" "$vocabulary/source.spm"
done

# FLORES-200 as published, and the devtest file of each language read.
lines="$bench/lines"
if [ "${FLORES:-0}" -gt 0 ]; then
    lines="$work/lines"
    archive="$work/flores/flores200_dataset.tar.gz"
    mkdir -p "$lines" "$work/flores"
    if [ ! -s "$archive" ]; then
        echo "downloading FLORES-200"
        curl -fsSL --retry 3 --retry-all-errors -o "$archive.part" https://dl.fbaipublicfiles.com/nllb/flores200_dataset.tar.gz
        mv "$archive.part" "$archive"
    fi
    echo "b8b0b76783024b85797e5cc75064eb83fc5288b41e9654dabc7be6ae944011f6  $archive" | sha256sum --check --quiet
    ln -sfn "$bench"/lines/*.tsv "$lines/"
    for language in ${languages//,/ }; do
        case "$language" in
        ja) flores=jpn_Jpan ;;
        ru) flores=rus_Cyrl ;;
        uk) flores=ukr_Cyrl ;;
        ko) flores=kor_Hang ;;
        el) flores=ell_Grek ;;
        de) flores=deu_Latn ;;
        pl) flores=pol_Latn ;;
        *) continue ;;
        esac
        devtest=flores200_dataset/devtest
        tar -xzf "$archive" -C "$work/flores" "./$devtest/$flores.devtest" "./$devtest/eng_Latn.devtest"
        paste <(head -n "$FLORES" "$work/flores/$devtest/$flores.devtest" | sed 's/^/flores\t/') <(head -n "$FLORES" "$work/flores/$devtest/eng_Latn.devtest") >"$lines/$language-flores.tsv"
    done
fi

bash "$repository/tools/ocr-bench/home.sh" "$work/home"
export LEXIGLANCE_HOME="$work/home"
started=$(date +%s)
result="$work/results/$label.tsv"
options=(--precision "$precision" --threads "$threads")
# A row: clean or the picture's layout, the line, the language it was taken for, the text translated, the
# milliseconds, the translation.
: >"$result.part"
for language in ${languages//,/ }; do
    for set in "$lines/$language.tsv" "$lines/$language-flores.tsv"; do
        if [ -e "$set" ]; then
            cut -f2 "$set" | "$driver" translate "$work/models/$(directory "$language")" "${options[@]}" |
                paste <(awk -F'\t' -v s="$(basename "$set" .tsv)" -v l="$language" '{ print "clean\t" s ":" NR - 1 "\t" l "\t" $2 }' "$set") - >>"$result.part"
        fi
    done
done
grep -E "^(${languages//,/|})-" "$truth" >"$work/pictures/chosen.tsv"
"$driver" feed "$work/pictures/chosen.tsv" "$work/pictures" --languages "$languages" --preferred "${languages%%,*}" \
    --models "$work/models" "${options[@]}" 2>"$work/results/$label.log" |
    awk -F'\t' 'NR == FNR { layout[$4] = $5; next } { print layout[$1] "\t" $0 }' "$truth" - >>"$result.part" || {
    cat "$work/results/$label.log" >&2
    rm -f "$result.part"
    exit 1
}
mv "$result.part" "$result"
rm -f "$work/results/$label.log"
echo "$label: $(wc -l <"$result") translations in $(($(date +%s) - started)) s, in $result"
if [ -n "$earlier" ]; then
    python3 "$bench/summary.py" "$lines" "$result" "$work/results/$earlier.tsv"
else
    python3 "$bench/summary.py" "$lines" "$result"
fi
