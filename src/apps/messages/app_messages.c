/*
 * app_messages.c — Messages (2026-11-11): one tile in Apps for the CyberSlate's messaging protocols, White Noise
 * (app_whitenoise.c: MLS over Nostr relays, through wnkit) and Bitchat (kapps' app_bitchat.c: Bluetooth mesh, through
 * rossini-bitchat). The user: "they should be one app … I don't want it to broadcast bluetooth or connect to relays
 * until one is selected"; "remove the word Messages and have the protocol named instead"; "a popover … such that we are
 * explicit in changing our messaging protocol … we might yet add more in the future".
 *
 *   messages_pick_screen  the first open (nothing chosen yet): a large card per protocol. Nothing is started here: no
 *                         Wi-Fi turned on, no wnkit, no Bluetooth helper. A tap on a card chooses it (config/
 *                         messages.conf "proto=ID") and the protocol's own screen takes this one's place.
 *   messages_menu_screen  the popover under the protocol's screen's title (a pill: its name and a down chevron): a row
 *                         per protocol, the one in use ticked. Choosing another one closes this protocol (its leave:
 *                         wnkit stopped, or Bitchat's helper told to quit) and opens that one in its place, and
 *                         remembers it. A tap outside, or on the one in use, just closes the popover.
 *
 * Apps' Messages tile opens the chosen protocol straight away (rossini_open("messages") → messages_proto()). The
 * deep links `whitenoise` and `bitchat` still open one directly, without choosing it. White Noise's background check
 * (statusrow.c) and the tile's unread badge only run while White Noise is the chosen one.
 * Bitchat is off until turned on (the user, 2026-11-13: "Bitchat should be a toggle where it defaults to off since it's
 * likely insecure and should only be turned on with intention"): Apps › hold Messages › its switch (config/messages.conf
 * "bitchat=1"). Off: no card, no row, the deep link refused (main.c rossini_open) and rossini-bitchat never started
 * (app_bitchat.c hp_start asks bitchat_allowed); turning it off while chosen leaves Messages with nothing chosen.
 * Adding a protocol: a row in PROTOS (its screen's title calls header_switch(…, HOT) and a tap on it messages_menu()).
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "cfg.h"
#include "icons.h"
#include "rossini.h"
#include "settings.h"

typedef struct {
	const char *id, *name, *what, *how;   /* how: what it goes over (the cards' small print) */
	void (*icon)(double cx, double cy, double s, int g);
	Screen *screen;
} Proto;
static const Proto PROTOS[] = {
	{"whitenoise", "White Noise", "Private chats with friends anywhere", "Over the internet · Nostr relays · MLS encryption",
	 icon_whitenoise, &whitenoise_screen},
	{"bitchat", "Bitchat", "Chat with people nearby, no internet", "Over Bluetooth · a mesh of phones · Noise encryption",
	 icon_bitchat, &bitchat_screen},
};
#define NPROTO (int)(sizeof(PROTOS) / sizeof(PROTOS[0]))
enum { HOT_PROTO0 = 50 };

