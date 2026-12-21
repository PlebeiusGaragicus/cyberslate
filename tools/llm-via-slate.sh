#!/bin/sh
# tools/llm-via-slate.sh REQ.json — a request to a model, sent by the slate.
#
# The Mac build has no keys (they are the slate's alone, /var/local/cyberslate). With
#   CYBERSLATE_LLM_STREAM_CMD=tools/llm-via-slate.sh
# in cyberslate-host's environment, each of an app's streamed requests (slate's app.llm_turn: pyapp.c's turn_start) is
# run by this in `cyberslate llm-stream`'s place: the request goes to the slate over SSH, the slate's own
# `cyberslate llm-stream` sends it with its keys, and its event lines come back as they are. No key leaves the slate.
# For trying an agent on the Mac against the real models (tools/vibe-try.py). VIBE_HOST: the slate (else tools/kssh's
# host). SLATE_DIR, SLATE_HOME: where the slate keeps the program and its data (the Kobo's: /opt/cyberslate,
# /mnt/onboard/cyberslate; a Kindle's: /mnt/us/cyberslate for both).
ROOT=$(cd "$(dirname "$0")/.." && pwd)
D=${SLATE_DIR:-/opt/cyberslate}
H=${SLATE_HOME:-/mnt/onboard/cyberslate}
# (kssh hands the slate's shell its commands on stdin: the request goes inside them, as base64)
{
	echo 'd=/tmp/llm-via.$$; mkdir -p $d || exit 1'
	echo "base64 -d > \$d/req.json <<'REQEOF'"
	base64 < "$1"
	echo 'REQEOF'
	echo "LD_LIBRARY_PATH=$D/lib CYBERSLATE_DIR=$D CYBERSLATE_HOME=$H CYBERSLATE_CA_FILE=$D/ca-certificates.crt $D/bin/cyberslate llm-stream \$d/req.json \$d < /dev/null; r=\$?; rm -rf \$d; exit \$r"
} | "$ROOT/tools/kssh" ${VIBE_HOST:+"$VIBE_HOST"}
