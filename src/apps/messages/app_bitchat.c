/*
 * app_bitchat.c — Bitchat (2026-11-08, docs/bitchat-proposal.md Plan 4): bitchat's Bluetooth chat on the Kindle Basic
 * 2024 (`rossini bitchat`, a tile in Apps): who's near, their public chat, and private chats with them. The radio, the
 * protocol and the crypto are rossini-bitchat's (bitchat_cmd, rossini/src/rossini_bitchat.c), a child with pipes while
 * the app is open (tab-separated lines; its header has them); this draws and types.
 *
 * Screens: Bitchat (a status line, the Nearby names, the public chat, the box), a private chat (encrypted with Noise
 * once a message has gone or come: its fingerprint; yours marked Delivered, Read), Your name (what phones show).
 * Messages live in memory only, as bitchat's own apps keep them: closing the app forgets them. The nickname is in
 * KAPPS_HOME/config/bitchat.conf ("kindle" until set). Previews: KAPPS_BC_DEMO=1, a made-up conversation, no helper.
 * The box, the scrolling and the bubbles are White Noise's chat's (rossini/src/app_whitenoise.c).
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cfg.h"
#include "apps.h"
#include "editor.h"
#include "helper.h"
#include "keyboard.h"

const char *bitchat_cmd;   /* rossini-bitchat (set by rossini); NULL: the screens draw, nothing is heard */
/* the Kindle Basic's Messages (2026-11-11): set, the title is a pill ("Bitchat" and a chevron) and a tap on it calls
 * this (White Noise in Bitchat's place); the wipe's three taps move to the header's blank band right of it */
int (*bitchat_allowed)(void);
void (*bitchat_switch)(void);
Screen bitchat_screen, bitchat_dm_screen, bitchat_name_screen;

/* ---- what's known (memory only) ---------------------------------------------------------------------------------- */
#define NPEERS 64
/* trust (the helper's): 0 the signing key only announced, 1 proven over Noise, 2 contested (two keys claimed the ID) */
typedef struct { char id[17], nick[64], fp[65]; int direct, secure, unread, here, securing, trust; } Peer;
static Peer peers[NPEERS];
static int npeers;
#define NMSGS 300
typedef struct {
	char chan[17];   /* "" the public chat, else the peer's ID */
	char nick[64], mid[48], from[17];   /* from: the sender's ID (public messages) */
	char *text;
	long long t;     /* ms since 1970 */
	int mine, state, read_sent, lines;   /* state, yours: 'w' waiting for a phone, 'p' public, 's' sending, 'd', 'r', 'f' */
	double h, w;
} Msg;
static Msg msgs[NMSGS];
static int nmsgs;
static char me_id[17], me_fp[65], nick[64] = "kindle", link_state[16] = "starting", dm_peer[17];
static int helper_dead, demo;

static int has_chat(const char *id) {   /* a private chat with ID on record */
	for (int i = 0; i < nmsgs; i++)
		if (!strcmp(msgs[i].chan, id)) return 1;
	return 0;
}
static Peer *peer_get(const char *id, int make) {
	for (int i = 0; i < npeers; i++)
		if (!strcmp(peers[i].id, id)) return &peers[i];
	if (!make) return NULL;
	Peer *p = npeers < NPEERS ? &peers[npeers++] : NULL;
	for (int i = 0; i < npeers && !p; i++)   /* full: someone gone, with no private chat, makes room (in place; R3) */
		if (!peers[i].here && !peers[i].unread && strcmp(peers[i].id, dm_peer) && !has_chat(peers[i].id)) p = &peers[i];
	if (!p) return NULL;
	memset(p, 0, sizeof(*p));
	snprintf(p->id, sizeof(p->id), "%s", id);
	snprintf(p->nick, sizeof(p->nick), "%.8s", id);
	return p;
}
/* NICK as shown: NICK#abcd (its ID's first digits) when someone else goes by it too (S5, 2026-11-09) */
static const char *shown(const char *id, const char *nk, char *b, size_t n) {
	for (int i = 0; i < npeers; i++)
		if (strcmp(peers[i].id, id) && !strcasecmp(peers[i].nick, nk)) {
			snprintf(b, n, "%s#%.4s", nk, id);
			return b;
		}
	return nk;
}
static int nearby(void) {
	int n = 0;
	for (int i = 0; i < npeers; i++) n += peers[i].here;
	return n;
}
static void unesc(char *s) {
	int k = 0;
	for (int i = 0; s[i]; i++)
		if (s[i] == '\\' && s[i + 1]) i++, s[k++] = s[i] == 'n' ? '\n' : s[i] == 't' ? '\t' : s[i];
		else s[k++] = s[i];
	s[k] = 0;
}
static void esc(char *o, size_t cap, const char *s, int n) {
	size_t k = 0;
	for (int i = 0; i < n && k + 3 < cap; i++)
		if (s[i] == '\\') o[k++] = '\\', o[k++] = '\\';
		else if (s[i] == '\n') o[k++] = '\\', o[k++] = 'n';
		else if (s[i] == '\t') o[k++] = '\\', o[k++] = 't';
		else if (s[i] != '\r') o[k++] = s[i];
	o[k] = 0;
}

