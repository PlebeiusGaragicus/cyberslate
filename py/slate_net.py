"""
slate_net.py — App network, secrets, WebSocket, Vault/Cashu/Seeds, LLM/models, and HTTPS mixin.
"""
import json
import os
import time
from typing import Any, Callable

from slate_draw import Response, WebSocket
from slate_types import CheckResult, Model, TurnHandler, TurnRequest, log


class _AppNetMixin:
    # ---- secrets: a login the system keeps for the app (root's) and puts on its web requests; never read back ----
    def secret_set(self, name, machine, login, password=None):
        """Keep a login as NAME, for MACHINE (the host it may go to) only; PASSWORD None: the one kept stays. MACHINE "":
        removed. app.https(…, auth=NAME) sends it."""
        m = {"c": "secret_set", "name": name, "machine": machine, "login": login}
        if password is not None: m["password"] = password
        self._send(m)

    def secret_url_set(self, name, url):
        """Keep an address that is itself a secret (a calendar's private link) as NAME; "" removes it.
        app.https(None, done, secret_url=NAME) fetches it; secret_info(NAME)["url_host"] is all the app sees of it."""
        self._send({"c": "secret_url_set", "name": name, "url": url})

    def studio_origin(self, default: str = "https://api.abvstudio.net") -> str:
        """Resolve Cyberstudio's scheme://host[:port] from STUDIO_URL / LLM_URL / VOICE_URL, else DEFAULT."""
        for fn, key in (("llm.env", "STUDIO_URL"), ("voice.env", "STUDIO_URL"),
                        ("llm.env", "LLM_URL"), ("llm.env", "URL"), ("voice.env", "VOICE_URL")):
            try:
                u = (self.secret_env(fn, key) or "").strip()
            except Exception:
                u = ""
            if not u or "://" not in u:
                continue
            scheme, rest = u.split("://", 1)
            if scheme not in ("http", "https"):
                continue
            hp = rest.split("/", 1)[0].split("?", 1)[0].split("#", 1)[0]
            h = hp.split(":", 1)[0].lower()
            if not h:
                continue
            if key == "STUDIO_URL" or h == "api.abvstudio.net" or h.endswith(".ts.net") or h in ("127.0.0.1", "localhost"):
                return "%s://%s" % (scheme, hp)
        return default.rstrip("/")

    def websocket(self, url, on_message, on_close=None, on_open=None):
        """A WebSocket (ws:// or wss://, e.g. a nostr relay): on_message(text) for each message, on_close(why) once at
        its end, on_open() when connected. The app stays up while one is open (closed with the app's last screen)."""
        self._jid += 1
        w = WebSocket(self, self._jid, on_message, on_close, on_open)
        self._ws[w.id] = w
        self._send({"c": "ws_open", "id": w.id, "url": url})
        return w

    def vault(self, cmd: str, args: "dict[str, Any] | None" = None,
              cb: "Callable[[bool, dict[str, Any]], None] | None" = None) -> int:
        """Call the isolated `cyberslate-vault` helper as role `app` (core apps with `"vault": 1` only).
        CB(ok, data) runs on the app's loop with the unwrapped result dict (when ok) or error dict."""
        self._jid += 1
        j = self._jid
        if cb:
            self._vault[j] = cb
        self._send({"c": "vault", "id": j, "cmd": cmd, "args": args or {}})
        return j

    def secure(self, action: str, args: "dict[str, Any] | None" = None,
               cb: "Callable[[bool, dict[str, Any]], None] | None" = None) -> int:
        """Open a `.secure` trusted C screen (`unlock`, `init`, `restore`, `change_passphrase`,
        `backup_words`, `pay`, `pay_amount`, `pending_qr`, `add_mint`, `remove_mint`, `restore_mints`,
        `wipe`, `seeds_gen`, `seeds_show`). Core apps with `"vault": 1` only. CB(ok, data) runs on close."""
        self._jid += 1
        j = self._jid
        if cb:
            self._secure[j] = cb
        self._send({"c": "secure", "id": j, "action": action, "args": args or {}})
        return j

    def cashu_rx_start(self, mint: str, amount: int, pubkey: str, creq: str = "", port: int = 80,
                       ap: bool = True, on_event: "Callable[[dict[str, Any]], None] | None" = None) -> None:
        """Start the `nobody` Cashu offline receive HTTP server (and optionally the slate's local Wi-Fi AP)."""
        self._cashu_rx = on_event
        self._send({"c": "cashu_rx_start", "mint": mint, "amount": int(amount), "pubkey": pubkey,
                    "creq": creq, "port": int(port), "ap": 1 if ap else 0})

    def cashu_rx_stop(self) -> None:
        """Stop the Cashu offline receive server and local Wi-Fi AP."""
        self._cashu_rx = None
        self._send({"c": "cashu_rx_stop"})

    def seeds_watch_start(self, port: int = 8081,
                          on_event: "Callable[[dict[str, Any]], None] | None" = None) -> None:
        """Start the `nobody` LAN watch-only xpub upload page (`cyberslate seeds-serve`)."""
        self._seeds_watch = on_event
        self._send({"c": "seeds_watch_start", "port": int(port)})

    def seeds_watch_stop(self) -> None:
        """Stop the watch-only xpub upload server."""
        self._seeds_watch = None
        self._send({"c": "seeds_watch_stop"})

    def keep_awake(self) -> None:
        """Does nothing: an app holds the slate neither awake nor in standby (the time untouched is the owner's setting;
        a request an app has running stays a standby by itself). Kept for apps on a slate that still call it."""

    def inbox_items(self):
        """What the system handed the app (pyapp.c's pyapp_inbox), oldest first: [(path, item dict)]. File each, then
        os.unlink(path). Files sent with one (a picture) are beside it in the same folder (inbox_dir())."""
        d, out = self.inbox_dir(), []
        try: names = sorted(n for n in os.listdir(d) if n.endswith(".json"))
        except OSError: return out
        for n in names:
            p = os.path.join(d, n)
            try:
                with open(p, encoding="utf-8") as f:
                    out.append((p, json.load(f)))
            except (OSError, ValueError): log("inbox: %s unreadable, left" % n)
        return out

    def inbox_dir(self): return os.path.join(self.data, "inbox")

    def secret_env(self, file, name):
        """A URL (NAME ending in _URL) from a system key file the app's row grants it (pyapp.c's .keys), "" if none:
        where its keys go. Never a key: app.https(…, auth="keys") sends that, as the system reads it."""
        return self._ask("secret_env", [[file, name]])[0]

    def secret_info(self, name):
        """{"machine", "login", "password": 1 if one is kept} (never the password)."""
        return self._ask("secret_info", [[name]])[0]
    def set_screensaver(self, mode, picture=None):
        """The sleep screen's mode ("photo", "today", an app's id…). PICTURE: a file in app.data, copied by the system as
        the Photo mode's picture (the app can't write the system's own files)."""
        self._send({"c": "screensaver", "mode": mode, "picture": picture} if picture else {"c": "screensaver", "mode": mode})

    def preload(self, items):
        """Pictures to decode ahead, [(path, x, y, w, h), …] as they'll be drawn (at most 64): the system decodes them while
        idle, and keeps what it decoded for the app's next opens too."""
        if items: self._send({"c": "preload", "items": [[p, x, y, w, h] for p, x, y, w, h in items[:64]]})

    def idle_for(self) -> float:
        """Seconds since the last touch, key or typed word. A screen that changes by itself (pictures, a list that
        came) waits until this is a second or two, so what's under the finger doesn't move as it taps."""
        return time.monotonic() - self._input_at

    def logm(self, msg):
        """A line in the system's own log (logs/cyberslate.txt, "pyapp ID: …") as well as the app's."""
        self._send({"c": "log", "m": msg})

    def llm(self, system, user, done, stream=None):
        """One question to the Studio's model, one answer: DONE(ok, text) is called later, on this app's loop (ok False:
        text says why). STREAM: a file in the app's data folder the reply is written into while it comes (to show
        progress). Returns a job for cancel(). It is llm_turn() with one message (agentkit.run_turn is a whole chat)."""
        got: list[str] = []
        if stream:
            try: open(stream, "w").close()
            except OSError: stream = None

        def on(what, v):
            if what == "text":
                got.append(v or "")
                if stream:
                    try:
                        with open(stream, "a", encoding="utf-8") as f: f.write(v or "")
                    except OSError: pass
            elif what == "done": done(True, "".join(got).strip())
            elif what == "err": done(False, str(v or "the model didn't answer"))
            elif what == "stopped": done(False, "cancelled")
        return self.llm_turn({"model": "", "system": system, "messages": [{"role": "user", "content": user}], "effort": "high", "think": False}, on)

    def app_check(self, app_id: str, done: "Callable[[CheckResult], None]", taps: "list[tuple[float, float]] | None" = None) -> int:
        """(The app that writes apps only: app.json "builder".) Start the vibe-coded app APP_ID once with no screen, as
        opening it would, to see that it draws: DONE(result) comes later, on this app's loop. TAPS (eight at most,
        screen units) are then tapped in turn, as a finger would, and what each did is in result["taps"]. If it
        offers a sleep face, that is drawn once too (result["sleep"]). Each frame is also kept as a picture
        (FrameSummary "png": a file in this app's `data`/.checks/, replaced by the next check).
        The checked app runs on an empty data folder of the check's own, never its real one: what it shows goes to a
        model, and the taps press its buttons. Nothing it asks for besides drawing is done (no web, no AI, no toast)."""
        self._jid += 1
        j = self._jid

        def got(ok: bool, out: str) -> None:
            r: Any = None
            for line in reversed((out or "").strip().splitlines()):   # (the program's one line of JSON, its last)
                if line.startswith("{"):
                    try: r = json.loads(line)
                    except ValueError: pass
                    break
            if not isinstance(r, dict): r = {"ok": 0, "error": "The check couldn't be run (%s)" % ((out or "no answer").strip()[-200:]), "where": "", "log": ""}
            done(r)
        self._jobs[j] = got
        self._busy += 1
        self._send({"c": "app_check", "id": j, "app": app_id, "taps": [[round(x), round(y)] for x, y in (taps or [])][:8]})
        return j

    def open_app(self, app_id: str, at: str = "") -> None:
        """(Core apps / builder only.) Open APP_ID (optionally at deep-link screen AT)."""
        msg = {"c": "open_app", "app": app_id}
        if at: msg["at"] = at
        self._send(msg)

    def chat_home(self, refresh: bool = False) -> dict:
        """(Core apps only.) Assistant home snapshot: status, default model, online, chats.tsv mtime, and Blank Slate chats."""
        r = self._ask("chat_home", [[1 if refresh else 0]])[0]
        return r if isinstance(r, dict) else {"status": "", "model": "", "online": 0, "mtime": 0, "chats": []}

    def chat_open(self, sid: str = "") -> None:
        """(Core apps only.) Open Blank Slate on a fresh chat (sid empty) or take up kept chat SID."""
        msg = {"c": "chat_open"}
        if sid: msg["id"] = sid
        self._send(msg)

    def open_model_default(self) -> None:
        """(Core apps only.) Open the system Default model picker."""
        self._send({"c": "open_model_default"})

    def wifi_scan(self, freqs: str = "") -> int:
        """(Core apps only.) Ask cyberslate-netd to scan all channels (freqs="") or comma-separated MHz frequencies.
        Returns 0 if started, 1 if a scan is already running, -1 if Wi-Fi is off/unavailable."""
        v = self._ask("wifi_scan", [[freqs]])[0]
        return int(v) if isinstance(v, (int, float)) else -1

    def wifi_heard(self, bssids: "list[str] | None" = None) -> "tuple[str, list[dict]]":
        """(Core apps only.) Ask cyberslate-netd for recently heard APs (or specific BSSIDs with TSF).
        Returns (connected_ssid, [{"bssid", "ssid", "freq", "level", "age", "tsf"}, ...])."""
        csv = ",".join(bssids) if bssids else ""
        r = self._ask("wifi_heard", [[csv]])[0]
        if not isinstance(r, dict):
            return "", []
        return str(r.get("ssid") or ""), list(r.get("bss") or [])

    def working(self, why: str = "") -> None:
        """(Core apps only.) Mark active foreground work in progress so standby does not sleep mid-operation."""
        self._send({"c": "working", "why": why})

    def helper_start(self, name: str, on_line: "Callable[[str | None, bool, bool], None]") -> None:
        """(Core apps only.) Start a persistent sidecar helper (e.g. 'bitchat') that outlives individual screens."""
        self._helpers[name] = on_line
        self._send({"c": "helper", "name": name, "op": "start"})

    def helper_send(self, name: str, line: str) -> None:
        """Send one line to a running persistent sidecar helper."""
        self._send({"c": "helper", "name": name, "op": "send", "line": line})

    def helper_stop(self, name: str) -> None:
        """Stop a running persistent sidecar helper."""
        self._helpers.pop(name, None)
        self._send({"c": "helper", "name": name, "op": "stop"})

    def helper_wipe(self, name: str) -> None:
        """Stop and wipe identity state of a sidecar helper."""
        self._send({"c": "helper", "name": name, "op": "wipe"})

    def wnkit(self, op: str, line: str = "") -> None:
        """(Core apps only.) Control wnkit sidecar ('start' | 'stop' | 'cmd')."""
        msg = {"c": "wnkit", "op": op}
        if line: msg["line"] = line
        self._send(msg)

    def wnkit_read(self, name: str) -> "str | None":
        """(Core apps only.) Read $WNKIT_RUN/NAME or None if absent."""
        v = self._ask("wnkit_read", [[name]])[0]
        return str(v) if isinstance(v, str) else None

    def messages_conf(self) -> dict:
        """(Core apps only.) Read config/messages.conf: {'proto': str, 'bitchat': 0|1}."""
        r = self._ask("messages_conf", [[]])[0]
        return r if isinstance(r, dict) else {"proto": "", "bitchat": 0}

    def messages_conf_set(self, *, proto: "str | None" = None, bitchat: "bool | None" = None) -> None:
        """(Core apps only.) Update config/messages.conf."""
        msg: dict[str, Any] = {"c": "messages_conf_set"}
        if proto is not None: msg["proto"] = proto
        if bitchat is not None: msg["bitchat"] = 1 if bitchat else 0
        self._send(msg)

    def open_book(self, file: str = "", title: str = "", quote: str = "", chapter: str = "", *,
                  author: str = "", cover: str = "", listen: int = 0) -> None:
        """(Core apps only.) Open a DRM-free EPUB/ebook from the library or app.data in Books, optionally jumping to
        QUOTE/CHAPTER or opening in Listen mode with AUTHOR and COVER metadata."""
        msg = {"c": "open_book", "file": file, "title": title, "quote": quote, "chapter": chapter}
        if author: msg["author"] = author
        if cover: msg["cover"] = cover
        if listen: msg["listen"] = int(listen)
        self._send(msg)

    def book_prepare(self, rel: str, done: "Callable[[bool, dict], None]") -> int:
        """(Core apps only.) Ingest device book REL via reader-ingest and pack meta/toc/ch into app.data/prepared/<sha>.tgz."""
        self._jid += 1
        j = self._jid

        def got(ok, out):
            info: dict[str, Any] = {}
            if ok:
                for line in (out or "").splitlines():
                    if "=" in line:
                        k, v = line.split("=", 1)
                        info[k.strip()] = v.strip()
            else:
                r = out or ""
                idx = r.find("REFUSED: ")
                info["error"] = ("Our reader can't open this book: " + r[idx + 9:].splitlines()[0]) if idx >= 0 else (r.strip()[-200:] or "Couldn't prepare this book")
            done(bool(ok and info.get("sha") and info.get("tgz")), info)

        self._jobs[j] = got
        self._busy += 1
        self._send({"c": "book_prepare", "id": j, "rel": rel})
        return j

    def paper_info(self, ids: "list[str]") -> dict:
        """(Core apps only.) Query Reader cache + Blank Slate chat history for arXiv IDs."""
        if not ids:
            return {}
        r = self._ask("paper_info", [list(ids[:60])])[0]
        return r if isinstance(r, dict) else {}

    def paper_ingest(self, arxiv_id: str, info_rel: str, html_rel: str, done: "Callable[[bool, str], None]") -> int:
        """(Core apps only.) Run cyberslate paper-ingest on metadata/HTML files in app.data."""
        self._jid += 1
        j = self._jid
        self._jobs[j] = done
        self._busy += 1
        msg = {"c": "paper_ingest", "id": j, "arxiv": arxiv_id, "info": info_rel}
        if html_rel:
            msg["html"] = html_rel
        self._send(msg)
        return j

    def paper_open(self, arxiv_id: str = "", title: str = "", mode: str = "read", sid: str = "") -> None:
        """(Core apps only.) Open ingested arXiv paper in Books ('read'), start a chat ('chat'), or reopen a chat ('take')."""
        msg = {"c": "paper_open", "mode": mode}
        if arxiv_id: msg["arxiv"] = arxiv_id
        if title: msg["title"] = title
        if sid: msg["sid"] = sid
        self._send(msg)

    def open_providers(self) -> None:
        """(Core apps only.) Open Settings › Providers so the user can enter or LocalSend an API key."""
        self._send({"c": "open_providers"})

    def add_audiobook(self, file: str, name: str) -> str:
        """Hand an audio file the app made to Audiobooks, as a book of its own: FILE, a bare name at the top of the
        app's data folder (an .m4a, .m4b, .mp3 or .mp4), is moved to AUDIOBOOKS/<the app's name>/NAME/NAME.ext (no app
        can write there itself) and the library looks again. Its title, author, cover and chapters are the file's own
        tags (an M4A's ©nam, ©ART, covr, chpl: YouTube's m4a.py writes them). Returns the book's file's path, or ""
        (not an audio file there, or it couldn't be moved: the app's log says why). The file is gone from the data
        folder once it worked; the book is the user's from then on (removed in Audiobooks)."""
        return str(self._ask("add_audiobook", [[file, name]])[0] or "")

    def app_free(self, app_id: str) -> bool:
        """True if a new vibe-coded app may take this id: a lowercase word no app has and no folder of the slate's."""
        return bool(self._ask("app_free", [[app_id]])[0])

    def llm_turn(self, req: TurnRequest, on: TurnHandler) -> int:
        """One request to a model, streamed: returns a job at once (cancel(job) stops it). agentkit.run_turn is the
        whole conversation on top of this (the tool loop, the chat's file); this is one request.
        REQ: {"model": an id from models() ("": the endpoint's default), "system": text, "messages": [...], "tools":
        [{"name", "description", "input_schema"}], "effort": "none|low|medium|high|xhigh|max", "max_tokens": n,
        "think": True (its thinking, summarised, as "think" events), "cache": True}. The messages are in one shape
        for every model, Anthropic's: {"role": "user"|"assistant", "content": text or a list of blocks
        ({"type": "text", "text"}, {"type": "tool_use", "id", "name", "input"}, {"type": "tool_result",
        "tool_use_id", "content"})}. Send a conversation back as it was, appended to and never rewritten: a model's
        thinking blocks are valid only while everything before them is unchanged.
        ON(what, v), on this app's loop: "text" (a piece of the answer), "think" (a piece of its thinking), "status"
        (percent of a long prompt read), "tool" ({"id", "name", "input"}: it asks for a tool), "usage" ({"in", "out",
        "cached", "context"} tokens), "message" (the whole answer, {"role": "assistant", "content": [...]}: append
        it to the conversation as it is), then one of "done" (why it ended: "end_turn", "tool_use": answer with
        tool_result blocks and ask again, "max_tokens", "refusal"), "err" (a sentence), "stopped" (cancelled).
        The keys are the system's: the app never sees them. The app stays up, and the slate awake, while one runs."""
        self._jid += 1
        j = self._jid
        jd = os.path.join(self.data, ".jobs")
        os.makedirs(jd, exist_ok=True)
        path = os.path.join(jd, "%d.turn.json" % j)
        with open(path, "w", encoding="utf-8") as f: json.dump(req, f, ensure_ascii=False)
        self._turns[j] = on
        self._busy += 1
        self._send({"c": "llm_turn", "id": j, "req": path})
        log("turn %d: asked (%s, %d messages, %d tools)" % (j, req.get("model") or "the default model", len(req.get("messages", [])),
                                                             len(req.get("tools") or [])))
        return j

    def models(self, done: Callable[[list[Model]], None]) -> None:
        """The models llm_turn can ask: DONE([{"id", "name", "context" (tokens; 0: not said), "efforts" (a list; []: it
        doesn't think; None: not said), "default_effort", "provider": "claude"|"endpoint"}]), from the system's kept
        list (asked for again from the server at most every ten minutes: the next call has it)."""
        self._jid += 1
        self._models[self._jid] = done
        self._send({"c": "models", "id": self._jid})

    # ---- the web (the system's TLS: the app's Python has sockets but no ssl) ----
    def https(self, url, done, method="GET", headers=None, body=None, save=None, timeout=30, max_bytes=16 << 20, auth=None, want=None,
              secret_url=None, key_in=None, public=False):
        """Fetch URL (https:// or http://) without blocking: DONE(resp) comes later, on this app's loop, with a
        Response (resp.ok: a 2xx answer came whole; resp.status, resp.type, resp.data (bytes), resp.text, resp.json(),
        resp.error: why not). HEADERS: {name: value}; BODY: str, bytes or a dict/list (sent as JSON); SAVE: a path in
        the app's data folder the answer is put in (whole, or not at all) instead of resp.data, for big ones.
        Redirects are followed. The system runs it as nobody, at most TIMEOUT seconds; cancel(job) stops it. AUTH: the
        name of a login kept by secret_set, sent (Basic) to its machine only; one the server refused (401) isn't sent
        again until it's set anew (resp.refused). WANT: the response's headers to bring (["ETag"]: resp.headers["etag"]).
        SECRET_URL: fetch the address kept by secret_url_set under that name (URL None). AUTH "keys": the system key
        this app is granted, as Bearer; with KEY_IN "body", put where BODY says {{KEY}} instead (a service that takes
        its key in the body), and only to the grant's hosts. AUTH "search": the system's web search key, to the search
        service alone (web.py's search uses it; every app may). PUBLIC: for an address a model chose (or a page chose
        for it): https only, and only the public internet is reached, at every redirect: never this slate or a
        machine of the home network ("Not a public address…" is the error)."""
        self._jid += 1
        j = self._jid
        jd = os.path.join(self.data, ".jobs")
        os.makedirs(jd, exist_ok=True)
        req = {"method": method, "url": url, "headers": [[str(k), str(v)] for k, v in (headers or {}).items()],
               "out": save or os.path.join(jd, "%d.body" % j), "max": int(max_bytes), "timeout": int(timeout * 1000)}
        if auth: req["auth"] = auth
        if want: req["want"] = list(want)
        if secret_url: req["secret_url"], req["url"] = secret_url, ""
        if key_in: req["key_in"] = key_in
        if public: req["public"] = 1
        url = url or "(%s)" % secret_url
        if isinstance(body, (dict, list)): body = json.dumps(body)
        if isinstance(body, bytes):
            req["body_file"] = os.path.join(jd, "%d.send" % j)
            with open(req["body_file"], "wb") as f: f.write(body)
        elif body is not None: req["body"] = str(body)
        with open(os.path.join(jd, "%d.json" % j), "w") as f: json.dump(req, f)
        t0 = time.monotonic()

        def got(ok, out):
            r = Response(url, save)
            if ok:
                try: m = json.loads(out)
                except ValueError: m = {}
                r.status, r.type, r.url = m.get("status", 0), m.get("type", ""), m.get("url", url)
                r.refused = bool(m.get("refused"))
                r.headers = m.get("headers") or {}
                r.ok = 200 <= r.status < 300
                if not save:
                    try:
                        with open(req["out"], "rb") as f: r.data = f.read()
                    except OSError: pass
                if not r.ok: r.error = "HTTP %d" % r.status
            else: r.error = out.strip() or "failed"
            for k in ("body_file",) + (() if save else ("out",)):
                try: req.get(k) and os.unlink(req[k])
                except OSError: pass
            log("https %d: %s %s → %s (%d bytes, %.2f s)" % (j, method, url[:120], r.status if ok else r.error,
                                                            len(r.data), time.monotonic() - t0))
            done(r)
        self._jobs[j] = got
        self._busy += 1
        self._send({"c": "https", "id": j, "req": os.path.join(jd, "%d.json" % j)})
        return j

