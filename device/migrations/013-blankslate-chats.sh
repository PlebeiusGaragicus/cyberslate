#!/bin/sh
# cyberslate/migrations/013-blankslate-chats.sh — the C chat's conversations (chats/STAMP.jsonl and their sidecars:
# .book what it was about, .set its settings, .src the app that began it, audio/ its clips) copied into Blank Slate's
# kept chats (blankslate/sessions/STAMP.{json,md}, py/sessionlog.py), and the one open (chats/current.*) made its held
# chat. Copies: chats/ is left as it was. A chat already there (by its id) is left; held.json is never overwritten.
export TZ="${TZ:-PST8PDT,M3.2.0,M11.1.0}"
HOME_DIR="${CYBERSLATE_HOME:-/mnt/us/cyberslate}"
CODE_DIR="${CYBERSLATE_ROOT:-/mnt/us/cyberslate}"
[ -d "$HOME_DIR/chats" ] || { echo "blankslate: no chats/ to bring over"; exit 0; }
PY=
for p in /mnt/base-us/python3/bin/python3.14 /mnt/us/python3/bin/python3.14 python3; do
	if [ -x "$p" ] || command -v "$p" >/dev/null 2>&1; then PY="$p"; break; fi
done
[ -n "$PY" ] || { echo "blankslate: python3 not found; skipped"; exit 0; }
mkdir -p "$HOME_DIR/blankslate" && : > "$HOME_DIR/blankslate/.pyapp"
"$PY" -I "$CODE_DIR/py/chatmigrate.py" "$HOME_DIR/chats" "$HOME_DIR/blankslate" "$CODE_DIR/py"
