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
for model in "$installed"/paddle/*.onnx; do
    ln -sfn "$model" "$models/paddle/"
done
# What is not installed comes from where the settings application gets it (apps/gui/OcrInstall.cpp): the default
# recogniser, and those the languages name.
source="$repository/apps/gui/OcrInstall.cpp"
release="$(sed -n 's/.*paddle_release *= *"\(.*\)";/\1/p' "$source")"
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
sed -n 's/.*"paddle": *"\(.*\)".*/\1/p' "$repository"/data/languages/*.json | sort -u | while read -r recogniser; do
    fetch "rec-${recogniser##*/}" "$release$recogniser"
done
