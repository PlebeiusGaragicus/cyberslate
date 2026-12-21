#!/bin/sh
# tone-preview.sh OUT_DIR — the instrument's sounds as a WAV on the Mac: every wave playing a phrase, a
# held saw gliding, a second finger, a loop of drums and a bass, made by the same code the slate plays
# (src/audio/tone_synth.c, built here with -DTONE_WAV). Listen with `afplay OUT_DIR/tones.wav`.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:?usage: tools/tone-preview.sh OUT_DIR}
mkdir -p "$OUT"
cc -O2 -Wall -Wextra -DTONE_WAV -o "$OUT/tone-wav" "$ROOT/src/audio/tone_synth.c" -lm
"$OUT/tone-wav" "$OUT/tones.wav"
