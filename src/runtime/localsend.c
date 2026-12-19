/*
 * localsend.c — system LocalSend overlay and receiver app: any app can receive files over local Wi-Fi from a phone,
 * tablet, or computer running LocalSend. No cloud, no cable. Receiving only.
 *
 *   localsend_receive(&ask, done, ctx)   a card over the caller's screen: "Audiobooks wants audio files · this Kindle
 *       is CyberSlate-022Q · open LocalSend on your phone and send to it". Wi-Fi comes on for as long as it is up
 *       (wifi_need) and the receiver runs only meanwhile (localsend_serve.c, a helper child that is nobody: it hears
 *       the network, this file never does). Each send asks on a second card, who and what, Accept | Decline: nothing
 *       is written before Accept. Only files of the kinds asked for are taken; the card says what was left out.
 *       It closes at Done or Cancel, when the caller's screen goes, and after QUIET_MS with nothing coming (the
 *       battery). Then DONE gets what came, in the system's spool: it moves what it wants (localsend_move), the rest
 *       is deleted.
 *   A Python app: app.localsend(kinds=…) (pyapp.c), the files moved into its own inbox folder.
 *   The LocalSend app (Settings): the same card with every kind, and where each thing goes: a book to the Reader's
 *       folder, audio to Audiobooks (one book a send), a picture to Images (its inbox: it files them into its
 *       Received album), anything else to the Kindle's `received` folder; a text is
 *       kept and can go to Journal. Its list says what came and where it went. Nothing here deletes.
 *
 * The helper is not trusted: a path it names must be SESSION/NAME under the spool and a plain file (never a link)
 * before anything of ours touches it.
 * Tests (the Mac): CYBERSLATE_LOCALSEND_PORT (its HTTP port), CYBERSLATE_LOCALSEND_IF (`none`: it announces nothing),
 * CYBERSLATE_RECEIVED, CYBERSLATE_BOOKS, AUDIOBOOKS_DIR. tools/localsend-ui-test.py.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "abook.h"
#include "cfg.h"
#include "helper.h"
#include "jail.h"
#include "json.h"
#include "cyberslate.h"
#include "settings.h"

#define LS_ITEMS 200
#define QUIET_MS 300000.0   /* nothing asked and nothing coming for this long: it closes */
#define TEXT_MAX 8000
enum { W_WIFI, W_STARTING, W_LISTEN };
static struct {
	int open, state, kinds, max_files, asking, receiving, n, pin_on, auto_close;
	long long max_bytes, a_bytes, cur_done, cur_size;
	char who[40], kinds_s[60], name[64], pin[8], note[200], spool[700], from[100], cur[200], why[12];
	char a_sid[40], a_who[100], a_model[60], a_names[3][100], a_dup_name[100];
	int a_n, a_nnames, a_skipped, a_dups;
	ls_done_fn done;
	void *ctx;
	LsItem it[LS_ITEMS];
	double quiet_from, drawn_at, wifi_from;
	Helper sv;
} L;
extern Screen localsend_ask;

static const char *received_dir(void) { return env_or("CYBERSLATE_RECEIVED", "/mnt/us/received"); }
static void books_dir(char *o, size_t n);

static void book_norm_stem(const char *name, char *out, size_t n) {
	const char *dot = strrchr(name, '.');
	size_t len = dot && dot != name ? (size_t)(dot - name) : strlen(name);
	/* Strip trailing " (2)" .. " (99)" duplicate copy suffix if present */
	if (len > 4 && name[len - 1] == ')') {
		size_t j = len - 2;
		while (j > 0 && name[j] >= '0' && name[j] <= '9') j--;
		if (j >= 2 && name[j] == '(' && name[j - 1] == ' ') len = j - 1;
	}
	if (len >= n) len = n - 1;
	memcpy(out, name, len);
	out[len] = 0;
}
static int book_already_exists(const char *name) {
	const char *dot = strrchr(name, '.');
	if (!dot || strcasecmp(dot, ".epub")) return 0;
	char dirs[1024], want[200], have[200];
	snprintf(dirs, sizeof(dirs), "%s", reader_books_dirs());
	book_norm_stem(name, want, sizeof(want));
	for (char *sv, *bdir = strtok_r(dirs, " \t", &sv); bdir; bdir = strtok_r(NULL, " \t", &sv)) {
		DIR *dir = opendir(bdir);
		if (!dir) continue;
		struct dirent *de;
		int found = 0;
		while ((de = readdir(dir))) {
			if (de->d_name[0] == '.') continue;
			const char *ed = strrchr(de->d_name, '.');
			if (!ed || strcasecmp(ed, ".epub")) continue;
			book_norm_stem(de->d_name, have, sizeof(have));
			if (!strcasecmp(want, have)) { found = 1; break; }
		}
		closedir(dir);
		if (found) return 1;
	}
	return 0;
}

/* ---- files ------------------------------------------------------------------------------------------------------- */
static int plain_file(const char *p) {
	struct stat st;
	return !lstat(p, &st) && S_ISREG(st.st_mode);
}
/* fallback when rename fails across filesystems or into /mnt/us/documents (Kindle's FSP rejects cross-directory
 * renames into documents with EPERM, while creating a new file directly succeeds) */
