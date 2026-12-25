/*
 * app_bluetooth.c — Settings › Bluetooth: the radio's switch, two headsets' routing, the paired devices, pairing one
 * (headphones, a keyboard), and the radio modes. What it shows and asks is btstate.c's.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "btstate.h"
#include "cyberslate.h"
#include "icons.h"

static double ne_armed;   /* No emissions tapped once while something plays */
static double return_at;  /* opened from Listen (bt_listen_open): closed once headphones connect */

void icon_bluetooth(double cx, double cy, double s, int g) {
	double t = s * 0.075, h = s * 0.36, w = s * 0.19;
	line(cx, cy - h, cx, cy + h, t, g);
	line(cx, cy - h, cx + w, cy - h / 2, t, g);
	line(cx + w, cy - h / 2, cx - w, cy + h / 2, t, g);
	line(cx, cy + h, cx + w, cy + h / 2, t, g);
	line(cx + w, cy + h / 2, cx - w, cy - h / 2, t, g);
}

static int is_keyboard(int cod) { return ((cod >> 8) & 0x1f) == 5 && (cod & 0x40); }
static int dev_keyboard(const BtDev *d) { return is_keyboard(d->cod) || d->hid; }

/* ---- the screen ------------------------------------------------------------------------------------------------ */
enum { HOT_SWITCH = 1, HOT_SCAN, HOT_PAIRDEV, HOT_PK_CANCEL,
       HOT_ROUTE_BOTH, HOT_ROUTE_1, HOT_ROUTE_2, HOT_SWAP,
       HOT_BTIDLE, HOT_BOON, HOT_NOEMIT, HOT_PG_PREV, HOT_PG_NEXT,
       HOT_DEV0 = 100, HOT_DISC0 = 200, HOT_FORGET0 = 400, HOT_PIN0 = 500 };
#define FORGET_W 56.0
#define BTN_W 184.0
#define BTN_H 52.0
#define ROW_BTNS (BTN_W + FORGET_W + 20)
#define CARD_Y (HEADER_H + (DH > DW ? 16.0 : 10.0))
#define CARD_H (DH > DW ? 120.0 : 100.0)
#define SEC_Y (CARD_Y + CARD_H + (DH > DW ? 24.0 : 10.0))
#define SEC_H (DH > DW ? 64.0 : 58.0)
#define ROW_H (DH > DW ? 92.0 : 74.0)
static int shown = -1, bt_page, bt_npages = 1;
static int full_look(void) {
	const BtView *bt = bt_view();
	unsigned h = (unsigned)bt_look() * 7 + (unsigned)bt->nfound * 3 + (unsigned)bt_scanning() + (bt->pairing[0] ? 911u : 0u) +
		     (unsigned)bt->adding * 4099 +
		     (unsigned)(headset_battery() + 2) * 19 + (unsigned)headset_battery_charging() * 53 +
		     (unsigned)radio_mode() * 13 + (unsigned)bt_idle_on() * 29 +
		     (unsigned)(ne_armed > 0 && now_ms() - ne_armed < 4000) * 61;
	for (int i = 0; i < bt->nfound; i++) {
		for (const char *p = bt->found[i].addr; *p; p++) h = h * 31 + (unsigned char)*p;
		for (const char *p = bt->found[i].name; *p; p++) h = h * 31 + (unsigned char)*p;
	}
	if (bt->pairing[0])
		for (int i = 0; i < bt->ndev; i++)
			if (!strcasecmp(bt->dev[i].addr, bt->pairing)) h = h * 17 + 1 + (unsigned)bt->dev[i].connected;
	return (int)(h & 0x7fffffff);
}
static double section_bar(double y, const char *title, int right_hot, const char *right_label) {
	double rw = right_label ? 168.0 : 0;
	text_box(SEMI, 9, MARGIN, y + 10, DW - 2 * MARGIN - rw - (right_label ? 12 : 0), 44, LEFT, DARK, title);
	if (right_label) small_button(right_hot, DW - MARGIN - rw, y + 4, rw, 52, right_label, 0);
	hline(MARGIN, DW - MARGIN, y + SEC_H - 4, 1.5, LIGHT);
	return y + SEC_H;
}

