"""
bitchat.py — Bitchat Bluetooth mesh chat (sandboxed Python port of src/apps/messages/app_bitchat.c)
over the persistent sidecar helper bridge (app.helper_start("bitchat", ...)).
"""
from __future__ import annotations

import os
import random
import time
from datetime import datetime
from typing import Any

import kit
from slate import (
    App, Screen, Draw, Ev,
    SANS, SEMI, BOLD, LEFT, CENTRE, RIGHT,
    BLACK, DARK, GRAY, LIGHT, PALE, WHITE,
    DW, DH, MARGIN, HEADER_H, KB_TOP, HOT_BACK,
    RD_FAST, RD_FULL,
)

HOT_SEND = 7300
HOT_STATUS = 7301
HOT_NAME = 7302
HOT_SAVE = 7303
HOT_TITLE = 7304
HOT_SWITCH = 7305
HOT_PEER0 = 7400

CHIP_H = 60.0   # >= 60 design units touch target
MAX_MSGS = 300


def _unesc(s: str) -> str:
    out, i = [], 0
    while i < len(s):
        if s[i] == "\\" and i + 1 < len(s):
            i += 1
            out.append("\n" if s[i] == "n" else "\t" if s[i] == "t" else s[i])
        else:
            out.append(s[i])
        i += 1
    return "".join(out)


def _esc(s: str) -> str:
    return s.replace("\\", "\\\\").replace("\n", "\\n").replace("\t", "\\t").replace("\r", "")


def _fmt_time_ms(tms: int) -> str:
    if tms <= 0:
        return ""
    return datetime.fromtimestamp(tms / 1000.0).strftime("%I:%M %p").lstrip("0")


