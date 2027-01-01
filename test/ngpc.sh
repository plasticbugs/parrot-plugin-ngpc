#!/bin/sh
# test/ngpc.sh [GAME] -- the plugin in the simulator, headless, against the
# kit's models of the console, the card, the PSRAM and a USB pad: what it
# says when there's nothing to play, and (given a game of your own, a .ngc
# or .ngp) that it plays one at full speed, takes the controller and a pad,
# and goes back to the menu. Output in $TMPDIR/ngpc-test.
#
# (test/run.sh builds a plugin's src/ alone, and this one needs vendor/
# too: the simulator takes the extra sources, so the checks are here.)
# No game is in this repository: name one you own.
set -e
plugin=$(cd "$(dirname "$0")/.." && pwd)
out=${TMPDIR:-/tmp}/ngpc-test
rm -rf "$out"; mkdir -p "$out"
status=0
sim() {
    "$plugin/sim/run.sh" src --src '../vendor/neopop/*.c' --src '../vendor/neopop/TLCS-900h/*.c' \
        --include vendor/neopop --include vendor/neopop/TLCS-900h \
        --define NESCV_MEMO_BITS=12 --define NESCV_FAST_KEYS --define NESCV_HEAL --define NESCV_HUES --headless "$@"
}
check() {       # check NAME PATTERN...: each pattern in NAME's log
    name=$1; shift
    for want in "$@"; do
        if ! grep -Eq -- "$want" "$out/$name/log.txt" 2>/dev/null; then
            echo "  FAIL: nothing in $out/$name/log.txt matches: $want"
            echo "  (what the simulator said, $out/$name.txt:)"
            tail -25 "$out/$name.txt" 2>/dev/null | sed 's/^/    /'
            status=1
        fi
    done
}
cd "$plugin"

echo "no game"
mkdir -p "$out/card/NG Pocket"
sim --card "$out/card" --ms 2000 --out "$out/none" >"$out/none.txt" 2>&1 || status=1
check none 'NGPC: pick a game in the menu'

echo "a file that isn't a game"
printf 'not a game' > "$out/card/NG Pocket/short.ngc"
sim --card "$out/card" --open "/NG Pocket/short.ngc" --ms 2000 --out "$out/short" >"$out/short.txt" 2>&1 || status=1
check short 'NGPC: the file is too small'

if [ -n "$1" ]; then
    # (the game's own folder is the card: a save the game makes lands
    # next to it, as on the cart)
    echo "a game: $(basename "$1")"
    mkdir -p "$out/game"
    # 20 s: A pressed now and then (past a title), the stick, a pad's buttons, Option
    sim --open "$1" --ms 20000 --out "$out/game" --wav "$out/game/sound.wav" \
        --script "4000:joy=fire 4100:joy= 6000:joy=fire 6100:joy= 8000:joy=fire 8100:joy= 9000:key=# 9100:key= \
                  10000:pad=south 10100:pad= 11000:pad=east+right 12000:pad= 12500:joy=right 16000:joy=fire2 \
                  16200:joy= 18000:snap=play" >"$out/game.txt" 2>&1 || status=1
    check game 'note "NGPC 100% [0-9]+P'
    grep " ms, .* lists" "$out/game.txt" | sed "s/^ */  /"
    python3 "$plugin/tools/wavlevel.py" "$out/game/sound.wav" | sed 's/^/  /'
fi
[ $status = 0 ] && echo "all checks passed ($out)"
exit $status
