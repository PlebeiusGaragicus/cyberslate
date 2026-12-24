/*
 * tickets.c — the tickets kept on the slate (tickets.h): feedback notes and crash reports with optional screenshots.
 *
 * Stored in CYBERSLATE_HOME/vibecode/T-YYYYMMDD-HHMMSS.txt (plus optional .png), numbered sequentially
 * via vibecode/.last, with header fields: number, created, from, screenshot, markup, status (open|done|ignored), seen.
 * Marked-up screenshots (markup.c) highlight regions for the developer: ID.png holds the screenshot composited with
 * red marks, ID.orig.png keeps the original unedited capture, ID.marks stores the stroke points (so re-opening Markup
 * lets Undo remove previous strokes), and the ticket header records a "markup:" line.
 */
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cyberslate.h"
#include "json.h"
#include "tickets.h"

int stbi_write_png(char const *filename, int w, int h, int comp, const void *data, int stride_in_bytes);

static void dir(char *p, size_t n) { snprintf(p, n, "%s/vibecode", cs_home); }
void ticket_path(const char *id, const char *ext, char *p, size_t n) {
	char d[600];
	dir(d, sizeof(d));
	snprintf(p, n, "%s/%s.%s", d, id, ext);
}
void ticket_new_id(char *o, size_t n) {
	char d[600];
	dir(d, sizeof(d));
	mkdir(d, 0755);
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(o, n, "T-%Y%m%d-%H%M%S", &tm);
}
/* Scan vibecode/T-*.txt headers: returns the highest ticket number on disk,
 * and if check_num > 0 sets *num_open = 1 when that ticket exists and is neither done nor ignored. */
static int scan_tickets_meta(int check_num, int *num_open) {
	char d[600];
	dir(d, sizeof(d));
	int max_n = 0;
	if (num_open) *num_open = 0;
	DIR *dp = opendir(d);
	struct dirent *e;
	while (dp && (e = readdir(dp))) {
		size_t l = strlen(e->d_name);
		if (strncmp(e->d_name, "T-", 2) || l < 6 || strcmp(e->d_name + l - 4, ".txt") || l - 4 >= sizeof(((Ticket *)0)->id)) continue;
		char p[700], b[1024] = "";
		snprintf(p, sizeof(p), "%s/%s", d, e->d_name);
		if (read_file(p, b, sizeof(b)) <= 0) continue;
		char *body = strstr(b, "\n\n");
		int num = 0;
		char st[16] = "";
		for (char *sv, *ln = strtok_r(body ? (*body = 0, b) : b, "\n", &sv); ln; ln = strtok_r(NULL, "\n", &sv)) {
			if (!strncmp(ln, "number: ", 8)) num = atoi(ln + 8);
			else if (!strncmp(ln, "status: ", 8)) snprintf(st, sizeof(st), "%s", ln + 8);
		}
		if (num > max_n) max_n = num;
		if (check_num > 0 && num == check_num && strcmp(st, "done") && strcmp(st, "ignored") && num_open) *num_open = 1;
	}
	if (dp) closedir(dp);
	return max_n;
}
/* the numbers: the highest ever given (vibecode/.last, or a ticket's if higher) */
static int last_num(void) {
	char d[600], p[700], b[16] = "";
	dir(d, sizeof(d)), snprintf(p, sizeof(p), "%s/.last", d);
	read_file(p, b, sizeof(b));
	int n = atoi(b), m = scan_tickets_meta(0, NULL);
	return m > n ? m : n;
}
static void set_last(int n) {
	char d[600], p[700], b[16];
	dir(d, sizeof(d)), snprintf(p, sizeof(p), "%s/.last", d), snprintf(b, sizeof(b), "%d\n", n);
	write_file(p, b);
}
static int cmp_desc(const void *a, const void *b) { return strcmp(((const Ticket *)b)->id, ((const Ticket *)a)->id); }
int tickets_load(Ticket *tk, int max) {
	char d[600];
	dir(d, sizeof(d));
	int ntk = 0;
	DIR *dp = opendir(d);
	struct dirent *e;
	while (dp && (e = readdir(dp)) && ntk < max) {
		size_t l = strlen(e->d_name);
		if (strncmp(e->d_name, "T-", 2) || l < 6 || strcmp(e->d_name + l - 4, ".txt") || l - 4 >= sizeof(tk[0].id)) continue;
		Ticket *t = &tk[ntk];
		memset(t, 0, sizeof(*t));
		snprintf(t->id, sizeof(t->id), "%.*s", (int)(l - 4), e->d_name);
		char p[700], b[4096] = "";
		ticket_path(t->id, "txt", p, sizeof(p));
		if (read_file(p, b, sizeof(b)) <= 0) continue;
		char *body = strstr(b, "\n\n");
		for (char *sv, *ln = strtok_r(body ? (*body = 0, b) : b, "\n", &sv); ln; ln = strtok_r(NULL, "\n", &sv)) {
			if (!strncmp(ln, "status: ", 8)) snprintf(t->status, sizeof(t->status), "%s", ln + 8);
			else if (!strncmp(ln, "number: ", 8)) t->num = atoi(ln + 8);
			else if (!strncmp(ln, "screenshot: ", 12)) t->shot = 1;
			else if (!strncmp(ln, "seen: ", 6)) t->seen = 1;
		}
		if (body) snprintf(t->first, sizeof(t->first), "%.*s", (int)strcspn(body + 2, "\n"), body + 2);
		ntk++;
	}
	if (dp) closedir(dp);
	qsort(tk, (size_t)ntk, sizeof(Ticket), cmp_desc);
	return ntk;
}