/* ---- the choice: KAPPS_HOME/config/messages.conf "proto=ID" -------------------------------------------------------- */
static const Proto *proto_by_id(const char *id) {
	for (int i = 0; i < NPROTO; i++)
		if (!strcmp(PROTOS[i].id, id)) return &PROTOS[i];
	return NULL;
}
int messages_bitchat_on(void) {   /* (rossini.h) Bitchat turned on in Messages' settings; off by default */
	char path[600], v[8] = "";
	cfg_path(path, sizeof(path), "messages.conf");
	return cfg_get(path, "bitchat", v, sizeof(v)) && !strcmp(v, "1");
}
static int shown(const Proto *p) { return strcmp(p->id, "bitchat") || messages_bitchat_on(); }
static int nshown(void) {
	int n = 0;
	for (int i = 0; i < NPROTO; i++) n += shown(&PROTOS[i]);
	return n;
}
const char *messages_proto(void) {   /* the chosen protocol's ID, "" before one is chosen */
	static char id[32];
	char path[600], p[32];
	cfg_path(path, sizeof(path), "messages.conf");
	id[0] = 0;
	if (cfg_get(path, "proto", p, sizeof(p)) && proto_by_id(p) && shown(proto_by_id(p))) snprintf(id, sizeof(id), "%s", p);
	return id;
}
void messages_set_bitchat(int on) {   /* (rossini.h: Messages' settings page) */
	char path[600];
	cfg_path(path, sizeof(path), "messages.conf");
	cfg_set(path, "bitchat", on ? "1" : "0");
	logm("messages: Bitchat turned %s", on ? "on" : "off");
}
static void choose(const Proto *p) {
	char path[600];
	cfg_path(path, sizeof(path), "messages.conf");
	cfg_set(path, "proto", p->id);
}
static const Proto *cur;   /* the protocol whose screen the popover opened over */
static void go(const Proto *p) {   /* P's screen in the top screen's place (the old one's leave stops its radio) */
	logm("messages: %s", p->id);
	choose(p);
	rossini_front(p->id);
	if (!strcmp(p->id, "whitenoise")) wifi_auto_on();   /* (the relays; Bitchat needs no Wi-Fi) */
	replace_top(p->screen);
	redraw(RD_FULL);
}

/* ---- the first open: a card each ----------------------------------------------------------------------------------- */
#define CARD_Y (HEADER_H + 180)   /* (150 until 2026-11-13: its second line ran under the card) */
#define CARD_H 330.0
#define CARD_GAP 34.0
static void pick_draw(void) {
	clear_screen(WHITE);
	header("Choose a protocol", NULL, 0);
	text_box(BOLD, 15, MARGIN, HEADER_H + 34, DW - 2 * MARGIN, 44, CENTRE, BLACK, "How should this CyberSlate talk?");
	text_wrap(SANS, 10, MARGIN + 30, HEADER_H + 84, DW - 2 * MARGIN - 60, 2, 0, CENTRE, DARK,
		  "Nothing connects until you choose. You can change it later from the name at the top.");
	for (int i = 0, k = 0; i < NPROTO; i++) {
		const Proto *p = &PROTOS[i];
		if (!shown(p)) continue;
		double x = MARGIN, y = CARD_Y + k++ * (CARD_H + CARD_GAP), w = DW - 2 * MARGIN, t = 150;
		round_rect(x, y, w, CARD_H, 28, WHITE);
		round_frame(x, y, w, CARD_H, 28, 3.5, BLACK);
		tile_dark_begin(), icon_tile(x + w / 2, y + 30 + t / 2, t);
		p->icon(x + w / 2, y + 30 + t / 2, t * 0.78, WHITE), tile_dark_end(x + w / 2, y + 30 + t / 2, t, 0);
		text_box(BOLD, 17, x + 20, y + t + 46, w - 40, 50, CENTRE, BLACK, p->name);
		text_box(SANS, 11, x + 20, y + t + 96, w - 40, 36, CENTRE, BLACK, p->what);
		text_box(SANS, 9, x + 20, y + t + 134, w - 40, 30, CENTRE, GRAY, p->how);
		hot(HOT_PROTO0 + i, x, y, w, CARD_H, 28);
	}
	if (!messages_bitchat_on())
		text_wrap(SANS, 9, MARGIN + 30, CARD_Y + nshown() * (CARD_H + CARD_GAP) + 10, DW - 2 * MARGIN - 60, 2, 0, CENTRE, GRAY,
			  "Bitchat (Bluetooth, nearby) is off. Hold Messages in Apps to turn it on.");
}
static void pick_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot >= HOT_PROTO0 && e->hot < HOT_PROTO0 + NPROTO && shown(&PROTOS[e->hot - HOT_PROTO0])) go(&PROTOS[e->hot - HOT_PROTO0]);
}
static void pick_enter(void) { rossini_front("messages"); }
Screen messages_pick_screen = {.name = "messages", .enter = pick_enter, .draw = pick_draw, .event = pick_event};

