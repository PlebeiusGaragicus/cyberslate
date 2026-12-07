#!/bin/sh
# tools/fake-mic.sh — a stand-in for rossini-mic on the Mac (2026-12-03): for the guide's pictures (tools/guide.py,
# ROSSINI_MIC_CMD=$ROOT/tools/fake-mic.sh with KAPPS_HEADSET set) of a voice memo and of dictation while they listen.
# `record OUT.wav|@FD [MAX_S]` as the real one: `rec`, then with MIC_WAVE the same `wave` line again and again (one
# voice, so the picture is the same every run), until `stop` (or EOF); then OUT a second of silence and `done 1.0`.
[ "$1" = record ] || { echo "usage: fake-mic.sh record OUT.wav|@FD [MAX_S]" >&2; exit 2; }
echo rec
W="wave 92 8 6 16 30 43 54 89 93 51 71 96 99 77 54 26 20 16 7 6 3"
[ -n "$MIC_WAVE" ] && { { while :; do echo "$W"; sleep 0.18; done; } & }
while read l; do [ "$l" = stop ] && break; done
[ -n "$MIC_WAVE" ] && kill $! 2>/dev/null
python3 -I -c "
import os, struct, sys
n, o = 16000, sys.argv[1]
f = os.fdopen(int(o[1:]), 'wb') if o[:1] == '@' else open(o, 'wb')
f.write(b'RIFF' + struct.pack('<I', 36 + 2 * n) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 16000, 32000, 2, 16) + b'data' + struct.pack('<I', 2 * n) + bytes(2 * n))" "$2"
echo "done 1.0"