class BitchatState:
    def __init__(self, app: App):
        self.app = app
        self.peers: dict[str, dict[str, Any]] = {}
        self.peer_order: list[str] = []
        self.msgs: list[dict[str, Any]] = []
        self.me_id = ""
        self.me_fp = ""
        self.nick = "CyberSlate"
        self.link_state = "starting"
        self.helper_dead = False
        self.wiping = False
        self.demo = False
        self.started = False
        self.dm_peer = ""

    def load_nick(self) -> None:
        try:
            with open(os.path.join(self.app.data, "bitchat.conf"), encoding="utf-8") as f:
                for line in f:
                    if line.startswith("nick="):
                        v = line[5:].strip()
                        if v:
                            self.nick = v[:48]
        except OSError:
            pass

    def save_nick(self, nk: str) -> None:
        nk = nk.strip()[:48] or "CyberSlate"
        self.nick = nk
        with open(os.path.join(self.app.data, "bitchat.conf"), "w", encoding="utf-8") as f:
            f.write("nick=%s\n" % nk)
        if self.started and not self.demo:
            self.app.helper_send("bitchat", "nick\t" + _esc(nk))

    def _peer(self, pid: str, make: bool = True) -> dict[str, Any] | None:
        if pid in self.peers:
            return self.peers[pid]
        if not make:
            return None
        p = {"id": pid, "nick": pid[:8], "fp": "", "direct": 0, "secure": 0,
             "unread": 0, "here": 0, "securing": 0, "trust": 0}
        self.peers[pid] = p
        self.peer_order.append(pid)
        return p

    def shown_nick(self, pid: str, nk: str) -> str:
        for oid, op in self.peers.items():
            if oid != pid and op["nick"].lower() == nk.lower():
                return "%s#%s" % (nk, pid[:4])
        return nk

    def nearby_count(self) -> int:
        return sum(1 for p in self.peers.values() if p.get("here"))

    def start(self) -> None:
        self.load_nick()
        self.demo = os.environ.get("CYBERSLATE_BC_DEMO") is not None
        if self.demo:
            if not self.msgs:
                self._demo_fill()
            return
        if self.started or self.wiping:
            return
        self.helper_dead = False
        self.link_state = "starting"
        self.started = True
        self.app.helper_start("bitchat", self.on_helper)
        self.app.helper_send("bitchat", "nick\t" + _esc(self.nick))

    def stop(self) -> None:
        if self.started:
            self.app.helper_stop("bitchat")
            self.started = False

    def wipe(self) -> None:
        self.peers.clear()
        self.peer_order.clear()
        self.msgs.clear()
        self.me_id = self.me_fp = ""
        if self.demo:
            return
        self.wiping = True
        self.started = False
        self.app.helper_wipe("bitchat")

    def _add_msg(self, m: dict[str, Any]) -> None:
        self.msgs.append(m)
        if len(self.msgs) > MAX_MSGS:
            self.msgs.pop(0)

    def on_helper(self, line: str | None, eof: bool, wiped: bool) -> None:
        if wiped:
            self.wiping = False
            self.start()
            if self.app.visible:
                self.app.redraw(RD_FAST)
            return
        if eof:
            self.started = False
            self.helper_dead = True
            self.link_state = "stopped"
            if self.app.visible:
                self.app.redraw(RD_FAST)
            return
        if not line:
            return
        f = line.split("\t")
        cmd = f[0]
        if cmd == "state" and len(f) >= 2:
            self.link_state = f[1]
        elif cmd == "me" and len(f) >= 3:
            self.me_id, self.me_fp = f[1], f[2]
        elif cmd == "peer" and len(f) >= 6:
            p = self._peer(f[1], True)
            if p:
                p["nick"] = _unesc(f[2]) or f[1][:8]
                p["here"] = int(f[3]) if f[3].isdigit() else 1
                p["direct"] = int(f[4]) if f[4].isdigit() else 0
                p["secure"] = int(f[5]) if f[5].isdigit() else 0
                if len(f) >= 7: p["fp"] = f[6]
                if len(f) >= 8 and f[7].isdigit(): p["trust"] = int(f[7])
        elif cmd == "gone" and len(f) >= 2:
            p = self._peer(f[1], False)
            if p: p["here"] = 0
        elif cmd == "msg" and len(f) >= 5:
            # msg\tFROM\tNICK\tMID\tTEXT
            self._add_msg({
                "chan": "", "from": f[1], "nick": _unesc(f[2]), "mid": f[3],
                "text": _unesc(f[4]), "t": int(time.time() * 1000), "mine": False, "state": "p", "read_sent": 1,
            })
        elif cmd == "dm" and len(f) >= 5:
            p = self._peer(f[1], True)
            if p and self.dm_peer != f[1]:
                p["unread"] += 1
            self._add_msg({
                "chan": f[1], "from": f[1], "nick": _unesc(f[2]), "mid": f[3],
                "text": _unesc(f[4]), "t": int(time.time() * 1000), "mine": False, "state": "d", "read_sent": 0,
            })
        elif cmd in ("sent", "delivered", "read", "unsent") and len(f) >= 2:
            mid = f[1]
            st_ch = {"sent": "p", "delivered": "d", "read": "r", "unsent": "f"}[cmd]
            for m in reversed(self.msgs):
                if m.get("mid") == mid:
                    m["state"] = st_ch
                    break
        if self.app.visible:
            self.app.redraw(RD_FAST)

    def send_text(self, chan: str, text: str) -> None:
        text = text.strip()
        if not text:
            return
        mid = "%x%x" % (int(time.time() * 1000), random.getrandbits(20))
        self._add_msg({
            "chan": chan, "from": self.me_id, "nick": self.nick, "mid": mid,
            "text": text, "t": int(time.time() * 1000), "mine": True,
            "state": "d" if self.demo else "s", "read_sent": 1,
        })
        if not self.demo and self.started:
            if chan:
                self.app.helper_send("bitchat", "dm\t%s\t%s\t%s" % (chan, mid, _esc(text)))
            else:
                self.app.helper_send("bitchat", "say\t%s\t%s" % (mid, _esc(text)))

    def _demo_fill(self) -> None:
        now = int(time.time() * 1000)
        self.link_state = "ready"
        self.me_id = "c50123456789abcd"
        self.me_fp = "4f8a21c09e33b710"
        p1 = self._peer("a1b2c3d4e5f60708", True)
        p1.update({"nick": "Ines", "here": 1, "direct": 1, "secure": 1, "trust": 1, "fp": "9b12a7e41103c58d"})
        p2 = self._peer("1122334455667788", True)
        p2.update({"nick": "Tamsin", "here": 1, "direct": 0, "secure": 0})
        self.dm_peer = p1["id"]
        self.msgs = [
            {"chan": "", "from": p1["id"], "nick": "Ines", "mid": "m1", "text": "Ferry just docked at pier four.",
             "t": now - 240000, "mine": False, "state": "p", "read_sent": 1},
            {"chan": "", "from": self.me_id, "nick": self.nick, "mid": "m2", "text": "Heading down in five minutes.",
             "t": now - 120000, "mine": True, "state": "p", "read_sent": 1},
            {"chan": p1["id"], "from": p1["id"], "nick": "Ines", "mid": "d1", "text": "Bring the spare lantern key?",
             "t": now - 90000, "mine": False, "state": "d", "read_sent": 1},
            {"chan": p1["id"], "from": self.me_id, "nick": self.nick, "mid": "d2", "text": "Already in my pocket.",
             "t": now - 30000, "mine": True, "state": "r", "read_sent": 1},
        ]


