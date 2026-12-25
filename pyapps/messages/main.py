"""
pyapps/messages — Messages: unified protocol chooser, protocol switcher popover, Messages Settings,
White Noise (Marmot MLS over Nostr via wnkit), and Bitchat (Bluetooth mesh via cyberslate-bitchat).
Replaces src/apps/messages/{app_messages,app_bitchat,app_whitenoise,chat_ui}.c.
"""
from __future__ import annotations

import os

from slate import (
    App, Screen, Draw, Ev,
    SANS, SEMI, BOLD, LEFT, CENTRE, RIGHT,
    BLACK, DARK, GRAY, LIGHT, WHITE,
    DW, DH, MARGIN, HEADER_H, PAGE_TOP, HOT_BACK,
    RD_FAST, RD_FULL,
)
from bitchat import BitchatState, BitchatScreen, BitchatNameScreen
from whitenoise import WhiteNoiseState, WhiteNoiseScreen

PROTOS = (
    ("whitenoise", "White Noise", "Private chats with friends anywhere", "Over the internet \u00b7 Nostr relays \u00b7 MLS encryption"),
    ("bitchat", "Bitchat", "Chat with people nearby, no internet", "Over Bluetooth \u00b7 a mesh of phones \u00b7 Noise encryption"),
)


def _icon_proto(d: Draw, pid: str, cx: float, cy: float, s: float, g: int) -> None:
    ink = BLACK if g == WHITE else WHITE
    if pid == "whitenoise":
        d.round_rect(cx - s * 0.36, cy - s * 0.28, s * 0.72, s * 0.50, s * 0.14, g)
        d.polygon([cx - s * 0.18, cy + s * 0.20, cx - s * 0.02, cy + s * 0.20, cx - s * 0.22, cy + s * 0.38], g)
        for k in (-0.18, 0.0, 0.18):
            d.disc(cx + k * s, cy - s * 0.03, s * 0.055, ink)
    else:
        # Bluetooth-style mesh glyph
        d.line(cx, cy - s * 0.34, cx, cy + s * 0.34, s * 0.07, g)
        d.line(cx, cy - s * 0.34, cx + s * 0.22, cy - s * 0.16, s * 0.07, g)
        d.line(cx + s * 0.22, cy - s * 0.16, cx - s * 0.20, cy + s * 0.16, s * 0.07, g)
        d.line(cx, cy + s * 0.34, cx + s * 0.22, cy + s * 0.16, s * 0.07, g)
        d.line(cx + s * 0.22, cy + s * 0.16, cx - s * 0.20, cy - s * 0.16, s * 0.07, g)


class PickScreen(Screen):
    name = "messages"
    HOT_PROTO0 = 50

    def enter(self) -> None:
        # If a protocol was already chosen, open straight into it unless deep-linked specifically to picker
        cfg = self.app.messages_conf()
        proto = cfg.get("proto", "")
        if proto == "whitenoise":
            self.app.swap(WhiteNoiseScreen)
        elif proto == "bitchat" and cfg.get("bitchat"):
            self.app.swap(BitchatScreen)

    def _shown(self) -> list[tuple[str, str, str, str]]:
        bon = bool(self.app.messages_conf().get("bitchat"))
        return [p for p in PROTOS if p[0] != "bitchat" or bon]

    def draw(self, d: Draw) -> None:
        d.clear(WHITE)
        d.header("Choose a protocol")
        d.text_box(BOLD, 14.5, MARGIN, HEADER_H + 18, DW - 2 * MARGIN, 40, CENTRE, BLACK, "How should this CyberSlate talk?")
        d.text_wrap(SANS, 9.8, MARGIN + 40, HEADER_H + 62, DW - 2 * MARGIN - 80, 2, 0, CENTRE, DARK,
                    "Nothing connects until you choose. You can change it later from the name at the top.")
        shown = self._shown()
        bon = len(shown) > 1
        card_y = HEADER_H + 136.0
        card_h = 330.0
        if len(shown) == 2:
            cw = (DW - 2 * MARGIN - 28.0) / 2.0
            for i, p in enumerate(shown):
                x = MARGIN + i * (cw + 28.0)
                self._draw_card(d, self.HOT_PROTO0 + i, x, card_y, cw, card_h, p)
        else:
            cw = min(640.0, DW - 2 * MARGIN)
            x = (DW - cw) / 2.0
            self._draw_card(d, self.HOT_PROTO0, x, card_y, cw, card_h, shown[0])
        if not bon:
            d.text_wrap(SANS, 9.0, MARGIN + 60, card_y + card_h + 26.0, DW - 2 * MARGIN - 120, 2, 0, CENTRE, GRAY,
                        "Bitchat (Bluetooth, nearby) is off. Tap \u2726 above to turn it on.")

    def _draw_card(self, d: Draw, hid: int, x: float, y: float, w: float, h: float, p: tuple[str, str, str, str]) -> None:
        d.round_rect(x, y, w, h, 26, WHITE)
        d.round_frame(x, y, w, h, 26, 3.0, BLACK)
        ts = 112.0
        d.round_rect(x + (w - ts) / 2.0, y + 26, ts, ts, 24, BLACK)
        _icon_proto(d, p[0], x + w / 2.0, y + 26 + ts / 2.0, ts * 0.78, WHITE)
        d.text_box(BOLD, 15.5, x + 20, y + ts + 42, w - 40, 44, CENTRE, BLACK, p[1])
        d.text_box(SANS, 10.5, x + 20, y + ts + 90, w - 40, 34, CENTRE, BLACK, p[2])
        d.text_box(SANS, 8.8, x + 20, y + ts + 128, w - 40, 30, CENTRE, GRAY, p[3])
        d.hot(hid, x, y, w, h, 26)

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
            return
        shown = self._shown()
        i = e.hot - self.HOT_PROTO0
        if 0 <= i < len(shown):
            self.app.switch_proto(shown[i][0])


