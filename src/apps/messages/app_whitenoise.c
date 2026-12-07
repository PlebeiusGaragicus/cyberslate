/*
 * app_whitenoise.c — White Noise (Marmot: MLS group messaging over Nostr) on the Kindle Basic 2024 (2026-10-31).
 * The protocol runs in wnkit (whitenoise/src/wnkit.c: MDK's C interface, one client for its whole life, as the phone
 * apps do), started by whitenoise/wnkit.sh while this app is open (and held: /var/run/wnkit.hold has our pid, so the
 * Today page's check doesn't stop it under us). Nothing is typed to set it up.
 *
 * Three screens:
 *   whitenoise_screen       "Messages" (the user's name for it, 2026-10-31; "Messages" on the Today page too): the
 *                           chats, front and centre (the user, 2026-10-31): a row each, title, last message, time,
 *                           unread count; "My code" in the header. Before there is an account: the scribble that makes
 *                           the key, then "Setting up…".
 *   whitenoise_code_screen  My code: the QR of nostr:npub… for White Noise on a phone (New chat → Scan QR Code).
 *   whitenoise_chat_screen  one chat, as Chat looks (the user, 2026-10-31): your messages in Chat's dotted bubbles,
 *                           the others' as plain Markdown under their name (rich.c, like Chat's answers); a reply box
 *                           with the keyboard (editor.c) and Send.
 *
 * Whether yours got out (the user, 2026-10-31: one sent as Wi-Fi came up sat in MDK's queue for 4 minutes and the
 * screen said nothing). As White Noise's phone apps show it (Android's MessageBubbleFooter: a static clock while
 * sending, a filled disc with a check once sent, a warning and retry on failure), under each of your bubbles: the
 * time and ◷ "Sending…" (wnkit has it, no relay yet; "Waiting for connection" while no relay is connected), ✓ the
 * time (a relay has it), ! "Not sent · tap to retry" (MDK gave up: a tap re-drives it, never a duplicate). There
 * is no "read" or "delivered to them": Marmot has no receipts, and the phone apps show none. A send goes out with a
 * token and shows at once (◷) until its row comes back from wnkit; refused outright (rare) → "Not sent · tap to
 * edit" puts the text back. Send works offline: MDK keeps the message and sends it when the relays are back.
 * Also: a day line ("Today", "Yesterday", "Thursday", "Sat, Oct 24") where the day changes, the time beside each
 * sender's name, "New messages" above the first unread as the chat opens, the message replied to (a grey line above
 * the reply), "edited". The chat list marks your last message ◷ / ✓ / ! too ("You: …").
 *
 * Snappy (the user, 2026-10-31: slow on a Wi-Fi without internet, "a toast or other indicator"): nothing waits for
 * wnkit or the relays. The last account, chat list and each chat's messages are in RAM from wnkit's last run, so the
 * list and a chat show at once; a black toast says "Starting White Noise…" / "Connecting to relays…" / "Offline ·
 * sends when connected" over the content until it's so; Send works throughout (the outbox waits for wnkit).
 *
 * wnkit's side, in /var/run/wnkit (WNKIT_RUN): `status` (starting | no-account | ready NPUB | busy … | error … |
 * stopping), `account`, `chats`, `m-GROUP` (one chat), `sends` and `net` (wnkit.c has the formats), `seq`
 * (bumped after each change: read every tick, the rest re-read when it moves), and the `cmd` FIFO (login, open,
 * close, send, retry, read, accept, older, quit; opened non-blocking, so a missing wnkit is an error, never a hang).
 *
 * The key, from a scribble (the user, 2026-10-31: "use the timing of the drawing and pixel data to hash along with
 * any random number generation the kindle might provide"):
 *   - every touch report while drawing (its raw and screen coordinates, kinput's stamp, and this process's
 *     CLOCK_MONOTONIC and CLOCK_REALTIME nanoseconds as it arrives) goes into one SHA-256 (the touch digest);
 *   - when the bar is full and the finger lifts, the drawing's pixels go into a second (the pixel digest);
 *   - secret = SHA-256("kindle-whitenoise-key-v1" ‖ touch digest ‖ pixel digest ‖ 32 bytes of getentropy()), so it
 *     is as strong as the stronger of the scribble and the kernel's generator (fed by the SoC's hardware RNG,
 *     /dev/hwrng = 1020f000.rng). Rehashed with a counter in the ~2^-128 case it isn't a valid secp256k1 key.
 *   - both digests are also written to /dev/urandom: mixed into the kernel's pool (not credited) for the keys MDK
 *     makes itself afterwards (MLS leaf and KeyPackage keys).
 * The nsec goes to wnkit as a `login` line on its FIFO (RAM, root only; never a file) as soon as wnkit says
 * "no-account", and this process wipes its copies right after. wnkit keeps it in its secret store (/var/local).
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "bearssl.h"
#include "editor.h"
#include "keyboard.h"
#include "qrcodegen.h"
#include "rich.h"
#include "rossini.h"

#define TARGET 300               /* touch samples (each ≥ 3 px from the last) to fill the bar */
#define AREA_X MARGIN
#define AREA_Y 190.0
#define AREA_W (DW - 2 * MARGIN)
#define AREA_H 660.0
#define BAR_Y (AREA_Y + AREA_H + 34)
#define BAR_H 22.0
#define PROFILE_NAME "Kindle"
#define HOLD_FILE "/var/run/wnkit.hold"
enum { HOT_RETRY = 1, HOT_CODE, HOT_SEND, HOT_SWITCH, HOT_CHAT = 100 };   /* HOT_CHAT + row */
enum { V_STARTING, V_SCRIBBLE, V_MAKING, V_FAILED, V_READY };

extern Screen whitenoise_code_screen, whitenoise_chat_screen;
static const char *kit_sh(void) { return env_or("WNKIT_SH", "/mnt/us/whitenoise/wnkit.sh"); }
static const char *kit_run(void) { return env_or("WNKIT_RUN", "/var/run/wnkit"); }

static int view, starting, start_failed;
static char status_line[300], npub[100], err[300], seq_seen[32], pending_nsec[80];

static void wipe(void *p, size_t n) {
	volatile unsigned char *v = p;
	while (n--) *v++ = 0;
}

/* ---- wnkit's files and FIFO ------------------------------------------------------------------------------------- */
static int kit_read(const char *name, char *buf, size_t n) {
	char p[600];
	snprintf(p, sizeof(p), "%s/%s", kit_run(), name);
	return read_file(p, buf, n);
}
static int kit_cmd(const char *line) {   /* one line (in one write) to wnkit's FIFO; -1 if wnkit isn't there */
	char p[600];
	snprintf(p, sizeof(p), "%s/cmd", kit_run());
	int fd = open(p, O_WRONLY | O_NONBLOCK);
	if (fd < 0) return -1;
	size_t len = strlen(line);
	char *b = malloc(len + 2);
	int ok = 0;
	if (b) {
		memcpy(b, line, len), b[len] = '\n';
		ok = write(fd, b, len + 1) == (ssize_t)(len + 1);
		wipe(b, len + 1), free(b);
	}
	close(fd);
	return ok ? 0 : -1;
}

/* the chats: GROUP \t UNREAD \t PENDING \t TITLE \t SENDER \t TEXT \t TIME \t STATE (the last message: - not ours) */
#define MAXC 60   /* (12 until 2026-11-15, 9 of them drawn: the list pages now) */
static struct { char group[80], title[120], sender[80], text[300]; int unread, pending; long t; char state; } chats[MAXC];
static int nchats = -1;   /* -1 = not known yet */
static char *field(char **p) {   /* next tab-separated field of a line (NUL-terminated in place) */
	char *s = *p, *t = s ? strchr(s, '\t') : NULL;
	if (t) *t = 0, *p = t + 1;
	else *p = NULL;
	return s ? s : (char *)"";
}
static void load_chats(void) {
	static char buf[32768];
	if (kit_read("chats", buf, sizeof(buf)) < 0) { nchats = -1; return; }
	int n = 0;
	for (char *line = buf, *next; line && *line && n < MAXC; line = next) {
		next = strchr(line, '\n');
		if (next) *next++ = 0;
		if (!*line) continue;
		char *p = line;
		snprintf(chats[n].group, sizeof(chats[n].group), "%s", field(&p));
		chats[n].unread = atoi(field(&p));
		chats[n].pending = atoi(field(&p));
		snprintf(chats[n].title, sizeof(chats[n].title), "%s", field(&p));
		snprintf(chats[n].sender, sizeof(chats[n].sender), "%s", field(&p));
		snprintf(chats[n].text, sizeof(chats[n].text), "%s", field(&p));
		chats[n].t = atol(field(&p));
		chats[n].state = *field(&p);
		if (!strchr("PSF", chats[n].state) || !chats[n].state) chats[n].state = '-';
		if (*chats[n].group) n++;
	}
	nchats = n;
}
/* the followed chat: "GROUP \t TITLE \t MORE \t FIRST_UNREAD", then
 * ID \t TIME \t MINE \t STATE \t FLAGS \t TOKEN \t SENDER \t RSENDER \t RTEXT \t TEXT; laid out with rich.c.
 * After the rows, the outbox: sends wnkit hasn't stored yet (or refused), drawn as yours. */
#define MAXM 200
#define OUTBOX 6
#define TEXT_MAX 4096   /* (> MAX_SEND: an outbox entry of MAX_SEND bytes still ends in a 0) */
typedef struct {
	char id[80], token[40], sender[80], rsender[64], rtext[160], text[TEXT_MAX];
	long t;
	int mine, edited, local;   /* local: an outbox entry, not a row of wnkit's */
	char state;                /* P pending, S on a relay, F failed; outbox: Q waiting for wnkit, X refused; - theirs */
	Rich *r;
	double w, text_h, h;       /* the bubble's (or text's) width, the text's height, the whole block's height */
	int day, fresh, name;      /* a day line above it, "New messages" above it, the sender's name above it */
} Msg;
static Msg msgs[MAXM + OUTBOX];
static int nmsgs, nrows, msg_more;   /* nrows: wnkit's rows (the rest are the outbox); msg_more: `older` has more */
static char msg_group[80], msg_title[120], open_group[80], read_upto[80], first_unread[80];
static char chat_title[120];   /* the header's: the list row's as it opens, then wnkit's (the file empties between chats) */
static int unread_seen;   /* first_unread taken from the first load of this opening (marking read clears it after) */
static void msgs_free(void) {
	for (int i = 0; i < nmsgs; i++) rich_free(msgs[i].r), msgs[i].r = NULL;
	nmsgs = nrows = 0;
}
static struct { char token[40], group[80], text[TEXT_MAX], why[160]; char state; double at; } outbox[OUTBOX];
static int nout;
static void outbox_drop(int k) {
	memmove(outbox + k, outbox + k + 1, sizeof(outbox[0]) * (size_t)(nout - k - 1));
	nout--;
}
/* wnkit's view of the network (`net`): an address, relays connected/total, ours pending; -1: not heard yet */
static int net_addr = -1, net_conn = -1, net_total, net_pend;
static int relays_ok(void) { return net_conn > 0; }
static double retried_at;   /* a tap on a stuck one: "Retrying…" for a few seconds */

