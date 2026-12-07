/*
 * wnkit.c — White Noise on the Kindle Basic 2024 through MDK's C interface (crates/marmot-c, libmarmot_c.a, v0.14.0):
 * ONE MarmotClient for the life of the process, as the iOS and Android apps hold one MarmotKit runtime. It replaces
 * wn/wnd: wnd builds a fresh account session for every command and keeps ~3–4 MB of each, on the Kindle and on a Mac
 * alike (measured 2026-10-31); the subscriptions here are opened once.
 *
 *   wnkit DATA_DIR RUN_DIR
 *
 * DATA_DIR (/var/local/whitenoise-kit): MDK's data, and secrets/: our secret store (MarmotSecretStore callbacks),
 * one 0600 file per account holding its secret key in hex, and a label → account index.
 * RUN_DIR (/var/run/wnkit, RAM, root only) is the screen's side (rossini/src/apps/messages/app_whitenoise.c):
 *   cmd       a FIFO, one command per line (fields split on single spaces; TEXT is the rest of the line, "\n" in it
 *             means a newline):
 *               login NSEC NAME   import this nsec (the scribble's key; never written to disk by us) and publish a
 *                                 profile named NAME (the rest of the line)
 *               open GROUP        follow this chat's messages          close       stop following it
 *               older GROUP       50 earlier messages of the followed chat (the window keeps what it had)
 *               send GROUP ~TOKEN TEXT   send TEXT; TOKEN (hex, ≤ 64) names the send in `sends` and comes back in
 *                                 the message's row (without "~TOKEN" wnkit makes one: `wnkit.sh cmd send G hi`)
 *               retry GROUP       re-drive this chat's undelivered messages of ours (never a duplicate)
 *               accept GROUP      accept a pending invitation           read GROUP MSG   mark the chat read up to MSG
 *               sync              catch up now (marmot_catch_up_accounts), then write `synced`
 *               quit              as SIGTERM
 *   status    one line: "starting" | "no-account" | "ready NPUB" | "busy TEXT" | "error TEXT" | "stopping"
 *   chats     one chat per line: GROUP \t UNREAD \t PENDING \t TITLE \t SENDER \t TEXT \t TIME \t STATE
 *             (STATE: the last message's, as in m-GROUP). Kept between runs (RAM): the screen shows it at once.
 *   account   the account's npub (kept between runs, removed with no account: the screen shows the cached list)
 *   m-GROUP   a chat, written while it's followed and kept after (RAM, between runs: the screen's cache as it opens):
 *             "GROUP \t TITLE \t MORE \t FIRST_UNREAD \t LIVE" first (MORE: 1 = earlier messages to page in;
 *             FIRST_UNREAD: a message ID or -; LIVE: pid.follow, new with each `open`, so a copy written for this
 *             opening tells itself from the cache), then one message per line, oldest first:
 *             ID \t TIME \t MINE \t STATE \t FLAGS \t TOKEN \t SENDER \t RSENDER \t RTEXT \t TEXT
 *             STATE (ours): P pending (not on a relay yet), S on a relay, F failed (MDK's local_publish_failed);
 *             - for the others'. MDK's own rule (storage-sqlite chat_list.rs), as the phone apps show it. FLAGS: e
 *             edited, else -. TOKEN: the send's, or -. RSENDER/RTEXT: what it replies to (one line), or empty.
 *             TEXT keeps its line breaks (Markdown) escaped: \n, \t, \\
 *   sends     the last few sends: TOKEN \t OK MESSAGE_ID | TOKEN \t FAIL REASON (MDK refused it outright)
 *   net       "ADDR CONNECTED TOTAL PENDING": wlan0 has an address (1/0), relays connected of the pool's total,
 *             our messages not on a relay yet (all chats); rewritten when one changes (checked every 2 s)
 *   synced    "OK|FAIL UNIX_TIME" after a `sync` (the Today page's check waits for it)
 *   seq       a counter, bumped after each of the files above changes
 * DATA_DIR/unread: the unread messages in all chats (+ pending invitations), rewritten with every chat list: the
 * Today page's badge, kept across restarts.
 * Files are replaced atomically (written to NAME.tmp, renamed). Fields have tabs and newlines turned into spaces;
 * TIME is Unix seconds. The log goes to stderr (wnkit.sh points it at /mnt/us/whitenoise/wnkit.txt); never a key.
 *
 * Getting messages out (2026-10-31: one sent while Wi-Fi was still coming up went to 0 relays and stayed there, the
 * screen none the wiser): sends are durable in MDK (marmot_send_text_with_client_token returns once it's stored) and
 * MDK retries them with a 1–60 s backoff. The net thread tells MDK when the network is back
 * (marmot_notify_connectivity_restored: the queued deliveries go at once) and, while there's an address but no
 * relay, catches up (which makes the pool connect) only when a relay answers a TCP connect, with backoff. On quit,
 * commands already in the FIFO are done first (a send just before ✕), then, if any of ours are still pending and
 * there's an address, it waits up to DRAIN_S for them (status "stopping"; wnkit.sh waits for it). MDK calls that
 * take ≥ 0.3 s are logged ("slow: …").
 *
 * Threads: main (setup, then the commands), chats (the presented chat list subscription), conversation (the
 * followed chat's window subscription) and net (address + relay health). Subscriptions are only touched by their own
 * thread; they wait with a 1 s timeout so they notice "quit" and a changed chat. SIGTERM/SIGINT = quit: the drain,
 * subscriptions freed, then marmot_client_shutdown_and_close, marmot_client_free.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "marmot.h"

/* White Noise's own relays, as the iOS app uses them (AppContainerConfig.swift, 2026-10-31): the runtime runs on the
 * two operated relays; a new account's NIP-65 list adds three general-purpose relays; its relay lists are published
 * to (bootstrap) and its inbox is on the operated pair. The deployment adds MDK's public indexers for lookups. */
static const char *SEED[] = {"wss://relay.eu.whitenoise.chat", "wss://relay.us.whitenoise.chat"};
static const char *ACCOUNT_RELAYS[] = {"wss://relay.eu.whitenoise.chat", "wss://relay.us.whitenoise.chat",
				       "wss://nos.lol", "wss://relay.primal.net", "wss://whitenoise.nostrdev.com"};
#define NSEED 2
#define NACCOUNT 5

#define DRAIN_S 15   /* on quit: how long to wait for our pending messages to reach a relay */