class MenuScreen(Screen):
    name = "messages_menu"
    HOT_PROTO0 = 50

    def __init__(self, app: "MessagesApp", current: str):
        super().__init__(app)
        self.current = current

    def _shown(self) -> list[tuple[str, str, str, str]]:
        bon = bool(self.app.messages_conf().get("bitchat"))
        return [p for p in PROTOS if p[0] != "bitchat" or bon]

    def draw(self, d: Draw) -> None:
        d.backdrop()
        shown = self._shown()
        row_h, head_h = 112.0, 50.0
        w = min(640.0, DW - 2 * MARGIN)
        h = head_h + len(shown) * row_h + 12.0
        x, y = MARGIN, HEADER_H + 10.0
        d.round_rect(x + 5, y + 6, w, h, 22, GRAY)
        d.round_rect(x, y, w, h, 22, WHITE)
        d.round_frame(x, y, w, h, 22, 3.0, BLACK)
        d.text_box(SEMI, 9.0, x + 24, y + 6, w - 48, head_h - 6, LEFT, DARK, "Messaging protocol")
        for i, p in enumerate(shown):
            ry = y + head_h + i * row_h
            on = (p[0] == self.current)
            d.hline(x + 20, x + w - 20, ry, 1.2, LIGHT)
            ts = 72.0
            d.round_rect(x + 24, ry + (row_h - ts) / 2.0, ts, ts, 16, BLACK)
            _icon_proto(d, p[0], x + 24 + ts / 2.0, ry + row_h / 2.0, ts * 0.78, WHITE)
            lx = x + 24 + ts + 20.0
            lw = w - (lx - x) - 76.0
            d.text_box(BOLD if on else SEMI, 13.0, lx, ry + 14, lw, 40, LEFT, BLACK, p[1])
            d.text_box(SANS, 9.0, lx, ry + 56, lw, 30, LEFT, DARK, p[2])
            if on:
                cx, cy = x + w - 44, ry + row_h / 2.0
                d.disc(cx, cy, 18, BLACK)
                d.line(cx - 8, cy + 1, cx - 2, cy + 7, 3.5, WHITE)
                d.line(cx - 2, cy + 7, cx + 9, cy - 6, 3.5, WHITE)
            d.hot(self.HOT_PROTO0 + i, x, ry, w, row_h, 0)

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        shown = self._shown()
        i = e.hot - self.HOT_PROTO0
        self.app.pop()
        if 0 <= i < len(shown) and shown[i][0] != self.current:
            self.app.switch_proto(shown[i][0])