static int copy_file(const char *src, const char *dst) {
	int in = open(src, O_RDONLY | O_NOFOLLOW), out = in >= 0 ? open(dst, O_WRONLY | O_CREAT | O_EXCL, 0644) : -1;
	char b[65536];
	ssize_t r = -1;
	while (out >= 0 && (r = read(in, b, sizeof(b))) > 0)
		if (write(out, b, (size_t)r) != r) { r = -1; break; }
	if (in >= 0) close(in);
	if (out >= 0 && (close(out) != 0 || r < 0)) unlink(dst), out = -1;
	return out >= 0 ? 0 : -1;
}
int localsend_move(const char *src, const char *dir, char *dst, size_t n) {   /* (cyberslate.h) never over a file: "name (2).ext" */
	const char *base = strrchr(src, '/');
	base = base ? base + 1 : src;
	const char *dot = strrchr(base, '.');
	int stem = dot && dot != base ? (int)(dot - base) : (int)strlen(base);
	struct stat st;
	if (!plain_file(src)) return -1;
	mkdir(dir, 0755);
	for (int k = 1; k < 1000; k++) {
		if (k == 1) snprintf(dst, n, "%s/%s", dir, base);
		else snprintf(dst, n, "%s/%.*s (%d)%s", dir, stem, base, k, base + stem);
		if (!lstat(dst, &st)) continue;
		if (!rename(src, dst)) return 0;
		if (!copy_file(src, dst)) { unlink(src); return 0; }
		break;
	}
	dst[0] = 0;
	return -1;
}
static void spool_clean(void) {   /* what no one took: a file cut off, a send no one filed */
	DIR *d = opendir(L.spool), *s;
	struct dirent *e, *f;
	char p[1100], q[1500];
	while (d && (e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		snprintf(p, sizeof(p), "%s/%s", L.spool, e->d_name);
		for (s = opendir(p); s && (f = readdir(s));)
			if (strcmp(f->d_name, ".") && strcmp(f->d_name, "..")) snprintf(q, sizeof(q), "%s/%s", p, f->d_name), unlink(q);
		if (s) closedir(s);
		if (rmdir(p) != 0) unlink(p);
	}
	if (d) closedir(d);
}
/* the helper's SESSION/NAME as a path of ours: 1 only if it is exactly that under the spool, and a plain file */
static int spool_path(const char *rel, char *p, size_t n) {
	const char *sl = strchr(rel, '/');
	if (!sl || sl - rel != 32 || strspn(rel, "0123456789abcdef") != 32 || !sl[1] || sl[1] == '.' || strchr(sl + 1, '/')) return 0;
	snprintf(p, n, "%s/%s", L.spool, rel);
	return plain_file(p);
}
static void item_add(const char *rel, int text, const char *from) {
	char p[1100];
	if (L.n >= LS_ITEMS || !spool_path(rel, p, sizeof(p))) { logm("localsend: %s isn't a file of the spool: left", rel); return; }
	int kind = text ? LS_TEXT : localsend_kind(p);
	if (kind && !text) {   /* (what it holds, not what it is called) */
		unsigned char b[68];
		int fd = open(p, O_RDONLY | O_NOFOLLOW);
		ssize_t r = fd >= 0 ? read(fd, b, sizeof(b)) : -1;
		if (fd >= 0) close(fd);
		if (r < 0 || !localsend_looks(kind, p, b, (size_t)r)) kind = 0;
	}
	L.it[L.n++] = (LsItem){.path = strdup(p), .kind = kind, .from = strdup(from)};
}

/* ---- the helper -------------------------------------------------------------------------------------------------- */
static char *field(char **p) {   /* the next tab-separated field of *P ("" at the end) */
	char *s = *p, *t = strchr(s, '\t');
	if (t) *t = 0, *p = t + 1;
	else *p = s + strlen(s);
	return s;
}
static void show(void) {
	if (top() == &localsend_ask) redraw(RD_FAST);
	else if (top() == &localsend_screen) redraw_overlay();
	L.drawn_at = now_ms();
}
static void size_say(long long b, char *o, size_t n) {
	if (b >= 1000000) snprintf(o, n, "%.1f MB", (double)b / 1e6);
	else snprintf(o, n, "%lld KB", b < 1000 ? 1 : b / 1000);
}
static void sv_start(void);
static void ls_close(const char *why);
static void sv_line(char *l) {
	char *p;
	if (!strncmp(l, "ready ", 6)) {
		if (sscanf(l + 6, "%*d %63s", L.name) == 1) L.state = W_LISTEN, logm("localsend: listening as %s", L.name);
	} else if (!strncmp(l, "ask ", 4)) {
		p = l + 4;
		snprintf(L.a_sid, sizeof(L.a_sid), "%s", field(&p));
		field(&p);   /* (its address: not shown) */
		snprintf(L.a_who, sizeof(L.a_who), "%s", field(&p));
		snprintf(L.a_model, sizeof(L.a_model), "%s", field(&p));
		L.a_n = atoi(field(&p)), L.a_bytes = atoll(field(&p)), L.a_skipped = atoi(field(&p));
		for (L.a_nnames = 0; L.a_nnames < 3 && *p; L.a_nnames++) snprintf(L.a_names[L.a_nnames], sizeof(L.a_names[0]), "%s", field(&p));
		L.a_dups = 0, L.a_dup_name[0] = 0;
		if (L.kinds & (LS_BOOK | LS_ANY)) {
			for (int i = 0; i < L.a_nnames; i++) {
				if (book_already_exists(L.a_names[i])) {
					if (!L.a_dups) snprintf(L.a_dup_name, sizeof(L.a_dup_name), "%s", L.a_names[i]);
					L.a_dups++;
				}
			}
		}
		L.asking = 1, L.note[0] = 0;
		logm("localsend: %s asks to send %d files (%lld bytes; %d left out%s)", L.a_who, L.a_n, L.a_bytes, L.a_skipped,
		     L.a_dups ? "; duplicate book" : "");
		if (top() == &localsend_screen) { push(&localsend_ask); return; }
	} else if (!strncmp(l, "none ", 5)) {
		p = l + 5, field(&p);
		char *who = field(&p);
		int k = atoi(field(&p));
		snprintf(L.note, sizeof(L.note), "%s sent %d file%s, none of a kind wanted here.", who, k, k == 1 ? "" : "s");
		logm("localsend: %s: %d files, none wanted", who, k);
	} else if (!strncmp(l, "text ", 5)) {
		p = l + 5, field(&p);
		char *who = field(&p);
		item_add(field(&p), 1, who);
		snprintf(L.note, sizeof(L.note), "A text came from %s.", who);
		L.quiet_from = now_ms();
		logm("localsend: a text from %s", who);
		if (L.auto_close && L.n > 0) { ls_close("done"); return; }
	} else if (!strncmp(l, "file ", 5)) {
		p = l + 5;
		L.cur_size = atoll(field(&p)), L.cur_done = 0;
		const char *b = strrchr(p, '/');
		snprintf(L.cur, sizeof(L.cur), "%s", b ? b + 1 : p);
		L.receiving = 1, L.note[0] = 0;
	} else if (!strncmp(l, "prog ", 5)) {
		L.cur_done = atoll(l + 5);
		if (now_ms() - L.drawn_at < 1500) return;   /* (the panel: a bar that moves every second and a half) */
	} else if (!strncmp(l, "got ", 4)) {
		p = l + 4, field(&p);
		item_add(field(&p), 0, L.from);
		L.cur_done = L.cur_size;
		return;   /* (drawn at the next file, or at `done`) */
	} else if (!strncmp(l, "done ", 5)) {
		if (!L.receiving) return;   /* (a text's) */
		int k = 0;
		for (int i = 0; i < L.n; i++) k += L.it[i].kind != LS_TEXT;
		L.receiving = 0, L.cur[0] = 0, L.quiet_from = now_ms();
		snprintf(L.note, sizeof(L.note), "Received from %s. %d file%s so far.", L.from, k, k == 1 ? "" : "s");
		logm("localsend: a send from %s is in (%d files so far)", L.from, k);
	} else if (!strncmp(l, "gone ", 5) || !strncmp(l, "denied ", 7)) {
		if (!L.asking || strcmp(strchr(l, ' ') + 1, L.a_sid)) return;
		L.asking = 0;
		if (l[0] == 'g') snprintf(L.note, sizeof(L.note), "%s stopped waiting.", L.a_who), logm("localsend: %s stopped waiting", L.a_who);
		if (top() == &localsend_ask) { pop(); return; }
	} else if (!strncmp(l, "cancel ", 7)) {
		if (!L.receiving) return;
		L.receiving = 0, L.cur[0] = 0;
		snprintf(L.note, sizeof(L.note), "%s stopped sending.", L.from);
		logm("localsend: %s stopped sending", L.from);
	} else if (!strncmp(l, "pin-wrong ", 10)) snprintf(L.note, sizeof(L.note), "A wrong PIN was tried.");
	else if (!strncmp(l, "bad ", 4)) {
		logm("localsend: %s", l + 4);
		if (strstr(l, "too many wrong PINs")) {   /* a new one: the old can be tried no more */
			snprintf(L.note, sizeof(L.note), "Too many wrong PINs: here is a new one.");
			sv_start();
		} else if (strstr(l, "came in short")) L.receiving = 0, L.cur[0] = 0, snprintf(L.note, sizeof(L.note), "A file didn't arrive whole.");
		else if (strstr(l, "nearly full")) snprintf(L.note, sizeof(L.note), "The Kindle is nearly full: not taken.");
		else if (strstr(l, "port ") || strstr(l, "can't write") || strstr(l, "udp")) snprintf(L.note, sizeof(L.note), "LocalSend couldn't start here.");
		else return;
	} else return;   /* (its notes for a reader: udp, req, info, offer, session) */
	show();
}
static void sv_poll(void) {
	if (helper_poll(&L.sv, sv_line) < 0 && L.open && L.state == W_LISTEN) {
		L.state = W_STARTING, L.receiving = L.asking = 0;
		snprintf(L.note, sizeof(L.note), "LocalSend stopped. Close this and open it again.");
		logm("localsend: the receiver ended");
		if (top() == &localsend_ask) pop();
		else show();
	}
}
static void sv_start(void) {
	char mf[16], mb[32], port[16];
	char *av[24];
	int n = 0;
	L.state = W_STARTING, L.pin[0] = 0;
	if (L.pin_on) {
		char t[40];
		if (random_token(t)) snprintf(L.pin, sizeof(L.pin), "%04u", (unsigned)(strtoul(t + 24, NULL, 16) % 10000));
	}
	snprintf(mf, sizeof(mf), "%d", L.max_files), snprintf(mb, sizeof(mb), "%lld", L.max_bytes);
	snprintf(port, sizeof(port), "%d", atoi(env_or("CYBERSLATE_LOCALSEND_PORT", "53317")));
	av[n++] = self_exe, av[n++] = "localsend-serve", av[n++] = L.spool, av[n++] = "--idle", av[n++] = "0";
	av[n++] = "--kinds", av[n++] = L.kinds_s, av[n++] = "--port", av[n++] = port;
	if (L.max_files > 0) av[n++] = "--max-files", av[n++] = mf;
	if (L.max_bytes > 0) av[n++] = "--max-bytes", av[n++] = mb;
	if (L.pin[0]) av[n++] = "--pin", av[n++] = L.pin;
	if (getenv("CYBERSLATE_LOCALSEND_IF")) av[n++] = "--if", av[n++] = getenv("CYBERSLATE_LOCALSEND_IF");
	av[n] = NULL;
	if (!helper_start(&L.sv, av, NULL)) { snprintf(L.note, sizeof(L.note), "LocalSend couldn't start here."); return; }
	helper_watch(&L.sv, sv_poll);
	logm("localsend: the receiver started (pid %d) for %s: %s", (int)L.sv.pid, L.who[0] ? L.who : "LocalSend", L.kinds_s);
}

/* ---- the card ---------------------------------------------------------------------------------------------------- */
#define LC_X 59.0
#define LC_W 640.0
#define LC_Y 150.0
#define LC_H 690.0
enum { HOT_CLOSE = 1, HOT_ACCEPT, HOT_DECLINE };
static void wants(char *o, size_t n) {   /* "Audiobooks wants audio files" */
	const char *w[4];
	int k = 0;
	if (L.kinds & LS_BOOK) w[k++] = "EPUB books";
	if (L.kinds & LS_AUDIO) w[k++] = "audio files";
	if (L.kinds & LS_IMAGE) w[k++] = "pictures";
	if (L.kinds & LS_TEXT) w[k++] = "a text";
	if ((L.kinds & LS_ANY) || !k) { snprintf(o, n, "Books, audio, pictures, text: anything"); return; }
	size_t l = (size_t)snprintf(o, n, "%s wants ", L.who[0] ? L.who : "This screen");
	for (int i = 0; i < k && l < n; i++) l += (size_t)snprintf(o + l, n - l, "%s%s", i == 0 ? "" : i == k - 1 ? " or " : ", ", w[i]);
}
int localsend_receive(const LsAsk *ask, ls_done_fn done, void *ctx) {
	if (L.open || stack_has(&localsend_screen)) return 0;
	char pc[600], v[8];
	memset(L.who, 0, sizeof(L.who)), L.note[0] = L.name[0] = L.from[0] = L.cur[0] = L.a_sid[0] = 0;
	snprintf(L.who, sizeof(L.who), "%s", ask && ask->who ? ask->who : "");
	snprintf(L.kinds_s, sizeof(L.kinds_s), "%s", ask && ask->kinds && ask->kinds[0] ? ask->kinds : "any");
	L.kinds = localsend_kinds(L.kinds_s), L.max_files = ask ? ask->max_files : 0, L.max_bytes = ask ? ask->max_bytes : 0;
	L.auto_close = ask ? ask->auto_close : 0;
	L.done = done, L.ctx = ctx, L.n = 0, L.asking = L.receiving = 0, L.open = 1;
	snprintf(L.why, sizeof(L.why), "cancel");
	cfg_path(pc, sizeof(pc), "localsend.conf");
	L.pin_on = cfg_get(pc, "PIN", v, sizeof(v)) && atoi(v);
	push(&localsend_screen);
	return 1;
}
static void ls_enter(void) {
	char d[700];
	if (!L.open) L.open = 1, L.kinds = LS_ANY, snprintf(L.kinds_s, sizeof(L.kinds_s), "any"), L.done = NULL, L.n = 0;   /* (a shot: by its name) */
	snprintf(d, sizeof(d), "%s/localsend", cs_home), mkdir(d, 0755);
	snprintf(L.spool, sizeof(L.spool), "%s/localsend/spool", cs_home), mkdir(L.spool, 0755);
	L.quiet_from = L.wifi_from = now_ms();
	if (getenv("CYBERSLATE_PREVIEW")) {   /* (shots: no network, nothing started) */
		L.state = W_LISTEN, snprintf(L.name, sizeof(L.name), "CyberSlate-7Q2X");
		if (L.pin_on) snprintf(L.pin, sizeof(L.pin), "4071");
		return;
	}
	spool_clean();
	wifi_need_on("localsend", 1, 0);
	if (wifi_online()) sv_start();
	else L.state = W_WIFI;
}
static void ls_leave(void) {
	helper_stop(&L.sv);
	wifi_need_off("localsend");
	if (L.n) snprintf(L.why, sizeof(L.why), "done");
	logm("localsend: closed (%s, %d things)", L.why, L.n);
	if (L.done) L.done(L.it, L.n, L.why, L.ctx);
	for (int i = 0; i < L.n; i++) {   /* a file that came and no one filed is never lost: the `received` folder has it */
		char dst[1200];
		if (L.it[i].kind != LS_TEXT && plain_file(L.it[i].path) && !localsend_move(L.it[i].path, received_dir(), dst, sizeof(dst)))
			logm("localsend: %s wasn't filed: kept as %s", strrchr(L.it[i].path, '/') + 1, dst);
		free((char *)L.it[i].path), free((char *)L.it[i].from);
	}
	if (!getenv("CYBERSLATE_PREVIEW")) spool_clean();
	L.n = 0, L.open = 0, L.asking = L.receiving = 0, L.done = NULL;
}
static void ls_close(const char *why) {
	snprintf(L.why, sizeof(L.why), "%s", why);
	if (top() == &localsend_ask) pop();
	if (top() == &localsend_screen) pop();
}
static void ls_tick(void) {
	double t = now_ms();
	if (getenv("CYBERSLATE_PREVIEW")) return;
	if (L.state == W_WIFI) {
		if (wifi_online()) sv_start(), show();
		else if (t - L.wifi_from > 30000 && !L.note[0]) snprintf(L.note, sizeof(L.note), "Wi-Fi isn't connected. Join a network in Settings, then open this again."), show();
	}
	if (L.receiving || L.asking) L.quiet_from = t;
	if (t - L.quiet_from > QUIET_MS) { ls_close("timeout"); return; }
	keep_awake();   /* (asleep, Wi-Fi goes: awake while the card is up, QUIET_MS at most with nothing coming) */
	if (L.receiving && t - L.drawn_at > 2500) show();
}
static Rect ls_area(void) { return drect(LC_X - 4, LC_Y - 4, LC_W + 12, LC_H + 14); }
static void ls_draw(void) {
	double x = LC_X + 36, w = LC_W - 72, y = LC_Y + 22;
	char l[300], a[40], b[40];
	card_frame(LC_X, LC_Y, LC_W, LC_H);
	text_box(BOLD, 15, x, y, w, 56, CENTRE, BLACK, "LocalSend");
	wants(l, sizeof(l));
	y = text_wrap(SANS, 11, x, y + 62, w, 2, 0, CENTRE, DARK, l) + 26;
	if (L.state == W_LISTEN) {
		text_box(SANS, 10, x, y, w, 34, CENTRE, DARK, startup_is_kobo() ? "This Kobo is" : "This Kindle is");
		text_box(BOLD, 18, x, y + 36, w, 64, CENTRE, BLACK, L.name);
		y += 112;
		if (L.pin[0]) snprintf(l, sizeof(l), "PIN %s", L.pin), text_box(SEMI, 14, x, y, w, 48, CENTRE, BLACK, l), y += 56;
		y = text_wrap(SANS, 11, x, y + 6, w, 3, 0, CENTRE, BLACK,
			      "On your phone or computer, open the LocalSend app and send to it. Both on the same Wi-Fi.") + 22;
	} else {
		text_box(SEMI, 13, x, y + 40, w, 50, CENTRE, BLACK, L.state == W_WIFI ? "Turning Wi-Fi on\xe2\x80\xa6" : "Starting\xe2\x80\xa6");
		y += 150;
	}
	line(x, y, x + w, y, 2, GRAY);
	y += 20;
	if (L.receiving) {
		snprintf(l, sizeof(l), "From %s", L.from);
		text_box(SANS, 10, x, y, w, 34, LEFT, DARK, l);
		text_box(SEMI, 12, x, y + 36, w, 44, LEFT, BLACK, L.cur[0] ? L.cur : "Coming\xe2\x80\xa6");
		if (L.cur_size > 0) {
			progress_bar(x, y + 90, w, 14, (double)L.cur_done / (double)L.cur_size);
			size_say(L.cur_done, a, sizeof(a)), size_say(L.cur_size, b, sizeof(b));
			snprintf(l, sizeof(l), "%s of %s", a, b);
			text_box(SANS, 10, x, y + 112, w, 34, RIGHT, DARK, l);
		}
	} else if (L.note[0]) text_wrap(SEMI, 12, x, y + 8, w, 3, 0, CENTRE, BLACK, L.note);
	else if (L.state == W_LISTEN) text_box(SANS, 12, x, y + 30, w, 50, CENTRE, GRAY, "Waiting for a send\xe2\x80\xa6");
	button(HOT_CLOSE, x, LC_Y + LC_H - 106, w, 78, L.n ? "Done" : "Cancel", L.n > 0);
}
static void ls_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_CLOSE) ls_close(L.n ? "done" : "cancel");
}
Screen localsend_screen = {.name = "localsend_receive", .enter = ls_enter, .leave = ls_leave, .draw = ls_draw, .event = ls_event,
			   .tick = ls_tick, .overlay = 1, .area = ls_area, .blur = 1};