static const char *data_dir, *run_dir;
static MarmotClient *client;
static volatile sig_atomic_t quit_req;   /* SIGTERM, SIGINT or `quit`: leave the command loop, then drain */
static volatile int quitting;            /* the threads stop (after the drain) */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;   /* account, want_group, seq, sends, conv_group */
static pthread_mutex_t catch_mu = PTHREAD_MUTEX_INITIALIZER;   /* one catch-up at a time (`sync`, the net thread) */
static char account[200], account_id[80], npub[100], want_group[80];
static volatile int want_older;   /* `older`: page the followed chat back (the conversation thread does it) */
/* ours not on a relay yet. The chat list only knows each chat's newest message (a reply after ours hides ours), so
 * the followed chat's own count replaces its row's, and stays after `close` (the drain comes after the screen
 * closes the chat): list_pend = the other chats' newest, conv_pend = every P row of conv_group */
static volatile int list_pend, conv_pend;
static char conv_group[80];
static unsigned long seq, follows;   /* follows: each new follow (the messages files' live tag) */
static volatile unsigned relays_up;   /* relays connected, as the net thread last saw */
static int pending_total(void) { return list_pend + conv_pend; }

/* ---- small helpers ------------------------------------------------------------------------------------------- */
static void logf_(const char *fmt, ...) {
	char t[32];
	time_t now = time(NULL);
	strftime(t, sizeof(t), "%F %T", localtime(&now));
	va_list ap;
	va_start(ap, fmt);
	fprintf(stderr, "%s ", t);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
}
static void wipe(void *p, size_t n) {
	volatile unsigned char *v = p;
	while (n--) *v++ = 0;
}
static const char *last_error(char *buf, size_t n) {   /* marmot_last_error_message, copied */
	char *m = marmot_last_error_message();
	snprintf(buf, n, "%s", m ? m : "no detail");
	marmot_string_free(m);
	return buf;
}
static void clean_field(char *s) {   /* tabs and line breaks → spaces */
	for (; *s; s++)
		if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' ';
}
static void put_field(FILE *f, const char *s) {
	char b[2048];
	snprintf(b, sizeof(b), "%s", s ? s : "");
	clean_field(b);
	fputs(b, f);
}
static void put_text(FILE *f, const char *s) {   /* a message's text, line breaks kept as \n (and \t, \\) */
	for (; s && *s; s++) {
		if (*s == '\n') fputs("\\n", f);
		else if (*s == '\t') fputs("\\t", f);
		else if (*s == '\\') fputs("\\\\", f);
		else if (*s != '\r') fputc(*s, f);
	}
}
static void put_short(FILE *f, const char *s, size_t max) {   /* one line, at most MAX bytes, cut between characters */
	char b[600];
	size_t n = 0;
	for (; s && *s && n + 4 < sizeof(b); s++) b[n++] = (*s == '\t' || *s == '\n' || *s == '\r') ? ' ' : *s;
	b[n] = 0;
	if (n > max) {
		n = max;
		while (n > 0 && ((unsigned char)b[n] & 0xC0) == 0x80) n--;   /* (not inside a UTF-8 sequence) */
		memcpy(b + n, "…", 4);
	}
	fputs(b, f);
}
/* MDK's delivery rule for a message of ours (storage-sqlite chat_list.rs), as the phone apps show it */
static char delivery(const char *direction, const char *source_id, const char *invalidation) {
	if (!direction || strcmp(direction, "sent")) return '-';
	if (invalidation && !strcmp(invalidation, "local_publish_failed")) return 'F';
	return source_id && *source_id ? 'S' : 'P';
}
static char delivery_state(MarmotChatListMessageDeliveryState d) {
	return d == MARMOT_CHAT_LIST_MESSAGE_DELIVERY_STATE_PENDING   ? 'P'
	       : d == MARMOT_CHAT_LIST_MESSAGE_DELIVERY_STATE_DELIVERED ? 'S'
	       : d == MARMOT_CHAT_LIST_MESSAGE_DELIVERY_STATE_FAILED    ? 'F'
								    : '-';
}
static double mono(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}
static void slow(const char *what, double t0) {   /* an MDK call that took long: logged (2026-10-31: "it's slow when Wi-Fi is
						    * on but not connected": this shows which call) */
	double d = mono() - t0;
	if (d >= 0.3) logf_("slow: %s took %.1f s", what, d);
}
static int have_addr(void) {   /* wlan0 has an IPv4 address (WNKIT_IF for tests) */
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0) return 0;
	struct ifreq ifr;
	memset(&ifr, 0, sizeof(ifr));
	const char *ifn = getenv("WNKIT_IF");
	snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", ifn && *ifn ? ifn : "wlan0");
	int ok = ioctl(s, SIOCGIFADDR, &ifr) == 0;
	close(s);
	return ok;
}
static uint64_t secs(uint64_t t) { return t > 100000000000ULL ? t / 1000 : t; }   /* ms or s → s */
static void bump(void) {
	char p[600], tmp[620];
	pthread_mutex_lock(&mu);
	unsigned long n = ++seq;
	pthread_mutex_unlock(&mu);
	snprintf(p, sizeof(p), "%s/seq", run_dir);
	snprintf(tmp, sizeof(tmp), "%s.tmp", p);
	FILE *f = fopen(tmp, "w");
	if (!f) return;
	fprintf(f, "%lu\n", n);
	fclose(f);
	rename(tmp, p);
}
/* write RUN_DIR/NAME through NAME.tmp; FN writes the content */
static void publish(const char *name, void (*fn)(FILE *, void *), void *ctx) {
	char p[600], tmp[620];
	snprintf(p, sizeof(p), "%s/%s", run_dir, name);
	snprintf(tmp, sizeof(tmp), "%s.tmp", p);
	FILE *f = fopen(tmp, "w");
	if (!f) { logf_("can't write %s: %s", tmp, strerror(errno)); return; }
	fn(f, ctx);
	fclose(f);
	rename(tmp, p);
	bump();
}
static void write_line(FILE *f, void *ctx) { fprintf(f, "%s\n", (const char *)ctx); }
static void set_status(const char *fmt, ...) {
	char s[600];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(s, sizeof(s), fmt, ap);
	va_end(ap);
	clean_field(s);
	publish("status", write_line, s);
	logf_("status: %s", s);
}

/* ---- the secret store: DATA_DIR/secrets/id-<account hex> (the secret key, hex) and label-<hex of the label>
 * (the account it names) ------------------------------------------------------------------------------------ */