class SettingsScreen(Screen):
    name = "messages_settings"
    HOT_OPEN = 10
    HOT_BITCHAT = 11

    def draw(self, d: Draw) -> None:
        bon = bool(self.app.messages_conf().get("bitchat"))
        d.clear(WHITE)
        d.header("Messages")
        d.app_head(self.HOT_OPEN)
        y = PAGE_TOP + 10.0
        d.text_box(SEMI, 8.8, MARGIN, y, DW - 2 * MARGIN, 34, LEFT, DARK, "PROTOCOLS")
        d.hline(MARGIN, DW - MARGIN, y + 36, 1.5, LIGHT)
        y += 42.0
        rh = 84.0
        sw, sh = 88.0, 44.0
        sx, sy = DW - MARGIN - sw, y + (rh - sh) / 2.0
        d.text_box(SEMI, 10.8, MARGIN, y + 6, sx - MARGIN - 20, 38, LEFT, BLACK, "Bitchat")
        d.text_box(SANS, 9.0, MARGIN, y + 44, sx - MARGIN - 20, 32, LEFT, DARK,
                   "On: in Messages' protocols" if bon else "Off: hidden, Bluetooth untouched")
        if bon:
            d.round_rect(sx, sy, sw, sh, sh / 2.0, BLACK)
            d.disc(sx + sw - sh / 2.0, sy + sh / 2.0, sh / 2.0 - 6, WHITE)
        else:
            d.round_frame(sx, sy, sw, sh, sh / 2.0, 2.8, BLACK)
            d.disc(sx + sh / 2.0, sy + sh / 2.0, sh / 2.0 - 6, BLACK)
        d.hot_shape(self.HOT_BITCHAT, sx - 10, y + 2, sw + 20, rh - 4, sx, sy, sw, sh, sh / 2.0)
        d.hline(MARGIN, DW - MARGIN, y + rh - 2, 1.5, LIGHT)
        y += rh + 14.0
        d.text_wrap(SANS, 8.8, MARGIN, y, DW - 2 * MARGIN, 3, 0, LEFT, GRAY,
                    "Bitchat talks to phones nearby over Bluetooth. Its security on the CyberSlate isn't proven: "
                    "turn it on only when you mean to use it. White Noise is always there.")

    def event(self, e: Ev) -> None:
        if e.type != "tap":
            return
        if e.hot == HOT_BACK:
            self.app.pop()
        elif e.hot == self.HOT_OPEN:
            self.app.open_home()
        elif e.hot == self.HOT_BITCHAT:
            bon = not bool(self.app.messages_conf().get("bitchat"))
            self.app.messages_conf_set(bitchat=bon)
            self.app.logm("messages: Bitchat turned %s" % ("on" if bon else "off"))
            self.app.redraw(RD_FAST)


class MessagesApp(App):
    def __init__(self):
        super().__init__("messages", PickScreen)
        self.bc = BitchatState(self)
        self.wn = WhiteNoiseState(self)

    def swap(self, cls, *args) -> None:
        while self.stack:
            self.stack.pop().leave()
        self.push(cls, *args)

    def switch_proto(self, pid: str) -> None:
        self.logm("messages: %s" % pid)
        self.messages_conf_set(proto=pid)
        if pid == "whitenoise":
            self.bc.stop()
            self.swap(WhiteNoiseScreen)
        else:
            self.wn.stop()
            self.swap(BitchatScreen)
        self.redraw(RD_FULL)

    def open_menu(self, current: str) -> None:
        self.backdrop()
        self.push(MenuScreen, current)


app = MessagesApp()


def goto_whitenoise(a: MessagesApp) -> None:
    a.swap(WhiteNoiseScreen)


def goto_bitchat(a: MessagesApp) -> None:
    if not a.messages_conf().get("bitchat") and not os.environ.get("CYBERSLATE_BC_DEMO"):
        a.logm("apps: bitchat is off: its settings instead")
        a.swap(SettingsScreen)
        return
    a.swap(BitchatScreen)


def goto_bitchat_dm(a: MessagesApp) -> None:
    a.bc.start()
    a.push(BitchatScreen, a.bc.dm_peer or "a1b2c3d4e5f60708")


def goto_bitchat_name(a: MessagesApp) -> None:
    a.push(BitchatNameScreen)


def goto_settings(a: MessagesApp) -> None:
    a.push(SettingsScreen)
