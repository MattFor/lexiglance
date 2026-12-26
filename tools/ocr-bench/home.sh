#!/usr/bin/env bash
# Makes a home of its own for a benchmark (LEXIGLANCE_HOME), so nothing of the user's is written to: the PaddleOCR
# installed for this user (Scanning -> Download PaddleOCR) and, fetched, the recognisers of the languages that are
# not, since with all of them loaded they also have to be told apart.
#   bash tools/ocr-bench/home.sh <home directory>
set -euo pipefail

repository="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
home="${1:?usage: home.sh <home directory>}"

installed="${XDG_DATA_HOME:-$HOME/.local/share}/lexiglance/ocr"
models="$home/data/ocr"
if [ ! -s "$installed/paddle/det.onnx" ] || [ ! -d "$installed/runtime" ]; then
    echo "PaddleOCR is not installed in $installed: Scanning -> Download PaddleOCR in the settings application" >&2
    exit 2
fi
mkdir -p "$models/paddle"
ln -sfn "$installed/runtime" "$models/runtime"
for model in "$installed"/paddle/*.{onnx,txt}; do
    [ -e "$model" ] || continue
    ln -sfn "$model" "$models/paddle/"
done
# What is not installed comes from where the settings application gets it: the default recogniser (OcrInstall.cpp), and
# those the languages name (lang::paddleSource).
source="$repository/apps/gui/OcrInstall.cpp"
sources="$repository/src/language/Language.cpp"
fetch() {
    if [ ! -s "$models/paddle/$1" ]; then
        echo "downloading $1"
        curl -fsSL --retry 3 -o "$models/paddle/$1" "$2" || {
            rm -f "$models/paddle/$1"
            echo "not downloaded: $2" >&2
        }
    fi
}
fetch rec.onnx "$(sed -n 's/.*paddle_models *= *"\(.*\)";/\1/p' "$source")$(sed -n 's/.*"\(rec\/[^"]*\.onnx\)".*/\1/p' "$source")"
release="$(sed -n 's/.*"\(https:[^"]*RapidOCR[^"]*\)".*/\1/p' "$sources")"
sed -n 's/.*"paddle": *"\(PP-.*\)".*/\1/p' "$repository"/data/languages/*.json | sort -u | while read -r recogniser; do
    fetch "rec-${recogniser##*/}" "$release$recogniser"
done
manga="$(sed -n 's/.*"\(https:[^"]*manga[^"]*\)".*/\1/p' "$sources")"
fetch rec-manga_PP-OCRv6_rec_small.onnx "${manga}rec/manga_rec.onnx"
fetch rec-manga_PP-OCRv6_rec_small.txt "${manga}ppocrv6_dict.txt"
fetch rec-cyrillic_PP-OCRv6_rec_small.onnx "$(sed -n 's/.*"\(https:[^"]*cyrillic[^"]*\)".*/\1/p' "$sources")"