static pthread_mutex_t smu = PTHREAD_MUTEX_INITIALIZER;
static int is_hex64(const char *s) {
	if (!s || strlen(s) != 64) return 0;
	for (; *s; s++)
		if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f'))) return 0;
	return 1;
}
static void id_path(char *o, size_t n, const char *id) { snprintf(o, n, "%s/secrets/id-%s", data_dir, id); }
static int label_path(char *o, size_t n, const char *label) {
	if (!label || strlen(label) > 200) return -1;
	int k = snprintf(o, n, "%s/secrets/label-", data_dir);
	for (const unsigned char *p = (const unsigned char *)label; *p && k + 3 < (int)n; p++) k += snprintf(o + k, n - k, "%02x", *p);
	return 0;
}
static int read_small(const char *path, char *out, size_t n) {   /* first line, trimmed */
	int fd = open(path, O_RDONLY);
	if (fd < 0) return -1;
	ssize_t r = read(fd, out, n - 1);
	close(fd);
	if (r <= 0) return -1;
	out[r] = 0;
	out[strcspn(out, "\r\n")] = 0;
	return 0;
}
static int write_small(const char *path, const char *s) {   /* 0600, through .tmp + fsync + rename */
	char tmp[700];
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	unlink(tmp);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (fd < 0) return -1;
	size_t len = strlen(s);
	int ok = write(fd, s, len) == (ssize_t)len && write(fd, "\n", 1) == 1 && fsync(fd) == 0;
	close(fd);
	if (!ok || rename(tmp, path) != 0) { unlink(tmp); return -1; }
	return 0;
}
/* the account an id-or-label names: ID if it is one, else the label's index entry */
static int resolve(const char *label, const char *id, char out[80]) {
	if (is_hex64(id)) { snprintf(out, 80, "%s", id); return 0; }
	char p[700];
	if (label_path(p, sizeof(p), label) != 0 || read_small(p, out, 80) != 0 || !is_hex64(out)) return -1;
	return 0;
}
static uint32_t ss_has_label(void *ud, const char *key, uint8_t *present) {
	(void)ud;
	char id[80], p[700];
	pthread_mutex_lock(&smu);
	*present = 0;
	if (resolve(key, NULL, id) == 0) {
		id_path(p, sizeof(p), id);
		*present = access(p, R_OK) == 0;
	}
	pthread_mutex_unlock(&smu);
	return MARMOT_STATUS_OK;
}
static uint32_t ss_has_id(void *ud, const char *key, uint8_t *present) {
	(void)ud;
	char p[700];
	pthread_mutex_lock(&smu);
	*present = 0;
	if (is_hex64(key)) {
		id_path(p, sizeof(p), key);
		*present = access(p, R_OK) == 0;
	}
	pthread_mutex_unlock(&smu);
	return MARMOT_STATUS_OK;
}
static uint32_t ss_write(void *ud, const char *label, const char *id, const char *secret_hex) {
	(void)ud;
	if (!is_hex64(id) || !is_hex64(secret_hex)) return MARMOT_STATUS_INVALID_ARGUMENT;
	char p[700];
	uint32_t st = MARMOT_STATUS_OK;
	pthread_mutex_lock(&smu);
	id_path(p, sizeof(p), id);
	if (write_small(p, secret_hex) != 0) st = MARMOT_STATUS_INVALID_ARGUMENT;
	if (st == MARMOT_STATUS_OK && label && *label && label_path(p, sizeof(p), label) == 0 && write_small(p, id) != 0)
		st = MARMOT_STATUS_INVALID_ARGUMENT;
	pthread_mutex_unlock(&smu);
	logf_("secret store: %s the key of %s", st == MARMOT_STATUS_OK ? "saved" : "FAILED to save", id);
	return st;
}
static uint32_t ss_load(void *ud, const char *label, const char *id, char **out) {
	(void)ud;
	char acct[80], p[700], buf[80];
	*out = NULL;
	pthread_mutex_lock(&smu);
	int ok = resolve(label, id, acct) == 0;
	if (ok) id_path(p, sizeof(p), acct);
	ok = ok && read_small(p, buf, sizeof(buf)) == 0 && is_hex64(buf);
	pthread_mutex_unlock(&smu);
	if (ok) *out = strdup(buf);
	wipe(buf, sizeof(buf));
	return ok && *out ? MARMOT_STATUS_OK : MARMOT_STATUS_UNKNOWN_ACCOUNT;
}
static uint32_t ss_remove(void *ud, const char *label, const char *id) {
	(void)ud;
	char acct[80], p[700];
	pthread_mutex_lock(&smu);
	if (resolve(label, id, acct) == 0) id_path(p, sizeof(p), acct), unlink(p);
	if (label && label_path(p, sizeof(p), label) == 0) unlink(p);
	pthread_mutex_unlock(&smu);
	return MARMOT_STATUS_OK;
}
static void ss_free(void *ud, char *s) {
	(void)ud;
	if (s) wipe(s, strlen(s)), free(s);
}