#define T_PT 9.0       /* the messages: Chat's size */
#define NAME_PT 8.0    /* a sender's name above their message */
#define NAME_H 30.0
#define BUB_PX 18.0    /* Chat's bubble: inner margins, corner, tail */
#define BUB_PY 10.0
#define BUB_R 20.0
#define TAIL_H 16.0
#define GAP 22.0
#define FOOT_H 30.0    /* under your bubble: the time and whether it got out */
#define FOOT_PT 8.0
#define QUOTE_H 36.0   /* the message it replies to: one grey line */
#define DAY_H 54.0     /* "Today" between days */
#define FRESH_H 48.0   /* "New messages" */
#define NAME_GAP 600   /* the name again after this many seconds, even from the same sender */
static double text_w_max(void) { return DW - 2 * MARGIN - 10; }
static long day_of(long t) { return t > 0 ? (long)ical_day_start((time_t)t, 0) : 0; }
static void decorate(void) {   /* what goes above each one: a day line, "New messages", the sender's name */
	for (int i = 0; i < nmsgs; i++) {
		Msg *m = &msgs[i], *p = i ? &msgs[i - 1] : NULL;
		m->day = !p || day_of(m->t) != day_of(p->t);
		m->fresh = *first_unread && !m->local && !strcmp(m->id, first_unread);
		m->name = !m->mine && (!p || m->day || m->fresh || p->mine || strcmp(p->sender, m->sender) || m->t - p->t > NAME_GAP);
		double above = (m->day ? DAY_H : 0) + (m->fresh ? FRESH_H : 0), q = *m->rtext || *m->rsender ? QUOTE_H : 0;
		if (m->mine) m->h = above + m->text_h + q + 2 * BUB_PY + TAIL_H + FOOT_H;
		else m->h = above + (m->name ? NAME_H : 0) + q + m->text_h;
	}
}
static void layout_msg(int i) {   /* yours: plain, in a bubble ≤ 80% wide; theirs: Markdown, full width, a name above */
	Msg *m = &msgs[i];
	double right = 0, bottom = 0, w = m->mine ? text_w_max() * 0.8 - 2 * BUB_PX : text_w_max();
	RichOpts o = {.markdown = !m->mine, .pt = T_PT, .x = 0, .w = w, .first_top = 0, .top = 0, .bottom = 1e9};
	m->r = rich_layout(*m->text ? m->text : " ", &o);
	if (m->r) rich_extent(m->r, &right, &bottom);
	if (*m->rtext || *m->rsender) right = fmax(right, fmin(w, 260));   /* (room for the quoted line) */
	m->w = m->mine ? right + 2 * BUB_PX : right, m->text_h = bottom;
}
static void cut_utf8(char *s, size_t max) {   /* at most MAX bytes, never inside a character */
	if (strlen(s) <= max) return;
	while (max > 0 && ((unsigned char)s[max] & 0xC0) == 0x80) max--;
	s[max] = 0;
}
static void add_outbox(void) {   /* the outbox's entries for this chat, after wnkit's rows, as yours */
	for (int k = 0; k < nout && nmsgs < MAXM + OUTBOX; k++) {
		if (strcmp(outbox[k].group, open_group)) continue;
		Msg *m = &msgs[nmsgs];
		memset(m, 0, sizeof(*m));
		snprintf(m->id, sizeof(m->id), "~%s", outbox[k].token);
		snprintf(m->token, sizeof(m->token), "%s", outbox[k].token);
		memcpy(m->text, outbox[k].text, sizeof(m->text));
		m->t = time(NULL), m->mine = 1, m->local = 1, m->state = outbox[k].state;
		layout_msg(nmsgs++);
	}
}
static void relayout(void) {   /* the outbox changed: drop its old entries, add the current ones */
	for (int i = nrows; i < nmsgs; i++) rich_free(msgs[i].r), msgs[i].r = NULL;
	nmsgs = nrows;
	add_outbox();
	decorate();
}
static void unescape_text(char *s) {   /* wnkit's messages file: \n, \t, \\ back to themselves */
	char *o = s;
	for (; *s; s++) {
		if (*s == '\\' && s[1] == 'n') *o++ = '\n', s++;
		else if (*s == '\\' && s[1] == 't') *o++ = '\t', s++;
		else if (*s == '\\' && s[1] == '\\') *o++ = '\\', s++;
		else *o++ = *s;
	}
	*o = 0;
}
/* RUN/m-GROUP: wnkit's copy of a chat (in RAM, kept between runs): what was there shows at once as the chat opens,
 * then what wnkit sends live replaces it. LIVE (the header's 5th field) tells them apart: the tag of the copy there
 * when the chat opened (enter_tag) is the cache; any other was written for this opening. */
static char enter_tag[40], live_tag[40];
static int loading_cache;   /* chat_enter's first load: whatever is there is the cache (its tag becomes enter_tag) */
static int kit_restarted;   /* wnkit came back while the chat was open: the first live load settles the outbox */
static int load_messages(void) {   /* 1 = what was loaded is live (written for this opening), not the cache */
	static char buf[524288];
	msgs_free();
	msg_group[0] = msg_title[0] = live_tag[0] = 0;
	char name[100];
	snprintf(name, sizeof(name), "m-%s", open_group);
	if (!*open_group || kit_read(name, buf, sizeof(buf)) < 0) {
		add_outbox(), decorate();
		return 0;
	}
	char *line = buf, *next = strchr(line, '\n');
	if (next) *next++ = 0;
	char *p = line;
	snprintf(msg_group, sizeof(msg_group), "%s", field(&p));
	snprintf(msg_title, sizeof(msg_title), "%s", field(&p));
	msg_more = atoi(field(&p));
	char *fu = field(&p);
	snprintf(live_tag, sizeof(live_tag), "%s", field(&p));
	if (loading_cache) snprintf(enter_tag, sizeof(enter_tag), "%s", live_tag);
	int live = !loading_cache && *live_tag && strcmp(live_tag, enter_tag);
	if (live && !unread_seen && !strcmp(msg_group, open_group)) {   /* (the first live one: before it's marked read) */
		unread_seen = 1;
		snprintf(first_unread, sizeof(first_unread), "%s", strcmp(fu, "-") ? fu : "");
	}
	int total = 0;   /* (only the newest MAXM are kept: count first) */
	for (char *q = next; q && *q; q = strchr(q, '\n'), q = q ? q + 1 : NULL) total++;
	int skip = total > MAXM ? total - MAXM : 0;
	for (line = next; line && *line && nmsgs < MAXM; line = next) {
		next = strchr(line, '\n');
		if (next) *next++ = 0;
		if (skip > 0) { skip--; continue; }
		p = line;
		Msg *m = &msgs[nmsgs];
		memset(m, 0, sizeof(*m));
		snprintf(m->id, sizeof(m->id), "%s", field(&p));
		m->t = atol(field(&p));
		m->mine = atoi(field(&p));
		m->state = *field(&p);
		if (!m->mine || !m->state || !strchr("PSF", m->state)) m->state = '-';
		m->edited = *field(&p) == 'e';
		char *tok = field(&p);
		snprintf(m->token, sizeof(m->token), "%s", strcmp(tok, "-") ? tok : "");
		snprintf(m->sender, sizeof(m->sender), "%s", field(&p));
		snprintf(m->rsender, sizeof(m->rsender), "%s", field(&p));
		char *rt = field(&p);
		if (*rt) rich_snippet(rt, m->rtext, sizeof(m->rtext), NULL);
		char *tx = field(&p);
		unescape_text(tx);   /* (first: the cut below is then never inside an escape) */
		size_t tl = strlen(tx);
		snprintf(m->text, sizeof(m->text), "%s", tx);
		if (tl >= sizeof(m->text)) cut_utf8(m->text, sizeof(m->text) - 4), strcat(m->text, "…");   /* (never mid-character) */
		if (*m->id) nmsgs++;
	}
	nrows = nmsgs;
	for (int k = nout - 1; k >= 0; k--) {   /* an outbox entry whose row is here now: the row shows it */
		int found = 0;
		for (int i = 0; i < nrows && !found; i++) found = *msgs[i].token && !strcmp(msgs[i].token, outbox[k].token);
		if (found) outbox_drop(k);
		else if (live && kit_restarted && outbox[k].state == 'Q' && !strcmp(outbox[k].group, open_group)) {
			outbox[k].state = 'X';   /* (wnkit went and came back, and its chat doesn't have it: it never took it) */
			snprintf(outbox[k].why, sizeof(outbox[k].why), "White Noise restarted before it took this.");
			logm("whitenoise: send %.8s lost in a restart: tap to edit", outbox[k].token);
		}
	}
	if (live) kit_restarted = 0;
	for (int i = 0; i < nmsgs; i++) layout_msg(i);
	add_outbox();
	decorate();
	return live;
}
/* wnkit's `sends`: TOKEN \t OK MESSAGE_ID | FAIL REASON. A refusal marks the outbox entry; one stored but whose row
 * hasn't come in 15 s (the chat wasn't followed, say) is dropped: MDK has it, and the chat shows it when it's back */
