"""
whitenoise.py — White Noise (Marmot MLS over Nostr via wnkit sidecar IPC):
  - WhiteNoiseScreen: chat list, scribble secp256k1/Bech32 keygen when no-account, protocol switch pill
  - WhiteNoiseCodeScreen: QR code of nostr:npub...
  - WhiteNoiseChatScreen: conversation bubbles + d.rich Markdown + reply editor + retry failed sends
"""
from __future__ import annotations

import hashlib
import os
import random
import struct
import time
from datetime import datetime
from typing import Any

from slate import (
    App, Screen, Draw, Ev,
    SANS, SEMI, BOLD, LEFT, CENTRE, RIGHT,
    BLACK, DARK, GRAY, LIGHT, PALE, WHITE,
    DW, DH, MARGIN, HEADER_H, KB_TOP, HOT_BACK,
    RD_FAST, RD_FULL, PG_POP, pager_event,
)
from bitchat import HOT_SWITCH, _draw_header_pill

SECP256K1_N = 0xFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFEBAAEDCE6AF48A03BBFD25E8CD0364141
_BECH32_CHARSET = "qpzry9x8gf2tvdw0s3jn54khce6mua7l"


def _bech32_polymod(values: list[int]) -> int:
    gen = (0x3b6a57b2, 0x26508e6d, 0x1ea119fa, 0x3d4233dd, 0x2a1462b3)
    chk = 1
    for v in values:
        b = chk >> 25
        chk = ((chk & 0x1ffffff) << 5) ^ v
        for i in range(5):
            chk ^= gen[i] if ((b >> i) & 1) else 0
    return chk


def _bech32_encode(hrp: str, data: bytes) -> str:
    # Convert 8-bit bytes to 5-bit groups
    acc, bits, ret = 0, 0, []
    for b in data:
        acc = (acc << 8) | b
        bits += 8
        while bits >= 5:
            bits -= 5
            ret.append((acc >> bits) & 31)
    if bits:
        ret.append((acc << (5 - bits)) & 31)
    hrp_exp = [ord(x) >> 5 for x in hrp] + [0] + [ord(x) & 31 for x in hrp]
    pm = _bech32_polymod(hrp_exp + ret + [0, 0, 0, 0, 0, 0]) ^ 1
    chk = [(pm >> 5 * (5 - i)) & 31 for i in range(6)]
    return hrp + "1" + "".join(_BECH32_CHARSET[x] for x in (ret + chk))


def _make_nsec(touch_digest: bytes) -> str:
    entropy = os.urandom(32)
    ctr = 0
    while True:
        h = hashlib.sha256(b"cyberslate-whitenoise-key-v1" + touch_digest + entropy + struct.pack("<I", ctr)).digest()
        v = int.from_bytes(h, "big")
        if 1 <= v < SECP256K1_N:
            return _bech32_encode("nsec", h)
        ctr += 1


def _fmt_time(ts: int) -> str:
    if ts <= 0:
        return ""
    a, b = datetime.fromtimestamp(ts), datetime.now()
    if a.date() == b.date():
        return a.strftime("%I:%M %p").lstrip("0")
    return a.strftime("%b %e").replace("  ", " ")