/* ---- the chats ------------------------------------------------------------------------------------------------- */
static void title_of(const MarmotConversationPresentation *p, char *o, size_t n) {
	if (p->title.tag == MARMOT_PRESENTATION_TEXT_LITERAL && p->title.LITERAL.text && *p->title.LITERAL.text)
		snprintf(o, n, "%s", p->title.LITERAL.text);
	else if (p->title.tag == MARMOT_PRESENTATION_TEXT_UNNAMED_GROUP && p->title.UNNAMED_GROUP.has_member_count)
		snprintf(o, n, "Group of %llu", (unsigned long long)p->title.UNNAMED_GROUP.member_count);
	else snprintf(o, n, "Chat");
}
static void write_chats(FILE *f, void *ctx) {
	const MarmotPresentedChatListSnapshot *s = ctx;
	for (uintptr_t i = 0; i < s->rows_len; i++) {
		const MarmotPresentedChatRow *r = &s->rows[i];
		char title[200];
		title_of(&r->presentation, title, sizeof(title));
		const MarmotChatListMessagePreview *m = r->row.last_message;
		put_field(f, r->row.group_id_hex);
		fprintf(f, "\t%llu\t%d\t", (unsigned long long)r->row.unread_count, r->row.pending_confirmation ? 1 : 0);
		put_field(f, title);
		fputc('\t', f);
		put_field(f, m ? m->sender_display_name : "");
		fputc('\t', f);
		put_field(f, m ? (m->deleted ? "(deleted)" : m->plaintext) : "");
		fprintf(f, "\t%llu\t%c\n", (unsigned long long)(m ? secs(m->timeline_at) : 0), m ? delivery_state(m->delivery_state) : '-');
	}
}
static void save_unread(const MarmotPresentedChatListSnapshot *s) {   /* DATA_DIR/unread, for the Today page's badge */
	unsigned long long n = 0;
	int pend = 0;
	char cg[80];
	pthread_mutex_lock(&mu);
	snprintf(cg, sizeof(cg), "%s", conv_group);
	pthread_mutex_unlock(&mu);
	for (uintptr_t i = 0; i < s->rows_len; i++) {
		n += s->rows[i].row.unread_count + (s->rows[i].row.pending_confirmation ? 1 : 0);
		const MarmotChatListMessagePreview *m = s->rows[i].row.last_message;
		if (*cg && s->rows[i].row.group_id_hex && !strcmp(s->rows[i].row.group_id_hex, cg)) continue;   /* (counted whole) */
		if (m && m->delivery_state == MARMOT_CHAT_LIST_MESSAGE_DELIVERY_STATE_PENDING) pend++;
	}
	if (pend != list_pend) logf_("pending: %d in the other chats", pend);
	list_pend = pend;   /* (the net thread publishes the total; the drain waits on it) */
	char p[700], tmp[720];
	snprintf(p, sizeof(p), "%s/unread", data_dir);
	snprintf(tmp, sizeof(tmp), "%s.tmp", p);
	FILE *f = fopen(tmp, "w");
	if (!f) return;
	fprintf(f, "%llu\n", n);
	fclose(f);
	rename(tmp, p);
}
static void *chats_thread(void *arg) {
	(void)arg;
	MarmotPresentedChatListSubscription *sub = NULL;
	char open_for[200] = "", e[300];
	while (!quitting) {
		char acct[200];
		pthread_mutex_lock(&mu);
		snprintf(acct, sizeof(acct), "%s", account);
		pthread_mutex_unlock(&mu);
		if (strcmp(acct, open_for)) {   /* (re)open for this account */
			if (sub) marmot_presented_chat_list_subscription_free(sub), sub = NULL;
			snprintf(open_for, sizeof(open_for), "%s", acct);
			double t0 = mono();
			if (*acct && marmot_open_presented_chat_list(client, acct, 0, &sub) != MARMOT_STATUS_OK) {
				logf_("chat list: %s", last_error(e, sizeof(e)));
				sub = NULL, open_for[0] = 0;
				sleep(2);
				continue;
			}
			slow("open the chat list", t0);
			if (sub) {
				MarmotPresentedChatListUpdate *u = NULL;
				if (marmot_presented_chat_list_subscription_snapshot(sub, &u) == MARMOT_STATUS_OK && u) {
					publish("chats", write_chats, &u->snapshot);
					save_unread(&u->snapshot);
					logf_("chats: %lu", (unsigned long)u->snapshot.rows_len);
					marmot_presented_chat_list_update_free(u);
				}
			}
		}
		if (!sub) { sleep(1); continue; }
		MarmotPresentedChatListUpdate *u = NULL;
		MarmotStatus st = marmot_presented_chat_list_subscription_next(sub, 1000, &u);
		if (st == MARMOT_STATUS_OK && u) {
			publish("chats", write_chats, &u->snapshot);
			save_unread(&u->snapshot);
			logf_("chats: %lu", (unsigned long)u->snapshot.rows_len);
			marmot_presented_chat_list_update_free(u);
		} else if (st == MARMOT_STATUS_CLOSED) {
			logf_("chat list closed");
			marmot_presented_chat_list_subscription_free(sub), sub = NULL, open_for[0] = 0;
			sleep(1);
		} else if (st != MARMOT_STATUS_TIMEOUT) {
			logf_("chat list: %s", last_error(e, sizeof(e)));
			sleep(1);
		}
	}
	if (sub) marmot_presented_chat_list_subscription_free(sub);
	return NULL;
}

/* ---- the followed chat ------------------------------------------------------------------------------------------ */
typedef struct { const MarmotConversationWindowSnapshot *s; const char *group; int pend; } ConvCtx;
static const char *name_of(const MarmotConversationWindowSnapshot *s, const char *id) {
	for (uintptr_t i = 0; id && i < s->identities_len; i++)
		if (s->identities[i].account_id_hex && !strcmp(s->identities[i].account_id_hex, id))
			return s->identities[i].display_name && *s->identities[i].display_name ? s->identities[i].display_name : NULL;
	return NULL;
}
static void write_messages(FILE *f, void *ctx) {
	ConvCtx *c = ctx;
	const MarmotConversationWindowSnapshot *s = c->s;
	char title[200], me[80];
	title_of(&s->header.selected, title, sizeof(title));
	put_field(f, c->group);
	fputc('\t', f);
	put_field(f, title);
	fprintf(f, "\t%d\t", s->has_more_before ? 1 : 0);
	put_field(f, s->read_state.first_unread_message_id_hex && *s->read_state.first_unread_message_id_hex
			     ? s->read_state.first_unread_message_id_hex
			     : "-");
	fprintf(f, "\t%d.%lu\n", (int)getpid(), follows);   /* (LIVE: which run and follow wrote it; a cached copy differs) */
	pthread_mutex_lock(&mu);
	snprintf(me, sizeof(me), "%s", account_id);
	pthread_mutex_unlock(&mu);
	for (uintptr_t i = 0; i < s->messages_len; i++) {
		const MarmotTimelineMessageRecord *m = &s->messages[i].timeline;
		if (m->kind != 9 || m->group_system) continue;   /* chat text only (no reactions, polls, system rows) */
		char who[100];
		const char *n = name_of(s, m->sender);
		snprintf(who, sizeof(who), "%s", n ? n : (m->sender ? m->sender : "?"));
		if (!n && strlen(who) > 8) who[8] = 0;
		int mine = m->sender && !strcmp(m->sender, me);
		char st = mine ? delivery(m->direction, m->source_message_id_hex, m->invalidation_status) : '-';
		if (st == 'P') c->pend++;
		put_field(f, m->message_id_hex);
		fprintf(f, "\t%llu\t%d\t%c\t%s\t", (unsigned long long)secs(m->timeline_at), mine, st,
			m->edit && m->edit->edit_count > 0 && !m->deleted ? "e" : "-");
		put_field(f, m->client_token && *m->client_token ? m->client_token : "-");
		fputc('\t', f);
		put_field(f, who);
		fputc('\t', f);
		const MarmotTimelineReplyPreview *r = m->reply_preview;   /* what it answers: who, and one line of it */
		if (r && !m->deleted) {
			const char *rn = name_of(s, r->sender);
			if (r->sender && me[0] && !strcmp(r->sender, me)) rn = "You";
			put_short(f, rn ? rn : "", 60);
			fputc('\t', f);
			put_short(f, r->deleted ? "(deleted)" : r->plaintext ? r->plaintext : "", 140);
		} else fputc('\t', f);
		fputc('\t', f);
		put_text(f, m->deleted ? "(deleted)" : m->plaintext);
		fputc('\n', f);
	}
}
/* the followed chat's snapshot → RUN/m-GROUP (a cache per chat, in RAM: the screen shows it at once as the chat opens,
 * then whatever comes live), and its count of ours still pending */