static int outbox_tick(void);
static int load_sends(void) {   /* 1 = the outbox changed */
	static char buf[4096];
	int changed = 0;
	if (kit_read("sends", buf, sizeof(buf)) >= 0)
		for (char *line = buf, *next; line && *line; line = next) {
			next = strchr(line, '\n');
			if (next) *next++ = 0;
			char *p = line, *tok = field(&p), *res = field(&p);
			for (int k = 0; k < nout; k++) {
				if (strcmp(outbox[k].token, tok) || outbox[k].state != 'Q') continue;
				if (!strncmp(res, "FAIL", 4)) {
					outbox[k].state = 'X', changed = 1;
					snprintf(outbox[k].why, sizeof(outbox[k].why), "%s", res[4] ? res + 5 : "");
					logm("whitenoise: send refused: %s", outbox[k].why);
				} else if (!strncmp(res, "OK", 2)) outbox[k].state = 'K';   /* (stored: its row is on its way) */
			}
		}
	return changed + outbox_tick();
}
/* every tick too: one stored ('K') whose row hasn't come in 15 s is dropped (MDK has it: it shows when the chat is
 * back). One wnkit hasn't answered ('Q') is never given up on by time: wnkit may just be busy (a retry, an accept),
 * and taking it back then would send it twice. It's settled by its row, a refusal, or a restart (load_messages) */
static int outbox_tick(void) {
	int changed = 0;
	for (int k = nout - 1; k >= 0; k--)
		if (outbox[k].state == 'K' && now_ms() - outbox[k].at > 15000) outbox_drop(k), changed = 1;
	return changed;
}
static void load_net(void) {   /* `net`: "ADDR CONNECTED TOTAL PENDING" */
	char b[64] = "";
	if (kit_read("net", b, sizeof(b)) < 0 || sscanf(b, "%d %d %d %d", &net_addr, &net_conn, &net_total, &net_pend) != 4)
		net_addr = net_conn = -1;
}
/* snappy (the user, 2026-10-31: "it takes a long while to load a chat and seems to even pause when the app is
 * initially loaded"): wnkit's last account and chat list are in RAM (RUN/account, chats), so the list shows at once
 * while wnkit starts (a toast says so); taps work; sends wait in the outbox ('W') until it's up */
static int kit_up, seen_up;     /* wnkit said "ready" (commands go through); it has, since we opened */
static char cached_npub[100];   /* RUN/account */
static void load_account(void) {
	if (kit_read("account", cached_npub, sizeof(cached_npub)) < 0) cached_npub[0] = 0;
	cached_npub[strcspn(cached_npub, "\n")] = 0;
}
static void parse_status(void) {   /* status_line → view, npub, err, kit_up */
	npub[0] = 0, kit_up = 0;
	if (!strncmp(status_line, "ready ", 6)) {
		snprintf(npub, sizeof(npub), "%s", status_line + 6);
		view = V_READY, kit_up = seen_up = 1;
	} else if (!strncmp(status_line, "error ", 6)) {
		snprintf(err, sizeof(err), "%s", status_line + 6);
		view = V_FAILED;
	} else if (!strncmp(status_line, "busy ", 5)) view = V_MAKING;
	else if (!strcmp(status_line, "no-account")) {
		if (view != V_SCRIBBLE && !pending_nsec[0]) view = V_SCRIBBLE;   /* (keeps a scribble in progress) */
		if (pending_nsec[0]) view = V_MAKING;
	} else if (*cached_npub) {   /* starting, stopping, or not there yet: the cached list, and a toast */
		snprintf(npub, sizeof(npub), "%s", cached_npub);
		view = V_READY;
	} else if (view != V_SCRIBBLE) view = V_STARTING;
}
/* the toast: a black pill over the content while the network or wnkit isn't there yet; nothing waits for it */
static const char *shown_toast;
static const char *toast_text(void) {
	if (view != V_READY) return NULL;
	if (!kit_up) return "Starting White Noise…";
	if (net_addr == 0) return wifi_mode_held() ? wifi_off_say("") : "Offline · sends when connected";
	if (net_addr == 1 && net_conn == 0) return "Connecting to relays…";
	return NULL;
}
static void draw_toast(double y) {
	const char *t = shown_toast = toast_text();
	if (!t) return;
	double h = 42, w = text_w(SEMI, 9, t) + 48, x = (DW - w) / 2;
	round_rect(x - 4, y - 4, w + 8, h + 8, (h + 8) / 2, WHITE);   /* (a white rim over what's under it) */
	round_rect(x, y, w, h, h / 2, BLACK);
	text_box(SEMI, 9, x, y, w, h, CENTRE, WHITE, t);
}

/* ---- the scribble -------------------------------------------------------------------------------------------- */
static br_sha256_context touch_ctx;
static int samples, drawing, lastx, lasty, last_pct = -1, scribble_ready;
static double px0, py0;   /* the stroke's last point (design units) */
static Rect dirty;

static int in_area(double x, double y) {
	return x >= AREA_X && x < AREA_X + AREA_W && y >= AREA_Y && y < AREA_Y + AREA_H;
}
static void feed(const Ev *e) {   /* one touch report into the touch digest */
	struct {
		int type, rawx, rawy, devx, devy;
		long cs;
		long long mono_ns, real_ns;
		int n;
	} r;
	struct timespec m, t;
	memset(&r, 0, sizeof(r));
	clock_gettime(CLOCK_MONOTONIC, &m), clock_gettime(CLOCK_REALTIME, &t);
	r.type = e->type, r.rawx = e->rawx, r.rawy = e->rawy, r.devx = e->devx, r.devy = e->devy, r.cs = e->cs;
	r.mono_ns = (long long)m.tv_sec * 1000000000LL + m.tv_nsec, r.real_ns = (long long)t.tv_sec * 1000000000LL + t.tv_nsec;
	r.n = samples;
	br_sha256_update(&touch_ctx, &r, sizeof(r));
	wipe(&r, sizeof(r));
}
static void draw_bar(void) {
	double f = samples >= TARGET ? 1 : (double)samples / TARGET;
	fill_rect(AREA_X, BAR_Y - 4, AREA_W, BAR_H + 8, WHITE);
	round_frame(AREA_X, BAR_Y, AREA_W, BAR_H, BAR_H / 2, 3, BLACK);
	if (f > 0) round_rect(AREA_X, BAR_Y, fmax(BAR_H, AREA_W * f), BAR_H, BAR_H / 2, BLACK);
}
static void dirty_add(double x0, double y0, double x1, double y1) {
	Rect r = drect(fmin(x0, x1) - 6, fmin(y0, y1) - 6, fabs(x1 - x0) + 12, fabs(y1 - y0) + 12);
	dirty = rect_empty(dirty) ? r : rect_union(dirty, r);
}
static void start_scribble(void) {
	samples = 0, drawing = 0, last_pct = -1, dirty = (Rect){0, 0, 0, 0}, scribble_ready = 1;
	br_sha256_init(&touch_ctx);
}

/* ---- the key ------------------------------------------------------------------------------------------------- */
static const uint8_t ORDER[32] = {   /* secp256k1's n */
	0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE,
	0xBA, 0xAE, 0xDC, 0xE6, 0xAF, 0x48, 0xA0, 0x3B, 0xBF, 0xD2, 0x5E, 0x8C, 0xD0, 0x36, 0x41, 0x41};
static int valid_scalar(const uint8_t k[32]) {   /* 0 < k < n */
	int zero = 1;
	for (int i = 0; i < 32; i++) zero &= k[i] == 0;
	if (zero) return 0;
	for (int i = 0; i < 32; i++)
		if (k[i] != ORDER[i]) return k[i] < ORDER[i];
	return 0;
}
static uint32_t polymod(const uint8_t *v, size_t n) {
	static const uint32_t G[5] = {0x3b6a57b2, 0x26508e6d, 0x1ea119fa, 0x3d4233dd, 0x2a1462b3};
	uint32_t c = 1;
	for (size_t i = 0; i < n; i++) {
		uint8_t b = (uint8_t)(c >> 25);
		c = ((c & 0x1ffffff) << 5) ^ v[i];
		for (int k = 0; k < 5; k++)
			if ((b >> k) & 1) c ^= G[k];
	}
	return c;
}
/* NIP-19 / BIP-173 bech32: "nsec" + 32 bytes → out (≥ 64 + 1) */
void wn_bech32(const char *hrp, const uint8_t *data, size_t len, char *out) {
	static const char CS[] = "qpzry9x8gf2tvdw0s3jn54khce6mua7l";
	uint8_t v[160];
	size_t n = 0, hl = strlen(hrp);
	for (size_t i = 0; i < hl; i++) v[n++] = (uint8_t)(hrp[i] >> 5);
	v[n++] = 0;
	for (size_t i = 0; i < hl; i++) v[n++] = (uint8_t)(hrp[i] & 31);
	size_t d0 = n;
	uint32_t acc = 0;
	int bits = 0;
	for (size_t i = 0; i < len; i++) {
		acc = ((acc << 8) | data[i]) & 0xfff, bits += 8;
		while (bits >= 5) bits -= 5, v[n++] = (uint8_t)((acc >> bits) & 31);
	}
	if (bits) v[n++] = (uint8_t)((acc << (5 - bits)) & 31);
	size_t d1 = n;
	for (int k = 0; k < 6; k++) v[n++] = 0;
	uint32_t mod = polymod(v, n) ^ 1;
	char *p = out;
	memcpy(p, hrp, hl), p += hl, *p++ = '1';
	for (size_t i = d0; i < d1; i++) *p++ = CS[v[i]];
	for (int k = 0; k < 6; k++) *p++ = CS[(mod >> (5 * (5 - k))) & 31];
	*p = 0;
	wipe(v, sizeof(v)), acc = 0;
}
static int kernel_random(uint8_t *b, size_t n) {
	if (getentropy(b, n) == 0) return 0;
	int fd = open("/dev/urandom", O_RDONLY);
	if (fd < 0) return -1;
	ssize_t r = read(fd, b, n);
	close(fd);
	return r == (ssize_t)n ? 0 : -1;
}
/* the scribble is done: digests + the kernel's bytes → the key → pending_nsec (sent in the tick) */
static int make_key(void) {
	uint8_t touch[32], pixels[32], kr[32], k[32];
	br_sha256_out(&touch_ctx, touch);
	br_sha256_context c;
	br_sha256_init(&c);
	Saved s = save_rect(drect(AREA_X, AREA_Y, AREA_W, AREA_H));   /* the drawing as it is in the framebuffer */
	if (s.px) br_sha256_update(&c, s.px, (size_t)s.r.w * s.r.h);
	br_sha256_update(&c, &s.r, sizeof(s.r));
	free_saved(&s);
	br_sha256_out(&c, pixels);
	if (kernel_random(kr, sizeof(kr)) != 0) {
		snprintf(err, sizeof(err), "The Kindle's random number generator didn't answer.");
		return -1;
	}
	int fd = open("/dev/urandom", O_WRONLY);   /* (mixed into the kernel's pool, not credited) */
	if (fd >= 0) {
		if (write(fd, touch, 32) < 0 || write(fd, pixels, 32) < 0) logm("whitenoise: /dev/urandom write failed");
		close(fd);
	}
	static const char TAG[] = "kindle-whitenoise-key-v1";
	for (uint8_t ctr = 0;; ctr++) {
		br_sha256_init(&c);
		br_sha256_update(&c, TAG, sizeof(TAG) - 1);
		br_sha256_update(&c, touch, 32), br_sha256_update(&c, pixels, 32), br_sha256_update(&c, kr, 32);
		if (ctr) br_sha256_update(&c, &ctr, 1);
		br_sha256_out(&c, k);
		if (valid_scalar(k)) break;
	}
	wn_bech32("nsec", k, 32, pending_nsec);
	wipe(k, 32), wipe(kr, 32), wipe(&c, sizeof(c)), wipe(&touch_ctx, sizeof(touch_ctx));
	logm("whitenoise: key made from %d touch samples", samples);
	return 0;
}
static void send_login(void) {   /* the pending key → wnkit, once it says no-account */
	char line[200];
	snprintf(line, sizeof(line), "login %s %s", pending_nsec, PROFILE_NAME);
	int ok = kit_cmd(line) == 0;
	wipe(line, sizeof(line));
	if (ok) {
		wipe(pending_nsec, sizeof(pending_nsec));
		logm("whitenoise: key handed to wnkit");
	}
}