/* ---- the helper: rossini-bitchat, a child with pipes, as Audiobooks' player ------------------------------------- */
static Helper hp = HELPER_INIT;   /* (helper.c) */
static void hp_send(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void hp_send(const char *fmt, ...) {
	if (hp.wfd < 0) return;
	char b[2400];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof(b) - 1, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
	b[n++] = '\n';
	helper_send(&hp, b, (size_t)n);
}
static void hp_stop(void) {   /* `quit`, then let it go: it sends a LEAVE and disconnects by itself (jobs_reap reaps it) */
	if (hp.wfd >= 0) hp_send("quit");
	helper_release(&hp);
}
static int wiping_(void);
static void hp_poll(void);
static void hp_start(void) {   /* (not while a wipe runs: the new helper would end `rossini-bitchat -W` before it's done) */
	if (!bitchat_cmd || demo || wiping_() || helper_running(&hp)) return;
	if (bitchat_allowed && !bitchat_allowed()) { logm("bitchat: off in Messages' settings: no helper"); return; }
	hp_stop();
	char *const av[] = {(char *)bitchat_cmd, NULL};
	if (!helper_start(&hp, av, NULL)) return;
	helper_watch(&hp, hp_poll);
	helper_dead = 0;
	snprintf(link_state, sizeof(link_state), "starting");
	char e[200];
	esc(e, sizeof(e), nick, (int)strlen(nick));
	hp_send("nick\t%s", e);
	logm("bitchat: %s started (pid %d)", bitchat_cmd, (int)hp.pid);
}

/* ---- the messages -------------------------------------------------------------------------------------------------- */
#define T_PT 9.0
#define NAME_PT 8.0
#define NAME_H 30.0
#define BUB_PX 18.0
#define BUB_PY 10.0
#define BUB_R 20.0
#define TAIL_H 16.0
#define GAP 22.0
#define FOOT_H 30.0
#define TEXT_W (DW - 2 * MARGIN - 10)
#define BUB_MAXW (DW - 2 * MARGIN - 90)
static void msg_layout(Msg *m) {
	double inner = m->mine ? BUB_MAXW - 2 * BUB_PX : TEXT_W;
	m->lines = text_lines(SANS, T_PT, inner, m->text);
	if (m->lines < 1) m->lines = 1;
	double lh = line_h(SANS, T_PT);
	if (m->mine) {
		m->w = m->lines == 1 && !strchr(m->text, '\n') ? fmin(text_w(SANS, T_PT, m->text), inner) + 2 * BUB_PX : BUB_MAXW;
		m->h = m->lines * lh + 2 * BUB_PY + TAIL_H + FOOT_H;
	} else m->w = TEXT_W, m->h = NAME_H + m->lines * lh;
}
static long long wall_ms(void);
static Msg *msg_add(const char *chan, const char *nk, const char *mid, const char *text, long long t, int mine, int state) {
	if (nmsgs == NMSGS) free(msgs[0].text), memmove(msgs, msgs + 1, sizeof(msgs[0]) * (NMSGS - 1)), nmsgs--;
	if (t > wall_ms() + 120000) t = wall_ms();   /* (a time from the future would stay at the bottom; S1) */
	int i = nmsgs;   /* in time order (sync replies from a phone can be older than what's here) */
	while (i > 0 && msgs[i - 1].t > t) i--;
	memmove(msgs + i + 1, msgs + i, sizeof(msgs[0]) * (size_t)(nmsgs - i));
	nmsgs++;
	Msg *m = &msgs[i];
	memset(m, 0, sizeof(*m));
	snprintf(m->chan, sizeof(m->chan), "%s", chan);
	snprintf(m->nick, sizeof(m->nick), "%s", nk);
	snprintf(m->mid, sizeof(m->mid), "%s", mid ? mid : "");
	m->text = strdup(text ? text : "");
	m->t = t, m->mine = mine, m->state = state;
	msg_layout(m);
	return m;
}
static long long wall_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static void clock_str(long long t, char *o, size_t n) {   /* "2:41 PM" */
	time_t tt = (time_t)(t / 1000);
	struct tm a;
	localtime_r(&tt, &a);
	strftime(o, n, "%I:%M %p", &a);
	if (o[0] == '0') memmove(o, o + 1, strlen(o));
}

/* ---- what's on screen: the chat of CHAN (public "" or a peer) ----------------------------------------------------- */
static const char *chan(void) { return top() == &bitchat_dm_screen ? dm_peer : ""; }
static int on_chat(void) { return top() == &bitchat_screen || top() == &bitchat_dm_screen; }
#define STATUS_H 44.0
#define CHIP_H 50.0
#define CHIP_GAP 10.0
#define MAX_LINES 4
#define BOX_R 28.0
#define BOX_PX 22.0
#define BOX_PY 12.0
#define SB 62.0
#define E_PT 11.0
enum { HOT_SEND = 7300, HOT_STATUS, HOT_NAME, HOT_SAVE, HOT_TITLE, HOT_WIPE_NO, HOT_WIPE_YES, HOT_SWITCH, HOT_PEER0 = 7400 };
static int wipe_ask, wiping;   /* the "Wipe everything?" card is up; a wipe is under way (rossini-bitchat -W) */
static int box_lines = 1, was_empty = 1, chip_rows;
static double off, drag_y0, drag_off0, last_frame;
static int dragging, drag_moved, frame_due;
static double strip_h(void) { return top() == &bitchat_screen ? chip_rows * (CHIP_H + CHIP_GAP) + 6 : 0; }
static double view_top(void) { return HEADER_H + STATUS_H + strip_h(); }
static double box_bottom(void) { return ed_osk() ? KB_TOP - 12 : DH - 18; }
static double box_h(void) { return box_lines * ed_line_h() + 2 * BOX_PY; }
static double box_top(void) { return box_bottom() - box_h(); }
static double box_x(void) { return MARGIN - 6; }
static double box_w(void) { return DW - 2 * MARGIN + 6 - SB - 12; }
static double msgs_bottom(void) { return box_top() - 14; }
static double view_h(void) { return msgs_bottom() - view_top(); }
static double content_h(void) {
	double h = 0;
	const char *c = chan();
	for (int i = 0; i < nmsgs; i++)
		if (!strcmp(msgs[i].chan, c)) h += msgs[i].h + GAP;
	return h + 10;
}
static double max_off(void) { return fmax(0, content_h() - view_h()); }
static void clamp_off(void) { off = fmin(fmax(off, 0), max_off()); }
static int box_empty(void) {
	int n;
	const char *t = ed_text(&n);
	for (int i = 0; i < n; i++)
		if (t[i] != ' ' && t[i] != '\n') return 0;
	return 1;
}
/* the tick: 250 ms only while a drag's last frame is owed (frame_due); else the editor's own rate. The helper's lines
 * come by themselves (helper_watch). (250 always, "for the helper's lines", until 2026-11-15) */
static int frame_due;
static void keep_tick(void) {
	if (!on_chat()) return;
	Screen *t = top();
	if (frame_due) { if (!t->tick_ms) t->tick_ms = 250; }
	else if (t->tick_ms == 250) t->tick_ms = 0;
}
static void place_editor(void) {
	double y = box_top() + BOX_PY, b = y + box_lines * ed_line_h();
	ed_area(y, b, b);
}

/* the status line: where the link is; "You: NICK" at its right (a tap: Your name) */
static void status_text(char *o, size_t n) {
	if (!bitchat_cmd && !demo) snprintf(o, n, "Bitchat's helper isn't on this Kindle");
	else if (wiping) snprintf(o, n, "Wiping…");
	else if (helper_dead) snprintf(o, n, "Bitchat stopped · tap to start it again");
	else if (!strcmp(link_state, "linked")) {
		int k = nearby();
		snprintf(o, n, "Connected · %d %s nearby", k, k == 1 ? "person" : "people");
	} else if (!strcmp(link_state, "linking")) snprintf(o, n, "Connecting to a phone…");
	else if (!strcmp(link_state, "lost")) snprintf(o, n, "The phone went away · looking again…");
	else if (!strcmp(link_state, "error")) snprintf(o, n, "Bluetooth didn't answer · tap to try again");
	else snprintf(o, n, "Looking for bitchat phones nearby…");
}
static void lock_glyph(double x, double y, int g) {   /* a padlock, 18 wide, its top at y */
	arc(x + 9, y + 9, 5.5, 2.4, 180, 360, g);
	line(x + 3.5, y + 9, x + 3.5, y + 11, 2.4, g), line(x + 14.5, y + 9, x + 14.5, y + 11, 2.4, g);
	round_rect(x, y + 11, 18, 14, 3, g);
}
static void draw_status(void) {
	double y = HEADER_H;
	char s[120], me[100];
	fill_rect(0, y, DW, STATUS_H, WHITE);
	if (top() == &bitchat_dm_screen) {
		Peer *p = peer_get(dm_peer, 0);
		if (p && p->secure) {
			char fp[40];
			snprintf(fp, sizeof(fp), "%.4s %.4s %.4s %.4s", p->fp, p->fp + 4, p->fp + 8, p->fp + 12);
			lock_glyph(MARGIN, y + 8, BLACK);
			text(SEMI, 9, MARGIN + 28, y + 8, BLACK, "Encrypted");
			text(SANS, 8, MARGIN + 34 + text_w(SEMI, 9, "Encrypted"), y + 10, GRAY, fp);
		} else
			text_box(SANS, 9, MARGIN, y, DW - 2 * MARGIN, STATUS_H - 8, LEFT, DARK,
				 p && p->securing ? "Securing the chat…" : !p || !p->here ? "Not nearby right now" : "Not encrypted yet · it will be once a message goes");
	} else {
		status_text(s, sizeof(s));
		snprintf(me, sizeof(me), "You: %s", nick);
		double mw = fmin(text_w(SEMI, 9, me) + 4, 260);
		text_box(SANS, 9, MARGIN, y, DW - 2 * MARGIN - mw - 20, STATUS_H - 8, LEFT, DARK, s);
		text_box(SEMI, 9, DW - MARGIN - mw, y, mw, STATUS_H - 8, RIGHT, BLACK, me);
		hot_plain(HOT_NAME, DW - MARGIN - mw - 10, y, mw + 20, STATUS_H);
		if (!wiping && (helper_dead || !strcmp(link_state, "error"))) hot_plain(HOT_STATUS, MARGIN, y, DW / 2, STATUS_H);
	}
	hline(MARGIN, DW - MARGIN, y + STATUS_H - 4, 1.2, LIGHT);
}
/* the Nearby names: pills, the phone we're linked to first; a lock where a chat is encrypted, a dot for unread */
/* the phone we're linked to, the others near, then people gone with a private chat on record (greyed; R3) */
static int peer_order[NPEERS], npo;
static void order_peers(void) {
	npo = 0;
	for (int pass = 2; pass >= 0; pass--)
		for (int i = 0; i < npeers; i++) {
			Peer *p = &peers[i];
			int in = pass == 2 ? p->here && p->direct : pass == 1 ? p->here && !p->direct : !p->here && (p->unread || has_chat(p->id));
			if (in) peer_order[npo++] = i;
		}
}
static int layout_chips(int draw) {   /* rows used (≤ 2) */
	double x = MARGIN, y = HEADER_H + STATUS_H + 4;
	int rows = npo ? 1 : 0;
	if (!npo && draw) text_box(SANS, 9, MARGIN, y, DW - 2 * MARGIN, CHIP_H, LEFT, GRAY, "No one nearby yet");
	for (int k = 0; k < npo; k++) {
		Peer *p = &peers[peer_order[k]];
		char nb[80];
		const char *nm = shown(p->id, p->nick, nb, sizeof(nb));
		double w = fmin(text_w(SEMI, 9, nm), 260) + 44 + (p->secure ? 24 : 0) + (p->unread ? 20 : 0);
		if (x + w > DW - MARGIN && x > MARGIN) {
			if (rows == 2) break;
			rows++, x = MARGIN, y += CHIP_H + CHIP_GAP;
		}
		if (draw) {
			round_frame(x, y, w, CHIP_H, CHIP_H / 2, p->direct ? 2.6 : 1.6, p->direct ? BLACK : p->here ? GRAY : LIGHT);
			double tx = x + 22;
			if (p->secure) lock_glyph(tx, y + 12, p->here ? DARK : GRAY), tx += 24;
			text_box(SEMI, 9, tx, y, w - (tx - x) - 22 - (p->unread ? 20 : 0), CHIP_H, LEFT, p->here ? BLACK : GRAY, nm);
			if (p->unread) disc(x + w - 26, y + CHIP_H / 2, 7, BLACK);
			hot(HOT_PEER0 + peer_order[k], x, y, w, CHIP_H, CHIP_H / 2);
		}
		x += w + CHIP_GAP;
	}
	return rows ? rows : 1;
}
static void draw_msgs(void) {
	double top_y = view_top(), y = msgs_bottom() + off;
	const char *c = chan();
	fill_rect(0, top_y, DW, msgs_bottom() - top_y, WHITE);
	int any = 0;
	for (int i = 0; i < nmsgs && !any; i++) any = !strcmp(msgs[i].chan, c);
	if (!any) {
		text_wrap(SANS, 10, MARGIN + 20, top_y + 60, DW - 2 * MARGIN - 40, 4, 0, CENTRE, DARK,
			  *c ? "No messages yet. What you write here is end-to-end encrypted."
			     : "No messages yet. What you write here goes to everyone nearby running bitchat.");
		return;
	}
	Rect old = current_clip();
	set_clip(drect(0, top_y, DW, msgs_bottom() - top_y));
	y -= 10;
	double lh = line_h(SANS, T_PT);
	for (int i = nmsgs - 1; i >= 0 && y > top_y; i--) {
		Msg *m = &msgs[i];
		if (strcmp(m->chan, c)) continue;
		y -= m->h;
		if (y < msgs_bottom()) {
			char tm[32];
			clock_str(m->t, tm, sizeof(tm));
			if (m->mine) {
				double x = DW - MARGIN - m->w, bh = m->lines * lh + 2 * BUB_PY;
				char foot[80];
				dotted_bubble(x, y, m->w, bh, BUB_R);
				text_wrap(SANS, T_PT, x + BUB_PX, y + BUB_PY, m->w - 2 * BUB_PX + 1, 0, 0, LEFT, BLACK, m->text);
				const char *st = m->state == 'w' ? "Sends when a phone is near" : m->state == 's' ? "Sending…" : m->state == 'd' ? "Delivered"
						 : m->state == 'r' ? "Read" : m->state == 'f' ? (*c ? "Not delivered" : "Not sent") : "";
				snprintf(foot, sizeof(foot), "%s%s%s", tm, *st ? " · " : "", st);
				text_box(m->state == 'f' ? SEMI : SANS, NAME_PT, MARGIN, y + bh + TAIL_H, DW - 2 * MARGIN, FOOT_H, RIGHT,
					 m->state == 'f' ? BLACK : GRAY, foot);
			} else {
				double nx = MARGIN;
				if (!*c) {   /* the name (#abcd if shared), and whether its key is proven (S3, S5) */
					char nb[80];
					Peer *p = m->from[0] ? peer_get(m->from, 0) : NULL;
					nx = text(SEMI, NAME_PT, MARGIN, y, DARK, m->from[0] ? shown(m->from, m->nick, nb, sizeof(nb)) : m->nick) + 14;
					if (p && p->trust != 1) nx = text(SANS, NAME_PT, nx, y, GRAY, p->trust == 2 ? "disputed ·" : "unverified ·") + 10;
				}
				text(SANS, NAME_PT, nx, y, GRAY, tm);
				text_wrap(SANS, T_PT, MARGIN, y + NAME_H, TEXT_W, 0, 0, LEFT, BLACK, m->text);
			}
		}
		y -= GAP;
	}
	if (off > 1) {   /* back to the newest */
		double cx = DW / 2, cy = msgs_bottom() - 44;
		disc(cx, cy, 34, WHITE), disc(cx, cy, 30, BLACK);
		line(cx, cy - 13, cx, cy + 13, 5, WHITE), line(cx - 11, cy + 2, cx, cy + 13, 5, WHITE), line(cx + 11, cy + 2, cx, cy + 13, 5, WHITE);
	}
	set_clip(old);
}
static int on_down_arrow(double x, double y) { return off > 1 && hypot(x - DW / 2, y - (msgs_bottom() - 44)) <= 44; }
static void repaint_msgs(void) {
	if (!on_chat() || redraw_pending()) return;
	draw_msgs();
	update(drect(0, view_top(), DW, msgs_bottom() - view_top()), WF_GL16, 0);
}
static void send_xy(double *x, double *y) { *x = DW - MARGIN - SB / 2, *y = box_bottom() - (ed_line_h() + 2 * BOX_PY) / 2; }
static int can_send(void) { return bitchat_cmd && !helper_dead && (*chan() == 0 || peer_get(dm_peer, 0)); }
static void draw_send(void) {
	double cx, cy;
	send_xy(&cx, &cy);
	fill_rect(cx - SB / 2 - 4, cy - SB / 2 - 4, SB + 8, SB + 8, WHITE);
	disc(cx, cy, SB / 2, !box_empty() && can_send() ? BLACK : LIGHT);
	line(cx, cy + 13, cx, cy - 13, 5, WHITE), line(cx - 11, cy - 2, cx, cy - 13, 5, WHITE), line(cx + 11, cy - 2, cx, cy - 13, 5, WHITE);
	hot(HOT_SEND, cx - SB / 2, cy - SB / 2, SB, SB, SB / 2);
}
static void repaint_send(void) {
	double cx, cy;
	draw_send();
	send_xy(&cx, &cy);
	update(drect(cx - SB / 2 - 4, cy - SB / 2 - 4, SB + 8, SB + 8), WF_GL16, 0);
}
static void draw_box(void) {
	double x = box_x(), y = box_top(), w = box_w(), h = box_h();
	fill_rect(0, y - 12, DW, h + 24, WHITE);
	round_rect(x, y, w, h, BOX_R, WHITE);
	round_frame(x, y, w, h, BOX_R, 2.5, ed_kb_on() ? BLACK : GRAY);
	ed_draw_text();
	if (box_empty() && !ed_kb_on()) text(SANS, E_PT, x + BOX_PX, y + BOX_PY, GRAY, *chan() ? "Private message" : "Message everyone nearby");
	draw_send();
}
/* "Wipe everything?" (a triple tap on the title, as bitchat's own: its "wipe all data?"), a card over the chat */
static void draw_wipe(void) {
	double x = MARGIN, w = DW - 2 * MARGIN, y = 270, h = 450;
	fill_rect(x - 8, y - 8, w + 16, h + 16, WHITE);
	round_rect(x, y, w, h, 24, WHITE);
	round_frame(x, y, w, h, 24, 3, BLACK);
	text_box(SEMI, 15, x + 36, y + 30, w - 72, 60, LEFT, BLACK, "Wipe everything?");
	text_wrap(SANS, 11, x + 36, y + 100, w - 72, 5, 0, LEFT, DARK,
		  "Every message, the people seen, your name and this Kindle's bitchat identity. Phones nearby will see a new, "
		  "anonymous peer.");
	double bw = (w - 72 - 24) / 2;
	button(HOT_WIPE_NO, x + 36, y + h - 110, bw, 80, "Cancel", 0);
	button(HOT_WIPE_YES, x + 36 + bw + 24, y + h - 110, bw, 80, "Wipe", 1);
}
static void draw_chat(void) {
	clear_screen(WHITE);
	const char *title = "Bitchat";
	char nb[80];
	if (top() == &bitchat_dm_screen) {
		Peer *p = peer_get(dm_peer, 0);
		title = p ? shown(p->id, p->nick, nb, sizeof(nb)) : "Private chat";
		header(title, NULL, 0);
	} else {
		if (bitchat_switch) {   /* (the pill switches; three taps beside it: the wipe) */
			double r = header_switch(title, NULL, 0, HOT_SWITCH) + 8;
			if (header_right_x() - 8 > r) hot_plain(HOT_TITLE, r, 0, header_right_x() - 8 - r, HEADER_H);
		} else header(title, NULL, 0);
		order_peers();
		chip_rows = layout_chips(1);
	}
	if (!bitchat_switch || top() != &bitchat_screen)
		hot_plain(HOT_TITLE, 76, 0, fmin(text_w(SEMI, 15, title) + 40, DW - 76 - 140), HEADER_H);   /* (three taps: the wipe) */
	draw_status();
	draw_msgs();
	draw_box();
	if (ed_osk()) kb_draw();
	if (wipe_ask) draw_wipe();
}

/* ---- the helper's lines ---------------------------------------------------------------------------------------- */
static void send_reads(void) {   /* the private chat on screen: its messages read */
	for (int i = 0; i < nmsgs; i++)
		if (!msgs[i].mine && !msgs[i].read_sent && !strcmp(msgs[i].chan, dm_peer) && msgs[i].mid[0])
			hp_send("read\t%s\t%s", dm_peer, msgs[i].mid), msgs[i].read_sent = 1;
	Peer *p = peer_get(dm_peer, 0);
	if (p) p->unread = 0;
}
static void hp_line(char *l) {
	char *f[6] = {l};
	int nf = 1, full = 0, msg = 0;
	for (char *p = l; *p && nf < 6; p++)
		if (*p == '\t') *p = 0, f[nf++] = p + 1;
	if (!strcmp(f[0], "me") && nf >= 3) snprintf(me_id, sizeof(me_id), "%s", f[1]), snprintf(me_fp, sizeof(me_fp), "%s", f[2]);
	else if (!strcmp(f[0], "state") && nf >= 2) {
		if (strcmp(link_state, f[1])) full = 1;
		snprintf(link_state, sizeof(link_state), "%s", f[1]);
		if (!strcmp(f[1], "linked"))
			for (int i = 0; i < nmsgs; i++)
				if (msgs[i].state == 'w') msgs[i].state = 's';   /* (then `sent MID`) */
	} else if (!strcmp(f[0], "peer") && nf >= 4) {
		Peer *p = peer_get(f[1], 1);
		if (p) unesc(f[3]), snprintf(p->nick, sizeof(p->nick), "%s", f[3]), p->direct = atoi(f[2]), p->here = 1, full = 1;
		if (p && nf >= 5) p->trust = atoi(f[4]);
	} else if (!strcmp(f[0], "gone") && nf >= 2) {
		Peer *p = peer_get(f[1], 0);
		if (p) p->here = 0, p->direct = 0, full = 1;
	} else if (!strcmp(f[0], "pub") && nf >= 5) {
		unesc(f[3]), unesc(f[4]);
		Msg *m = msg_add("", f[3], NULL, f[4], atoll(f[2]), 0, 0);
		snprintf(m->from, sizeof(m->from), "%s", f[1]), msg = !*chan();
	} else if ((!strcmp(f[0], "sent") || !strcmp(f[0], "unsent")) && nf >= 2) {   /* a public message of ours (R6) */
		for (int i = nmsgs - 1; i >= 0; i--)
			if (msgs[i].mine && !msgs[i].chan[0] && !strcmp(msgs[i].mid, f[1])) {
				msgs[i].state = f[0][0] == 's' ? 'p' : 'f', msg = !*chan();
				break;
			}
	} else if (!strcmp(f[0], "dm") && nf >= 5) {
		Peer *p = peer_get(f[1], 1);
		unesc(f[4]);
		msg_add(f[1], p ? p->nick : f[1], f[2], f[4], atoll(f[3]), 0, 0);
		if (top() == &bitchat_dm_screen && !strcmp(dm_peer, f[1])) send_reads(), msg = 1;
		else if (p) p->unread++, full = top() == &bitchat_screen;
	} else if (!strcmp(f[0], "secure") && nf >= 3) {
		Peer *p = peer_get(f[1], 1);
		if (p) p->secure = atoi(f[2]), p->securing = 0, snprintf(p->fp, sizeof(p->fp), "%s", nf >= 4 ? f[3] : ""), full = 1;
	} else if (!strcmp(f[0], "ack") && nf >= 4) {
		for (int i = nmsgs - 1; i >= 0; i--)
			if (msgs[i].mine && !strcmp(msgs[i].mid, f[2])) {
				int s = !strcmp(f[3], "read") ? 'r' : !strcmp(f[3], "delivered") ? 'd' : 'f';
				if (!(msgs[i].state == 'r' && s == 'd')) msgs[i].state = s;   /* (a late "delivered" after "read") */
				if (s == 'f') {
					Peer *p = peer_get(f[1], 0);
					if (p) p->securing = 0;
				}
				msg = !strcmp(chan(), f[1]);
				break;
			}
	} else if (!strcmp(f[0], "log") && nf >= 2) logm("bitchat: %s", f[1]);
	if (full && on_chat()) redraw(RD_FAST);
	else if (msg) repaint_msgs();
}
static void hp_poll(void) {
	if (helper_poll(&hp, hp_line) < 0) {
		logm("bitchat: the helper ended");
		hp_stop();
		helper_dead = 1;
		if (on_chat()) redraw(RD_FAST);
	}
}

/* ---- the box: one editor, opened by whichever chat is on top (its draft kept) ------------------------------------ */
static char *draft_pub, *draft_dm;
static void send_message(void);
static int enter_sends(void) {
	if (!box_empty() && can_send()) send_message();
	return 1;
}
static int box_changed(void) {
	int n = ed_lines();
	if (n < 1) n = 1;
	if (n > MAX_LINES) n = MAX_LINES;
	int empty = box_empty();
	if (n != box_lines) {
		box_lines = n, was_empty = empty;
		place_editor();
		redraw(RD_FAST);
		return 1;
	}
	if (empty != was_empty) was_empty = empty, repaint_send();
	return 0;
}
static void kb_changed(int on) {
	(void)on;
	place_editor();
}
static void box_open(Screen *s) {
	EdOpts o = {.screen = s, .x = box_x() + BOX_PX, .w = box_w() - 2 * BOX_PX, .pt = E_PT, .fx = box_x() + 8,
		    .fw = box_w() - 16, .changed = box_changed, .kb_changed = kb_changed, .enter = enter_sends};
	const char *d = s == &bitchat_dm_screen ? draft_dm : draft_pub;
	ed_open(&o, d, d ? (int)strlen(d) : 0, 0);
	int n = ed_lines();
	box_lines = n < 1 ? 1 : n > MAX_LINES ? MAX_LINES : n;
	was_empty = box_empty(), off = 0, dragging = drag_moved = frame_due = 0;
	place_editor();
	s->tick_ms = 0;
}
static void box_close(Screen *s) {
	int n;
	const char *t = ed_text(&n);
	char **d = s == &bitchat_dm_screen ? &draft_dm : &draft_pub;
	free(*d), *d = n > 0 ? strndup(t, (size_t)n) : NULL;
	ed_close();
	s->tick_ms = 0;
}
static void send_message(void) {
	int n;
	const char *t = ed_text(&n);
	while (n > 0 && (t[n - 1] == ' ' || t[n - 1] == '\n')) n--;
	while (n > 0 && (*t == ' ' || *t == '\n')) t++, n--;
	if (n <= 0) return;
	int cap = *chan() ? 240 : 1000;   /* (a private message is one TLV of ≤ 255 bytes; a public one is split by the helper) */
	if (n > cap) {
		n = cap;
		while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) n--;
	}
	char text[1100], e[2200];
	memcpy(text, t, (size_t)n), text[n] = 0;
	esc(e, sizeof(e), text, n);
	unsigned char r[16];   /* a message ID: a UUID, as the phones make them */
	char mid[40];
	int fd = open("/dev/urandom", O_RDONLY);
	if (fd < 0 || read(fd, r, 16) != 16) for (int i = 0; i < 16; i++) r[i] = (unsigned char)(rand() ^ (int)now_ms());
	if (fd >= 0) close(fd);
	r[6] = (r[6] & 0x0f) | 0x40, r[8] = (r[8] & 0x3f) | 0x80;
	snprintf(mid, sizeof(mid), "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X", r[0], r[1], r[2], r[3], r[4], r[5],
		 r[6], r[7], r[8], r[9], r[10], r[11], r[12], r[13], r[14], r[15]);
	if (*chan()) {
		hp_send("dm\t%s\t%s\t%s", dm_peer, mid, e);
		msg_add(dm_peer, nick, mid, text, wall_ms(), 1, 's');
		Peer *p = peer_get(dm_peer, 0);
		if (p && !p->secure) p->securing = 1;
	} else {
		hp_send("say\t%s\t%s", mid, e);   /* (`sent MID` once it's out, `unsent MID` if it can't go) */
		msg_add("", nick, mid, text, wall_ms(), 1, strcmp(link_state, "linked") ? 'w' : 's');
	}
	ed_clear();
	box_lines = 1, was_empty = 1, off = 0;
	place_editor();
	redraw(RD_FAST);
}