/* ---- writing one, and its header ---- */
#define MK_LINE "markup: red marks on the screenshot (what the note points at)"
int ticket_file(const char *shot, const char *from, const char *text) {
	char id[32], p[700], when[40], b[4400], mk[700];
	int num = last_num() + 1;
	if (shot[0]) snprintf(id, sizeof(id), "%s", shot);
	else ticket_new_id(id, sizeof(id));
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(when, sizeof(when), "%Y-%m-%d %H:%M %Z", &tm);
	if (!from[0]) from = "vibecode";
	ticket_path(id, "marks", mk, sizeof(mk));
	snprintf(b, sizeof(b), "number: %d\ncreated: %s\nfrom: %s\n%s%s%s%sstatus: open\n\n%s\n", num, when, from,
		 shot[0] ? "screenshot: " : "", shot, shot[0] ? ".png\n" : "", shot[0] && exists(mk) ? MK_LINE "\n" : "", text);
	ticket_path(id, "txt", p, sizeof(p));
	if (write_file(p, b) != 0) logm("vibe code: can't write %s", p);
	else set_last(num), logm("vibe code: #%d %s filed (%s%s)", num, id, from, shot[0] ? ", a screenshot" : "");
	return num;
}
int ticket_set_status(const char *id, const char *st) {   /* the file's status line */
	char p[700], buf[4400], out[4500];
	ticket_path(id, "txt", p, sizeof(p));
	int n = read_file(p, buf, sizeof(buf));
	if (n <= 0) return -1;
	char *l = strstr(buf, "\nstatus: ");
	if (!l) { logm("vibe code: %s has no status line", id); return -1; }
	char *end = strchr(l + 1, '\n');
	snprintf(out, sizeof(out), "%.*s\nstatus: %s%s", (int)(l - buf), buf, st, end ? end : "\n");
	if (write_file(p, out) != 0) { logm("vibe code: can't write %s", p); return -1; }
	return 0;
}
/* Keep ID's header in sync with ID.marks: insert a "markup:" line after "screenshot:" if marks exist, else remove it */
void ticket_marked(const char *id) {
	char p[700], mk[700], buf[4400], out[4600];
	ticket_path(id, "txt", p, sizeof(p)), ticket_path(id, "marks", mk, sizeof(mk));
	int n = read_file(p, buf, sizeof(buf));
	if (n <= 0) return;   /* (not filed yet: ticket_file writes it) */
	char *body = strstr(buf, "\n\n"), *l = strstr(buf, "\nmarkup: ");
	if (!body) return;
	if (l && l < body) {   /* (out first) */
		char *end = strchr(l + 1, '\n');
		memmove(l, end, strlen(end) + 1);
		body = strstr(buf, "\n\n");
	}
	char *sh = strstr(buf, "\nscreenshot: ");
	if (exists(mk) && sh && sh < body) {
		char *end = strchr(sh + 1, '\n');
		snprintf(out, sizeof(out), "%.*s\n" MK_LINE "%s", (int)(end - buf), buf, end);
	} else snprintf(out, sizeof(out), "%s", buf);
	if (strcmp(out, buf) || l) write_file(p, out);
}
void ticket_drop_shot(const char *id) {
	static const char *const X[] = {"png", "orig.png", "marks"};
	char p[700];
	for (int i = 0; i < 3; i++) ticket_path(id, X[i], p, sizeof(p)), unlink(p);
}
void ticket_delete(const char *id) {
	char p[700];
	ticket_path(id, "txt", p, sizeof(p)), unlink(p);
	ticket_drop_shot(id);
	logm("vibe code: %s deleted", id);
}

