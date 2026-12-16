#!/bin/sh
# tools/llm-via-kindle.sh REQ.json [ROOT] — a request to a model, sent by the Kindle.
#
# The Mac build has no keys (they are the Kindle's alone, /var/local/cyberslate). With
#   CYBERSLATE_LLM_STREAM_CMD=tools/llm-via-kindle.sh
# in cyberslate-host's environment, each of an app's streamed requests (slate's app.llm_turn: pyapp.c's turn_start) is
# run by this in `rossini llm-stream`'s place: the request goes to the Kindle over SSH, the Kindle's own
# `rossini llm-stream` sends it with its keys, and its event lines come back as they are. No key leaves the Kindle.
# For trying an agent on the Mac against the real models (tools/vibe-try.py). VIBE_HOST: the Kindle (else ssh/host's,
# as tools/kssh; else cyberslate.local).
ROOT=$(cd "$(dirname "$0")/.." && pwd)
[ -z "$VIBE_HOST" ] && [ -s "$ROOT/ssh/host" ] && VIBE_HOST=$(cat "$ROOT/ssh/host")
exec "$ROOT/tools/kssh" "${VIBE_HOST:-cyberslate.local}" \
	'd=/tmp/llm-via.$$; mkdir -p $d && cat > $d/req.json && /mnt/us/cyberslate/bin/cyberslate llm-stream $d/req.json $d; r=$?; rm -rf $d; exit $r' < "$1"