class WhiteNoiseState:
    def __init__(self, app: App):
        self.app = app
        self.view = "starting"     # starting | scribble | making | failed | ready
        self.status_line = ""
        self.npub = ""
        self.err = ""
        self.seq = ""
        self.chats: list[dict[str, Any]] = []
        self.net = (0, 0, 0, 0)    # addr, conn, total, pend
        self.pending_nsec = ""
        self._poll_gen = 0

    def start(self) -> None:
        self.app.wifi_do("auto_on")
        self.app.wnkit("start")
        self.poll_once()
        self._arm_poll()

    def stop(self) -> None:
        self._poll_gen += 1
        self.app.wnkit("stop")

    def _arm_poll(self) -> None:
        self._poll_gen += 1
        gen = self._poll_gen
        def tick():
            if gen != self._poll_gen or not self.app.visible:
                return
            if self.poll_once():
                self.app.redraw(RD_FAST)
            self._arm_poll()
        self.app.after(1.0, tick)

    def poll_once(self) -> bool:
        changed = False
        if self.pending_nsec:
            st = (self.app.wnkit_read("status") or "").strip()
            if st == "no-account":
                self.app.wnkit("cmd", "login %s CyberSlate" % self.pending_nsec)
                self.pending_nsec = ""
                self.view = "making"
                changed = True
        seq = (self.app.wnkit_read("seq") or "").strip()
        if seq and seq == self.seq and self.view == "ready":
            return changed
        self.seq = seq
        st = (self.app.wnkit_read("status") or "").strip()
        if st != self.status_line:
            self.status_line = st
            changed = True
        if st == "no-account":
            if self.view != "scribble" and not self.pending_nsec:
                self.view = "scribble"
                changed = True
        elif st.startswith("ready "):
            self.npub = st[6:].strip()
            self.view = "ready"
            self._load_chats()
            self._load_net()
            changed = True
        elif st.startswith("error "):
            self.err = st[6:].strip()
            self.view = "failed"
            changed = True
        else:
            acc = (self.app.wnkit_read("account") or "").strip()
            if acc:
                self.npub = acc
                self.view = "ready"
                self._load_chats()
                self._load_net()
                changed = True
        return changed

    def _load_chats(self) -> None:
        raw = self.app.wnkit_read("chats")
        if raw is None:
            return
        out = []
        for line in raw.splitlines():
            f = (line.split("\t") + [""] * 8)[:8]
            if not f[0]:
                continue
            out.append({
                "group": f[0], "unread": int(f[1]) if f[1].isdigit() else 0,
                "pending": int(f[2]) if f[2].isdigit() else 0,
                "title": f[3] or f[0][:12], "sender": f[4], "text": f[5],
                "t": int(f[6]) if f[6].isdigit() else 0,
                "state": f[7] if f[7] in ("P", "S", "F") else "-",
            })
        self.chats = out

    def _load_net(self) -> None:
        raw = (self.app.wnkit_read("net") or "").strip().split()
        if len(raw) >= 4 and all(x.isdigit() for x in raw[:4]):
            self.net = tuple(int(x) for x in raw[:4])