def _draw_header_pill(d: Draw, app: App, title: str, right_label: str | None = None, right_hot: int = 0) -> float:
    d.header("", right_label, right_hot)
    tw = app.text_w(BOLD, 14.0, title) + 46.0
    pw = min(DW - 380.0, max(160.0, tw))
    px, py, ph = 84.0, 16.0, 56.0
    d.round_frame(px, py, pw, ph, ph / 2.0, 2.2, BLACK)
    d.text_box(BOLD, 13.5, px + 16, py, pw - 44, ph, LEFT, BLACK, title)
    # Down chevron
    cx, cy = px + pw - 22, py + ph / 2.0
    d.line(cx - 7, cy - 3, cx, cy + 4, 2.8, BLACK)
    d.line(cx, cy + 4, cx + 7, cy - 3, 2.8, BLACK)
    d.hot(HOT_SWITCH, px, py, pw, ph, ph / 2.0)
    return px + pw


class BitchatScreen(Screen):
    name = "bitchat"

    def __init__(self, app: App, dm_peer: str = ""):
        super().__init__(app)
        self.dm_peer = dm_peer
        self.text = ""
        self.taps: list[float] = []

    def enter(self) -> None:
        st: BitchatState = self.app.bc
        st.start()
        if self.dm_peer:
            st.dm_peer = self.dm_peer
            p = st.peers.get(self.dm_peer)
            if p: p["unread"] = 0
            for m in st.msgs:
                if m["chan"] == self.dm_peer and not m["mine"] and not m.get("read_sent"):
                    m["read_sent"] = 1
                    if st.started and not st.demo:
                        self.app.helper_send("bitchat", "read\t%s\t%s" % (self.dm_peer, m["mid"]))
        if os.environ.get("CYBERSLATE_BC_WIPE") and not self.dm_peer:
            self.app.after(0.05, lambda: self._ask_wipe(None))

    def _status_line(self) -> str:
        st: BitchatState = self.app.bc
        if st.wiping: return "Wiping\u2026"
        if st.link_state == "no_helper": return "Bitchat helper not installed on this slate"
        if st.helper_dead or st.link_state == "error": return "Mesh offline \u00b7 tap to restart"
        if st.link_state == "starting": return "Starting Bluetooth mesh\u2026"
        n = st.nearby_count()
        return ("%d nearby" % n) if n else "Listening for nearby phones\u2026"

    def _ask_wipe(self, e: Ev | None) -> None:
        kit.Confirm.ask(self.app, e, "Wipe Bitchat identity?",
                        "Forgets all messages, peers and generates a new key.",
                        lambda: (self.app.bc.wipe(), self.app.redraw(RD_FAST)), yes="Wipe")

    def draw(self, d: Draw) -> None:
        st: BitchatState = self.app.bc
        d.clear(WHITE)
        if not self.dm_peer:
            r = _draw_header_pill(d, self.app, "Bitchat") + 8.0
            d.hot_plain(HOT_TITLE, r, 0, max(40.0, DW - 260 - r), HEADER_H)
        else:
            p = st.peers.get(self.dm_peer)
            title = st.shown_nick(self.dm_peer, p["nick"]) if p else self.dm_peer[:8]
            d.header(title)
            d.hot_plain(HOT_TITLE, 84, 0, 320, HEADER_H)

        y = HEADER_H + 8.0
        if not self.dm_peer:
            # Status + nickname
            d.text_box(SANS, 9.0, MARGIN, y, DW * 0.55, 38, LEFT, DARK, self._status_line())
            if not st.wiping and (st.helper_dead or st.link_state == "error"):
                d.hot_plain(HOT_STATUS, MARGIN, y, DW * 0.5, 38)
            nm_lbl = "You: " + st.nick + " \u203a"
            mw = min(320.0, self.app.text_w(SEMI, 9.2, nm_lbl) + 20.0)
            d.text_box(SEMI, 9.2, DW - MARGIN - mw, y, mw, 38, RIGHT, BLACK, nm_lbl)
            d.hot_plain(HOT_NAME, DW - MARGIN - mw - 10, y, mw + 20, 42)
            y += 44.0
            # Nearby peer chips (CHIP_H = 60)
            x = MARGIN
            shown_peers = [pid for pid in st.peer_order if st.peers[pid].get("here") or st.peers[pid].get("unread")]
            if shown_peers:
                for idx, pid in enumerate(shown_peers[:6]):
                    p = st.peers[pid]
                    lbl = st.shown_nick(pid, p["nick"]) + ((" (%d)" % p["unread"]) if p["unread"] else "")
                    cw = min(220.0, self.app.text_w(SEMI, 9.2, lbl) + 34.0)
                    if x + cw > DW - MARGIN:
                        break
                    if p.get("unread"):
                        d.round_rect(x, y, cw, CHIP_H, CHIP_H / 2.0, BLACK)
                    else:
                        d.round_frame(x, y, cw, CHIP_H, CHIP_H / 2.0, 2.0, BLACK)
                    d.text_box(SEMI, 9.2, x, y, cw, CHIP_H, CENTRE, WHITE if p.get("unread") else BLACK, lbl)
                    d.hot(HOT_PEER0 + idx, x, y, cw, CHIP_H, CHIP_H / 2.0)
                    x += cw + 12.0
                y += CHIP_H + 10.0
            d.hline(MARGIN, DW - MARGIN, y, 1.2, LIGHT)
            y += 8.0
        else:
            p = st.peers.get(self.dm_peer)
            sub = ("Noise encrypted" + ((" \u00b7 " + p["fp"][:12]) if p and p.get("fp") else "")) if (p and p.get("secure")) else "Securing Noise session on first message"
            d.text_box(SANS, 8.6, MARGIN, y, DW - 2 * MARGIN, 34, LEFT, DARK, sub)
            y += 38.0
            d.hline(MARGIN, DW - MARGIN, y, 1.2, LIGHT)
            y += 8.0

        # Message list (bottom-aligned above input box)
        bot = (KB_TOP if self.app.kb else DH) - 96.0
        chan_msgs = [m for m in st.msgs if m["chan"] == self.dm_peer]
        if not chan_msgs:
            d.text_box(SANS, 10.5, MARGIN, y + 60, DW - 2 * MARGIN, 44, CENTRE, GRAY,
                       "Private messages are end-to-end encrypted." if self.dm_peer else "No public messages yet.")
        else:
            my = bot - 12.0
            maxw = DW - 2 * MARGIN - 110.0
            for m in reversed(chan_msgs):
                lines = max(1, self.app.text_lines(SANS, 9.5, maxw - 32, m["text"]))
                bh = lines * self.app.line_h(SANS, 9.5) + 22.0
                meta_h = 26.0
                if my - bh - meta_h < y:
                    break
                my -= (bh + meta_h + 10.0)
                if m["mine"]:
                    bw = min(maxw, max(120.0, self.app.text_w(SANS, 9.5, m["text"]) + 36.0))
                    bx = DW - MARGIN - bw
                    d.round_rect(bx, my, bw, bh, 18, PALE)
                    d.round_frame(bx, my, bw, bh, 18, 1.5, BLACK)
                    d.text_wrap(SANS, 9.5, bx + 16, my + 10, bw - 32, lines + 1, 0, LEFT, BLACK, m["text"])
                    st_lbl = {"s": "Sending\u2026", "d": "Delivered", "r": "Read", "f": "Not sent"}.get(m["state"], "")
                    foot = " \u00b7 ".join(x for x in (_fmt_time_ms(m["t"]), st_lbl) if x)
                    d.text_box(SANS, 8.0, bx, my + bh + 2, bw, 24, RIGHT, GRAY, foot)
                else:
                    if not self.dm_peer:
                        d.text_box(SEMI, 8.5, MARGIN, my, maxw, 24, LEFT, DARK, m["nick"])
                        by_ = my + 24.0
                    else:
                        by_ = my
                    d.text_wrap(SANS, 9.5, MARGIN, by_, maxw, lines + 1, 0, LEFT, BLACK, m["text"])
                    d.text_box(SANS, 8.0, MARGIN, by_ + bh - 12, maxw, 24, LEFT, GRAY, _fmt_time_ms(m["t"]))

        # Reply editor + Send
        ed_y = (KB_TOP if self.app.kb else DH) - 82.0
        send_w = 132.0
        ed_w = DW - 2 * MARGIN - send_w - 14.0
        d.round_frame(MARGIN, ed_y, ed_w, 64, 14, 2.0, BLACK)
        with d.when("empty"):
            d.text_box(SANS, 10.5, MARGIN + 14, ed_y, ed_w - 28, 64, LEFT, GRAY,
                       "Private message" if self.dm_peer else "Message everyone nearby")
        d.editor("bc_msg", MARGIN + 14, ed_w - 28, 10.5, ed_y + 12, ed_y + 56, ed_y + 56,
                 kb=self.app.kb, text=self.text, single=True)
        d.button(HOT_SEND, DW - MARGIN - send_w, ed_y, send_w, 64, "Send", 1 if self.text.strip() else 0)

    def event(self, e: Ev) -> None:
        if e.text is not None:
            self.text = e.text
        if e.type == "enter":
            self.app.bc.send_text(self.dm_peer, self.text)
            self.text = ""
            self.app.redraw(RD_FAST)
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
            return
        if e.hot == HOT_SWITCH and not self.dm_peer:
            self.app.open_menu("bitchat")
            return
        if e.hot == HOT_TITLE:
            now = time.monotonic()
            self.taps = [t for t in self.taps if now - t < 0.7] + [now]
            if len(self.taps) >= 3:
                self.taps = []
                self._ask_wipe(e)
            return
        if e.hot == HOT_SEND and self.text.strip():
            self.app.bc.send_text(self.dm_peer, self.text)
            self.text = ""
            self.app.redraw(RD_FAST)
            return
        if e.hot == HOT_NAME and not self.dm_peer:
            self.app.push(BitchatNameScreen)
            return
        if e.hot == HOT_STATUS:
            self.app.bc.helper_dead = False
            self.app.bc.start()
            self.app.redraw(RD_FAST)
            return
        if not self.dm_peer and e.hot >= HOT_PEER0:
            shown_peers = [pid for pid in self.app.bc.peer_order if self.app.bc.peers[pid].get("here") or self.app.bc.peers[pid].get("unread")]
            idx = e.hot - HOT_PEER0
            if 0 <= idx < len(shown_peers):
                self.app.push(BitchatScreen, shown_peers[idx])