static void show_conv(const MarmotConversationWindowSnapshot *s, const char *group) {
	char name[100];
	ConvCtx c = {s, group, 0};
	snprintf(name, sizeof(name), "m-%s", group);
	publish(name, write_messages, &c);
	pthread_mutex_lock(&mu);
	snprintf(conv_group, sizeof(conv_group), "%s", group);
	pthread_mutex_unlock(&mu);
	if (c.pend != conv_pend) logf_("pending: %d in the followed chat", c.pend);
	conv_pend = c.pend;
}
static void *conv_thread(void *arg) {
	(void)arg;
	MarmotConversationWindowSubscription *sub = NULL;
	MarmotConversationWindowSnapshot *last = NULL;   /* the newest snapshot (paging starts from its revision) */
	char cur[80] = "", e[300];
	while (!quitting) {
		char want[80], acct[200];
		pthread_mutex_lock(&mu);
		snprintf(want, sizeof(want), "%s", want_group);
		snprintf(acct, sizeof(acct), "%s", account);
		pthread_mutex_unlock(&mu);
		if (strcmp(want, cur)) {
			if (last) marmot_conversation_window_snapshot_free(last), last = NULL;
			if (sub) marmot_conversation_window_subscription_free(sub), sub = NULL;
			snprintf(cur, sizeof(cur), "%s", want);
			if (!*want || !*acct) continue;   /* (closed: its m- file and pending count stay, for the drain) */
			double t0 = mono();
			if (marmot_open_conversation_window(client, acct, want, MARMOT_CONVERSATION_OPEN_MODE_LATEST, NULL, NULL, 0,
							    &sub) != MARMOT_STATUS_OK) {
				logf_("open %s: %s", want, last_error(e, sizeof(e)));
				sub = NULL;
				sleep(2);
				cur[0] = 0;   /* (retry) */
				continue;
			}
			slow("open the chat", t0);
			follows++;
			MarmotConversationWindowSnapshot *s = NULL;
			t0 = mono();
			if (marmot_conversation_window_subscription_snapshot(sub, &s) == MARMOT_STATUS_OK && s) {
				show_conv(s, cur);
				last = s;
			}
			slow("the chat's first snapshot", t0);
			want_older = 0;
			logf_("following %s", cur);
		}
		if (!sub) { usleep(300000); continue; }
		MarmotConversationWindowSnapshot *s = NULL;
		MarmotStatus st;
		if (want_older && last) {   /* 50 earlier messages; the result is the whole window, as with next */
			want_older = 0;
			if (!last->has_more_before) continue;
			double t0 = mono();
			st = marmot_conversation_window_subscription_page(sub, &last->revision, MARMOT_CONVERSATION_PAGE_DIRECTION_OLDER,
									  50, 0, &s);
			slow("older", t0);
			logf_("older: %s (%lu messages)", st == MARMOT_STATUS_OK ? "ok" : last_error(e, sizeof(e)),
			      s ? (unsigned long)s->messages_len : 0UL);
			if (st != MARMOT_STATUS_OK) continue;
		} else st = marmot_conversation_window_subscription_next(sub, 1000, &s);
		if (st == MARMOT_STATUS_OK && s) {
			show_conv(s, cur);
			if (last) marmot_conversation_window_snapshot_free(last);
			last = s;
		} else if (st == MARMOT_STATUS_CLOSED) {
			if (last) marmot_conversation_window_snapshot_free(last), last = NULL;
			marmot_conversation_window_subscription_free(sub), sub = NULL, cur[0] = 0;
		} else if (st != MARMOT_STATUS_TIMEOUT) {
			logf_("messages: %s", last_error(e, sizeof(e)));
			sleep(1);
		}
	}
	if (last) marmot_conversation_window_snapshot_free(last);
	if (sub) marmot_conversation_window_subscription_free(sub);
	return NULL;
}

/* ---- the network: is there an address, are relays connected, are ours out ------------------------------------
 * The relay pool connects on its own, with backoff; a start before Wi-Fi was up (the Today page turns it on, the
 * screen opens 3 s later) left it backed off with a message queued. So: when the address comes, tell MDK
 * (notify_connectivity_restored: queued deliveries go now) and, while there's an address but no relay for 3 s,
 * catch up (that connects the pool): 3 s after the address, then 30, 60, 120, 300 s apart, and only if a White
 * Noise relay answers a TCP connect within 3 s. (Every 20 s regardless, the first version, made the app slow on
 * a Wi-Fi without internet, 2026-10-31: each catch-up waited out the network in MDK's account worker, which marking
 * read and sending queue behind.) When relays come back, tell MDK again. */
static int relay_reachable(void) {   /* a TCP connect to a seed relay's port 443 within 3 s (DNS first) */
	for (int i = 0; i < NSEED; i++) {
		const char *h = strstr(SEED[i], "://");
		char host[128];
		snprintf(host, sizeof(host), "%s", h ? h + 3 : SEED[i]);
		host[strcspn(host, "/:")] = 0;
		struct addrinfo hints = {0}, *ai = NULL;
		hints.ai_family = AF_INET, hints.ai_socktype = SOCK_STREAM;
		if (getaddrinfo(host, "443", &hints, &ai) != 0 || !ai) return 0;   /* (no DNS: the other won't resolve either) */
		int fd = socket(ai->ai_family, SOCK_STREAM, 0), ok = 0;
		if (fd >= 0) {
			fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
			if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) ok = 1;
			else if (errno == EINPROGRESS) {
				struct pollfd p = {fd, POLLOUT, 0};
				int err = 0;
				socklen_t len = sizeof(err);
				ok = poll(&p, 1, 3000) == 1 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0;
			}
			close(fd);
		}
		freeaddrinfo(ai);
		if (ok) return 1;
	}
	return 0;
}
static MarmotStatus catch_up(const char *why) {
	char e[300];
	pthread_mutex_lock(&catch_mu);
	double t0 = mono();
	MarmotStatus st = marmot_catch_up_accounts(client);
	if (st != MARMOT_STATUS_OK) logf_("catch-up (%s): %s", why, last_error(e, sizeof(e)));
	else logf_("catch-up (%s): done in %.1f s", why, mono() - t0);
	marmot_notify_connectivity_restored(client);
	pthread_mutex_unlock(&catch_mu);
	return st;
}
typedef struct { int addr; unsigned conn, total; int pend; } Net;
static void write_net(FILE *f, void *ctx) {
	const Net *n = ctx;
	fprintf(f, "%d %u %u %d\n", n->addr, n->conn, n->total, n->pend);
}
static void *net_thread(void *arg) {
	(void)arg;
	Net was = {-1, 0, 0, -1};
	double next_catch = 0, gap = 30;   /* (the nudge's schedule: see above) */
	int conn_was = -1;
	while (!quitting) {
		Net n = {have_addr(), 0, 0, pending_total()};
		MarmotRelayHealth *h = NULL;
		if (marmot_relay_health(client, &h) == MARMOT_STATUS_OK && h) n.conn = h->connected, n.total = h->total_relays;
		marmot_relay_health_free(h);
		relays_up = n.conn;
		double now = mono();
		char acct[200];
		pthread_mutex_lock(&mu);
		snprintf(acct, sizeof(acct), "%s", account);
		pthread_mutex_unlock(&mu);
		if (n.addr && was.addr != 1) {
			next_catch = now + 3, gap = 30;
			if (was.addr == 0) {
				logf_("network: an address");
				marmot_notify_connectivity_restored(client);
			}
		}
		if (!n.addr && was.addr == 1) logf_("network: no address");
		if ((int)n.conn != conn_was) {
			logf_("relays: %u of %u connected", n.conn, n.total);
			if (n.conn > 0 && conn_was == 0) marmot_notify_connectivity_restored(client);   /* (back: ours go now) */
			if (n.conn > 0) gap = 30;
			conn_was = (int)n.conn;
		}
		if (n.addr && n.conn == 0 && *acct && !quit_req && now >= next_catch) {
			next_catch = now + gap, gap = gap * 2 > 300 ? 300 : gap * 2;
			double t0 = mono();
			if (relay_reachable()) catch_up("an address, no relay");
			else logf_("network: no relay answers (%.1f s): no catch-up; next in %.0f s", mono() - t0, next_catch - now);
		}
		if (n.addr != was.addr || n.conn != was.conn || n.total != was.total || n.pend != was.pend) {
			publish("net", write_net, &n);
			was = n;
		}
		for (int i = 0; i < 4 && !quitting; i++) usleep(500000);
	}
	return NULL;
}