/* ---- the chat screens' events (Bitchat's and a private chat's) ---------------------------------------------------- */
static void wipe_now(void);
static void chat_event(const Ev *e) {
	if (wipe_ask) {   /* the card: Wipe, or anything else cancels */
		if (e->type == EV_TAP) {
			if (e->hot == HOT_WIPE_YES) wipe_now();
			else wipe_ask = 0, redraw(RD_FAST);
		}
		return;
	}
	if (e->type == EV_TAP && e->hot == HOT_SWITCH && bitchat_switch) { bitchat_switch(); return; }
	if (e->type == EV_TAP && e->hot == HOT_TITLE) {   /* three taps, each within 0.7 s of the last */
		static double t0;
		static int taps;
		taps = now_ms() - t0 < 700 ? taps + 1 : 1, t0 = now_ms();
		if (taps >= 3) {
			taps = 0, wipe_ask = 1;
			if (ed_kb_on()) ed_set_kb(0);
			redraw(RD_FAST);
		}
		return;
	}
	int in_view = e->y0 > view_top() && e->y0 < msgs_bottom();
	if (!(dragging && (e->type == EV_MOVE || e->type == EV_UP)) && ed_event(e)) { keep_tick(); return; }
	switch (e->type) {
	case EV_DOWN:
		if (in_view) dragging = 1, drag_moved = 0, drag_y0 = e->y, drag_off0 = off;
		return;
	case EV_MOVE:
		if (!dragging) return;
		if (fabs(e->y - drag_y0) > 12) drag_moved = 1;
		if (drag_moved) off = drag_off0 + (e->y - drag_y0), clamp_off(), frame_due = 1;
		return;
	case EV_UP:
		if (!dragging) return;
		dragging = 0;
		if (drag_moved) frame_due = 0, repaint_msgs();
		return;
	case EV_KEY:
		off += (!strcmp(e->key, "pageup") ? 1 : -1) * view_h() * 0.85, clamp_off(), repaint_msgs();
		return;
	case EV_SWIPE:
		return;
	case EV_TAP:
		if (drag_moved && in_view) return;
		if (e->hot == HOT_BACK) { pop(); return; }
		if (e->hot == HOT_SEND) {
			if (can_send()) send_message();
			return;
		}
		if (e->hot == HOT_NAME) { box_close(top()), push(&bitchat_name_screen); return; }   /* (one editor: the box reopens on resume) */
		if (e->hot == HOT_STATUS) { helper_dead = 0, hp_start(), redraw(RD_FAST); return; }
		if (e->hot >= HOT_PEER0 && e->hot < HOT_PEER0 + npeers) {
			box_close(top());
			snprintf(dm_peer, sizeof(dm_peer), "%s", peers[e->hot - HOT_PEER0].id);
			push(&bitchat_dm_screen);
			return;
		}
		if (on_down_arrow(e->x, e->y)) { off = 0, repaint_msgs(); return; }
		if (in_view && ed_kb_on()) ed_set_kb(0);
		return;
	}
}
static void chat_flush(void) {   /* a drag: a GL16 frame at most every 250 ms (this panel's greys stay right) */
	ed_flush();
	if (frame_due && now_ms() - last_frame >= 250) frame_due = 0, last_frame = now_ms(), repaint_msgs();
	keep_tick();
}
static void chat_tick(void) {
	ed_tick();
	if (frame_due && !dragging) frame_due = 0, repaint_msgs();
	keep_tick();
	hp_poll();
	/* (linked, it kept the Kindle awake while open until 2026-11-21: an app left untouched sleeps at the one setting) */
}