/* ---- filed by the system and by apps ---- */
/* an app crashed (pyapp.c's crash_ticket): a ticket written at once, no screen of its own: "APP crashed:
 * ERROR", where, what it was handling and the traceback; the screen as it was when SHOT. vibecode/.crashes keeps
 * "NUM<tab>APP|ERROR|WHERE" a line, so a crash whose ticket is still open isn't filed again */
int tickets_crash(const char *app, const char *err, const char *where, const char *ev, const char *tb, int shot) {
	char d[600], id[32], p[700], cp[700], when[40], sig[900], line[1000];
	dir(d, sizeof(d));
	mkdir(d, 0755);
	snprintf(sig, sizeof(sig), "%s|%s|%s", app, err, where);
	for (char *s = sig; *s; s++)
		if (*s == '\n' || *s == '\t' || *s == '\r') *s = ' ';
	snprintf(cp, sizeof(cp), "%s/.crashes", d);
	FILE *f = fopen(cp, "r");
	while (f && fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\n")] = 0;
		char *tab = strchr(line, '\t');
		if (!tab || strcmp(tab + 1, sig)) continue;
		int n = atoi(line), is_open = 0;
		scan_tickets_meta(n, &is_open);
		if (is_open) {
			fclose(f);
			logm("vibe code: %s crashed as in #%d, still open: not filed again", app, n);
			return 0;
		}
	}
	if (f) fclose(f);
	int num = last_num() + 1;
	ticket_new_id(id, sizeof(id));
	int has_shot = 0;
	if (shot && !stack_has_secure()) {
		ticket_path(id, "png", p, sizeof(p));
		has_shot = stbi_write_png(p, W, H, 1, fb, stride) != 0;
	}
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(when, sizeof(when), "%Y-%m-%d %H:%M %Z", &tm);
	size_t bn = 6000 + strlen(tb);
	char *b = malloc(bn);
	if (!b) return -1;
	snprintf(b, bn, "number: %d\ncreated: %s\nfrom: %s\n%s%s%sstatus: open\n\n%s crashed: %s\n\n"
		 "(Filed by itself when the app crashed.)\nWhere: %s\n%s%s%s%s%s",
		 num, when, app, has_shot ? "screenshot: " : "", has_shot ? id : "", has_shot ? ".png\n" : "", app, err[0] ? err : "it stopped",
		 where[0] ? where : "(no traceback: it stopped without one)", ev[0] ? "While handling: " : "", ev, ev[0] ? "\n" : "",
		 tb[0] ? "\n" : "", tb);
	ticket_path(id, "txt", p, sizeof(p));
	int bad = write_file(p, b);
	free(b);
	if (bad) { logm("vibe code: can't write %s", p); return -1; }
	set_last(num);
	f = fopen(cp, "a");
	if (f) fprintf(f, "%d\t%s\n", num, sig), fclose(f);
	logm("vibe code: #%d %s filed (%s crashed%s)", num, id, app, has_shot ? ", a screenshot" : "");
	tickets_changed();
	return num;
}