/* ---- the account --------------------------------------------------------------------------------------------- */
static void use_account(const char *label, const char *id) {
	char *np = NULL;
	if (marmot_npub(client, id, &np) != MARMOT_STATUS_OK) np = NULL;
	pthread_mutex_lock(&mu);
	snprintf(account, sizeof(account), "%s", label);
	snprintf(account_id, sizeof(account_id), "%s", id);
	snprintf(npub, sizeof(npub), "%s", np ? np : "");
	pthread_mutex_unlock(&mu);
	marmot_string_free(np);
	publish("account", write_line, npub);   /* (stays across runs, in RAM: the screen shows the cached list at once) */
	set_status("ready %s", npub);
}
static void find_account(void) {   /* the first signing account this home has */
	MarmotAccountSummaryList *l = NULL;
	char e[300];
	if (marmot_list_accounts(client, &l) != MARMOT_STATUS_OK || !l) {
		set_status("error %s", last_error(e, sizeof(e)));
		return;
	}
	for (uintptr_t i = 0; i < l->len; i++)
		if (l->items[i].local_signing && !l->items[i].signed_out) {
			use_account(l->items[i].label, l->items[i].account_id_hex);
			marmot_account_summary_list_free(l);
			return;
		}
	marmot_account_summary_list_free(l);
	snprintf(e, sizeof(e), "%s/account", run_dir);
	unlink(e);   /* (no cached list to show: the screen asks for a scribble) */
	set_status("no-account");
}
static void do_login(char *nsec, const char *name) {
	char e[300];
	if (*account) { set_status("ready %s", npub); wipe(nsec, strlen(nsec)); return; }
	set_status("busy Publishing this Kindle's key to the relays");
	MarmotAccountSummary *s = NULL;
	MarmotStatus st = marmot_login(client, nsec, ACCOUNT_RELAYS, NACCOUNT, SEED, NSEED, SEED, NSEED, &s);
	wipe(nsec, strlen(nsec));
	if (st != MARMOT_STATUS_OK || !s) {
		set_status("error %s", last_error(e, sizeof(e)));
		return;
	}
	logf_("login: %s", s->account_id_hex);
	char label[200], id[80];
	snprintf(label, sizeof(label), "%s", s->label), snprintf(id, sizeof(id), "%s", s->account_id_hex);
	marmot_account_summary_free(s);
	if (name && *name) {
		MarmotUserProfileMetadata p = {0}, *out = NULL;
		p.name = (char *)name, p.display_name = (char *)name, p.about = (char *)"White Noise on a Kindle";
		if (marmot_publish_user_profile(client, label, &p, ACCOUNT_RELAYS, NACCOUNT, SEED, NSEED, &out) == MARMOT_STATUS_OK)
			logf_("profile published: %s", name);
		else logf_("profile: %s", last_error(e, sizeof(e)));
		marmot_user_profile_metadata_free(out);
	}
	use_account(label, id);
}

/* ---- commands -------------------------------------------------------------------------------------------------- */
static void unescape(char *s) {   /* "\n" → newline, "\\" → "\" */
	char *o = s;
	for (; *s; s++) {
		if (*s == '\\' && s[1] == 'n') *o++ = '\n', s++;
		else if (*s == '\\' && s[1] == '\\') *o++ = '\\', s++;
		else *o++ = *s;
	}
	*o = 0;
}
/* the last few sends' outcomes, for the screen: TOKEN \t OK MESSAGE_ID | FAIL REASON */
#define NSENDS 8
static struct { char token[80], res[240]; } sends[NSENDS];
static int nsends;
static void write_sends(FILE *f, void *ctx) {
	(void)ctx;
	for (int i = 0; i < nsends; i++) fprintf(f, "%s\t%s\n", sends[i].token, sends[i].res);
}
static void send_result(const char *token, const char *fmt, ...) {
	char r[240];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(r, sizeof(r), fmt, ap);
	va_end(ap);
	clean_field(r);
	pthread_mutex_lock(&mu);
	if (nsends == NSENDS) memmove(sends, sends + 1, sizeof(sends[0]) * (NSENDS - 1)), nsends--;
	snprintf(sends[nsends].token, sizeof(sends[0].token), "%s", token);
	snprintf(sends[nsends].res, sizeof(sends[0].res), "%s", r);
	nsends++;
	pthread_mutex_unlock(&mu);
	publish("sends", write_sends, NULL);
}
static int is_token(const char *t) {
	size_t n = strlen(t);
	if (n < 8 || n > 64) return 0;
	for (; *t; t++)
		if (!((*t >= '0' && *t <= '9') || (*t >= 'a' && *t <= 'f'))) return 0;
	return 1;
}
static int is_group(const char *g) {
	size_t n = strlen(g);
	if (n < 16 || n > 64) return 0;
	for (; *g; g++)
		if (!((*g >= '0' && *g <= '9') || (*g >= 'a' && *g <= 'f'))) return 0;
	return 1;
}
/* what may wait on the network runs in its own thread, so the commands behind it don't (2026-10-31: on a Wi-Fi
 * without internet the Today page's `sync` took 10–27 s, and an `open` waited behind it: "it takes a long while to
 * load a chat"). quit waits for running jobs (≤ 10 s) before closing MDK. */