/* ---- the chats (the main screen) --------------------------------------------------------------------------------- */
#define ROW_H 100.0
#define LIST_Y (HEADER_H + 8)
static void when(long t, char *o, size_t n) {   /* "2:41 PM" today, "Yesterday", else "Oct 28" */
	o[0] = 0;
	if (t <= 0) return;
	time_t tt = t, now = time(NULL);
	struct tm a, b;
	localtime_r(&tt, &a), localtime_r(&now, &b);
	if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) {
		strftime(o, n, "%I:%M %p", &a);
		if (o[0] == '0') memmove(o, o + 1, strlen(o));
	} else if (ical_day_start(now, 0) - ical_day_start(tt, 0) <= 86400) snprintf(o, n, "Yesterday");
	else strftime(o, n, "%b %e", &a);
}
static void glyph_clock(double cx, double cy, int g), glyph_sent(double cx, double cy), glyph_failed(double cx, double cy);
/* the list in pages once it's longer than the screen (9 rows; 8 above the pager) */
static int cpage;
static int list_per(void) { return nchats <= 9 ? 9 : 8; }
static int list_pages(void) { return nchats <= 9 ? 1 : (nchats + 7) / 8; }
static void draw_chat_rows(void) {
	if (nchats <= 0) {   /* nothing yet: how to start one */
		text_box(SEMI, 13, MARGIN, 300, DW - 2 * MARGIN, 44, CENTRE, BLACK, nchats < 0 ? "Loading…" : "No chats yet");
		if (nchats == 0) {
			text_wrap(SANS, 10, MARGIN + 40, 356, DW - 2 * MARGIN - 80, 4, 0, CENTRE, DARK,
				  "Show your code, and scan it with White Noise on a phone (New chat › Scan QR Code) to start "
				  "a chat with this Kindle.");
			button(HOT_CODE, (DW - 320) / 2, 470, 320, 76, "Show my code", 1);
		}
		return;
	}
	double y = LIST_Y;
	int per = list_per(), pages = list_pages();
	if (cpage >= pages) cpage = pages - 1;
	if (pages > 1) pager(DH - 70, cpage, pages);
	for (int k = cpage * per; k < nchats && k < (cpage + 1) * per; k++, y += ROW_H) {
		char t[160], last[400], tm[32];
		when(chats[k].t, tm, sizeof(tm));
		double tw = *tm ? text_w(SANS, 9, tm) + 8 : 0, bw = 0;
		snprintf(t, sizeof(t), "%s", chats[k].title);
		text_box(chats[k].unread || chats[k].pending ? BOLD : SEMI, 12, MARGIN, y + 14, DW - 2 * MARGIN - tw, 32, LEFT,
			 BLACK, t);
		if (*tm) text_box(SANS, 9, DW - MARGIN - tw, y + 14, tw, 32, RIGHT, chats[k].unread ? BLACK : GRAY, tm);
		char st = chats[k].pending ? '-' : chats[k].state;   /* (yours: its glyph first, as in the chat) */
		if (chats[k].pending) snprintf(last, sizeof(last), "Invitation: tap to open");
		else if (st == 'F') snprintf(last, sizeof(last), "Not sent: %s", chats[k].text);
		else if (st != '-') snprintf(last, sizeof(last), "You: %s", chats[k].text);
		else snprintf(last, sizeof(last), "%s%s%s", chats[k].sender, *chats[k].sender ? ": " : "",
			      *chats[k].text ? chats[k].text : "No messages yet");
		double gx = 0;
		if (st != '-') {
			gx = 26;
			if (st == 'S') glyph_sent(MARGIN + 9, y + 68);
			else if (st == 'F') glyph_failed(MARGIN + 9, y + 68);
			else glyph_clock(MARGIN + 9, y + 68, DARK);
		}
		if (chats[k].unread > 0) {   /* the count, right, under the time */
			char u[16];
			snprintf(u, sizeof(u), "%d", chats[k].unread);
			bw = fmax(38, text_w(SEMI, 9, u) + 20);
			round_rect(DW - MARGIN - bw, y + 54, bw, 30, 15, BLACK);
			text_box(SEMI, 9, DW - MARGIN - bw, y + 54, bw, 30, CENTRE, WHITE, u);
		}
		text_box(st == 'F' ? SEMI : SANS, 10, MARGIN + gx, y + 52, DW - 2 * MARGIN - gx - (bw ? bw + 16 : 0), 32, LEFT,
			 st == 'F' ? BLACK : DARK, last);
		hline(MARGIN, DW - MARGIN, y + ROW_H - 1, 1.5, PALE);
		hot(HOT_CHAT + k, 0, y, DW, ROW_H, 0);
	}
}
static void wn_draw(void) {
	clear_screen(WHITE);
	/* the protocol's name, a pill: Messages' popover (app_messages.c; until 2026-11-11 the title said "Messages") */
	header_switch("White Noise", view == V_READY ? "My code" : NULL, view == V_READY ? HOT_CODE : 0, HOT_SWITCH);
	if (view == V_SCRIBBLE) {
		text_box(BOLD, 14, MARGIN, 100, DW - 2 * MARGIN, 40, CENTRE, BLACK, "Make this Kindle's key");
		text_box(SANS, 11, MARGIN, 140, DW - 2 * MARGIN, 34, CENTRE, DARK,
			 "Scribble in the box until the bar is full.");
		round_frame(AREA_X, AREA_Y, AREA_W, AREA_H, 16, 3, BLACK);
		draw_bar();
		text_box(SANS, 9, MARGIN, BAR_Y + BAR_H + 14, DW - 2 * MARGIN, 30, CENTRE, GRAY,
			 "Your strokes and their timing are mixed with the Kindle's randomness.");
	} else if (view == V_MAKING || view == V_STARTING) {
		const char *a = view == V_MAKING ? "Setting up White Noise…" : "Starting White Noise…";
		const char *b = !wifi_online() ? "Waiting for Wi-Fi…"
			      : view == V_MAKING ? "Publishing this Kindle's key to the relays."
						 : "Connecting to the relays.";
		text_box(BOLD, 14, MARGIN, 380, DW - 2 * MARGIN, 44, CENTRE, BLACK, a);
		text_box(SANS, 11, MARGIN, 440, DW - 2 * MARGIN, 34, CENTRE, DARK, b);
	} else if (view == V_FAILED) {
		text_box(BOLD, 14, MARGIN, 330, DW - 2 * MARGIN, 44, CENTRE, BLACK, "That didn't work");
		text_wrap(SANS, 11, MARGIN + 20, 390, DW - 2 * MARGIN - 40, 6, 0, CENTRE, DARK, err);
		button(HOT_RETRY, (DW - 300) / 2, 600, 300, 76, "Try again", 1);
	} else draw_chat_rows(), draw_toast(DH - 76);
}
static void repaint_rows(void) {   /* the same rows, new text: below the header only (hotspots stay) */
	if (top() != &whitenoise_screen || view != V_READY || redraw_pending()) return;
	fill_rect(0, HEADER_H, DW, DH - HEADER_H, WHITE);
	draw_chat_rows();
	draw_toast(DH - 76);
	update(drect(0, HEADER_H, DW, DH - HEADER_H), WF_GL16, 0);
}

/* ---- My code ----------------------------------------------------------------------------------------------------- */
#define QR_Y 250.0
#define QR_BOX 470.0
static void draw_qr(void) {
	char uri[120];
	snprintf(uri, sizeof(uri), "nostr:%s", npub);
	uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(10)], tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];
	if (!qrcodegen_encodeText(uri, tmp, qr, qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true)) {
		text_box(SANS, 12, MARGIN, QR_Y, DW - 2 * MARGIN, QR_BOX, CENTRE, DARK, "(the QR code didn't fit)");
		return;
	}
	int n = qrcodegen_getSize(qr), m = px(QR_BOX) / (n + 8);   /* whole device pixels per module, 4-module margin */
	int side = m * n, dx = (int)(X(DW / 2) - side / 2.0), dy = (int)(Y(QR_Y + QR_BOX / 2) - side / 2.0);
	double d = m / U;
	for (int y = 0; y < n; y++)
		for (int x = 0; x < n; x++)
			if (qrcodegen_getModule(qr, x, y)) fill_rect(ux(dx + x * m), uy(dy + y * m), d, d, BLACK);
}
static void code_draw(void) {
	clear_screen(WHITE);
	header("My code", NULL, 0);
	text_box(BOLD, 13, MARGIN, 120, DW - 2 * MARGIN, 40, CENTRE, BLACK, PROFILE_NAME " on White Noise");
	text_wrap(SANS, 10, MARGIN + 30, 168, DW - 2 * MARGIN - 60, 3, 0, CENTRE, DARK,
		  "Scan it with White Noise on a phone: New chat › Scan QR Code.");
	draw_qr();
	char a[48], b[48];
	snprintf(a, sizeof(a), "%.32s", npub), snprintf(b, sizeof(b), "%s", strlen(npub) > 32 ? npub + 32 : "");
	text_box(MONO, 9, MARGIN, QR_Y + QR_BOX + 20, DW - 2 * MARGIN, 26, CENTRE, GRAY, a);
	text_box(MONO, 9, MARGIN, QR_Y + QR_BOX + 46, DW - 2 * MARGIN, 26, CENTRE, GRAY, b);
}
static void code_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_BACK) pop();
}
static void wn_tick(void);
Screen whitenoise_code_screen = {
	.name = "whitenoise-code", .draw = code_draw, .event = code_event, .tick = wn_tick,
};