/* a new plain-text ticket (used by granted Python apps such as Assistant). Allocates a fresh
 * sequential number and unique T-ID using O_CREAT|O_EXCL so existing tickets can never be overwritten or edited. */
int tickets_create_text(const char *from, const char *text, char *id_out, size_t id_n) {
	if (id_out && id_n) id_out[0] = 0;
	if (!text) return -1;
	while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') text++;
	size_t len = strlen(text);
	while (len && (text[len - 1] == ' ' || text[len - 1] == '\t' || text[len - 1] == '\r' || text[len - 1] == '\n')) len--;
	if (!len) return -1;
	if (len > 4000) {
		len = 4000;
		while (len && ((unsigned char)text[len] & 0xC0) == 0x80) len--;
	}
	char who[32] = "";
	if (from && from[0]) {
		size_t k = 0;
		for (const char *s = from; *s && k + 1 < sizeof(who); s++)
			if (isalnum((unsigned char)*s) || *s == '-' || *s == '_') who[k++] = *s;
		who[k] = 0;
	}
	if (!who[0]) snprintf(who, sizeof(who), "assistant");
	char d[600], base[24], id[32], p[700], when[40];
	dir(d, sizeof(d));
	mkdir(d, 0755);
	ticket_new_id(base, sizeof(base));
	int fd = -1;
	for (int seq = 0; seq < 100 && fd < 0; seq++) {
		if (seq == 0) snprintf(id, sizeof(id), "%s", base);
		else snprintf(id, sizeof(id), "%s-%d", base, seq + 1);
		ticket_path(id, "txt", p, sizeof(p));
		fd = open(p, O_WRONLY | O_CREAT | O_EXCL, 0644);
	}
	if (fd < 0) { logm("vibe code: can't allocate ticket file in %s", d); return -1; }
	int num = last_num() + 1;
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(when, sizeof(when), "%Y-%m-%d %H:%M %Z", &tm);
	size_t cap = len + 256;
	char *b = malloc(cap);
	if (!b) { close(fd), unlink(p); return -1; }
	int n = snprintf(b, cap, "number: %d\ncreated: %s\nfrom: %s\nstatus: open\n\n%.*s\n", num, when, who, (int)len, text);
	int bad = n <= 0 || (size_t)n >= cap;
	if (!bad) {
		size_t off = 0;
		while (off < (size_t)n) {
			ssize_t w = write(fd, b + off, (size_t)n - off);
			if (w <= 0) { bad = 1; break; }
			off += (size_t)w;
		}
	}
	free(b);
	if (close(fd) != 0 || bad) { unlink(p), logm("vibe code: can't write %s", p); return -1; }
	set_last(num);
	if (id_out && id_n) snprintf(id_out, id_n, "%s", id);
	logm("vibe code: #%d %s filed (%s)", num, id, who);
	tickets_changed();
	return num;
}

typedef struct {
	char id[32], created[48], from[48], status[16];
	int num, shot, seen;
	char *body;
} TicketFull;

static int cmp_full_desc(const void *a, const void *b) {
	const TicketFull *x = a, *y = b;
	if (x->num != y->num) return y->num - x->num;
	return strcmp(y->id, x->id);
}