typedef struct { char what[16], acct[200], group[80]; } Job;
static pthread_mutex_t jmu = PTHREAD_MUTEX_INITIALIZER;
static int jobs;   /* running */
static void *job_main(void *arg) {
	Job *j = arg;
	char e[300], r[64];
	double t0 = mono();
	if (!strcmp(j->what, "sync")) {
		MarmotStatus st = *j->acct ? catch_up("sync") : MARMOT_STATUS_UNKNOWN_ACCOUNT;
		snprintf(r, sizeof(r), "%s %lld", st == MARMOT_STATUS_OK ? "OK" : "FAIL", (long long)time(NULL));
		publish("synced", write_line, r);
	} else if (!strcmp(j->what, "retry")) {
		MarmotSendSummary *s = NULL;
		marmot_notify_connectivity_restored(client);
		if (marmot_retry_group_convergence(client, j->acct, j->group, &s) == MARMOT_STATUS_OK)
			logf_("retry: %u published", s ? s->published : 0);
		else logf_("retry: %s", last_error(e, sizeof(e)));
		marmot_send_summary_free(s);
	} else if (!strcmp(j->what, "accept")) {
		MarmotAppGroupRecord *g = NULL;
		if (marmot_accept_group_invite(client, j->acct, j->group, &g) != MARMOT_STATUS_OK)
			logf_("accept: %s", last_error(e, sizeof(e)));
		marmot_app_group_record_free(g);
	}
	slow(j->what, t0);
	free(j);
	pthread_mutex_lock(&jmu);
	jobs--;
	pthread_mutex_unlock(&jmu);
	return NULL;
}
static void job(const char *what, const char *acct, const char *group) {
	Job *j = calloc(1, sizeof(*j));
	if (!j) return;
	snprintf(j->what, sizeof(j->what), "%s", what), snprintf(j->acct, sizeof(j->acct), "%s", acct);
	snprintf(j->group, sizeof(j->group), "%s", group);
	pthread_attr_t a;
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	pthread_t t;
	pthread_mutex_lock(&jmu);
	if (pthread_create(&t, &a, job_main, j) == 0) jobs++;
	else free(j), logf_("%s: no thread", what);
	pthread_mutex_unlock(&jmu);
	pthread_attr_destroy(&a);
}
static int jobs_running(void) {
	pthread_mutex_lock(&jmu);
	int n = jobs;
	pthread_mutex_unlock(&jmu);
	return n;
}
static void command(char *line) {
	char e[300], acct[200];
	line[strcspn(line, "\r\n")] = 0;
	char *sp = strchr(line, ' '), *arg = sp ? sp + 1 : (char *)"";
	if (sp) *sp = 0;
	pthread_mutex_lock(&mu);
	snprintf(acct, sizeof(acct), "%s", account);
	pthread_mutex_unlock(&mu);
	if (!strcmp(line, "login")) {
		char *name = strchr(arg, ' ');
		if (name) *name++ = 0;
		logf_("cmd login (name %s)", name ? name : "-");   /* (never the key) */
		do_login(arg, name);
		return;
	}
	logf_("cmd %s %.80s", line, !strcmp(line, "send") ? "…" : arg);
	if (!strcmp(line, "quit")) { quit_req = 1; return; }
	if (!strcmp(line, "sync")) {   /* (the Today page's check: in the background, so an `open` never waits for it) */
		job("sync", acct, "");
		return;
	}
	if (!strcmp(line, "open") && is_group(arg)) {
		pthread_mutex_lock(&mu);
		snprintf(want_group, sizeof(want_group), "%s", arg);
		pthread_mutex_unlock(&mu);
		return;
	}
	if (!strcmp(line, "older")) {
		pthread_mutex_lock(&mu);
		int same = !strcmp(arg, want_group);
		pthread_mutex_unlock(&mu);
		if (same) want_older = 1;
		return;
	}
	if (!strcmp(line, "close")) {
		pthread_mutex_lock(&mu);
		want_group[0] = 0;
		pthread_mutex_unlock(&mu);
		return;
	}
	if (!*acct) { logf_("no account yet"); return; }
	char *rest = strchr(arg, ' ');
	if (rest) *rest++ = 0;
	if (!is_group(arg)) { logf_("bad group"); return; }
	if (!strcmp(line, "send") && rest && *rest) {
		/* durable at once (MDK's local-send queue), then out to the relays in the background: the message's row
		 * shows P until a relay has it (S). Only an outright refusal comes back here, as FAIL in `sends`. */
		char token[80], *text = rest, *sp2 = strchr(rest, ' ');
		if (rest[0] == '~' && sp2) {   /* "~TOKEN TEXT" (the screen's way) */
			*sp2 = 0;
			if (is_token(rest + 1)) snprintf(token, sizeof(token), "%s", rest + 1), text = sp2 + 1;
			else *sp2 = ' ';   /* (not a token: all of it is the text) */
		}
		if (text == rest) {   /* no token given (by hand, over SSH): make one */
			uint8_t b[16];
			if (getentropy(b, sizeof(b)) != 0) memset(b, 0, sizeof(b));
			for (int i = 0; i < 16; i++) snprintf(token + 2 * i, 3, "%02x", b[i]);
		}
		unescape(text);
		if (!*text) { send_result(token, "FAIL Nothing to send."); return; }
		MarmotLocalSendAcceptance *a = NULL;
		double t0 = mono();
		MarmotStatus sst = marmot_send_text_with_client_token(client, acct, arg, text, token, &a);
		slow("send", t0);
		if (sst == MARMOT_STATUS_OK) {
			logf_("send %.8s: stored (message %.12s); out to the relays next", token, a && a->message_id_hex ? a->message_id_hex : "?");
			send_result(token, "OK %s", a && a->message_id_hex ? a->message_id_hex : "-");
		} else {
			last_error(e, sizeof(e));
			logf_("send %.8s: refused: %s", token, e);
			send_result(token, "FAIL %s", e);
		}
		marmot_local_send_acceptance_free(a);
	} else if (!strcmp(line, "retry")) {   /* re-drive what's stuck (no duplicates: MDK's own retry), in the background */
		job("retry", acct, arg);
	} else if (!strcmp(line, "read") && rest && *rest) {
		MarmotChatListRow *r = NULL;
		double t0 = mono();
		if (marmot_mark_timeline_message_read(client, acct, arg, rest, &r) != MARMOT_STATUS_OK)
			logf_("read: %s", last_error(e, sizeof(e)));
		slow("mark read", t0);
		marmot_chat_list_row_free(r);
	} else if (!strcmp(line, "accept")) {
		job("accept", acct, arg);
	} else logf_("unknown command");
}

