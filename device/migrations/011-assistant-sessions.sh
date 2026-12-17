#!/bin/sh
# cyberslate/migrations/011-assistant-sessions.sh — rescue an orphaned Assistant call history
# (`.jobs/call-hist.jsonl`) into `assistant/sessions/YYYY-MM-DD-HHMMSS.{json,md}` before the next
# voice session overwrites `.jobs/call-hist.jsonl`.
export TZ="${TZ:-PST8PDT,M3.2.0,M11.1.0}"
HOME_DIR="${CYBERSLATE_HOME:-/mnt/us/cyberslate}"
CODE_DIR="${CYBERSLATE_ROOT:-/mnt/us/cyberslate}"
DATA="$HOME_DIR/assistant"
HIST="$DATA/.jobs/call-hist.jsonl"

[ -s "$HIST" ] || { echo "assistant: no call-hist.jsonl to rescue"; exit 0; }

PY=
for p in /mnt/base-us/python3/bin/python3.14 /mnt/us/python3/bin/python3.14 python3; do
	if [ -x "$p" ] || command -v "$p" >/dev/null 2>&1; then
		PY="$p"
		break
	fi
done
[ -n "$PY" ] || { echo "assistant: python3 not found; skipped"; exit 0; }

"$PY" - "$DATA" "$HIST" "$CODE_DIR/pyapps/assistant" <<'PYEOF'
import json, os, sys, time

data_dir, hist_path, code_dir = sys.argv[1], sys.argv[2], sys.argv[3]
sys.path.insert(0, code_dir)
import sessions

turns = []
with open(hist_path, "r", encoding="utf-8", errors="replace") as f:
    for line in f:
        line = line.strip()
        if not line:
            continue
        try:
            m = json.loads(line)
        except ValueError:
            continue
        role = m.get("role")
        text = str(m.get("content") or m.get("text") or "").strip()
        if role in ("user", "assistant") and text:
            turns.append({"role": role, "text": text})

if not sessions.has_user_turn(turns):
    print("assistant: call-hist.jsonl has no user turns; skipped")
    sys.exit(0)

first_u = next(t["text"] for t in turns if t["role"] == "user")

# Skip if held.json already holds this exact conversation
held_p = os.path.join(data_dir, "held.json")
if os.path.isfile(held_p):
    try:
        hd = json.loads(open(held_p, "r", encoding="utf-8").read())
        ht = [t for t in (hd.get("turns") or []) if isinstance(t, dict) and t.get("role") == "user" and t.get("text")]
        if ht and str(ht[0].get("text", "")).strip() == first_u and len(hd.get("turns") or []) >= len(turns):
            print("assistant: call-hist.jsonl already active in held.json; skipped")
            sys.exit(0)
    except (OSError, ValueError):
        pass

# Idempotency: skip if an archive with the same first user turn and turn count already exists
sdir = sessions.sessions_dir(data_dir)
if os.path.isdir(sdir):
    for fn in os.listdir(sdir):
        if not fn.endswith(".json"):
            continue
        try:
            d = json.loads(open(os.path.join(sdir, fn), "r", encoding="utf-8").read())
            dt = [t for t in (d.get("turns") or []) if isinstance(t, dict) and t.get("role") == "user" and t.get("text")]
            if dt and str(dt[0].get("text", "")).strip() == first_u and len(d.get("turns") or []) == len(turns):
                print("assistant: call-hist.jsonl already rescued in " + fn)
                sys.exit(0)
        except (OSError, ValueError):
            continue

mtime = os.path.getmtime(hist_path)
sid = time.strftime("%Y-%m-%d-%H%M%S", time.localtime(mtime))
saved = sessions.archive_session(data_dir, turns, started=mtime, ended=mtime, session_id=sid)
print(f"assistant: rescued {len(turns)} turns from call-hist.jsonl -> sessions/{saved}.{{json,md}}")
PYEOF
exit $?