static void bt_draw(void) {
	const BtView *bt = bt_view();
	shown = full_look();
	clear_screen(WHITE);
	header("Bluetooth", NULL, 0);
	int s = bt_state(), on = s == 1 || s == 2 || s == 3;
	round_frame(MARGIN, CARD_Y, DW - 2 * MARGIN, CARD_H, 18, 2, BLACK);
	double tx = MARGIN + 24, tw = DW - 2 * MARGIN - 48 - SWITCH_W - 20;
	char title[96], sub[128];
	sub[0] = 0;
	int nconn = 0, nconn_audio = 0;
	for (int i = 0; i < bt->ndev; i++) {
		if (bt->dev[i].connected) {
			nconn++;
			if (!dev_keyboard(&bt->dev[i])) nconn_audio++;
		}
	}
	if (bt->nconn > nconn_audio) nconn_audio = bt->nconn;
	if (s < 0) snprintf(title, sizeof(title), "Asking…");
	else if (s == 3) snprintf(title, sizeof(title), "Turning on…");
	else if (s == 4) snprintf(title, sizeof(title), "Turning off…");
	else if (s == 2) {
		int hb = headset_battery(), hc = headset_battery_charging();
		if (nconn_audio >= 2) {
			snprintf(title, sizeof(title), "2 headsets connected");
			snprintf(sub, sizeof(sub), "#1 %s \xc2\xb7 #2 %s",
				 bt->slot[0].name[0] ? bt->slot[0].name : "Headset 1",
				 bt->slot[1].name[0] ? bt->slot[1].name : "Headset 2");
		} else if (nconn >= 2) {
			snprintf(title, sizeof(title), "%d devices connected", nconn);
			snprintf(sub, sizeof(sub), "Audio and input active");
		} else {
			snprintf(title, sizeof(title), "%s", bt->name[0] ? bt->name : "Connected");
			if (hb >= 0) snprintf(sub, sizeof(sub), "Connected \xc2\xb7 %d%%%s", hb, hc ? " charging" : "");
			else snprintf(sub, sizeof(sub), "Connected");
		}
	} else if (s == 1) {
		snprintf(title, sizeof(title), "Not connected");
		snprintf(sub, sizeof(sub), bt->ndev > 0 ? "Tap a device below, or + Pair" : "Tap + Pair to add headphones or keyboard");
	} else {
		snprintf(title, sizeof(title), "Off");
		snprintf(sub, sizeof(sub), "Toggle switch to turn on");
	}
	fit_text(title, sizeof(title), SEMI, 15, tw);
	text_box(SEMI, 15, tx, CARD_Y + (sub[0] ? 16 : (CARD_H - 48) / 2), tw, 48, LEFT, s == 2 ? BLACK : DARK, title);
	if (sub[0]) {
		fit_text(sub, sizeof(sub), SANS, 10, tw);
		text_box(SANS, 10, tx, CARD_Y + 66, tw, 36, LEFT, DARK, sub);
	}
	double sx = DW - MARGIN - 24 - SWITCH_W, sy = CARD_Y + (CARD_H - SWITCH_H) / 2;
	switch_pill(sx, sy, on, s >= 3 || s < 0 ? GRAY : BLACK);
	hot_shape(HOT_SWITCH, sx - 8, sy - 8, SWITCH_W + 16, SWITCH_H + 16, sx, sy, SWITCH_W, SWITCH_H, SWITCH_H / 2);

	double sec_y = SEC_Y;
	if (nconn_audio >= 2 && !bt->adding) {
		double ry = CARD_Y + CARD_H + 12, rh = 50, rr = rh / 2;
		text_box(SEMI, 9.5, MARGIN, ry, 106, rh, LEFT, DARK, "AUDIO");
		double px = MARGIN + 110;
		static const struct { int hot, val; double w; const char *lbl; } pills[3] = {
			{HOT_ROUTE_BOTH, 3, 110, "Both"},
			{HOT_ROUTE_1,    1,  80, "#1"},
			{HOT_ROUTE_2,    2,  80, "#2"},
		};
		for (int k = 0; k < 3; k++) {
			int act = bt->route == pills[k].val;
			if (act) round_rect(px, ry, pills[k].w, rh, rr, BLACK);
			else { round_rect(px, ry, pills[k].w, rh, rr, WHITE); round_frame(px, ry, pills[k].w, rh, rr, 2, BLACK); }
			text_box(SEMI, 10, px, ry, pills[k].w, rh, CENTRE, act ? WHITE : BLACK, pills[k].lbl);
			hot(pills[k].hot, px, ry, pills[k].w, rh, rr);
			px += pills[k].w + 10;
		}
		double sw = 128;
		small_button(HOT_SWAP, DW - MARGIN - sw, ry, sw, rh, "Swap", 0);
		sec_y = ry + rh + 12;
	}

	if (bt->adding && (s == 1 || s == 2)) {
		double y = section_bar(sec_y, "PAIR A DEVICE", HOT_PK_CANCEL, bt->pairing[0] ? NULL : "Cancel");
		if (bt->pairing[0]) {
			int paired_now = 0;
			for (int i = 0; i < bt->ndev; i++)
				if (!strcasecmp(bt->dev[i].addr, bt->pairing)) { paired_now = 1; break; }
			char msg[160];
			snprintf(msg, sizeof(msg), paired_now ? "Paired with %s. Connecting…" : "Pairing with %s…",
				 bt->pairing_name[0] ? bt->pairing_name : bt->pairing);
			fit_text(msg, sizeof(msg), SEMI, 13, DW - 2 * MARGIN);
			text_box(SEMI, 13, MARGIN, y + 12, DW - 2 * MARGIN, 52, LEFT, BLACK, msg);
			if (bt->pin >= 0 && !paired_now) {
				char ptxt[16];
				snprintf(ptxt, sizeof(ptxt), "%06d", bt->pin);
				text_wrap(SANS, 11, MARGIN, y + 68, DW - 2 * MARGIN, 2, 0, LEFT, DARK,
					  "Type this code on the keyboard, then press Enter:");
				round_frame(MARGIN, y + 148, DW - 2 * MARGIN, 144, 18, 3, BLACK);
				text_box(BOLD, 40, MARGIN, y + 148, DW - 2 * MARGIN, 144, CENTRE, BLACK, ptxt);
			} else {
				text_wrap(SANS, 11, MARGIN, y + 68, DW - 2 * MARGIN, 2, 0, LEFT, DARK,
					  paired_now ? "Finishing the connection…" : "Keep the device in pairing mode.");
			}
			return;
		}
		if (bt_scanning()) {
			text_wrap(SANS, 10.5, MARGIN, y + 8, DW - 2 * MARGIN, 3, 0, LEFT, DARK,
				  "Searching… Put headphones or keyboard in pairing mode.");
			y += 108;
		} else {
			small_button(HOT_SCAN, MARGIN, y + 10, 280, 56, bt->scan_at > 0 ? "Search again" : "Search", 0);
			if (bt->scan_at > 0 && !bt->nfound)
				text_box(SANS, 10, MARGIN + 300, y + 10, DW - 2 * MARGIN - 300, 56, LEFT, DARK, "None found");
			y += 80;
		}
		for (int i = 0; i < bt->nfound && y + ROW_H <= DH - 20; i++, y += ROW_H) {
			const BtDev *d = &bt->found[i];
			char nm[64];
			snprintf(nm, sizeof(nm), "%s", d->name[0] ? d->name : d->addr);
			fit_text(nm, sizeof(nm), SANS, 12.5, DW - 2 * MARGIN - BTN_W - 20);
			text_box(SANS, 12.5, MARGIN, y + 10, DW - 2 * MARGIN - BTN_W - 20, 44, LEFT, BLACK, nm);
			text_box(SANS, 9.5, MARGIN, y + 52, DW - 2 * MARGIN - BTN_W - 20, 32, LEFT, DARK, d->addr);
			small_button(HOT_DISC0 + i, DW - MARGIN - BTN_W, y + (ROW_H - BTN_H) / 2, BTN_W, BTN_H, "Pair", 1);
			hline(MARGIN, DW - MARGIN, y + ROW_H - 2, 1, LIGHT);
		}
		return;
	}
	char hdr[48];
	if (bt->ndev > 0) snprintf(hdr, sizeof(hdr), "PAIRED \xc2\xb7 %d", bt->ndev);
	else snprintf(hdr, sizeof(hdr), "PAIRED DEVICES");
	double y = section_bar(sec_y, hdr, HOT_PAIRDEV, (s == 1 || s == 2) ? "+ Pair" : NULL);
	const double RADIOS_H = 224.0;
	double list_bottom = DH - 6 - RADIOS_H;
	bt_npages = 1;
	if (bt->ndev <= 0) {
		text_box(SANS, 11.5, MARGIN, y + 12, DW - 2 * MARGIN, 52, LEFT, GRAY, on ? "None paired yet" : "Turn Bluetooth on to see them");
		bt_page = 0;
	} else {
		/* Sort connected devices first so active / newly paired devices always appear on page 1. */
		int order[32], n = bt->ndev < 32 ? bt->ndev : 32, no = 0;
		for (int i = 0; i < n; i++) if (bt->dev[i].connected) order[no++] = i;
		for (int i = 0; i < n; i++) if (!bt->dev[i].connected) order[no++] = i;
		double rh = ROW_H;
		int per = (int)((list_bottom - y) / rh);
		if (per < 1) per = 1;
		bt_npages = (no + per - 1) / per;
		if (bt_page >= bt_npages) bt_page = bt_npages - 1;
		if (bt_page < 0) bt_page = 0;
		if (bt_npages > 1) {
			/* Inline pager controls on the PAIRED section bar, left of + Pair. */
			double px = DW - MARGIN - ((s == 1 || s == 2) ? 180.0 : 0.0) - 180.0;
			double py = sec_y + 4.0;
			small_button(HOT_PG_PREV, px, py, 50, 48, "\xe2\x80\xb9", 0);
			char pg[16];
			snprintf(pg, sizeof(pg), "%d/%d", bt_page + 1, bt_npages);
			text_box(SEMI, 9.5, px + 52, py, 72, 48, CENTRE, DARK, pg);
			small_button(HOT_PG_NEXT, px + 126, py, 50, 48, "\xe2\x80\xba", 0);
		}
		int i0 = bt_page * per, i1 = i0 + per;
		if (i1 > no) i1 = no;
		for (int k = i0; k < i1; k++, y += rh) {
			int i = order[k];
			const BtDev *d = &bt->dev[i];
			int mine = bt->acting[0] && !strcmp(bt->acting, d->addr), kbd = dev_keyboard(d), audio = !kbd && ((d->cod >> 8) & 0x1f) == 4;
			int slot_tag = d->slot ? d->slot : d->pin_slot;
			char sub[64];
			if (mine)
				snprintf(sub, sizeof(sub), "%s", bt->acting_conn ? (kbd ? "Connecting\xe2\x80\xa6 press a key" : "Connecting\xe2\x80\xa6") : "Disconnecting\xe2\x80\xa6");
			else if (d->connected && !kbd && d->batt >= 0)
				snprintf(sub, sizeof(sub), "Connected \xc2\xb7 %d%%%s", d->batt, d->chg ? " charging" : "");
			else if (d->connected)
				snprintf(sub, sizeof(sub), "Connected");
			else if (d->pin_slot > 0 && !kbd)
				snprintf(sub, sizeof(sub), "Pinned as #%d", d->pin_slot);
			else
				snprintf(sub, sizeof(sub), "%s", kbd ? "Keyboard" : audio ? "Headphones" : "");
			double left_x = MARGIN;
			if (slot_tag > 0 && !kbd) {
				double pw = 42, ph = 32, py = y + (rh - ph) / 2;
				if (d->slot > 0) round_rect(left_x, py, pw, ph, 9, BLACK);
				else { round_rect(left_x, py, pw, ph, 9, WHITE); round_frame(left_x, py, pw, ph, 9, 2, BLACK); }
				char tb[8];
				snprintf(tb, sizeof(tb), "#%d", slot_tag);
				text_box(BOLD, 9.5, left_x, py, pw, ph, CENTRE, d->slot > 0 ? WHITE : BLACK, tb);
				left_x += pw + 12;
			}
			char nm[64];
			double tw = DW - MARGIN - left_x - ((s == 1 || s == 2) ? ROW_BTNS : 0);
			snprintf(nm, sizeof(nm), "%s", d->name[0] ? d->name : d->addr);
			fit_text(nm, sizeof(nm), d->connected ? SEMI : SANS, 12.0, tw);
			if (sub[0]) fit_text(sub, sizeof(sub), SANS, 9.0, tw);
			if (sub[0]) {
				text_box(d->connected ? SEMI : SANS, 12.0, left_x, y + 4, tw, 36, LEFT, BLACK, nm);
				text_box(SANS, 9.0, left_x, y + 40, tw, 28, LEFT, d->connected ? BLACK : DARK, sub);
			} else {
				text_box(SANS, 12.0, left_x, y + (rh - 38) / 2, tw, 38, LEFT, BLACK, nm);
			}
			if (!kbd && (s == 1 || s == 2))
				hot_plain(HOT_PIN0 + i, MARGIN, y, DW - MARGIN - ROW_BTNS - MARGIN, rh);
			if (s == 1 || s == 2) {
				small_button(HOT_DEV0 + i, DW - MARGIN - FORGET_W - BTN_W, y + (rh - BTN_H) / 2, BTN_W, BTN_H,
					     d->connected ? "Disconnect" : "Connect", !d->connected && !mine);
				double cx = DW - MARGIN - FORGET_W / 2 + 4, cy = y + rh / 2, r = 10;
				line(cx - r, cy - r, cx + r, cy + r, 3.2, DARK);
				line(cx - r, cy + r, cx + r, cy - r, 3.2, DARK);
				hot_shape(HOT_FORGET0 + i, cx - 32, cy - 32, 64, 64, cx - 22, cy - 22, 44, 44, 22);
			}
			hline(MARGIN, DW - MARGIN, y + rh - 2, 1, LIGHT);
		}
	}
	double ry = list_bottom + 2;
	text_box(SEMI, 9, MARGIN, ry + 2, DW - 2 * MARGIN, 30, LEFT, DARK, "POWER & RADIOS");
	hline(MARGIN, DW - MARGIN, ry + 34, 1.5, LIGHT);
	ry += 36;
	static const double sh_row = 60.0;
	int rm = radio_mode();
	char boon_sub[120];
	if (rm == RADIO_BOONDOCKING) {
		time_t t = (time_t)radio_mode_since();
		char d[40] = "";
		if (t) strftime(d, sizeof(d), " \xc2\xb7 since %b %e", localtime(&t));
		snprintf(boon_sub, sizeof(boon_sub), "Wi-Fi off, whatever asks%s", d);
	} else snprintf(boon_sub, sizeof(boon_sub), "Wi-Fi off, whatever asks; Bluetooth works");
	int armed = ne_armed > 0 && now_ms() - ne_armed < 4000;
	const struct { int hot; const char *name, *sub; int on; } rows[3] = {
		{HOT_BTIDLE, "Bluetooth off when unused", "After 15 min on with nothing connected", bt_idle_on()},
		{HOT_BOON,   "Boondocking",               boon_sub, rm == RADIO_BOONDOCKING},
		{HOT_NOEMIT, "No emissions",              armed ? "Tap again: the sound stops with Bluetooth"
								: "No Wi-Fi, no Bluetooth, no sound", rm == RADIO_NO_EMISSIONS},
	};
	for (int k = 0; k < 3; k++) {
		double sx = DW - MARGIN - SWITCH_W, sy = ry + (sh_row - SWITCH_H) / 2;
		text_box(SEMI, 10.2, MARGIN, ry + 2, sx - MARGIN - 16, 30, LEFT, BLACK, rows[k].name);
		text_box(SANS, 8.8, MARGIN, ry + 31, sx - MARGIN - 16, 26, LEFT, GRAY, rows[k].sub);
		switch_pill(sx, sy, rows[k].on, BLACK);
		hot_shape(rows[k].hot, sx - 8, sy - 6, SWITCH_W + 16, SWITCH_H + 12, sx, sy, SWITCH_W, SWITCH_H, SWITCH_H / 2);
		if (k < 2) hline(MARGIN, DW - MARGIN, ry + sh_row - 1, 1.5, LIGHT);
		ry += sh_row;
	}
	if (bt_npages > 1) dock_pages(bt_page, bt_npages, NULL);
}
static void bt_forget_yes(void *ctx) {
	const BtView *bt = bt_view();
	int idx = (int)(intptr_t)ctx;
	int s = bt_state();
	if (idx >= 0 && idx < bt->ndev && (s == 1 || s == 2)) bt_forget(idx);
	redraw(RD_FAST);
}
static void bt_event(const Ev *e) {
	const BtView *bt = bt_view();
	if (e->type == EV_TAP && e->hot == HOT_BACK) { return_at = 0; pop(); return; }
	if (!bt->adding && bt_npages > 1 && pager_event(e, &bt_page, bt_npages, PG_WRAP)) {
		redraw(RD_FAST);
		return;
	}
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_PG_PREV && bt_npages > 1) { bt_page = (bt_page + bt_npages - 1) % bt_npages; redraw(RD_FAST); return; }
	if (e->hot == HOT_PG_NEXT && bt_npages > 1) { bt_page = (bt_page + 1) % bt_npages; redraw(RD_FAST); return; }
	int s = bt_state(), on = s == 1 || s == 2;
	if (e->hot == HOT_BTIDLE) {
		bt_idle_set(!bt_idle_on());
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_BOON) {
		radio_mode_set(radio_mode() == RADIO_BOONDOCKING ? RADIO_NORMAL : RADIO_BOONDOCKING, "Settings \xe2\x80\xba Bluetooth");
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_NOEMIT) {
		int is_on = radio_mode() == RADIO_NO_EMISSIONS;
		if (!is_on && os_media_is_playing() && !(ne_armed > 0 && now_ms() - ne_armed < 4000)) {
			ne_armed = now_ms();
			redraw(RD_FAST);
			return;
		}
		ne_armed = 0;
		radio_mode_set(is_on ? RADIO_NORMAL : RADIO_NO_EMISSIONS, "Settings \xe2\x80\xba Bluetooth");
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_PAIRDEV && on) { bt_scan(); redraw(RD_FAST); return; }
	if (e->hot == HOT_ROUTE_BOTH && btd_active()) { bt_route(3); redraw(RD_FAST); return; }
	if (e->hot == HOT_ROUTE_1 && btd_active()) { bt_route(1); redraw(RD_FAST); return; }
	if (e->hot == HOT_ROUTE_2 && btd_active()) { bt_route(2); redraw(RD_FAST); return; }
	if (e->hot == HOT_SWAP && btd_active()) { bt_swap(); redraw(RD_FAST); return; }
	if (e->hot >= HOT_PIN0 && e->hot < HOT_PIN0 + bt->ndev && btd_active() && on) {
		bt_pin(e->hot - HOT_PIN0);
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_PK_CANCEL) {
		bt_scan_end();
		redraw(RD_FAST);
		return;
	}
	if (e->hot >= HOT_FORGET0 && e->hot < HOT_FORGET0 + bt->ndev && on) {
		int idx = e->hot - HOT_FORGET0;
		char note[180];
		const char *nm = bt->dev[idx].name[0] ? bt->dev[idx].name : bt->dev[idx].addr;
		snprintf(note, sizeof(note), "%s — to use it again, you'll pair it again.", nm);
		ui_confirm(e->y, "Forget this device?", note, "Forget", bt_forget_yes, (void *)(intptr_t)idx);
		return;
	}
	if (e->hot == HOT_SWITCH && s >= 0 && s < 3) {
		if (s != 0) bt_add_end();
		bt_set(s == 0), redraw(RD_FAST);
	}
	else if (e->hot == HOT_SCAN && (s == 1 || s == 2) && !bt_scanning()) bt_scan(), redraw(RD_FAST);
	else if (e->hot >= HOT_DEV0 && e->hot < HOT_DEV0 + bt->ndev && !bt->acting[0] && (s == 1 || s == 2))
		bt_connect(e->hot - HOT_DEV0, !bt->dev[e->hot - HOT_DEV0].connected), redraw(RD_FAST);
	else if (e->hot >= HOT_DISC0 && e->hot < HOT_DISC0 + bt->nfound && !bt->pairing[0] && (s == 1 || s == 2))
		bt_pair(e->hot - HOT_DISC0), redraw(RD_FAST);
}
static void bt_screen_tick(void) {
	const BtView *bt = bt_view();
	bt_tick(2000);
	if (return_at > 0 && top() == &bluetooth_screen && bt->answered_at > return_at && bt->st == 2) {
		logm("bluetooth: connected: back to Listen");
		return_at = 0;
		pop();
		return;
	}
	if (full_look() != shown && !redraw_pending()) redraw(RD_FAST);
}
void bt_listen_open(void) {
	return_at = now_ms();
	push(&bluetooth_screen);
}
static void bt_enter(void) {
	bt_page = 0;
	bt_scan_end();
	bt_ask();
}
Screen bluetooth_screen = {.name = "bluetooth", .enter = bt_enter, .leave = bt_add_end, .draw = bt_draw, .event = bt_event,
			   .tick = bt_screen_tick};
