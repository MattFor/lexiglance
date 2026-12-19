#!/usr/bin/env bash
# Tries the keys and the wheel on a daemon, as fast as a hand at its most impatient, without touching the desktop: the
# daemon runs in a display of its own (Xvfb) over a page of Japanese, xdotool holds the trigger, presses the sentence
# and length keys and turns the wheel, and the daemon's own log says what came of it. Every press of the sentence key has to
# count, pressed again before the translation is made too, and text chosen with the wheel has to stay chosen while the
# pointer wobbles.
#   bash tools/input-test.sh <lexiglanced>
# Reads with what is installed for this user, none of which it writes to: PaddleOCR (Scanning -> Download PaddleOCR),
# the Japanese translation model (Translation -> Download) and a Japanese dictionary. Needs Xvfb, xdotool, ImageMagick,
# fontconfig and python3. Leaves its log and screenshots behind when a check fails (KEEP=1: always).
set -euo pipefail

daemon="${1:?usage: input-test.sh <lexiglanced>}"
for tool in Xvfb xdotool magick display import fc-match python3; do
    command -v "$tool" >/dev/null || {
        echo "$tool is needed" >&2
        exit 2
    }
done
data="${XDG_DATA_HOME:-$HOME/.local/share}/lexiglance"
# The Japanese model: FuguMT, or the OPUS-MT one it replaces.
for needed in ocr/paddle/det.onnx ocr/runtime 'translation/*ja-en*/tokenizer.json' 'dictionaries/*.lgd'; do
    compgen -G "$data/$needed" >/dev/null || {
        echo "$data/$needed is needed: PaddleOCR, the Japanese translation model and a Japanese dictionary" >&2
        exit 2
    }
done