class WhiteNoiseScreen(Screen):
    name = "whitenoise"
    HOT_RETRY = 1
    HOT_CODE = 2
    HOT_CHAT0 = 100
    ROW_H = 92.0
    TARGET = 120

    def __init__(self, app: App):
        super().__init__(app)
        self.page = 0
        self.samples = 0
        self.hasher = hashlib.sha256()
        self.pts: list[tuple[float, float]] = []
        self.moves = True

    def enter(self) -> None:
        self.app.wn.start()

    def _per(self) -> int:
        return max(1, int((DH - 76.0 - (HEADER_H + 10.0)) / self.ROW_H))

    def _npages(self) -> int:
        n = len(self.app.wn.chats)
        return max(1, (n + self._per() - 1) // self._per())

    def draw(self, d: Draw) -> None:
        wn: WhiteNoiseState = self.app.wn
        d.clear(WHITE)
        _draw_header_pill(d, self.app, "White Noise",
                          "My code" if (wn.view == "ready" and wn.npub) else None,
                          self.HOT_CODE if (wn.view == "ready" and wn.npub) else 0)
        if wn.view == "scribble":
            d.text_box(BOLD, 13, MARGIN, HEADER_H + 18, DW - 2 * MARGIN, 40, CENTRE, BLACK,
                       "Scribble below to generate your private key")
            ax, ay, aw, ah = MARGIN, HEADER_H + 74.0, DW - 2 * MARGIN, DH - HEADER_H - 144.0
            d.round_frame(ax, ay, aw, ah, 16, 2.2, BLACK)
            for i in range(1, len(self.pts)):
                d.line(self.pts[i - 1][0], self.pts[i - 1][1], self.pts[i][0], self.pts[i][1], 3.5, BLACK)
            d.progress_bar(MARGIN, DH - 48.0, DW - 2 * MARGIN, 20.0, min(1.0, self.samples / float(self.TARGET)))
            return
        if wn.view == "failed":
            d.text_box(SEMI, 13, MARGIN, HEADER_H + 180, DW - 2 * MARGIN, 46, CENTRE, BLACK, "White Noise couldn't start")
            d.text_wrap(SANS, 10, MARGIN + 60, HEADER_H + 236, DW - 2 * MARGIN - 120, 3, 0, CENTRE, DARK, wn.err or "wnkit isn't running.")
            d.button(self.HOT_RETRY, (DW - 280) / 2.0, HEADER_H + 340, 280, 74, "Try again", 1)
            return
        if wn.view != "ready":
            msg = "Setting up your account\u2026" if wn.view == "making" else "Starting White Noise\u2026"
            d.text_box(SEMI, 12.5, MARGIN, DH / 2 - 40, DW - 2 * MARGIN, 50, CENTRE, DARK, msg)
            return

        if not wn.chats:
            d.text_box(SEMI, 13, MARGIN, HEADER_H + 160, DW - 2 * MARGIN, 46, CENTRE, BLACK, "No chats yet")
            d.text_wrap(SANS, 10, MARGIN + 80, HEADER_H + 216, DW - 2 * MARGIN - 160, 3, 0, CENTRE, DARK,
                        "Tap Show my code and scan it from White Noise on your phone to start a private chat.")
            d.button(self.HOT_CODE, (DW - 300) / 2.0, HEADER_H + 310, 300, 72, "Show my code", 1)
            return

        per = self._per()
        np = self._npages()
        if self.page >= np:
            self.page = np - 1
        y = HEADER_H + 10.0
        for k in range(per):
            i = self.page * per + k
            if i >= len(wn.chats):
                break
            c = wn.chats[i]
            d.text_box(BOLD if c["unread"] else SEMI, 11.2, MARGIN, y + 10, DW - 2 * MARGIN - 160, 36, LEFT, BLACK,
                       self.app.fit_text(c["title"], BOLD, 11.2, DW - 2 * MARGIN - 160))
            d.text_box(SANS, 8.6, DW - MARGIN - 150, y + 12, 150, 30, RIGHT, GRAY, _fmt_time(c["t"]))
            prefix = {"P": "\u25f7 ", "S": "\u2713 ", "F": "! "}.get(c["state"], "")
            sub = "Invitation \u00b7 tap to accept" if c["pending"] else (prefix + (("%s: %s" % (c["sender"], c["text"])) if c["sender"] else c["text"]))
            d.text_box(SANS, 9.2, MARGIN, y + 48, DW - 2 * MARGIN - 70, 32, LEFT, DARK,
                       self.app.fit_text(sub, SANS, 9.2, DW - 2 * MARGIN - 70))
            if c["unread"]:
                d.round_rect(DW - MARGIN - 48, y + 48, 44, 30, 15, BLACK)
                d.text_box(BOLD, 8.6, DW - MARGIN - 48, y + 48, 44, 30, CENTRE, WHITE,
                           "99+" if c["unread"] > 99 else str(c["unread"]))
            d.hline(MARGIN, DW - MARGIN, y + self.ROW_H - 1, 1.2, LIGHT)
            d.hot(self.HOT_CHAT0 + k, MARGIN - 8, y + 2, DW - 2 * MARGIN + 16, self.ROW_H - 6, 10)
            y += self.ROW_H
        d.pager(DH - 70.0, self.page, np)
        d.dock_pages(self.page, np)

    def event(self, e: Ev) -> None:
        wn: WhiteNoiseState = self.app.wn
        if wn.view == "scribble" and e.type in ("down", "move", "up"):
            if e.type in ("down", "move") and HEADER_H + 74 <= e.y <= DH - 70:
                self.hasher.update(struct.pack("<ddq", e.x, e.y, time.monotonic_ns()))
                self.pts.append((e.x, e.y))
                if len(self.pts) > 400:
                    self.pts = self.pts[-400:]
                self.samples += 1
                if self.samples % 8 == 0 or self.samples >= self.TARGET:
                    self.app.redraw(RD_FAST)
            if e.type == "up" and self.samples >= self.TARGET:
                wn.pending_nsec = _make_nsec(self.hasher.digest())
                wn.view = "making"
                wn.poll_once()
                self.app.redraw(RD_FAST)
            return
        res = pager_event(e, self.page, self._npages(), PG_POP)
        if res is not None:
            if res == -1:
                self.app.pop()
            else:
                self.page = res
                self.app.redraw(RD_FAST)
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
        elif e.hot == HOT_SWITCH:
            self.app.open_menu("whitenoise")
        elif e.hot == self.HOT_RETRY:
            wn.err = ""
            wn.view = "starting"
            wn.start()
            self.app.redraw(RD_FAST)
        elif e.hot == self.HOT_CODE and wn.npub:
            self.app.push(WhiteNoiseCodeScreen)
        elif wn.view == "ready" and e.hot >= self.HOT_CHAT0:
            idx = self.page * self._per() + (e.hot - self.HOT_CHAT0)
            if 0 <= idx < len(wn.chats):
                c = wn.chats[idx]
                if c["pending"]:
                    self.app.wnkit("cmd", "accept " + c["group"])
                    self.app.redraw(RD_FAST)
                else:
                    self.app.push(WhiteNoiseChatScreen, c)


class WhiteNoiseCodeScreen(Screen):
    name = "whitenoise_code"

    def draw(self, d: Draw) -> None:
        wn: WhiteNoiseState = self.app.wn
        d.clear(WHITE)
        d.header("My code")
        uri = "nostr:" + wn.npub
        sz = 380.0
        d.qr((DW - sz) / 2.0, HEADER_H + 36.0, sz, uri)
        d.text_wrap(SANS, 9.5, MARGIN + 60, HEADER_H + 436.0, DW - 2 * MARGIN - 120, 2, 0, CENTRE, DARK,
                    "In White Noise on your phone: New chat \u2192 Scan QR Code.")
        d.text_box(SANS, 8.2, MARGIN, HEADER_H + 510.0, DW - 2 * MARGIN, 36, CENTRE, GRAY,
                   self.app.fit_text(wn.npub, SANS, 8.2, DW - 2 * MARGIN))

    def event(self, e: Ev) -> None:
        if e.type == "tap" and e.hot == HOT_BACK:
            self.app.pop()


class WhiteNoiseChatScreen(Screen):
    name = "whitenoise_chat"
    HOT_SEND = 10
    HOT_RETRY0 = 200

    def __init__(self, app: App, chat: dict[str, Any]):
        super().__init__(app)
        self.chat = dict(chat)
        self.msgs: list[dict[str, Any]] = []
        self.text = ""
        self._poll_gen = 0

    def enter(self) -> None:
        self.app.wnkit("cmd", "open " + self.chat["group"])
        self.app.wnkit("cmd", "read " + self.chat["group"])
        self._load_msgs()
        self._arm_poll()

    def leave(self) -> None:
        self._poll_gen += 1
        self.app.wnkit("cmd", "close")

    def _arm_poll(self) -> None:
        self._poll_gen += 1
        gen = self._poll_gen
        def tick():
            if gen != self._poll_gen or not self.app.visible or self.app.top() is not self:
                return
            if self._load_msgs():
                self.app.redraw(RD_FAST)
            self._arm_poll()
        self.app.after(1.0, tick)

    def _load_msgs(self) -> bool:
        raw = self.app.wnkit_read("m-" + self.chat["group"])
        if raw is None:
            return False
        parsed = []
        for line in raw.splitlines():
            f = (line.split("\t") + [""] * 7)[:7]
            if not f[0]:
                continue
            parsed.append({
                "id": f[0], "mine": f[1] == "1", "sender": f[2],
                "t": int(f[3]) if f[3].isdigit() else 0, "state": f[4],
                "text": f[5].replace("\\n", "\n").replace("\\t", "\t"),
            })
        if parsed != self.msgs:
            self.msgs = parsed
            return True
        return False

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header(self.app.fit_text(self.chat.get("title") or "Chat", BOLD, 13, DW - 300))
        top_y = HEADER_H + 10.0
        bot_y = (KB_TOP if self.app.kb else DH) - 94.0
        if not self.msgs:
            d.text_box(SANS, 10.5, MARGIN, top_y + 80, DW - 2 * MARGIN, 44, CENTRE, GRAY, "No messages yet.")
        else:
            my = bot_y - 10.0
            maxw = DW - 2 * MARGIN - 110.0
            for idx in range(len(self.msgs) - 1, -1, -1):
                m = self.msgs[idx]
                lines = max(1, self.app.text_lines(SANS, 9.5, maxw - 32, m["text"]))
                bh = lines * self.app.line_h(SANS, 9.5) + 22.0
                if my - bh - 34 < top_y:
                    break
                my -= (bh + 36.0)
                if m["mine"]:
                    bw = min(maxw, max(120.0, self.app.text_w(SANS, 9.5, m["text"]) + 36.0))
                    bx = DW - MARGIN - bw
                    d.round_rect(bx, my, bw, bh, 18, PALE)
                    d.round_frame(bx, my, bw, bh, 18, 1.5, BLACK)
                    d.text_wrap(SANS, 9.5, bx + 16, my + 10, bw - 32, lines + 1, 0, LEFT, BLACK, m["text"])
                    st_lbl = {"P": "\u25f7 Sending\u2026", "S": "\u2713 " + _fmt_time(m["t"]), "F": "! Not sent \u00b7 tap to retry"}.get(m["state"], _fmt_time(m["t"]))
                    d.text_box(SANS, 8.0, bx, my + bh + 2, bw, 24, RIGHT, BLACK if m["state"] == "F" else GRAY, st_lbl)
                    if m["state"] == "F":
                        d.hot(self.HOT_RETRY0 + idx, bx, my, bw, bh + 28, 18)
                else:
                    d.text_box(SEMI, 8.5, MARGIN, my, maxw, 24, LEFT, DARK, m["sender"])
                    d.text_wrap(SANS, 9.5, MARGIN, my + 24, maxw, lines + 1, 0, LEFT, BLACK, m["text"])
                    d.text_box(SANS, 8.0, MARGIN, my + bh + 12, maxw, 22, LEFT, GRAY, _fmt_time(m["t"]))

        ed_y = (KB_TOP if self.app.kb else DH) - 82.0
        send_w = 132.0
        ed_w = DW - 2 * MARGIN - send_w - 14.0
        d.round_frame(MARGIN, ed_y, ed_w, 64, 14, 2.0, BLACK)
        with d.when("empty"):
            d.text_box(SANS, 10.5, MARGIN + 14, ed_y, ed_w - 28, 64, LEFT, GRAY, "Message")
        d.editor("wn_msg", MARGIN + 14, ed_w - 28, 10.5, ed_y + 12, ed_y + 56, ed_y + 56,
                 kb=self.app.kb, text=self.text, single=True)
        d.button(self.HOT_SEND, DW - MARGIN - send_w, ed_y, send_w, 64, "Send", 1 if self.text.strip() else 0)

    def _send(self) -> None:
        txt = self.text.strip()
        if not txt:
            return
        tok = "%x%x" % (int(time.time() * 1000), random.getrandbits(16))
        esc = txt.replace("\\", "\\\\").replace("\n", "\\n").replace("\t", "\\t")
        self.app.wnkit("cmd", "send %s %s %s" % (self.chat["group"], tok, esc))
        self.msgs.append({"id": tok, "mine": True, "sender": "", "t": int(time.time()), "state": "P", "text": txt})
        self.text = ""
        self.app.redraw(RD_FAST)

    def event(self, e: Ev) -> None:
        if e.text is not None:
            self.text = e.text
        if e.type == "enter":
            self._send()
            return
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
        elif e.hot == self.HOT_SEND:
            self._send()
        elif e.hot >= self.HOT_RETRY0:
            idx = e.hot - self.HOT_RETRY0
            if 0 <= idx < len(self.msgs):
                self.app.wnkit("cmd", "retry %s %s" % (self.chat["group"], self.msgs[idx]["id"]))
                self.app.redraw(RD_FAST)