void tickets_json(char **o, size_t *ol, size_t *oc, const char *status_filter, int limit) {
	char d[600];
	dir(d, sizeof(d));
	int want_all = !status_filter || !status_filter[0] || !strcmp(status_filter, "all");
	TicketFull *list = NULL;
	int n = 0, cap = 0;
	DIR *dp = opendir(d);
	struct dirent *e;
	while (dp && (e = readdir(dp)) && n < 2000) {
		size_t l = strlen(e->d_name);
		if (strncmp(e->d_name, "T-", 2) || l < 6 || strcmp(e->d_name + l - 4, ".txt") || l - 4 >= sizeof(list[0].id)) continue;
		char id[32], p[700], b[8192];
		snprintf(id, sizeof(id), "%.*s", (int)(l - 4), e->d_name);
		ticket_path(id, "txt", p, sizeof(p));
		if (read_file(p, b, sizeof(b)) <= 0) continue;
		TicketFull tf;
		memset(&tf, 0, sizeof(tf));
		snprintf(tf.id, sizeof(tf.id), "%s", id);
		snprintf(tf.status, sizeof(tf.status), "open");
		char *body = strstr(b, "\n\n");
		for (char *sv, *ln = strtok_r(body ? (*body = 0, b) : b, "\n", &sv); ln; ln = strtok_r(NULL, "\n", &sv)) {
			if (!strncmp(ln, "number: ", 8)) tf.num = atoi(ln + 8);
			else if (!strncmp(ln, "created: ", 9)) snprintf(tf.created, sizeof(tf.created), "%s", ln + 9);
			else if (!strncmp(ln, "from: ", 6)) snprintf(tf.from, sizeof(tf.from), "%s", ln + 6);
			else if (!strncmp(ln, "status: ", 8)) {
				if (!strcmp(ln + 8, "done") || !strcmp(ln + 8, "ignored")) snprintf(tf.status, sizeof(tf.status), "%s", ln + 8);
				else snprintf(tf.status, sizeof(tf.status), "open");
			} else if (!strncmp(ln, "screenshot: ", 12)) tf.shot = 1;
			else if (!strncmp(ln, "seen: ", 6)) tf.seen = 1;
		}
		if (!want_all && strcmp(tf.status, status_filter) != 0) continue;
		const char *bt = body ? body + 2 : "";
		size_t bl = strlen(bt);
		while (bl && (bt[bl - 1] == '\n' || bt[bl - 1] == '\r')) bl--;
		tf.body = malloc(bl + 1);
		if (!tf.body) continue;
		memcpy(tf.body, bt, bl), tf.body[bl] = 0;
		if (n == cap) {
			int nc = cap ? cap * 2 : 64;
			TicketFull *nl = realloc(list, (size_t)nc * sizeof(*nl));
			if (!nl) { free(tf.body); break; }
			list = nl, cap = nc;
		}
		list[n++] = tf;
	}
	if (dp) closedir(dp);
	if (n > 1) qsort(list, (size_t)n, sizeof(*list), cmp_full_desc);
	int emit = (limit > 0 && limit < n) ? limit : n;
	json_put(o, ol, oc, "[", 1);
	for (int i = 0; i < emit; i++) {
		const TicketFull *t = &list[i];
		char hd[160];
		int hl = snprintf(hd, sizeof(hd), "%s{\"number\":%d,\"screenshot\":%d,\"seen\":%d,\"id\":",
				  i ? "," : "", t->num, t->shot, t->seen);
		json_put(o, ol, oc, hd, (size_t)hl);
		json_quote(o, ol, oc, t->id, strlen(t->id));
		json_put(o, ol, oc, ",\"status\":", 10);
		json_quote(o, ol, oc, t->status, strlen(t->status));
		json_put(o, ol, oc, ",\"created\":", 11);
		json_quote(o, ol, oc, t->created, strlen(t->created));
		json_put(o, ol, oc, ",\"from\":", 8);
		json_quote(o, ol, oc, t->from, strlen(t->from));
		json_put(o, ol, oc, ",\"body\":", 8);
		json_quote(o, ol, oc, t->body, strlen(t->body));
		json_put(o, ol, oc, "}", 1);
	}
	json_put(o, ol, oc, "]", 1);
	for (int i = 0; i < n; i++) free(list[i].body);
	free(list);
}