class BitchatNameScreen(Screen):
    name = "bitchat-name"

    def __init__(self, app: App):
        super().__init__(app)
        self.text = ""

    def enter(self) -> None:
        self.app.bc.load_nick()
        self.text = self.app.bc.nick

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Your name", "Save", HOT_SAVE)
        d.text_wrap(SANS, 10.0, MARGIN, HEADER_H + 24, DW - 2 * MARGIN, 2, 0, LEFT, DARK,
                    "Shown to nearby Bitchat phones over Bluetooth.")
        d.round_frame(MARGIN, HEADER_H + 100, DW - 2 * MARGIN, 74, 14, 2.0, BLACK)
        with d.when("empty"):
            d.text_box(SANS, 12.0, MARGIN + 16, HEADER_H + 100, DW - 2 * MARGIN - 32, 74, LEFT, GRAY, "Your name")
        d.editor("bc_nick", MARGIN + 16, DW - 2 * MARGIN - 32, 12.0, HEADER_H + 114, HEADER_H + 166, HEADER_H + 166,
                 kb=True, text=self.text, single=True)

    def event(self, e: Ev) -> None:
        if e.text is not None:
            self.text = e.text
        if e.type == "enter":
            self.app.bc.save_nick(self.text)
            self.app.pop()
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
        elif e.hot == HOT_SAVE:
            self.app.bc.save_nick(self.text)
            self.app.pop()