/* ---- a chat: its messages, and a reply box with the keyboard (‹ goes back to the list) ---------------------------
 * The box is kapps' editor (editor.c: the keyboard, autocorrect, swipe typing, selection), as in Chat. It grows to
 * MAX_LINES; the messages fill what's left above it, newest at the bottom. Send → a `send` line to wnkit ("\n" for a
 * line break, "\\" for a backslash); the message then comes back through wnkit's conversation window like any other.
 * A tap on the messages puts the keyboard away. What's typed stays as this chat's draft until it's sent or the app
 * closes. */
#define E_PT 11.0             /* the reply box's text */
#define SB 62.0               /* the Send button's diameter */
#define MAX_LINES 4
#define BOX_R 28.0
#define BOX_PX 22.0
#define BOX_PY 12.0
#define MAX_SEND 4000         /* bytes of one message (wnkit reads lines of up to 8 KB, escaped) */
static int box_lines = 1, was_empty = 1;

static char draft_group[80], *draft;   /* the last chat's unsent text */
static double box_bottom(void) { return ed_osk() ? KB_TOP - 12 : DH - 18; }
static double box_h(void) { return box_lines * ed_line_h() + 2 * BOX_PY; }
static double box_top(void) { return box_bottom() - box_h(); }
static double box_x(void) { return MARGIN - 6; }
static double box_w(void) { return DW - 2 * MARGIN + 6 - SB - 12; }
static double msgs_bottom(void) { return box_top() - 14; }
static void place_editor(void) {
	double y = box_top() + BOX_PY, b = y + box_lines * ed_line_h();
	ed_area(y, b, b);
}
static int box_empty(void) {
	int n;
	const char *t = ed_text(&n);
	for (int i = 0; i < n; i++)
		if (t[i] != ' ' && t[i] != '\n') return 0;
	return 1;
}
static void send_xy(double *x, double *y) { *x = DW - MARGIN - SB / 2, *y = box_bottom() - (ed_line_h() + 2 * BOX_PY) / 2; }
static int can_send(void) { return view == V_READY; }   /* (wnkit up or not: the outbox waits for it) */
static void draw_send(void) {   /* an arrow up; grey when there's nothing to send or wnkit isn't up (offline is fine:
				 * MDK keeps it and sends it when the relays are back, and the footer says so) */
	double cx, cy;
	send_xy(&cx, &cy);
	fill_rect(cx - SB / 2 - 4, cy - SB / 2 - 4, SB + 8, SB + 8, WHITE);
	int on = !box_empty() && can_send();
	disc(cx, cy, SB / 2, on ? BLACK : LIGHT);
	line(cx, cy + 13, cx, cy - 13, 5, WHITE);
	line(cx - 11, cy - 2, cx, cy - 13, 5, WHITE);
	line(cx + 11, cy - 2, cx, cy - 13, 5, WHITE);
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
	if (box_empty() && !ed_kb_on()) text(SANS, E_PT, x + BOX_PX, y + BOX_PY, GRAY, "Message");
	draw_send();
}

/* scrolling (the user, 2026-10-31), as Chat: the messages are one column, OFF above its bottom (0 = the newest at the
 * bottom of the view: new ones keep it there; scrolled up, the view stays put as they come). A drag moves it (GL16
 * frames ≤ 4 a second, a last one on lift); a bar at the right shows where; a round ↓ comes back to the newest. At the
 * top, "Earlier messages…" asks wnkit for 50 more (`older`). */
#define MORE_H 56.0      /* "Earlier messages…" above the first, while wnkit has more */
#define BAR_W 6.0
#define DOWN_R 30.0
static double off, drag_y0, drag_off0, last_frame;
static int dragging, drag_moved, frame_due, older_asked;
static double view_top(void) { return HEADER_H; }
static double view_h(void) { return msgs_bottom() - view_top(); }
static double content_h(void) {
	double h = msg_more ? MORE_H : 0;
	for (int i = 0; i < nmsgs; i++) h += msgs[i].h + (i ? GAP : 0);
	return h + 10;
}
static double max_off(void) { return fmax(0, content_h() - view_h()); }
static void clamp_off(void) { off = fmin(fmax(off, 0), max_off()); }
static void down_xy(double *x, double *y) { *x = DW / 2, *y = msgs_bottom() - DOWN_R - 14; }
static int on_down(double x, double y) {   /* (by position: the arrow appears in partial refreshes, which keep no hotspots) */
	double cx, cy;
	down_xy(&cx, &cy);
	return off > 1 && hypot(x - cx, y - cy) <= DOWN_R + 14;
}
static void ask_older(void) {   /* the top is in view and wnkit has more: once per page */
	if (!msg_more || older_asked) return;
	char line[120];
	snprintf(line, sizeof(line), "older %s", open_group);
	if (kit_cmd(line) == 0) older_asked = 1, logm("whitenoise: earlier messages");
}
/* ---- the delivery glyphs (Android White Noise's: a static clock, a filled disc with a check, a warning) ---- */
static void glyph_clock(double cx, double cy, int g) {
	ring(cx, cy, 8, 1.8, g);
	line(cx, cy + 0.5, cx, cy - 5, 1.8, g);
	line(cx, cy + 0.5, cx + 4, cy + 0.5, 1.8, g);
}
static void glyph_sent(double cx, double cy) {
	disc(cx, cy, 8.5, BLACK);
	line(cx - 4.2, cy + 0.2, cx - 1.2, cy + 3.4, 2.2, WHITE);
	line(cx - 1.2, cy + 3.4, cx + 4.4, cy - 3.2, 2.2, WHITE);
}
static void glyph_failed(double cx, double cy) {
	disc(cx, cy, 8.5, BLACK);
	line(cx, cy - 5, cx, cy + 1, 2.4, WHITE);
	disc(cx, cy + 4, 1.5, WHITE);
}
static void clock_str(long t, char *o, size_t n) {   /* "2:41 PM" */
	time_t tt = t;
	struct tm a;
	localtime_r(&tt, &a);
	strftime(o, n, "%I:%M %p", &a);
	if (o[0] == '0') memmove(o, o + 1, strlen(o));
}
static void day_str(long t, char *o, size_t n) {   /* "Today", "Yesterday", "Thursday" (this week), "Sat, Oct 24" */
	time_t tt = t, now = time(NULL);
	struct tm a, b;
	localtime_r(&tt, &a), localtime_r(&now, &b);
	long d = (long)((ical_day_start(now, 0) - ical_day_start(tt, 0) + 43200) / 86400);   /* (rounded: 23/25 h DST days) */
	if (d <= 0) snprintf(o, n, "Today");
	else if (d == 1) snprintf(o, n, "Yesterday");
	else if (d < 7) strftime(o, n, "%A", &a);
	else strftime(o, n, a.tm_year == b.tm_year ? "%a, %b %e" : "%a, %b %e, %Y", &a);
}
static int is_stuck(const Msg *m) { return m->state == 'P' || m->state == 'F' || m->state == 'X'; }
/* the footer under your bubble: what it says, how strongly */
static const char *footer_label(const Msg *m, char *o, size_t n, int *font, int *g) {
	char tm[32];
	clock_str(m->t, tm, sizeof(tm));
	*font = SANS, *g = GRAY;
	int retrying = now_ms() - retried_at < 8000;
	switch (m->state) {
	case 'S': snprintf(o, n, "%s%s", m->edited ? "edited · " : "", tm); break;
	case 'P':
		*g = DARK;
		snprintf(o, n, "%s", retrying ? "Retrying…" : relays_ok() || net_conn < 0 ? "Sending…" : "Waiting for connection");
		break;
	case 'F': *font = SEMI, *g = BLACK, snprintf(o, n, "%s", retrying ? "Retrying…" : "Not sent · tap to retry"); break;
	case 'X': *font = SEMI, *g = BLACK, snprintf(o, n, "Not sent · tap to edit"); break;
	default: *g = DARK, snprintf(o, n, "Sending…"); break;   /* Q, K: the outbox, wnkit storing it */
	}
	return o;
}
static void draw_footer(const Msg *m, double y) {   /* right-aligned under the bubble's tail: label, then glyph */
	char lab[64];
	int font, g;
	footer_label(m, lab, sizeof(lab), &font, &g);
	double gx = DW - MARGIN - 9, cy = y + FOOT_H / 2;
	if (m->state == 'S') glyph_sent(gx, cy);
	else if (m->state == 'F' || m->state == 'X') glyph_failed(gx, cy);
	else glyph_clock(gx, cy, DARK);
	text_box(font, FOOT_PT, MARGIN, y, DW - 2 * MARGIN - 26, FOOT_H, RIGHT, g, lab);
}
static void draw_rule(double y, double h, const char *label, int strong) {   /* "Today", "New messages" */
	double tw = text_w(SEMI, FOOT_PT, label), cx = DW / 2, mid = y + h / 2;
	int g = strong ? BLACK : LIGHT;
	hline(MARGIN + 30, cx - tw / 2 - 16, mid, strong ? 1.8 : 1.2, g);
	hline(cx + tw / 2 + 16, DW - MARGIN - 30, mid, strong ? 1.8 : 1.2, g);
	text_box(SEMI, FOOT_PT, cx - tw / 2 - 8, y, tw + 16, h, CENTRE, strong ? BLACK : GRAY, label);
}
static void draw_quote(const Msg *m, double x, double y, double w) {   /* the message it answers: a bar, one line */
	char q[260];
	snprintf(q, sizeof(q), "%s%s%s", m->rsender, *m->rsender && *m->rtext ? ": " : "", m->rtext);
	fill_rect(x, y + 7, 4, QUOTE_H - 16, LIGHT);
	text_box(SANS, FOOT_PT, x + 14, y, w - 14, QUOTE_H - 4, LEFT, GRAY, q);
}
/* where the stuck ones are on screen (a tap there: retry, or the text back): found by position, as ↓ is */
#define MAXTAPS 24
static struct { double y0, y1; int i; } taps[MAXTAPS];
static int ntaps;