/* ---- demo (previews: KAPPS_BC_DEMO=1) ----------------------------------------------------------------------------- */
static void demo_fill(void) {
	if (npeers) return;
	long long t = wall_ms() - 20 * 60000;
	Peer *a = peer_get("04806dfebf523419", 1), *b = peer_get("9a1c33e07b55d201", 1), *c = peer_get("5be2a9f0c4d61e88", 1),
	     *d = peer_get("e2c4710b9f3a5d66", 1), *g = peer_get("71f0c2d4a8e93b15", 1);
	snprintf(a->nick, sizeof(a->nick), "anon8568"), a->here = a->direct = 1, a->secure = 1, a->trust = 1;
	snprintf(a->fp, sizeof(a->fp), "04806dfebf52341900d0dbbead8e4048717ed265c4795aa7fa930484f90e22d4");
	snprintf(b->nick, sizeof(b->nick), "satoshi"), b->here = 1, b->unread = 1, b->trust = 1;
	snprintf(c->nick, sizeof(c->nick), "coffee-shop"), c->here = 1, c->trust = 0;      /* (its key not proven: "unverified") */
	snprintf(d->nick, sizeof(d->nick), "Satoshi"), d->here = 1, d->trust = 1;          /* (the same name: #abcd) */
	snprintf(g->nick, sizeof(g->nick), "lighthouse"), g->here = 0, g->trust = 1;       /* (gone; a private chat on record) */
	snprintf(link_state, sizeof(link_state), "linked");
	snprintf(msg_add("", "satoshi", NULL, "anyone around the farmers market today?", t, 0, 0)->from, 17, "%s", b->id);
	snprintf(msg_add("", "coffee-shop", NULL, "Fresh pour-over until 2. Mesh folks get 10% off, just show the app.", t + 120000, 0, 0)->from, 17,
		 "%s", c->id);
	snprintf(msg_add("", "Satoshi", NULL, "Not that one. I'm by the fountain.", t + 200000, 0, 0)->from, 17, "%s", d->id);
	msg_add("", nick, "P1", "Hello from a Kindle! Reading by the window, say hi.", t + 300000, 1, 'p');
	snprintf(msg_add("", "anon8568", NULL, "No way, a Kindle on bitchat?", t + 360000, 0, 0)->from, 17, "%s", a->id);
	msg_add("", nick, "P2", "It's an e-reader, yes.", t + 380000, 1, 's');
	msg_add("71f0c2d4a8e93b15", "lighthouse", "L1", "See you at the pier tomorrow.", t - 600000, 0, 0);
	msg_add("04806dfebf523419", "anon8568", "D1", "Is that really an e-reader?", t + 400000, 0, 0);
	msg_add("04806dfebf523419", nick, "D2", "It is. Bluetooth, Noise, the works. All on e-ink.", t + 460000, 1, 'r');
	msg_add("04806dfebf523419", "anon8568", "D3", "Amazing. Battery?", t + 520000, 0, 0);
	msg_add("04806dfebf523419", nick, "D4", "Weeks, as long as I close the app.", t + 580000, 1, 'd');
}

