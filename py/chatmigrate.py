"""
chatmigrate.py — the C chat's conversations into Blank Slate's (device/migrations/013-blankslate-chats.sh; tests:
tests/chat-migrate-test.py). Usage: python3 -I chatmigrate.py CHATS_DIR BLANKSLATE_DATA SDK_DIR
"""
import json, os, re, shutil, sys, time

chats, data, sdk = sys.argv[1], sys.argv[2], sys.argv[3]
sys.path.insert(0, sdk)
import sessionlog   # noqa: E402

STAMP = re.compile(r"^\d{4}-\d{2}-\d{2}-\d{6}$")
SET_KEYS = {"model": "model", "thinking": "thinking", "mode": "mode", "bookmode": "bookmode"}


def read(p):
    try: return open(p, encoding="utf-8", errors="replace").read()
    except OSError: return ""


def convert(base):
    """chats/BASE.jsonl and its sidecars → (turns, llm_hist, source, settings), or None if it holds no question."""
    turns, hist = [], []
    os.makedirs(os.path.join(data, "audio"), exist_ok=True)
    for line in read(base + ".jsonl").splitlines():
        try: m = json.loads(line)
        except ValueError: continue
        if not isinstance(m, dict): continue
        role, c = m.get("role"), m.get("content")
        c = c if isinstance(c, str) else ""
        if role == "user":
            if m.get("audio") and m.get("pending"):   # a clip still waiting for its words
                fn = os.path.basename(str(m["audio"]))
                src = os.path.join(chats, "audio", fn)
                if os.path.isfile(src) and not os.path.exists(os.path.join(data, "audio", fn)): shutil.copy2(src, os.path.join(data, "audio", fn))
                turns.append({"role": "user", "text": "", "audio": fn, "secs": int(m.get("secs") or 1), "pending": True})
                continue
            shown = m.get("shown") if isinstance(m.get("shown"), str) else c
            shown = re.sub(r"\s*\(Local time:[^)]*\)\s*$", "", shown).strip()
            if not shown: continue
            if m.get("unsent"):
                turns.append({"role": "user", "text": shown, "unsent": True})
                continue
            turns.append({"role": "user", "text": shown})
            hist.append({"role": "user", "content": c or shown})
        elif role == "assistant":
            calls = m.get("tool_calls") if isinstance(m.get("tool_calls"), list) else []
            for tc in calls:
                fn = (tc.get("function") or {}) if isinstance(tc, dict) else {}
                name = str(fn.get("name") or "")
                if name: turns.append({"role": "tool", "icon": "search" if name in ("grep", "search", "web_search") else "doc", "text": name.replace("_", " ")})
            if c.strip(): turns.append({"role": "assistant", "text": c.strip()})
            h = {"role": "assistant", "content": c}
            if calls: h["tool_calls"] = calls
            if c.strip() or calls: hist.append(h)
        elif role == "tool":
            hist.append({"role": "tool", "tool_call_id": str(m.get("tool_call_id") or ""), "content": c})
    if not sessionlog.has_user_turn(turns): return None
    src = {}
    items = []
    for line in read(base + ".book").splitlines():
        d, _, title = line.partition("\t")
        if d.strip(): items.append({"about": os.path.basename(d.strip().rstrip("/")), "title": title.strip()})
    if items: src = {"key": "about:" + items[0]["about"], "about": items[0]["about"], "title": items[0]["title"], "items": items[:4]}
    seed = read(base + ".src").strip()
    if seed: src["key"] = seed
    settings = {}
    for line in read(base + ".set").splitlines():
        k, _, v = line.partition("=")
        k, v = k.strip(), v.strip()
        if k in SET_KEYS and v and v != "default": settings[SET_KEYS[k]] = v
        if k == "short_replies" and v in ("1", "on", "yes"): settings["terse"] = True
    return turns, hist, src or None, settings


def main():
    sdir = sessionlog.sessions_dir(data)
    n = kept = 0
    cur_ino = os.stat(os.path.join(chats, "current.jsonl")).st_ino if os.path.isfile(os.path.join(chats, "current.jsonl")) else -1
    for name in sorted(os.listdir(chats)):
        if not name.endswith(".jsonl") or not STAMP.match(name[:-6]): continue
        sid, base = name[:-6], os.path.join(chats, name[:-6])
        if os.path.exists(os.path.join(sdir, sid + ".json")): kept += 1; continue
        got = convert(base)
        if not got: continue
        turns, hist, src, settings = got
        t0 = time.mktime(time.strptime(sid, "%Y-%m-%d-%H%M%S"))
        t1 = max(t0, os.path.getmtime(base + ".jsonl"))
        sessionlog.archive_session(data, turns, [], started=t0, ended=t1, source=src, session_id=sid, llm_hist=hist, settings=settings)
        n += 1
    held = os.path.join(data, "held.json")
    cur = os.path.join(chats, "current")
    if cur_ino >= 0 and not os.path.exists(held) and not any(   # (the chat open, unless it is a filed one under its other name)
            os.stat(os.path.join(chats, f)).st_ino == cur_ino for f in os.listdir(chats) if f.endswith(".jsonl") and f != "current.jsonl"):
        got = convert(cur)
        if got:
            turns, hist, src, settings = got
            now = os.path.getmtime(cur + ".jsonl")
            d = {"topic": sessionlog.topic_of(turns), "started": now, "updated": now, "continuous": False, "turns": turns,
                 "llm_hist": hist[-80:], "visuals": [], "active_vis": None}
            if src: d["source"] = src
            if settings: d["settings"] = settings
            with open(held + ".tmp", "w", encoding="utf-8") as f: json.dump(d, f)
            os.replace(held + ".tmp", held)
            sessionlog.index_put(data, sessionlog.HELD, now, turns, [], src)
            print("blankslate: the open chat is its held chat")
    print("blankslate: %d chats brought over, %d there already" % (n, kept))


main()