/* the question: a send, who and what; nothing is written before Accept */
#define LA_X 79.0
#define LA_W 600.0
#define LA_Y 230.0
#define LA_H 560.0
static Rect la_area(void) { return drect(LA_X - 4, LA_Y - 4, LA_W + 12, LA_H + 14); }
static void la_enter(void) {
	if (getenv("CYBERSLATE_PREVIEW") && !L.a_sid[0]) {   /* (a shot: by its name) */
		snprintf(L.a_who, sizeof(L.a_who), "Ana's iPhone"), snprintf(L.a_model, sizeof(L.a_model), "iPhone");
		snprintf(L.a_names[0], sizeof(L.a_names[0]), "The Odyssey.epub"), snprintf(L.a_names[1], sizeof(L.a_names[0]), "IMG_2619.PNG");
		snprintf(L.a_names[2], sizeof(L.a_names[0]), "IMG_2620.PNG");
		L.a_n = 5, L.a_nnames = 3, L.a_bytes = 12400000, L.a_skipped = 1;
	}
}
static void la_draw(void) {
	double x = LA_X + 36, w = LA_W - 72, y = LA_Y + 24;
	char l[400], sz[40];
	card_frame(LA_X, LA_Y, LA_W, LA_H);
	text_box(BOLD, 14, x, y, w, 56, CENTRE, BLACK, L.a_who);
	size_say(L.a_bytes, sz, sizeof(sz));
	snprintf(l, sizeof(l), "%s%swants to send %d file%s \xc2\xb7 %s", L.a_model, L.a_model[0] ? " \xc2\xb7 " : "", L.a_n, L.a_n == 1 ? "" : "s", sz);
	text_box(SANS, 10, x, y + 58, w, 36, CENTRE, DARK, l);
	y += 116;
	for (int i = 0; i < L.a_nnames; i++, y += 42) text_box(SEMI, 11, x, y, w, 40, CENTRE, BLACK, L.a_names[i]);
	if (L.a_n > L.a_nnames) snprintf(l, sizeof(l), "and %d more", L.a_n - L.a_nnames), text_box(SANS, 10, x, y, w, 36, CENTRE, DARK, l), y += 40;
	if (L.a_skipped) {
		snprintf(l, sizeof(l), "%d more not taken: not of a kind asked for here.", L.a_skipped);
		y = text_wrap(SANS, 10, x, y + 8, w, 2, 0, CENTRE, DARK, l) + 8;
	}
	if (L.a_dups) {
		double wy = LA_Y + LA_H - 246.0;
		if (y + 8 > wy) wy = y + 8;
		round_rect(x, wy, w, 118, 16, PALE);
		round_frame(x, wy, w, 118, 16, 2.0, BLACK);
		text_box(BOLD, 10.5, x + 16, wy + 12, w - 32, 30, CENTRE, BLACK,
			 L.a_dups == 1 ? "Already in your book library" : "Duplicate books already in library");
		text_wrap(SANS, 9.0, x + 20, wy + 46, w - 40, 2, 0, CENTRE, DARK,
			  "Accept will save a second copy. Decline to avoid a duplicate.");
	}
	button(HOT_DECLINE, x, LA_Y + LA_H - 110, w / 2 - 10, 80, "Decline", L.a_dups ? 1 : 0);
	button(HOT_ACCEPT, x + w / 2 + 10, LA_Y + LA_H - 110, w / 2 - 10, 80, "Accept", L.a_dups ? 0 : 1);
}
static void la_event(const Ev *e) {
	if (e->type != EV_TAP || (e->hot != HOT_ACCEPT && e->hot != HOT_DECLINE)) return;   /* (a tap beside it: nothing) */
	int yes = e->hot == HOT_ACCEPT;
	if (L.asking) helper_sendf(&L.sv, "%s %s", yes ? "allow" : "deny", L.a_sid);
	logm("localsend: %s's send %s", L.a_who, yes ? "accepted" : "declined");
	if (yes && L.asking) snprintf(L.from, sizeof(L.from), "%s", L.a_who), L.receiving = 1, L.cur[0] = 0, L.cur_size = 0;
	L.asking = 0, L.a_sid[0] = 0;
	pop();
}
Screen localsend_ask = {.name = "localsend_ask", .enter = la_enter, .draw = la_draw, .event = la_event, .tick = ls_tick, .overlay = 1,
			.area = la_area, .blur = 1};