/* ---- Bitchat (the public chat) ------------------------------------------------------------------------------------ */
static void load_nick(void) {
	char path[600], p[sizeof(nick)];
	cfg_path(path, sizeof(path), "bitchat.conf");
	if (cfg_get(path, "nick", p, sizeof(p))) snprintf(nick, sizeof(nick), "%s", p);
}
static void save_nick(const char *nk) {   /* NICK ours, in config/bitchat.conf, and told to the helper */
	char path[600], e[200];
	snprintf(nick, sizeof(nick), "%s", nk);
	cfg_path(path, sizeof(path), "bitchat.conf");
	cfg_set(path, "nick", nick);
	esc(e, sizeof(e), nick, (int)strlen(nick));
	hp_send("nick\t%s", e);
}

/* ---- the wipe (2026-11-09, the user: "a triple click gesture which asks us if we want to clear/wipe everything? Same
 * feature as bitchat"): as bitchat's panicClearAllData. At once: the helper stopped (its LEAVE), every message, person
 * and draft gone from memory, the screen redrawn with a flash (no ghost of them on the e-ink), the name anon#### as
 * bitchat makes it. Then, in the background: `rossini-bitchat -W` (the keys overwritten and deleted: a new peer ID
 * next start) and every log's "bitchat:" lines deleted (all of logs/: on the Kindle Basic each app has its own, and
 * Bitchat writes into the one of the process it runs in, logs/apps.txt from Apps); a new helper once that's done. ----------------------------------- */
