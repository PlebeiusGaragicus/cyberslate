#!/bin/sh
# noise-preview.sh OUT_DIR [SECONDS] — Pink Noise's sounds as WAVs on the Mac: each of the sixteen alone at
# level 100, and each built-in mix, SECONDS long (60), made by the same code the slate plays (src/audio/noise_synth.c,
# built here with -DNOISE_WAV). Prints each one's RMS, an A-weighted level (to even them out: noise_synth.c's NORM) and
# how much of real time it took to make, at the app's volume 70 (NOISE_VOL=0–100 for another). Listen with
# `afplay OUT_DIR/rain.wav` (or Quick Look).
#   tools/noise-preview.sh OUT_DIR SECONDS id:level…   one mix of your own (OUT_DIR/mix.wav)
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:?usage: tools/noise-preview.sh OUT_DIR [SECONDS [id:level…]]}
SECS=${2:-60}
mkdir -p "$OUT"
cc -O2 -Wall -Wextra -DNOISE_WAV -o "$OUT/noise-wav" "$ROOT/src/audio/noise_synth.c" -lm
if [ $# -gt 2 ]; then
	shift 2
	"$OUT/noise-wav" "$OUT/mix.wav" "$SECS" "$@"
	exit
fi
for s in white pink brown green rain thunder ocean stream fire wind fan train crickets birds cafe purr; do
	"$OUT/noise-wav" "$OUT/$s.wav" "$SECS" "$s:100"
done
grep -o '{"[^"]*", "[a-z]*:[0-9][^"]*"}' "$ROOT/src/audio/noise_synth.c" | sed 's/{"\([^"]*\)".*/\1/' | while IFS= read -r p; do
	f=$(echo "$p" | tr 'A-Z ' 'a-z-' | tr -cd 'a-z-')
	"$OUT/noise-wav" "$OUT/mix-$f.wav" "$SECS" preset "$p"
done