/* ---- the LocalSend app (Settings): everything taken, each thing to where it belongs ------------------------------ */
#define NROW 40
#define SHOWN 5
typedef struct { long t; int kind; char from[60], name[160], where[700]; } Row;   /* a text: NAME its start, WHERE its file ("": in Journal) */
static Row rows[NROW];
static int nrows, app_pin;
enum { HOT_RECV = 1, HOT_PIN, HOT_JOURNAL0 = 50 };
static void hist_path(char *p, size_t n) { snprintf(p, n, "%s/localsend/received.tsv", cs_home); }
static void hist_load(void) {
	char p[700], l[1200];
	hist_path(p, sizeof(p));
	FILE *f = fopen(p, "r");
	nrows = 0;
	while (f && fgets(l, sizeof(l), f)) {
		char *q = l;
		l[strcspn(l, "\n")] = 0;
		if (nrows == NROW) memmove(rows, rows + 1, sizeof(Row) * (NROW - 1)), nrows--;
		Row *r = &rows[nrows];
		r->t = atol(field(&q)), r->kind = atoi(field(&q));
		snprintf(r->from, sizeof(r->from), "%s", field(&q)), snprintf(r->name, sizeof(r->name), "%s", field(&q));
		snprintf(r->where, sizeof(r->where), "%s", field(&q));
		if (r->t > 0) nrows++;
	}
	if (f) fclose(f);
}
static void hist_save(void) {
	char p[700];
	size_t cap = (size_t)NROW * 1100 + 1, k = 0;
	char *o = malloc(cap);
	if (!o) return;
	o[0] = 0;
	for (int i = 0; i < nrows; i++)
		k += (size_t)snprintf(o + k, cap - k, "%ld\t%d\t%s\t%s\t%s\n", rows[i].t, rows[i].kind, rows[i].from, rows[i].name, rows[i].where);
	hist_path(p, sizeof(p));
	write_file(p, o);
	free(o);
}
static void utf8_whole(char *s) {   /* S as snprintf cut it: not ending inside a character */
	size_t k = strlen(s), i = k ? k - 1 : 0;
	if (!k) return;
	while (i && ((unsigned char)s[i] & 0xC0) == 0x80) i--;
	unsigned char c = (unsigned char)s[i];
	if (k - i < (size_t)(c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1)) s[i] = 0;
}
static Row *hist_add(int kind, const char *from, const char *name, const char *where) {
	if (nrows == NROW) memmove(rows, rows + 1, sizeof(Row) * (NROW - 1)), nrows--;
	Row *r = &rows[nrows++];
	memset(r, 0, sizeof(*r));
	r->t = (long)time(NULL), r->kind = kind;
	snprintf(r->from, sizeof(r->from), "%s", from), snprintf(r->name, sizeof(r->name), "%s", name), snprintf(r->where, sizeof(r->where), "%s", where);
	utf8_whole(r->name), utf8_whole(r->from);
	for (char *c = r->from; *c; c++) if (*c == '\t' || *c == '\n') *c = ' ';
	for (char *c = r->name; *c; c++) if (*c == '\t' || *c == '\n' || *c == '\r') *c = ' ';
	return r;
}
static void folder_name(const char *s, char *o, size_t n) {   /* a folder's name from a sender's words */
	size_t k = 0;
	for (const unsigned char *c = (const unsigned char *)s; *c && k + 1 < n && k < 80; c++)
		o[k++] = *c < 32 || *c == 127 || strchr("/\\:*?\"<>|", *c) ? ' ' : (char)*c;
	while (k && (o[k - 1] == ' ' || o[k - 1] == '.')) k--;
	o[k] = 0;
	while (*o == ' ' || *o == '.') memmove(o, o + 1, strlen(o));
	if (!o[0]) snprintf(o, n, "Received");
}
static void books_dir(char *o, size_t n) {   /* CyberSlate's own books folder (/mnt/us/books, separate from Amazon's documents/) */
	reader_books_write_dir(o, n);
}
/* (cyberslate.h) each thing to where it belongs, and into the LocalSend app's list: a book to the Reader's folder, audio
 * to Audiobooks (a folder of its own a send), a text kept for Journal, anything else to `received` */