static int wiping_(void) { return wiping; }
static void wipe_done(int status, const char *out, void *ctx) {
	(void)out, (void)ctx;
	wiping = 0;
	if (status) logm("the wipe's command ended with %d", status);
	if (on_chat()) hp_start(), redraw(RD_FAST);
}
static void wipe_now(void) {
	wipe_ask = 0;
	if (top() == &bitchat_dm_screen) pop();   /* (its draft goes to draft_dm: freed below) */
	hp_stop();
	for (int i = 0; i < nmsgs; i++) free(msgs[i].text);
	nmsgs = npeers = 0, helper_dead = 0, off = 0;
	me_id[0] = me_fp[0] = dm_peer[0] = 0;
	free(draft_pub), free(draft_dm), draft_pub = draft_dm = NULL;
	ed_clear();
	box_lines = 1, was_empty = 1;
	place_editor();
	unsigned char r[2] = {0, 0};
	int fd = open("/dev/urandom", O_RDONLY);
	if (fd < 0 || read(fd, r, 2) != 2) r[0] = (unsigned char)rand(), r[1] = (unsigned char)rand();
	if (fd >= 0) close(fd);
	char nk[16];
	snprintf(nk, sizeof(nk), "anon%04d", 1000 + (r[0] << 8 | r[1]) % 9000);
	save_nick(nk);
	snprintf(link_state, sizeof(link_state), "starting");
	if (bitchat_cmd && !demo) {
		const char *buf = getenv("KAPPS_LOGBUF");
		char cmd[1600];
		snprintf(cmd, sizeof(cmd),
			 "'%s' -W; s=$?; for f in '%s'/logs/*.txt* '%s'/logs/2[0-9]*-[0-9][0-9]/*.txt*%s%s%s; do [ -f \"$f\" ] && sed -i '/ bitchat: /d' \"$f\"; done; exit $s",
			 bitchat_cmd, kapps_home, kapps_home, buf && *buf ? " '" : "", buf && *buf ? buf : "", buf && *buf ? "'" : "");   /* (the
			old months' logs too: logs/YYYY-MM/, sys.c's logs_month) */
		wiping = 1;
		spawn(cmd, wipe_done, NULL);   /* (wipe_done comes even if it can't start) */
	}
	redraw(RD_FLASH);
}