work="$(mktemp -d)"
log="$work/daemon.log"
mkdir -p "$work/home/config" "$work/home/data/dictionaries"
ln -s "$data/ocr" "$data/translation" "$work/home/data/"
ln -s "$data"/dictionaries/*.lgd "$work/home/data/dictionaries/"
cat >"$work/home/config/config.json" <<'EOF'
{
  "language": "ja",
  "statistics": false,
  "scan": { "trigger": ["Super", "Alt_L"], "accessibility": false, "selection": "off", "ocr": "always", "ocr_engine": "paddle" },
  "translation": { "enabled": true, "sentence_key": "Shift_L" },
  "audio": { "enabled": false },
  "anki": { "enabled": false }
}
EOF
# Three sentences in 30 px letters from x = 80; a line's letters are 28 px above the y given.
magick -size 1600x900 xc:'#f5f5f5' -font "$(fc-match -f '%{file}' ':lang=ja')" -pointsize 30 -fill '#141414' \
    -annotate +80+150 '魔王を倒すために、勇者は仲間と長い旅に出ることにした。' \
    -annotate +80+330 '図書館で借りた本を明日までに返さなければなりません。' \
    -annotate +80+510 '彼女は毎朝コーヒーを飲みながら新聞を読む。' "$work/page.png"

Xvfb -displayfd 3 -screen 0 1600x900x24 -nolisten tcp 3>"$work/display" >"$work/xvfb.log" 2>&1 &
started=($!)
failures=0
# shellcheck disable=SC2329 # called by the trap
finish() {
    kill "${started[@]}" 2>/dev/null || true
    # Gone before their folder is: the daemon writes to it until it exits.
    wait "${started[@]}" 2>/dev/null || true
    if [ "$failures" -eq 0 ] && [ -z "${KEEP:-}" ]; then
        rm -rf "$work"
    else
        echo "the log and screenshots are in $work"
    fi
}
trap finish EXIT
for _ in $(seq 50); do
    [ -s "$work/display" ] && break
    sleep 0.1
done
DISPLAY=":$(cat "$work/display")"
export DISPLAY LEXIGLANCE_HOME="$work/home"
# Nothing of the session this is started from: its accessibility bus would be read instead of the page.
unset DBUS_SESSION_BUS_ADDRESS AT_SPI_BUS_ADDRESS WAYLAND_DISPLAY

display -geometry +0+0 "$work/page.png" >/dev/null 2>&1 &
started+=($!)
"$daemon" --verbose >>"$log" 2>&1 &
started+=($!)
for _ in $(seq 300); do
    grep -q 'text capture:' "$log" && break
    sleep 0.1
done
if ! grep -q 'text capture:.*OCR (' "$log"; then
    echo "the daemon did not come up reading the screen:" >&2
    tail -n 5 "$log" >&2
    failures=1
    exit 1
fi
sleep 1

# A step of the test, marked in the log, with a screenshot of how the step before it ended.
step() {
    import -window root "$work/before-$1.png" 2>/dev/null || true
    echo "#### $1" >>"$log"
}
# How many lines of the log between a step's mark and the next one match.
logged() {
    awk -v from="#### $1" -v pattern="$2" '$0 == from { on = 1; next } /^####/ { on = 0 } on && $0 ~ pattern { n++ } END { print n + 0 }' "$log"
}
check() {
    if test "$2" "$3" "$4"; then
        echo "ok    $1"
    else
        echo "FAIL  $1 ($2 $3 $4 does not hold)"
        failures=$((failures + 1))
    fi
}
tap() {
    xdotool keydown Shift_L
    sleep 0.03
    xdotool keyup Shift_L
    sleep "${1:-0.05}"
}
# Keys at once through XTest, each NAME a press and a release, NAME:down or NAME:up one of them. Not xdotool: it
# presses Left Shift with Right Shift (the sentence key) and Left Ctrl with Right Ctrl.
keys() {
    python3 -c '
import ctypes, sys
x11, xtst = ctypes.CDLL("libX11.so.6"), ctypes.CDLL("libXtst.so.6")
x11.XOpenDisplay.restype = ctypes.c_void_p
x11.XStringToKeysym.restype = ctypes.c_ulong
x11.XKeysymToKeycode.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
xtst.XTestFakeKeyEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]
x11.XFlush.argtypes = [ctypes.c_void_p]
display = x11.XOpenDisplay(None)
for word in sys.argv[1:]:
    name, _, state = word.partition(":")
    code = x11.XKeysymToKeycode(display, x11.XStringToKeysym(name.encode()))
    for down in ([True, False] if not state else [state == "down"]):
        xtst.XTestFakeKeyEvent(display, code, down, 0)
x11.XFlush(display)
' "$@"
}

xdotool mousemove 365 138
step trigger
xdotool keydown Super_L keydown Alt_L
sleep 3
step translate
tap 6
step burst
for _ in 1 2 3 4 5; do tap; done
sleep 2
# Another sentence, pressed twice before its translation can be done: on, and off again. Left of the popup, which
# hangs over this line: the pointer on the popup looks nothing up.
xdotool mousemove 200 318
sleep 2
step early
tap 0.1
tap 5
xdotool mousemove 365 138
sleep 2
step wheel
for notch in 1 2 3 4 5 6; do
    xdotool click 4
    xdotool mousemove_relative -- $(((notch % 2) * 10 - 5)) $(((notch % 3) * 3 - 3))
    sleep 0.03
done
sleep 2
step chosen
tap 6
step release
xdotool keyup Alt_L keyup Super_L
sleep 1
# Pressed again where the wheel chose text: the word is looked up afresh, and the wheel chooses there again.
step again
xdotool keydown Super_L keydown Alt_L
sleep 3
xdotool click 4
sleep 2
xdotool keyup Alt_L keyup Super_L
sleep 1
# Twenty quick presses at twenty places, each let go after 30 ms: every one is looked up where it was pressed.
xdotool mousemove 95 138
sleep 1
step taps
taps=(keydown Super_L)
for i in $(seq 0 19); do taps+=(mousemove $((95 + 30 * i)) 138 keydown Alt_L sleep 0.03 keyup Alt_L sleep 0.03); done
xdotool "${taps[@]}" keyup Super_L
sleep 4
# The length keys (Right Shift longer, Right Ctrl shorter): every press counts however fast, and a held key is one.
# The step mark comes first: the press of the trigger looks up too, and belongs to this step, not to the one before.
step longer
xdotool keydown Super_L keydown Alt_L
sleep 3
# shellcheck disable=SC2046 # twenty words, split on purpose
keys $(printf 'Shift_R %.0s' $(seq 20))
sleep 1
step shorter
# shellcheck disable=SC2046
keys $(printf 'Control_R %.0s' $(seq 20))
sleep 1
step hold
keys Shift_R:down
sleep 1
keys Shift_R:up
sleep 1
# Each step lands: from one character (twenty shorter) the hold made two, three quick presses make five.
step sized
keys Shift_R Shift_R Shift_R
sleep 1
tap 6
xdotool keyup Alt_L keyup Super_L
sleep 1
# A program that holds the pointer, as a game does, is served before the daemon's wheel grab. One that reads the wheel
# as buttons may get the first turn of a hold and no more, and has the wheel again once the trigger is let go.
step held
python3 - "$work/turns" <<'HOLDER' &
import ctypes
import sys

x11 = ctypes.CDLL("libX11.so.6")
x11.XOpenDisplay.restype = ctypes.c_void_p
x11.XDefaultRootWindow.restype = ctypes.c_ulong
x11.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
x11.XGrabPointer.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_uint, ctypes.c_int, ctypes.c_int,
                             ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong]
x11.XNextEvent.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
display = x11.XOpenDisplay(None)
# ButtonPressMask, both modes GrabModeAsync. Anything but GrabSuccess leaves no file, and the checks fail.
if x11.XGrabPointer(display, x11.XDefaultRootWindow(display), 0, 4, 1, 1, 0, 0, 0) != 0:
    sys.exit(1)
event = ctypes.create_string_buffer(192)
with open(sys.argv[1], "w") as turns:
    while True:
        turns.flush()
        x11.XNextEvent(display, event)
        turns.write("turn\n")
HOLDER
started+=($!)
sleep 1
xdotool keydown Super_L keydown Alt_L
sleep 3
for _ in 1 2 3 4 5; do
    xdotool click 4
    sleep 0.1
done
sleep 1
held_turns="$(wc -l <"$work/turns" || echo 99)"
xdotool keyup Alt_L keyup Super_L
sleep 1
for _ in 1 2 3; do
    xdotool click 4
    sleep 0.1
done
sleep 0.5
step end

check 'the word under the pointer is looked up' "$(logged trigger 'lookup: «')" -ge 1
check 'the sentence key translates the sentence' "$(logged translate 'translation: [0-9]+ characters')" -ge 1
check 'five quick presses turn it off, on, off, on, off' "$(logged burst 'turned off with the sentence key')" -eq 3
check 'pressed again before the translation is made, it is turned off' "$(logged early 'turned off with the sentence key')" -eq 1
check 'the wheel chooses more text' "$(logged wheel 'lookup: [0-9]+ terms')" -ge 1
check 'the pointer wobbling on the wheel does not look the word up afresh' "$(logged wheel 'capture: [0-9]+ characters')" -eq 0
check 'the sentence key translates the text the wheel chose' "$(logged chosen 'translation: [0-9]+ characters')" -ge 1
check 'letting go of the trigger closes the popup' "$(logged release 'popup closed')" -ge 1
check 'pressed again where the wheel chose text, the popup shows again' "$(logged again 'render: [0-9]+ terms')" -ge 1
check 'the wheel chooses more text there again' "$(logged again 'lookup: [0-9]+ terms')" -ge 2
check 'twenty quick presses at twenty places are each looked up' "$(logged taps 'lookup: [0-9]+ terms')" -eq 20
check 'twenty quick presses of the longer key make twenty steps' "$(logged longer 'length step [+]1')" -eq 20
check 'twenty quick presses of the shorter key make twenty steps' "$(logged shorter 'length step -1')" -eq 20
check 'a length key held for a second is one step' "$(logged hold 'length step')" -eq 1
check 'the length keys do not work the sentence key' "$(logged longer 'turned off with the sentence key')" -eq 0
check 'each press of a length key is one character: five chosen' "$(logged sized 'translation: 5 characters')" -eq 1
check 'a program that holds the pointer gets no more than the first turn' "$held_turns" -le 1
check 'the wheel chooses more text over that program' "$(logged held 'lookup: [0-9]+ terms')" -ge 2
check 'with the trigger let go that program has the wheel again' "$(($(wc -l <"$work/turns" || echo 0) - held_turns))" -eq 3
exit "$((failures > 0))"