/* ---- the popover under the title's pill ------------------------------------------------------------------------------ */
#define POP_X (MARGIN - 6)
#define POP_Y (HEADER_H + 8)
#define POP_W (DW - 2 * MARGIN + 12)
#define ROW_H 118.0
#define POP_HEAD 52.0
static double pop_h(void) { return POP_HEAD + nshown() * ROW_H + 10; }
static Rect menu_area(void) { return drect(POP_X - 4, HEADER_H - 8, POP_W + 8, pop_h() + 20); }
static void menu_draw(void) {
	double x = POP_X, y = POP_Y, w = POP_W;
	round_rect(x + 5, y + 7, w, pop_h(), 22, GRAY);   /* (a shadow: it floats over the chat) */
	round_rect(x, y, w, pop_h(), 22, WHITE);
	round_frame(x, y, w, pop_h(), 22, 3, BLACK);
	double tx = 84 + 60, tip[] = {tx - 16, y + 2, tx + 16, y + 2, tx, y - 13};   /* (pointing at the pill) */
	polygon(tip, 3, BLACK);
	text_box(SEMI, 9, x + 26, y + 6, w - 52, POP_HEAD - 6, LEFT, DARK, "Messaging protocol");
	for (int i = 0, k = 0; i < NPROTO; i++) {
		const Proto *p = &PROTOS[i];
		if (!shown(p)) continue;
		double ry = y + POP_HEAD + k++ * ROW_H, t = 76, on = p == cur;
		hline(x + 20, x + w - 20, ry, 1.2, LIGHT);
		tile_dark_begin(), icon_tile(x + 26 + t / 2, ry + ROW_H / 2, t);
		p->icon(x + 26 + t / 2, ry + ROW_H / 2, t * 0.78, WHITE), tile_dark_end(x + 26 + t / 2, ry + ROW_H / 2, t, 0);
		double lx = x + 26 + t + 22, lw = w - (lx - x) - 80;
		text_box(on ? BOLD : SEMI, 13, lx, ry + 14, lw, 44, LEFT, BLACK, p->name);
		text_box(SANS, 9, lx, ry + 58, lw, 30, LEFT, DARK, p->what);
		if (on) {   /* the one in use: a tick in a disc */
			double cx = x + w - 46, cy = ry + ROW_H / 2;
			disc(cx, cy, 20, BLACK);
			line(cx - 9, cy + 1, cx - 2, cy + 8, 4, WHITE), line(cx - 2, cy + 8, cx + 10, cy - 7, 4, WHITE);
		}
		hot(HOT_PROTO0 + i, x, ry, w, ROW_H, 0);
	}
}
static void menu_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	int i = e->hot - HOT_PROTO0;
	pop();   /* (a tap outside, or on the one in use: just closes) */
	if (i >= 0 && i < NPROTO && &PROTOS[i] != cur && shown(&PROTOS[i])) go(&PROTOS[i]);
}
Screen messages_menu_screen = {.name = "messages_menu", .draw = menu_draw, .event = menu_event, .overlay = 1,
			       .area = menu_area};
void messages_menu(void) {   /* (from the protocol's screen: its title's pill) */
	cur = NULL;
	for (int i = 0; i < NPROTO; i++)
		if (top() == PROTOS[i].screen) cur = &PROTOS[i];
	push(&messages_menu_screen);
}

/* ---- Apps › hold Messages: its settings (RApp.settings; in the launcher's own file until 2026-11-15) ------------------ */
enum { HOT_SET_BITCHAT = SETTING_HOT0 };
double messages_settings(double y) {
	int on = messages_bitchat_on();
	y = setting_section(y, "PROTOCOLS");
	y = setting_switch(y, HOT_SET_BITCHAT, "Bitchat", on ? "On: in Messages' protocols" : "Off: hidden, Bluetooth untouched", on);
	text_wrap(SANS, 8.5, MARGIN, y + 10, DW - 2 * MARGIN, 3, 0, LEFT, GRAY,
		  "Bitchat talks to phones nearby over Bluetooth. Its security on the CyberSlate isn't proven: turn it on only "
		  "when you mean to use it. White Noise is always there.");
	y += 110;
	return y;
}
int messages_settings_tap(const Ev *e) {
	if (e->hot != HOT_SET_BITCHAT) return 0;
	messages_set_bitchat(!messages_bitchat_on());
	redraw(RD_FAST);
	return 1;
}