static void main_enter(void) {
	demo = getenv("KAPPS_BC_DEMO") != NULL;
	load_nick();
	if (demo) demo_fill();
	else hp_start();
	box_open(&bitchat_screen);
	if (getenv("KAPPS_PREVIEW") && getenv("KAPPS_KB") && !ed_kb_on()) ed_set_kb(1);
	if (getenv("KAPPS_PREVIEW") && getenv("KAPPS_TYPE")) ed_type(getenv("KAPPS_TYPE")), box_changed();
	if (getenv("KAPPS_PREVIEW") && getenv("KAPPS_BC_WIPE")) wipe_ask = 1;   /* (previews: the card) */
}
static void main_leave(void) {
	wipe_ask = 0;   /* (a wipe under way goes on: wipe_done starts no helper once we're gone) */
	box_close(&bitchat_screen);
	hp_stop();
	for (int i = 0; i < nmsgs; i++) free(msgs[i].text);
	nmsgs = 0, npeers = 0, helper_dead = 0;
	snprintf(link_state, sizeof(link_state), "starting");
	free(draft_pub), free(draft_dm), draft_pub = draft_dm = NULL;
}
static void main_resume(void) { box_open(&bitchat_screen); }
Screen bitchat_screen = {.name = "bitchat", .enter = main_enter, .draw = draw_chat, .event = chat_event, .leave = main_leave,
			 .tick = chat_tick, .flush = chat_flush, .resume = main_resume, .moves = 1};