static void draw_msgs(void) {   /* the column, its bottom OFF below the view's: drawn upwards while in view */
	double top_y = view_top(), y = msgs_bottom() + off;
	fill_rect(0, HEADER_H, DW, msgs_bottom() - HEADER_H, WHITE);
	ntaps = 0;
	if (strcmp(msg_group, open_group) || nmsgs == 0) {
		text_box(SANS, 11, MARGIN, HEADER_H + 40, DW - 2 * MARGIN, 40, CENTRE, DARK,
			 strcmp(msg_group, open_group) ? "Loading…" : "No messages yet. Say hello!");
		draw_toast(view_top() + 110);
		return;
	}
	Rect old = current_clip();
	set_clip(drect(0, top_y, DW, msgs_bottom() - top_y));
	y -= 10;
	int i;
	for (i = nmsgs - 1; i >= 0 && y > top_y; i--) {
		Msg *m = &msgs[i];
		y -= m->h;
		if (y > msgs_bottom()) { y -= GAP; continue; }   /* (below the view) */
		double by = y;
		if (m->day) {
			char d[40];
			day_str(m->t, d, sizeof(d));
			draw_rule(by, DAY_H, d, 0), by += DAY_H;
		}
		if (m->fresh) draw_rule(by, FRESH_H, "New messages", 1), by += FRESH_H;
		int quoted = *m->rtext || *m->rsender;
		if (m->mine) {   /* Chat's dotted bubble, at the right; the quote inside it; the footer under the tail */
			double x = DW - MARGIN - m->w, bh = m->text_h + (quoted ? QUOTE_H : 0) + 2 * BUB_PY;
			dotted_bubble(x, by, m->w, bh, BUB_R);
			if (quoted) draw_quote(m, x + BUB_PX, by + BUB_PY - 4, m->w - 2 * BUB_PX);
			if (m->r) rich_draw_at(m->r, 0, x + BUB_PX, by + BUB_PY + (quoted ? QUOTE_H - 4 : 0), top_y - 40, msgs_bottom());
			draw_footer(m, by + bh + TAIL_H);
			if (is_stuck(m) && ntaps < MAXTAPS) taps[ntaps].y0 = by, taps[ntaps].y1 = by + bh + TAIL_H + FOOT_H, taps[ntaps++].i = i;
		} else {         /* the name and time (when the sender changes, or after a while), the quote, the text */
			double ty = by;
			if (m->name) {
				char tm[32];
				clock_str(m->t, tm, sizeof(tm));
				text(SEMI, NAME_PT, MARGIN, ty, GRAY, m->sender);
				text(SANS, NAME_PT, MARGIN + text_w(SEMI, NAME_PT, m->sender) + 14, ty, GRAY, tm);
				if (m->edited) text(SANS, NAME_PT, MARGIN + text_w(SEMI, NAME_PT, m->sender) + 28 + text_w(SANS, NAME_PT, tm), ty, GRAY, "· edited");
				ty += NAME_H;
			}
			if (quoted) draw_quote(m, MARGIN, ty + 2, text_w_max()), ty += QUOTE_H;
			if (m->r) rich_draw_at(m->r, 0, MARGIN, ty, top_y - 40, msgs_bottom());
		}
		y -= GAP;
	}
	if (msg_more && i < 0 && y + GAP > top_y) {   /* the top of the column (the first one drawn): more to come */
		text_box(SANS, 9, MARGIN, y + GAP - MORE_H, DW - 2 * MARGIN, MORE_H, CENTRE, GRAY, "Earlier messages…");
		ask_older();
	}
	double ch = content_h(), vh = view_h();
	if (ch > vh) {   /* the bar: where the view is in the column */
		double bh = fmax(40, vh * vh / ch), by = top_y + (vh - bh) * (1 - off / (ch - vh));
		round_rect(DW - BAR_W - 2, by, BAR_W, bh, BAR_W / 2, GRAY);
	}
	if (off > 1) {   /* back to the newest */
		double cx, cy;
		down_xy(&cx, &cy);
		disc(cx, cy, DOWN_R + 4, WHITE);
		disc(cx, cy, DOWN_R, BLACK);
		line(cx, cy - 13, cx, cy + 13, 5, WHITE);
		line(cx - 11, cy + 2, cx, cy + 13, 5, WHITE);
		line(cx + 11, cy + 2, cx, cy + 13, 5, WHITE);
	}
	draw_toast(view_top() + 12);   /* (over the top of the view: the newest stay in sight) */
	set_clip(old);
}
static void repaint_msgs(void) {   /* new messages: only the area above the box (the keyboard stays as it is) */
	if (top() != &whitenoise_chat_screen || redraw_pending()) return;
	draw_msgs();
	update(drect(0, HEADER_H, DW, msgs_bottom() - HEADER_H), WF_GL16, 0);
}
static void draw_chat(void) {
	clear_screen(WHITE);
	header(*chat_title ? chat_title : "Chat", NULL, 0);
	draw_msgs();
	draw_box();
	if (ed_osk()) kb_draw();
}
/* after each edit: grow or shrink the box (the messages move: a full redraw); the Send button follows the text */
static int box_changed(void) {
	int n = ed_lines();
	if (n < 1) n = 1;
	if (n > MAX_LINES) n = MAX_LINES;
	int empty = box_empty();
	if (n != box_lines) {
		box_lines = n;
		place_editor();
		was_empty = empty;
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
static void put_escaped(char *o, size_t n, const char *t, int len) {   /* "\n" and "\\" for wnkit's line */
	size_t k = 0;
	for (int i = 0; i < len && k + 3 < n; i++) {
		if (t[i] == '\n') o[k++] = '\\', o[k++] = 'n';
		else if (t[i] == '\\') o[k++] = '\\', o[k++] = '\\';
		else if (t[i] != '\r') o[k++] = t[i];
	}
	o[k] = 0;
}
/* outbox entry K (state W) → wnkit's FIFO (Q). wnkit gone: it says so, and a tap gives the text back */
static void hand_over(int k) {
	static char line[2 * TEXT_MAX + 200];
	int n = snprintf(line, sizeof(line), "send %s ~%s ", outbox[k].group, outbox[k].token);
	put_escaped(line + n, sizeof(line) - (size_t)n, outbox[k].text, (int)strlen(outbox[k].text));
	outbox[k].at = now_ms();
	if (kit_cmd(line) != 0) {
		logm("whitenoise: send: wnkit isn't running");
		outbox[k].state = 'X';
		snprintf(outbox[k].why, sizeof(outbox[k].why), "White Noise wasn't running.");
	} else outbox[k].state = 'Q', logm("whitenoise: sending %d bytes (%.8s)", (int)strlen(outbox[k].text), outbox[k].token);
}
static int hand_over_waiting(void) {   /* wnkit is up: the ones that waited for it go (1 = any did) */
	int any = 0;
	if (!kit_up) return 0;
	for (int k = 0; k < nout; k++)
		if (outbox[k].state == 'W') hand_over(k), any = 1;
	return any;
}
static void draft_add(const char *t) {   /* a text that didn't go: onto the end of this chat's draft */
	if (!draft) { draft = strdup(t); return; }
	char *d = malloc(strlen(draft) + strlen(t) + 3);
	if (!d) return;
	sprintf(d, "%s\n\n%s", draft, t);
	free(draft), draft = d;
}
static void send_reply(void);
static int enter_sends(void) {   /* Enter on a physical keyboard (shift+Enter: a new line) */
	if (!box_empty() && can_send()) send_reply();
	return 1;
}
static void send_reply(void) {
	int n;
	const char *t = ed_text(&n);
	while (n > 0 && (t[n - 1] == ' ' || t[n - 1] == '\n')) n--;   /* (trailing space and line breaks) */
	while (n > 0 && (*t == ' ' || *t == '\n')) t++, n--;
	if (n <= 0) return;
	if (n > MAX_SEND) {   /* (never cut a character in half: MDK refuses text that isn't UTF-8) */
		n = MAX_SEND;
		while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) n--;
	}
	/* into the outbox (shown at once as "Sending…"), with a token wnkit's row will carry back */
	if (nout == OUTBOX) outbox_drop(0);
	uint8_t rb[16];
	if (kernel_random(rb, sizeof(rb)) != 0) for (int i = 0; i < 16; i++) rb[i] = (uint8_t)(rand() ^ (int)now_ms());
	char token[40];
	for (int i = 0; i < 16; i++) snprintf(token + 2 * i, 3, "%02x", rb[i]);
	int o = nout++;
	snprintf(outbox[o].token, sizeof(outbox[o].token), "%s", token);
	snprintf(outbox[o].group, sizeof(outbox[o].group), "%s", open_group);
	memcpy(outbox[o].text, t, (size_t)n), outbox[o].text[n] = 0;
	outbox[o].state = 'W', outbox[o].at = now_ms(), outbox[o].why[0] = 0;
	if (kit_up) hand_over(o);   /* (else it waits for wnkit: wn_tick hands it over as it comes up) */
	else logm("whitenoise: %d bytes wait for wnkit (%.8s)", n, token);
	ed_clear();
	box_lines = 1, was_empty = 1, off = 0;   /* (back to the newest: it's there) */
	place_editor();
	relayout();
	redraw(RD_FAST);
}
static void unsend(int i) {   /* a refused one, tapped: its text back in the box (after what's there), out of the outbox */
	for (int k = 0; k < nout; k++)
		if (!strcmp(outbox[k].token, msgs[i].token)) {
			if (box_empty()) ed_clear();
			else ed_type("\n\n");
			ed_type(outbox[k].text);
			box_changed();
			outbox_drop(k);
			break;
		}
	relayout();
	redraw(RD_FAST);
}
static void retry_stuck(void) {   /* a tap on one that's stuck: MDK re-drives this chat's (never a duplicate) */
	char line[120];
	snprintf(line, sizeof(line), "retry %s", open_group);
	if (kit_cmd(line) == 0) retried_at = now_ms(), logm("whitenoise: retry");
	repaint_msgs();
}
static int jumped;   /* opened on unread ones: moved to the first, once */
static void chat_enter(void) {
	msgs_free(), msg_group[0] = 0, read_upto[0] = 0, msg_more = 0, first_unread[0] = 0, unread_seen = 0, ntaps = 0;
	off = 0, dragging = drag_moved = frame_due = older_asked = jumped = kit_restarted = 0;
	enter_tag[0] = 0, loading_cache = 1;
	load_messages();   /* (the cache: on screen with the first frame) */
	loading_cache = 0;
	char line[120];
	snprintf(line, sizeof(line), "open %s", open_group);
	if (kit_cmd(line) != 0) logm("whitenoise: wnkit isn't up yet: the chat opens when it is");
	EdOpts o = {.screen = &whitenoise_chat_screen, .x = box_x() + BOX_PX, .w = box_w() - 2 * BOX_PX, .pt = E_PT,
		    .fx = box_x() + 8, .fw = box_w() - 16, .changed = box_changed, .kb_changed = kb_changed, .enter = enter_sends};
	const char *d = draft && !strcmp(draft_group, open_group) ? draft : NULL;
	ed_open(&o, d, d ? (int)strlen(d) : 0, 0);
	int n = ed_lines();
	box_lines = n < 1 ? 1 : n > MAX_LINES ? MAX_LINES : n;
	was_empty = box_empty();
	place_editor();
	if (getenv("KAPPS_PREVIEW") && getenv("KAPPS_KB") && !ed_kb_on()) ed_set_kb(1);   /* (harness) */
	if (getenv("KAPPS_PREVIEW") && getenv("KAPPS_TYPE")) ed_type(getenv("KAPPS_TYPE")), box_changed();
}
static void chat_leave(void) {
	int n;
	const char *t = ed_text(&n);
	free(draft), draft = n > 0 ? strndup(t, (size_t)n) : NULL;
	for (int k = 0; k < nout; k++)   /* the outbox: what didn't go (refused, or still waiting for wnkit) → the draft */
		if (!strcmp(outbox[k].group, open_group) && (outbox[k].state == 'X' || (outbox[k].state == 'W' && !kit_up)))
			draft_add(outbox[k].text);
	hand_over_waiting();
	for (int k = nout - 1; k >= 0; k--)   /* (the rest are wnkit's now: they show when the chat opens again) */
		if (!strcmp(outbox[k].group, open_group)) outbox_drop(k);
	snprintf(draft_group, sizeof(draft_group), "%s", open_group);
	ed_close();
	whitenoise_chat_screen.tick_ms = 0;
	kit_cmd("close");
	open_group[0] = 0;
	msgs_free();
}
static void chat_event(const Ev *e) {
	int in_view = e->y0 > view_top() && e->y0 < msgs_bottom();
	if (!(dragging && (e->type == EV_MOVE || e->type == EV_UP)) && ed_event(e)) return;
	switch (e->type) {
	case EV_DOWN:
		if (!in_view) return;
		dragging = 1, drag_moved = 0, drag_y0 = e->y, drag_off0 = off;
		return;
	case EV_MOVE:
		if (!dragging) return;
		if (fabs(e->y - drag_y0) > 12) drag_moved = 1;
		if (drag_moved) off = drag_off0 + (e->y - drag_y0), clamp_off(), frame_due = 1;   /* (down: earlier ones) */
		return;
	case EV_UP:
		if (!dragging) return;
		dragging = 0;
		if (drag_moved) frame_due = 0, repaint_msgs();
		return;
	case EV_KEY:
		off += (!strcmp(e->key, "pageup") ? 1 : -1) * view_h() * 0.85, clamp_off(), repaint_msgs();
		return;
	case EV_TYPE: {   /* a physical keyboard's Up / Down, the box not typing (Tab): a third of the view (≤ 4 a second, held) */
		static double last;
		if ((strcmp(e->key, "up") && strcmp(e->key, "down")) || now_ms() - last < 250) return;
		last = now_ms();
		off += (e->key[0] == 'u' ? 1 : -1) * view_h() / 3, clamp_off(), repaint_msgs();
		return;
	}
	case EV_TAP:
		if (drag_moved && in_view) return;   /* (it scrolled) */
		if (e->hot == HOT_BACK) { pop(); return; }
		if (e->hot == HOT_SEND) {
			if (can_send()) send_reply();
			return;
		}
		if (on_down(e->x, e->y)) { off = 0, repaint_msgs(); return; }
		for (int k = 0; in_view && k < ntaps; k++)   /* one of yours that's stuck: retry it, or take it back */
			if (e->y >= taps[k].y0 && e->y <= taps[k].y1 && e->x > DW / 3) {
				if (msgs[taps[k].i].state == 'X') unsend(taps[k].i);
				else retry_stuck();
				return;
			}
		if (in_view && ed_kb_on()) ed_set_kb(0);   /* (a tap on the messages puts the keyboard away) */
		return;
	}
}
static void chat_flush(void) {   /* a drag: a frame at most every 250 ms (GL16 greys stay right on this panel) */
	ed_flush();
	if (frame_due && now_ms() - last_frame >= 250) frame_due = 0, last_frame = now_ms(), repaint_msgs();
}
static void chat_tick(void) {
	ed_tick();   /* (the editor sets tick_ms for the backspace repeat and its settle) */
	if (frame_due && !dragging) frame_due = 0, repaint_msgs();
	static double last;
	if (now_ms() - last < 900) return;   /* (wnkit's files about once a second, whatever tick_ms is) */
	last = now_ms();
	static int was_ready = -1;   /* (Send is grey until there's an account) */
	int on = can_send();
	if (on != was_ready && was_ready >= 0) repaint_send();
	was_ready = on;
	wn_tick();
}
Screen whitenoise_chat_screen = {
	.name = "whitenoise-chat", .enter = chat_enter, .draw = draw_chat, .event = chat_event, .leave = chat_leave,
	.tick = chat_tick, .flush = chat_flush, .moves = 1,
};
static char pending_accept[80];   /* an invitation tapped before wnkit was up: accepted as it comes up */
static void open_chat(int k) {   /* a tap on an invitation accepts it (the tap is the consent) */
	snprintf(open_group, sizeof(open_group), "%s", chats[k].group);
	snprintf(chat_title, sizeof(chat_title), "%s", chats[k].title);
	if (chats[k].pending) {
		char line[120];
		snprintf(line, sizeof(line), "accept %s", open_group);
		if (kit_up && kit_cmd(line) == 0) logm("whitenoise: accepted the invitation to %s", chats[k].title);
		else snprintf(pending_accept, sizeof(pending_accept), "%s", open_group);
	}
	push(&whitenoise_chat_screen);
	redraw(RD_FULL);
}

/* ---- the main screen and the shared tick -------------------------------------------------------------------------- */
static void kit_started(int st, const char *out, void *ctx) {
	(void)ctx;
	starting = 0;
	if (st != 0) {
		start_failed = 1;
		snprintf(err, sizeof(err), "%s", out && !strncmp(out, "error ", 6) ? out + 6 : "White Noise didn't start.");
		err[strcspn(err, "\n")] = 0;
		view = V_FAILED;
		logm("whitenoise: wnkit didn't start (%d)", st);
		if (top() == &whitenoise_screen) redraw(RD_FULL);
	}
}
static void start_kit(int restart) {   /* restart: after an error wnkit keeps saying so; a fresh one starts clean */
	char cmd[1500];
	if (restart) snprintf(cmd, sizeof(cmd), "sh %s stop; sh %s start 2>&1", kit_sh(), kit_sh());
	else snprintf(cmd, sizeof(cmd), "sh %s start 2>&1", kit_sh());
	starting = 1, start_failed = 0;
	spawn(cmd, kit_started, NULL);
}
static void wn_enter(void) {
	npub[0] = err[0] = status_line[0] = seq_seen[0] = 0, nchats = -1, view = V_STARTING, scribble_ready = 0;
	wipe(pending_nsec, sizeof(pending_nsec));
	char me[24];
	snprintf(me, sizeof(me), "%d", (int)getpid());
	write_file(env_or("WNKIT_HOLD", HOLD_FILE), me);   /* (the Today page's check leaves wnkit running for us) */
	kit_up = seen_up = 0, pending_accept[0] = 0, shown_toast = NULL;
	load_account();   /* (the first frame: the last run's account and chat list, from RAM, if there are any) */
	load_chats();
	load_net();
	if (kit_read("status", status_line, sizeof(status_line)) < 0) status_line[0] = 0;   /* (running already: its word) */
	status_line[strcspn(status_line, "\n")] = 0;
	parse_status();
	start_kit(0);
	logm("whitenoise: open (%s)", view == V_READY ? (kit_up ? "ready" : "the cached list while wnkit starts") : "starting");
}
static uint32_t fnv(uint32_t h, const char *s) {   /* FNV-1a: what's shown, to repaint only when it changed */
	for (; s && *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
	return (h ^ '|') * 16777619u;
}
static uint32_t chats_sig(void) {
	char n[32];
	snprintf(n, sizeof(n), "%d", nchats);
	uint32_t h = fnv(2166136261u, n);
	for (int k = 0; k < nchats; k++) {
		char v[64];
		snprintf(v, sizeof(v), "%d %d %ld %c", chats[k].unread, chats[k].pending, chats[k].t, chats[k].state);
		h = fnv(fnv(fnv(fnv(h, chats[k].title), chats[k].sender), chats[k].text), v);
	}
	return h;
}
static uint32_t msgs_sig(void) {   /* the title, every message's ID and state, the paging mark, the footers' words */
	char v[64];
	snprintf(v, sizeof(v), "%d %d %d %d", nmsgs, msg_more, relays_ok(), now_ms() - retried_at < 8000);
	uint32_t h = fnv(fnv(2166136261u, msg_title), v);
	for (int i = 0; i < nmsgs; i++) {
		char st[4] = {msgs[i].state, msgs[i].edited ? 'e' : '-', 0};
		h = fnv(fnv(h, msgs[i].id), st);
	}
	return h;
}
static void net_changed(void) {   /* wnkit's `net` moved: the Wi-Fi icon (the toast: wn_tick) */
	if (kit_up && relays_ok()) wifi_note_online();   /* (relays connected: the internet is there) */
}
static void net_watch(void) {   /* every tick: an address but no relay for 6 s → the Wi-Fi icon checks the internet */
	static double no_relay_since;   /* (-1: checked, for this outage) */
	if (net_addr == 1 && net_conn == 0) {
		if (!no_relay_since) no_relay_since = now_ms();
		else if (no_relay_since > 0 && now_ms() - no_relay_since > 6000) wifi_check_soon(), no_relay_since = -1;
	} else no_relay_since = 0;
}
static void wn_tick(void) {   /* wnkit's files (only when its seq moved), the pending key, the screens */
	/* (it kept the Kindle awake for as long as it was open, waiting for a scan or a message, until 2026-11-21: an app
	 * left open untouched sleeps at the one setting now, docs/plan-power.md; open-work 3) */
	char s[32] = "";
	kit_read("seq", s, sizeof(s));
	static double noted;   /* (relays connected: tell the Wi-Fi icon now and then, so it needn't check itself) */
	if (kit_up && relays_ok() && now_ms() - noted > 30000) noted = now_ms(), wifi_note_online();
	net_watch();
	if (strcmp(s, seq_seen)) {
		snprintf(seq_seen, sizeof(seq_seen), "%s", s);
		char st[300] = "";
		kit_read("status", st, sizeof(st));
		st[strcspn(st, "\n")] = 0;
		int old_view = view, old_n = nchats, old_addr = net_addr, old_conn = net_conn, old_up = kit_up, old_seen = seen_up;
		char old_npub[100];
		snprintf(old_npub, sizeof(old_npub), "%s", npub);
		load_account();
		if (strcmp(st, status_line)) snprintf(status_line, sizeof(status_line), "%s", st), parse_status();
		if (view == V_SCRIBBLE && !scribble_ready) start_scribble();
		if (kit_up && !old_up) {   /* wnkit is up (the first time, or back): what waited for it */
			char line[120];
			if (*pending_accept) {
				snprintf(line, sizeof(line), "accept %s", pending_accept);
				if (kit_cmd(line) == 0) logm("whitenoise: accepted the invitation (tapped while starting)");
				pending_accept[0] = 0;
			}
			if (top() == &whitenoise_chat_screen && *open_group) {   /* (the chat opened before it was up, or it restarted) */
				snprintf(line, sizeof(line), "open %s", open_group);
				kit_cmd(line);
				kit_restarted = old_seen;
				logm("whitenoise: wnkit is up: following the chat%s", old_seen ? " again" : "");
			}
			hand_over_waiting();
		}
		uint32_t sig = chats_sig();
		load_chats();
		uint32_t sig2 = chats_sig();
		load_net();
		if (net_addr != old_addr || net_conn != old_conn) net_changed();
		load_sends();   /* (a refusal: load_messages below adds the outbox back as it is now) */
		int toast_moved = toast_text() != shown_toast;   /* (the same literal or not) */
		if (top() == &whitenoise_chat_screen) {
			char was_newest[80] = "", was_first[80] = "";   /* (scrolled up: keep the view where it is) */
			if (nmsgs) snprintf(was_newest, sizeof(was_newest), "%s", msgs[nmsgs - 1].id),
				   snprintf(was_first, sizeof(was_first), "%s", msgs[0].id);
			int live = load_messages();
			if (live && *first_unread && !jumped && off == 0) {   /* (opened on unread ones: start at the first, its line on top) */
				jumped = 1;
				double below = 10;
				int k = nmsgs - 1;
				for (; k >= 0 && strcmp(msgs[k].id, first_unread); k--) below += msgs[k].h + GAP;
				if (k >= 0) off = fmax(0, below + msgs[k].h - view_h());
			}
			if (off > 0 && *was_newest) {   /* the ones after the old newest push the column up by their height */
				int k = nmsgs - 1;
				while (k >= 0 && strcmp(msgs[k].id, was_newest)) k--;
				for (int i = k + 1; k >= 0 && i < nmsgs; i++) off += msgs[i].h + GAP;
			}
			if (nmsgs && strcmp(msgs[0].id, was_first)) older_asked = 0;   /* (a page came: the next may be asked) */
			clamp_off();
			if (live && !strcmp(msg_group, open_group) && nrows > 0 && strcmp(msgs[nrows - 1].id, read_upto)) {
				char line[200];   /* (wnkit's newest row: never an outbox entry's "~token") */
				snprintf(read_upto, sizeof(read_upto), "%s", msgs[nrows - 1].id);
				snprintf(line, sizeof(line), "read %s %s", open_group, read_upto);
				kit_cmd(line);
			}
			static uint32_t shown;   /* (the header: a full draw; the rest: the messages' area only) */
			uint32_t now = msgs_sig();
			if (!strcmp(msg_group, open_group) && *msg_title && strcmp(chat_title, msg_title)) {
				snprintf(chat_title, sizeof(chat_title), "%s", msg_title);   /* (renamed, or first heard) */
				shown = now;
				redraw(RD_FAST);
			} else if (now != shown || toast_moved) shown = now, repaint_msgs();
		} else if (top() == &whitenoise_code_screen) {
			if (strcmp(npub, old_npub)) redraw(RD_FAST);
		} else if (view != old_view || strcmp(npub, old_npub)) {
			logm("whitenoise: %s", status_line);
			redraw(RD_FULL);
		} else if (view == V_READY && old_n != nchats) {   /* (new rows need their tap areas: only a full draw has them) */
			logm("whitenoise: chats %d → %d", old_n, nchats);
			redraw(RD_FAST);
		} else if (view == V_READY && (sig != sig2 || toast_moved)) repaint_rows();
	}
	if (nout && outbox_tick() && top() == &whitenoise_chat_screen) relayout(), repaint_msgs();
	if (top() == &whitenoise_chat_screen && retried_at > 0 && now_ms() - retried_at > 8000) {
		retried_at = 0;   /* ("Retrying…" is over: the footers say what's what again) */
		repaint_msgs();
	}
	if (pending_nsec[0] && !strcmp(status_line, "no-account")) send_login();
	if (!starting && !start_failed && !*s) {   /* (wnkit gone: no seq file) */
		char p[600];
		snprintf(p, sizeof(p), "%s/status", kit_run());
		if (!exists(p)) start_kit(0);
	}
}
static void wn_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_BACK) { pop(); return; }
	if (e->type == EV_TAP && e->hot == HOT_SWITCH) { messages_menu(); return; }
	if (view == V_FAILED && e->type == EV_TAP && e->hot == HOT_RETRY) {
		err[0] = 0, status_line[0] = 0, seq_seen[0] = 0, view = V_STARTING, scribble_ready = 0;
		start_kit(1);
		redraw(RD_FULL);
		return;
	}
	if (view == V_READY && e->type == EV_TAP && e->hot == HOT_CODE && *npub) {
		push(&whitenoise_code_screen);
		redraw(RD_FULL);
		return;
	}
	if (view == V_READY && list_pages() > 1 && pager_event(e, &cpage, list_pages(), PG_WRAP)) return;
	if (view == V_READY && e->type == EV_TAP && e->hot >= HOT_CHAT && e->hot < HOT_CHAT + nchats) {
		open_chat(e->hot - HOT_CHAT);
		return;
	}
	if (view != V_SCRIBBLE) return;
	if (e->type == EV_DOWN || e->type == EV_MOVE || e->type == EV_UP) feed(e);
	if (e->type == EV_DOWN && in_area(e->x, e->y)) {
		drawing = 1, px0 = e->x, py0 = e->y, lastx = e->devx, lasty = e->devy;
		set_clip(drect(AREA_X + 4, AREA_Y + 4, AREA_W - 8, AREA_H - 8));
		disc(e->x, e->y, 3, BLACK);
		clear_clip();
		dirty_add(e->x, e->y, e->x, e->y);
	} else if (e->type == EV_MOVE && drawing) {
		set_clip(drect(AREA_X + 4, AREA_Y + 4, AREA_W - 8, AREA_H - 8));
		line(px0, py0, e->x, e->y, 6, BLACK);
		clear_clip();
		dirty_add(px0, py0, e->x, e->y);
		px0 = e->x, py0 = e->y;
		if (abs(e->devx - lastx) + abs(e->devy - lasty) >= 3 && samples < TARGET)
			samples++, lastx = e->devx, lasty = e->devy;
	} else if (e->type == EV_UP) {
		drawing = 0;
		if (samples >= TARGET) {
			if (make_key() == 0) view = V_MAKING;
			else view = V_FAILED;
			scribble_ready = 0;
			if (pending_nsec[0] && !strcmp(status_line, "no-account")) send_login();
			redraw(RD_FULL);
		}
	}
}
static void wn_flush(void) {   /* one frame of the drawing: the strokes (DU) and the bar when it moved */
	if (view != V_SCRIBBLE) return;
	if (!rect_empty(dirty)) update(dirty, WF_DU, 0), dirty = (Rect){0, 0, 0, 0};
	int pct = samples * 100 / TARGET;
	if (pct != last_pct) {
		last_pct = pct;
		draw_bar();
		update(drect(AREA_X, BAR_Y - 4, AREA_W, BAR_H + 8), WF_DU, 0);
	}
}
static void wn_leave(void) {
	wipe(pending_nsec, sizeof(pending_nsec));
	wipe(&touch_ctx, sizeof(touch_ctx));
	unlink(env_or("WNKIT_HOLD", HOLD_FILE));
	char cmd[700];
	snprintf(cmd, sizeof(cmd), "sh %s stop", kit_sh());
	run_bg(cmd);
	logm("whitenoise: close");
}
Screen whitenoise_screen = {
	.name = "whitenoise", .enter = wn_enter, .draw = wn_draw, .event = wn_event, .tick = wn_tick, .leave = wn_leave,
	.flush = wn_flush, .moves = 1,
};