void localsend_route(const LsItem *it, int n) {
	char dst[1200], dir[900], adir[900] = "", folder[100], day[16], *pics = NULL;   /* PICS: Images' inbox item, as it grows */
	size_t pl = 0, pc = 0;
	int npics = 0;
	hist_load();
	int naudio = 0, moved = 0;
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	strftime(day, sizeof(day), "%Y-%m-%d", &tm);
	for (int i = 0; i < n; i++) naudio += it[i].kind == LS_AUDIO;
	for (int i = 0; i < n; i++) {
		const char *base = strrchr(it[i].path, '/') + 1, *where = "received";
		if (it[i].kind == LS_TEXT) {   /* kept as a file of ours; its start in the list */
			char *t = malloc(TEXT_MAX + 1), p[700];
			int fd = open(it[i].path, O_RDONLY | O_NOFOLLOW);
			ssize_t r = t && fd >= 0 ? read(fd, t, TEXT_MAX) : -1;
			if (fd >= 0) close(fd);
			if (r > 0) {
				t[r] = 0;
				snprintf(p, sizeof(p), "%s/localsend/texts", cs_home), mkdir(p, 0755);
				snprintf(p, sizeof(p), "%s/localsend/texts/%ld-%d.txt", cs_home, (long)now, i);
				if (!write_file(p, t)) hist_add(LS_TEXT, it[i].from, t, p), moved++;
			}
			free(t);
			continue;
		}
		if (it[i].kind == LS_BOOK) books_dir(dir, sizeof(dir)), where = "Books";
		else if (it[i].kind == LS_AUDIO) {   /* one book a send, a folder of its own: a lone file's under its name, several under the sender's and the day */
			struct stat st;
			if (!adir[0]) {
				if (naudio == 1) {
					snprintf(dst, sizeof(dst), "%s", base);
					char *dot = strrchr(dst, '.');
					if (dot) *dot = 0;
				} else snprintf(dst, sizeof(dst), "%s %s", it[i].from, day);
				folder_name(dst, folder, sizeof(folder));
				mkdir(abook_root(), 0755);
				snprintf(adir, sizeof(adir), "%s/%s", abook_root(), folder);
				for (int k = 2; k < 100 && !lstat(adir, &st); k++) snprintf(adir, sizeof(adir), "%s/%s (%d)", abook_root(), folder, k);   /* (never into a book that is there) */
			}
			snprintf(dir, sizeof(dir), "%s", adir), where = "Audiobooks";
		} else if (it[i].kind == LS_IMAGE && !pyapp_inbox_path("photos", "localsend", dir, sizeof(dir))) where = "Images";   /* (its inbox: it files them) */
		else snprintf(dir, sizeof(dir), "%s", received_dir());
		if (localsend_move(it[i].path, dir, dst, sizeof(dst))) {   /* (its place won't take it: not lost) */
			logm("localsend: %s couldn't be moved to %s (%s)", base, dir, strerror(errno));
			where = "received";
			if (localsend_move(it[i].path, received_dir(), dst, sizeof(dst))) continue;
		}
		hist_add(it[i].kind, it[i].from, strrchr(dst, '/') + 1, where), moved++;
		logm("localsend: %s is %s", base, dst);
		if (!strcmp(where, "Images")) {
			if (geteuid() == 0) {
				uid_t u = jail_uid("photos");
				if (chown(dir, u, u) != 0) {}
				if (chown(dst, u, u) != 0) {}
			}
			const char *b = strrchr(dst, '/') + 1;
			const char *lead = npics++ ? "," : "{\"kind\":\"localsend\",\"files\":[";
			json_put(&pics, &pl, &pc, lead, strlen(lead));
			json_quote(&pics, &pl, &pc, b, strlen(b));
		}
	}
	if (pics) json_put(&pics, &pl, &pc, "]}", 2), pyapp_inbox("photos", pics), free(pics);   /* Images takes them: now if it runs, else as it opens */
	if (moved) hist_save();
}
static void app_done(const LsItem *it, int n, const char *why, void *ctx) { (void)why, (void)ctx, localsend_route(it, n); }
/* the card for an app that takes one kind: Audiobooks' + (its hook, audiobooks_localsend), Read Along's + */
static void ab_done(const LsItem *it, int n, const char *why, void *ctx) {
	(void)why, (void)ctx;
	localsend_route(it, n);
	if (n) audiobooks_added();   /* (the library looks again) */
}
void localsend_audiobooks(void) { localsend_receive(&(LsAsk){.who = "Audiobooks", .kinds = "audio"}, ab_done, NULL); }
void localsend_books(void) { localsend_receive(&(LsAsk){.who = "Read Along", .kinds = "book"}, app_done, NULL); }
static void app_enter(void) {
	char p[600], v[8];
	cfg_path(p, sizeof(p), "localsend.conf");
	app_pin = cfg_get(p, "PIN", v, sizeof(v)) && atoi(v);
	hist_load();
}
static void app_draw(void) {
	clear_screen(WHITE);
	header("LocalSend", NULL, 0);
	double y = HEADER_H + 26, w = DW - 2 * MARGIN;
	y = text_wrap(SANS, 12, MARGIN, y, w, 5, 0, LEFT, BLACK,
		      "Send books, audio, pictures and text here from the LocalSend app on your phone or computer. Same Wi-Fi, "
		      "no cable, no cloud.") + 24;
	button(HOT_RECV, MARGIN, y, w, 84, "Receive", 1);
	y = setting_switch(y + 104, HOT_PIN, "Ask for a PIN", "The sender types four digits shown here", app_pin);
	y = setting_section(y + 8, "Received");
	if (!nrows) text_box(SANS, 11, MARGIN, y + 10, w, 50, LEFT, GRAY, "Nothing yet.");
	for (int i = nrows - 1, k = 0; i >= 0 && k < SHOWN; i--, k++, y += 74) {
		Row *r = &rows[i];
		char l[300];
		int text = r->kind == LS_TEXT, journal = text && r->where[0];
		double nw = w - (journal ? 190 : 0);
		if (text) snprintf(l, sizeof(l), "\xe2\x80\x9c%s\xe2\x80\x9d", r->name);
		else snprintf(l, sizeof(l), "%s", r->name);
		text_box(SEMI, 11, MARGIN, y + 4, nw, 36, LEFT, BLACK, l);
		snprintf(l, sizeof(l), "from %s \xc2\xb7 %s", r->from, text ? (r->where[0] ? "a text" : "a text, in Journal") : !strcmp(r->where, "received") ?
			 "in the folder \xe2\x80\x9creceived\xe2\x80\x9d" : !strcmp(r->where, "Books") ? "in Books" : !strcmp(r->where, "Images") ?
			 "in Images \xe2\x80\xba Received" : "in Audiobooks");
		text_box(SANS, 9, MARGIN, y + 38, nw, 30, LEFT, DARK, l);
		if (journal) small_button(HOT_JOURNAL0 + i, DW - MARGIN - 176, y + 8, 176, 54, "To Journal", 0);
		line(MARGIN, y + 72, DW - MARGIN, y + 72, 1, GRAY);
	}
	text_wrap(SANS, 9, MARGIN, DH - 96, w, 2, 0, CENTRE, GRAY,
		  "Books go to Books, audio to Audiobooks, pictures to Images, everything else to the Kindle's \xe2\x80\x9creceived\xe2\x80\x9d folder.");
}
static void app_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_RECV) localsend_receive(&(LsAsk){.kinds = "any"}, app_done, NULL);
	else if (e->hot == HOT_PIN) {
		char p[600];
		cfg_path(p, sizeof(p), "localsend.conf");
		app_pin = !app_pin, cfg_seti(p, "PIN", app_pin);
		redraw(RD_FAST);
	} else if (e->hot >= HOT_JOURNAL0 && e->hot < HOT_JOURNAL0 + nrows) {   /* the text, whole, as an entry of Journal's (its inbox) */
		Row *r = &rows[e->hot - HOT_JOURNAL0];
		char *t = malloc(TEXT_MAX + 1), *j = NULL;
		size_t jl = 0, jc = 0;
		int k = t && r->kind == LS_TEXT && r->where[0] ? read_file(r->where, t, TEXT_MAX + 1) : -1;
		if (k > 0) {
			json_put(&j, &jl, &jc, "{\"kind\":\"entry\",\"text\":", 23), json_quote(&j, &jl, &jc, t, (size_t)k), json_put(&j, &jl, &jc, "}", 1);
			pyapp_inbox("journal", j);
			unlink(r->where), r->where[0] = 0;   /* (ours: the text is Journal's now) */
			hist_save();
			toast("Saved in Journal");
		}
		free(j), free(t);
		redraw(RD_FAST);
	}
}
static void app_resume(void) { hist_load(); }   /* (the card closed: what it filed) */
Screen localsend_app_screen = {.name = "localsend", .enter = app_enter, .draw = app_draw, .event = app_event, .resume = app_resume};

/* the tile: an arrow down into a tray */
void icon_localsend(double cx, double cy, double s, int g) {
	int bg = g == WHITE ? BLACK : WHITE;
	double w = s * 0.64, h = s * 0.30, x = cx - w / 2, y = cy + s * 0.10;
	round_rect(x, y, w, h, s * 0.08, g);
	round_rect(x + s * 0.07, y - s * 0.04, w - s * 0.14, h - s * 0.04, s * 0.03, bg);
	line(cx, cy - s * 0.36, cx, cy + s * 0.14, s * 0.08, g);
	line(cx - s * 0.17, cy - s * 0.03, cx, cy + s * 0.15, s * 0.08, g);
	line(cx + s * 0.17, cy - s * 0.03, cx, cy + s * 0.15, s * 0.08, g);
}