/* ---- a private chat ------------------------------------------------------------------------------------------------- */
static void dm_enter(void) {
	if (getenv("KAPPS_BC_DEMO")) {   /* (a preview straight onto this screen) */
		demo = 1, demo_fill();
		if (!dm_peer[0]) snprintf(dm_peer, sizeof(dm_peer), "04806dfebf523419");
	}
	free(draft_dm), draft_dm = NULL;
	send_reads();
	box_open(&bitchat_dm_screen);
}
static void dm_leave(void) {
	box_close(&bitchat_dm_screen);
	dm_peer[0] = 0;
}
static void dm_resume(void) { box_open(&bitchat_dm_screen); }
Screen bitchat_dm_screen = {.name = "bitchat-dm", .enter = dm_enter, .draw = draw_chat, .event = chat_event, .leave = dm_leave,
			    .tick = chat_tick, .flush = chat_flush, .resume = dm_resume, .moves = 1};

/* ---- Your name -------------------------------------------------------------------------------------------------------- */
static int name_enter_key(void);
static void name_place(void) { ed_area(HEADER_H + 210, HEADER_H + 210 + ed_line_h(), HEADER_H + 210 + ed_line_h()); }
static void name_open(void) {
	EdOpts o = {.screen = &bitchat_name_screen, .x = MARGIN + 22, .w = DW - 2 * MARGIN - 44, .pt = E_PT, .fx = MARGIN + 6,
		    .fw = DW - 2 * MARGIN - 12, .plain = 1, .enter = name_enter_key};
	ed_open(&o, nick, (int)strlen(nick), 0);
	name_place();
	ed_set_kb(1);
}
static void name_draw(void) {
	clear_screen(WHITE);
	header("Your name", "Save", HOT_SAVE);
	text_wrap(SANS, 10, MARGIN, HEADER_H + 40, DW - 2 * MARGIN, 4, 0, LEFT, DARK,
		  "What bitchat phones nearby show for this Kindle. Up to 29 letters.");
	double y = HEADER_H + 210 - BOX_PY;
	round_frame(MARGIN, y, DW - 2 * MARGIN, ed_line_h() + 2 * BOX_PY, BOX_R, 2.5, BLACK);
	ed_draw();
}
static void name_save(void) {
	int n;
	const char *t = ed_text(&n);
	while (n > 0 && (t[n - 1] == ' ' || t[n - 1] == '\n')) n--;
	while (n > 0 && (*t == ' ' || *t == '\n')) t++, n--;
	if (n > 29) {
		n = 29;
		while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) n--;
	}
	if (n > 0) {
		char nk[64];
		memcpy(nk, t, (size_t)n), nk[n] = 0;
		for (char *p = nk; *p; p++)
			if (*p == '\n' || *p == '\t') *p = ' ';
		save_nick(nk);
	}
	pop();
}
static int name_enter_key(void) {
	name_save();
	return 1;
}
static void name_leave(void) { ed_close(), bitchat_name_screen.tick_ms = 0; }
static void name_event(const Ev *e) {
	if (ed_event(e)) return;
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) pop();
	else if (e->hot == HOT_SAVE) name_save();
}
static void name_tick(void) {
	ed_tick();
	hp_poll();
}
Screen bitchat_name_screen = {.name = "bitchat-name", .enter = name_open, .draw = name_draw, .event = name_event, .leave = name_leave,
			      .tick = name_tick, .flush = ed_flush, .moves = 1};