/* the complete lines in BUF (HAVE bytes) → command(); the rest kept. LEFTOVER: quitting, these were in the pipe
 * already (a `quit` among them changes nothing) */
static void commands(char *buf, size_t *have, int leftover) {
	buf[*have] = 0;
	char *nl;
	while ((nl = memchr(buf, '\n', *have))) {
		*nl = 0;
		size_t used = (size_t)(nl - buf) + 1;
		if (leftover && strncmp(buf, "quit", 4)) logf_("(a command left in the pipe at quit)");
		if (!leftover || strncmp(buf, "quit", 4)) command(buf);
		wipe(buf, used);   /* (a login line held a key) */
		memmove(buf, buf + used, *have - used);
		*have -= used;
		buf[*have] = 0;
	}
	if (*have == 8192 - 1) *have = 0;   /* (an overlong line: dropped) */
}
static void on_signal(int sig) { (void)sig; quit_req = 1; }

int main(int argc, char **argv) {
	if (argc != 3) { fprintf(stderr, "usage: wnkit DATA_DIR RUN_DIR\n"); return 2; }
	data_dir = argv[1], run_dir = argv[2];
	umask(077);
	char p[700], e[300];
	mkdir(data_dir, 0700);
	snprintf(p, sizeof(p), "%s/secrets", data_dir);
	mkdir(p, 0700);
	mkdir(run_dir, 0700);
	struct sigaction sa = {0};
	sa.sa_handler = on_signal;   /* (no SA_RESTART: the FIFO read returns, and we notice) */
	sigaction(SIGTERM, &sa, NULL), sigaction(SIGINT, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	snprintf(p, sizeof(p), "%s/cmd", run_dir);
	unlink(p);
	if (mkfifo(p, 0600) != 0) { perror("mkfifo"); return 1; }
	/* (the last run's chat list stays until the subscription's first snapshot replaces it: emptying it here showed
	 * "No chats yet" for a second and cost the screen two full redraws) */
	publish("sends", write_line, (void *)"");
	snprintf(p, sizeof(p), "%s/net", run_dir);
	unlink(p);   /* (the last run's network isn't this one's) */
	set_status("starting");

	MarmotDeployment *dep = NULL;
	MarmotSecretStore store = {.user_data = NULL, .has_secret_for_label = ss_has_label,
				   .has_secret_for_account_id = ss_has_id, .write_secret = ss_write,
				   .load_secret = ss_load, .remove_secret = ss_remove, .free_secret = ss_free};
	snprintf(p, sizeof(p), "%s/mdk", data_dir);
	mkdir(p, 0700);
	if (marmot_deployment_white_noise(&dep) != MARMOT_STATUS_OK ||
	    marmot_client_new_with_secret_store(p, SEED, NSEED, &store, dep, &client) != MARMOT_STATUS_OK) {
		set_status("error %s", last_error(e, sizeof(e)));
		marmot_deployment_free(dep);
		return 1;
	}
	marmot_deployment_free(dep);
	double t0 = mono();
	MarmotStatus started = marmot_client_start(client);
	slow("start the client", t0);
	if (started != MARMOT_STATUS_OK) {
		set_status("error %s", last_error(e, sizeof(e)));
		marmot_client_free(client);
		return 1;
	}
	logf_("client started (%s)", p);
	t0 = mono();
	find_account();
	slow("find the account", t0);
	pthread_t ct, vt, nt;
	pthread_create(&ct, NULL, chats_thread, NULL);
	pthread_create(&vt, NULL, conv_thread, NULL);
	pthread_create(&nt, NULL, net_thread, NULL);

	snprintf(p, sizeof(p), "%s/cmd", run_dir);
	char buf[8192];
	size_t have = 0;
	int fd = -1;
	while (!quit_req) {   /* the FIFO, held open read-write so it never reads EOF between writers */
		if (fd < 0) fd = open(p, O_RDWR);
		if (fd < 0) { if (errno == EINTR) continue; logf_("cmd: %s", strerror(errno)); sleep(1); continue; }
		ssize_t r = read(fd, buf + have, sizeof(buf) - 1 - have);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) { close(fd), fd = -1, have = 0; continue; }
		have += (size_t)r;
		commands(buf, &have, 0);
	}
	logf_("quitting");
	set_status("stopping");   /* (wnkit.sh start waits for this one to finish before starting another) */
	unlink(p);   /* (new writers fail now: the screen sees we're gone) */
	if (fd >= 0) {   /* lines already in the pipe (a send right before ✕): done before the drain, not dropped */
		fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
		ssize_t r;
		while ((r = read(fd, buf + have, sizeof(buf) - 1 - have)) > 0) have += (size_t)r, commands(buf, &have, 1);
		close(fd);
	}
	wipe(buf, sizeof(buf));
	/* ours still on their way: give them DRAIN_S (the threads keep running), but only while a relay is connected: with
	 * none, nothing can go, and waiting kept the next opening on "Starting…" for 29 s (2026-10-31) */
	if (pending_total() > 0 && relays_up > 0) {
		logf_("waiting up to %d s for %d message(s) of ours to reach a relay", DRAIN_S, pending_total());
		marmot_notify_connectivity_restored(client);
		for (int i = 0; i < DRAIN_S * 4 && pending_total() > 0; i++) usleep(250000);
		if (pending_total() > 0) logf_("still %d not on a relay: MDK sends them next time", pending_total());
		else logf_("they're out");
	}
	else if (pending_total() > 0) logf_("%d of ours not on a relay, and no relay connected: MDK sends them next time",
					    pending_total());
	quitting = 1;
	pthread_join(ct, NULL), pthread_join(vt, NULL), pthread_join(nt, NULL);
	for (int i = 0; i < 40 && jobs_running() > 0; i++) usleep(250000);   /* (a sync, retry or accept still out) */
	if (jobs_running() > 0) {   /* (closing MDK under a running call isn't safe: leave as a kill would) */
		logf_("a job is still waiting on the network: exiting without closing MDK");
		_exit(0);
	}
	if (marmot_client_shutdown_and_close(client) != MARMOT_STATUS_OK) logf_("shutdown: %s", last_error(e, sizeof(e)));
	marmot_client_free(client);
	logf_("bye");
	return 0;
}
