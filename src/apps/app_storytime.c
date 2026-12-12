/*
 * app_storytime.c — Storytime: queues story and illustration-booklet jobs on ABVStudio and collects the finished works
 * on a local shelf. Reading and listening delegate to the Reader (opening directly into Read or Listen). Story EPUBs
 * live in storytime/books/, separate from the Reader's Books so only Storytime opens them.
 *
 * Shelf (storytime_screen): in-progress items first (source book, length/style, server stage and progress), then
 * finished items newest first as 3 × 2 cards showing the source book in italics, cover (ABVStudio artwork or printed
 * jacket) with a "New" badge until opened, and whole-word wrapped title. Story detail (storytime_story_screen): cover,
 * source book, metadata, teaser, Listen and Read (or Cancel/Remove while pending). New (storytime_new_screen): pick a
 * book (storytime_pick_screen lists Reader-compatible books on the Kindle, newest opened first, prepared by Reader
 * ingest), choose "A new story" (30 · 60 · 90 min, model from cache/models.txt, Surprise me) or "Illustrations".
 *
 * Files (KAPPS_HOME/storytime/; storytime-sync.sh handles network sync in a child):
 *   requests/ID.req      queued request (id= book= dir= minutes= model= book_title= author= created=); renamed to
 *                        ID.sent once submitted. ID.cancel requests cancellation on next sync.
 *   server.tsv           server story rows (id status stage progress book book_title author minutes model title teaser
 *                        words created finished error cover updated mode kind pics picmodel; "-" = empty)
 *   stories/ID.tsv       fetched story metadata row followed by its EPUB path
 *   books/ID.epub        story EPUBs with embedded illustrations
 *   covers/ID.jpg        e-ink-toned story covers from ABVStudio
 *   book, model          last chosen book (path, title, author, cover) and model
 *   opened/ID            marker clearing the "New" badge once opened
 * Syncs on enter, after submit or cancel, every minute while items are pending on the shelf, and every 10 minutes idle.
 *
 * Illustrated tab: extracts visual passages from a book on ABVStudio and renders them in a style chosen from samples
 * (storytime_style_screen). Finished booklets open full-screen in storytime_view_screen with a footer bar (‹ N / M
 * Caption ›) showing caption and source passage. Files: requests/ID.req with kind=booklet style=; server-booklets.tsv
 * (id status stage progress book book_title author pictures style title created finished error cover updated
 * picture_model); booklets/ID/ (booklet.tsv, pictures.tsv: n chapter para_from para_to chapter_title who place caption
 * passage; N.jpg, cover.jpg); styles.tsv (name label full line) and styles/NAME.jpg; tab (last selected tab).
 */
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cfg.h"
#include "icons.h"
#include "llm_core.h"
#include "rossini.h"
#include "settings.h"

/* ---- the files -------------------------------------------------------------------------------------------------- */
enum { F_ID, F_STATUS, F_STAGE, F_PROGRESS, F_BOOK, F_BTITLE, F_AUTHOR, F_MINUTES, F_MODEL, F_TITLE, F_TEASER, F_WORDS,
       F_CREATED, F_FINISHED, F_ERROR, F_COVER, F_UPDATED, F_MODE, F_KIND, F_PICS, F_PICMODEL, NF };
typedef struct {
	char id[40], status[16], stage[120], btitle[160], author[120], model[80], title[200], teaser[400], path[400], cover[440];
	char mode[16], kind[80], picmodel[80];   /* the story page's details: staged/oneshot, its kind, what drew its pictures */
	char style[40];                          /* a booklet's (its path: its folder, booklets/ID; pics: how many) */
	int progress, minutes, words, opened, pics;
	long created, finished;
} Story;
#define MAXS 200
static Story shelf[MAXS], pend[40];
static int nshelf, npend;

static void sdir(char *p, size_t n, const char *sub) { snprintf(p, n, "%s/storytime%s%s", kapps_home, sub ? "/" : "", sub ? sub : ""); }
static void field(char *o, size_t n, const char *s) { snprintf(o, n, "%s", strcmp(s, "-") ? s : ""); }
static int split(char *l, char **f, int max) {   /* tab-separated, in place */
	int k = 0;
	f[k++] = l;
	for (char *p = l; *p && k < max; p++)
		if (*p == '\t') *p = 0, f[k++] = p + 1;
	return k;
}
static void from_row(Story *s, char *line) {
	char *f[NF + 1];
	int k = split(line, f, NF);
	for (int i = k; i < NF; i++) f[i] = "-";
	field(s->id, sizeof(s->id), f[F_ID]), field(s->status, sizeof(s->status), f[F_STATUS]);
	field(s->stage, sizeof(s->stage), f[F_STAGE]), field(s->btitle, sizeof(s->btitle), f[F_BTITLE]);
	field(s->author, sizeof(s->author), f[F_AUTHOR]), field(s->model, sizeof(s->model), f[F_MODEL]);
	field(s->title, sizeof(s->title), f[F_TITLE]), field(s->teaser, sizeof(s->teaser), f[F_TEASER]);
	s->progress = atoi(f[F_PROGRESS]), s->minutes = atoi(f[F_MINUTES]), s->words = atoi(f[F_WORDS]);
	s->created = atol(f[F_CREATED]), s->finished = atol(f[F_FINISHED]);
	field(s->mode, sizeof(s->mode), f[F_MODE]), field(s->kind, sizeof(s->kind), f[F_KIND]);
	field(s->picmodel, sizeof(s->picmodel), f[F_PICMODEL]), s->pics = atoi(f[F_PICS]);
	if (!strcmp(s->status, "failed")) field(s->stage, sizeof(s->stage), f[F_ERROR]);
}
/* Illustrated: the shelf's tab (0 stories, 1 booklets); a booklet's row (server-booklets.tsv, booklets/ID/booklet.tsv) */
static int tab;
enum { B_ID, B_STATUS, B_STAGE, B_PROGRESS, B_BOOK, B_BTITLE, B_AUTHOR, B_PICS, B_STYLE, B_TITLE, B_CREATED, B_FINISHED,
       B_ERROR, B_COVER, B_UPDATED, B_PICMODEL, NB };
static void from_brow(Story *s, char *line) {
	char *f[NB + 1];
	int k = split(line, f, NB);
	for (int i = k; i < NB; i++) f[i] = "-";
	field(s->id, sizeof(s->id), f[B_ID]), field(s->status, sizeof(s->status), f[B_STATUS]);
	field(s->stage, sizeof(s->stage), f[B_STAGE]), field(s->btitle, sizeof(s->btitle), f[B_BTITLE]);
	field(s->author, sizeof(s->author), f[B_AUTHOR]), field(s->style, sizeof(s->style), f[B_STYLE]);
	field(s->title, sizeof(s->title), f[B_TITLE]), field(s->picmodel, sizeof(s->picmodel), f[B_PICMODEL]);
	s->progress = atoi(f[B_PROGRESS]), s->pics = atoi(f[B_PICS]);
	s->created = atol(f[B_CREATED]), s->finished = atol(f[B_FINISHED]);
	if (!strcmp(s->status, "failed")) field(s->stage, sizeof(s->stage), f[B_ERROR]);
}
static int by_newest(const void *a, const void *b) {
	const Story *x = a, *y = b;
	long u = x->finished ? x->finished : x->created, v = y->finished ? y->finished : y->created;
	return u < v ? 1 : u > v ? -1 : 0;
}
static int on_shelf(const char *id) {
	for (int i = 0; i < nshelf; i++)
		if (!strcmp(shelf[i].id, id)) return 1;
	return 0;
}
static int in_pend(const char *id) {
	for (int i = 0; i < npend; i++)
		if (!strcmp(pend[i].id, id)) return 1;
	return 0;
}
static int has_file(const char *sub, const char *id, const char *ext) {
	char p[700];
	snprintf(p, sizeof(p), "%s/storytime/%s/%s%s", kapps_home, sub, id, ext);
	return exists(p);
}
static void req_val(const char *buf, const char *key, char *o, size_t n) {
	o[0] = 0;
	size_t k = strlen(key);
	for (const char *l = buf; l && *l; l = strchr(l, '\n'), l = l ? l + 1 : NULL)
		if (!strncmp(l, key, k) && l[k] == '=') { snprintf(o, n, "%.*s", (int)strcspn(l + k + 1, "\n"), l + k + 1); return; }
}
static void load_booklets(void);
static int req_is_booklet(const char *buf) { char k[16]; req_val(buf, "kind", k, sizeof(k)); return !strcmp(k, "booklet"); }
static void load(void) {
	char p[600], b[4096];
	nshelf = npend = 0;
	if (tab) { load_booklets(); return; }
	sdir(p, sizeof(p), "stories");
	DIR *d = opendir(p);
	for (struct dirent *e; d && (e = readdir(d)) && nshelf < MAXS;) {
		size_t n = strlen(e->d_name);
		if (n < 5 || strcmp(e->d_name + n - 4, ".tsv")) continue;
		char f[800];
		snprintf(f, sizeof(f), "%s/%s", p, e->d_name);
		if (read_file(f, b, sizeof(b)) <= 0) continue;
		char *nl = strchr(b, '\n');
		if (!nl) continue;
		*nl = 0;
		Story *s = &shelf[nshelf];
		memset(s, 0, sizeof(*s));
		from_row(s, b);
		snprintf(s->path, sizeof(s->path), "%.*s", (int)strcspn(nl + 1, "\n"), nl + 1);
		if (!s->id[0] || !exists(s->path)) continue;   /* (its EPUB deleted: off the shelf) */
		s->opened = has_file("opened", s->id, "");
		snprintf(s->cover, sizeof(s->cover), "%s/storytime/covers/%s.jpg", kapps_home, s->id);
		if (!exists(s->cover)) s->cover[0] = 0;
		nshelf++;
	}
	if (d) closedir(d);
	qsort(shelf, (size_t)nshelf, sizeof(Story), by_newest);
	/* being written: the server's (not on the shelf yet, not cancelled here), then requests it doesn't know yet */
	static char srv[64 * 1024];
	sdir(p, sizeof(p), "server.tsv");
	if (read_file(p, srv, sizeof(srv)) > 0)
		for (char *sv, *l = strtok_r(srv, "\n", &sv); l && npend < 40; l = strtok_r(NULL, "\n", &sv)) {
			Story s = {0};
			from_row(&s, l);
			if (!s.id[0] || on_shelf(s.id) || has_file("requests", s.id, ".cancel") || !strcmp(s.status, "cancelled"))
				continue;
			if (!strcmp(s.status, "done")) snprintf(s.stage, sizeof(s.stage), "Done: fetching it…");
			pend[npend++] = s;
		}
	sdir(p, sizeof(p), "requests");
	d = opendir(p);
	for (struct dirent *e; d && (e = readdir(d)) && npend < 40;) {
		char *dot = strrchr(e->d_name, '.');
		if (!dot || (strcmp(dot, ".req") && strcmp(dot, ".sent"))) continue;
		char id[40];
		snprintf(id, sizeof(id), "%.*s", (int)(dot - e->d_name), e->d_name);
		if (on_shelf(id) || in_pend(id) || has_file("requests", id, ".cancel")) continue;
		char f[800], v[32], err[200];
		snprintf(f, sizeof(f), "%s/%s", p, e->d_name);
		if (read_file(f, b, sizeof(b)) <= 0 || req_is_booklet(b)) continue;
		Story *s = &pend[npend++];
		memset(s, 0, sizeof(*s));
		snprintf(s->id, sizeof(s->id), "%s", id);
		req_val(b, "book_title", s->btitle, sizeof(s->btitle));
		req_val(b, "author", s->author, sizeof(s->author));
		req_val(b, "model", s->model, sizeof(s->model));
		req_val(b, "minutes", v, sizeof(v)), s->minutes = atoi(v);
		req_val(b, "created", v, sizeof(v)), s->created = atol(v);
		req_val(b, "error", err, sizeof(err));
		snprintf(s->status, sizeof(s->status), "%s", strcmp(dot, ".sent") ? "waiting" : "sent");
		snprintf(s->stage, sizeof(s->stage), "%s", err[0] ? err : strcmp(dot, ".sent") ? "Waiting to be sent" : "Sent");
	}
	if (d) closedir(d);
	qsort(pend, (size_t)npend, sizeof(Story), by_newest);
}
/* Illustrated's shelf: booklets/ID/ (fetched whole by the sync), then the server's being drawn, then requests */
static void load_booklets(void) {
	char p[600], b[4096];
	sdir(p, sizeof(p), "booklets");
	DIR *d = opendir(p);
	for (struct dirent *e; d && (e = readdir(d)) && nshelf < MAXS;) {
		if (e->d_name[0] == '.') continue;
		char f[800];
		snprintf(f, sizeof(f), "%s/%s/booklet.tsv", p, e->d_name);
		if (read_file(f, b, sizeof(b)) <= 0) continue;
		b[strcspn(b, "\n")] = 0;
		Story *s = &shelf[nshelf];
		memset(s, 0, sizeof(*s));
		from_brow(s, b);
		if (!s->id[0]) continue;
		snprintf(s->path, sizeof(s->path), "%s/%s", p, e->d_name);
		s->opened = has_file("opened", s->id, "");
		snprintf(s->cover, sizeof(s->cover), "%s/cover.jpg", s->path);   /* (none: the first picture) */
		if (!exists(s->cover)) snprintf(s->cover, sizeof(s->cover), "%s/1.jpg", s->path);
		if (!exists(s->cover)) s->cover[0] = 0;
		nshelf++;
	}
	if (d) closedir(d);
	qsort(shelf, (size_t)nshelf, sizeof(Story), by_newest);
	static char srv[64 * 1024];
	sdir(p, sizeof(p), "server-booklets.tsv");
	if (read_file(p, srv, sizeof(srv)) > 0)
		for (char *sv, *l = strtok_r(srv, "\n", &sv); l && npend < 40; l = strtok_r(NULL, "\n", &sv)) {
			Story s = {0};
			from_brow(&s, l);
			if (!s.id[0] || on_shelf(s.id) || has_file("requests", s.id, ".cancel") || has_file("deleted", s.id, "") ||
			    !strcmp(s.status, "cancelled"))
				continue;
			if (!strcmp(s.status, "done")) snprintf(s.stage, sizeof(s.stage), "Done: fetching it…");
			pend[npend++] = s;
		}
	sdir(p, sizeof(p), "requests");
	d = opendir(p);
	for (struct dirent *e; d && (e = readdir(d)) && npend < 40;) {
		char *dot = strrchr(e->d_name, '.');
		if (!dot || (strcmp(dot, ".req") && strcmp(dot, ".sent"))) continue;
		char id[40];
		snprintf(id, sizeof(id), "%.*s", (int)(dot - e->d_name), e->d_name);
		if (on_shelf(id) || in_pend(id) || has_file("requests", id, ".cancel")) continue;
		char f[800], v[32], err[200];
		snprintf(f, sizeof(f), "%s/%s", p, e->d_name);
		if (read_file(f, b, sizeof(b)) <= 0 || !req_is_booklet(b)) continue;
		Story *s = &pend[npend++];
		memset(s, 0, sizeof(*s));
		snprintf(s->id, sizeof(s->id), "%s", id);
		req_val(b, "book_title", s->btitle, sizeof(s->btitle));
		req_val(b, "author", s->author, sizeof(s->author));
		req_val(b, "model", s->model, sizeof(s->model));
		req_val(b, "style", s->style, sizeof(s->style));
		req_val(b, "created", v, sizeof(v)), s->created = atol(v);
		req_val(b, "error", err, sizeof(err));
		snprintf(s->status, sizeof(s->status), "%s", strcmp(dot, ".sent") ? "waiting" : "sent");
		snprintf(s->stage, sizeof(s->stage), "%s", err[0] ? err : strcmp(dot, ".sent") ? "Waiting to be sent" : "Sent");
	}
	if (d) closedir(d);
	qsort(pend, (size_t)npend, sizeof(Story), by_newest);
}

/* Illustration styles: loaded from storytime/styles.tsv (server list: name label full line), falling back to built-in
 * presets (crayon first); "" means suited to the book (agent's choice). */
typedef struct { char name[32], label[48], full[16], line[120]; } Sty;
static Sty styles[24];
static int nstyles;
static void load_styles(void) {
	static const char *const OURS[][2] = {{"crayon", "Crayon"}, {"charcoal", "Charcoal"}, {"woodcut", "Woodcut"},
		{"engraving", "Engraving"}, {"pencil", "Pencil"}, {"inkwash", "Ink wash"}, {"picturebook", "Picture book"},
		{"courtroom", "Courtroom sketch"}, {"photo", "Photograph"}, {"photo60", "1960s photograph"}, {"colour", "Colour film"}};
	char p[600], b[8192];
	nstyles = 0;
	sdir(p, sizeof(p), "styles.tsv");
	if (read_file(p, b, sizeof(b)) > 0)
		for (char *sv, *l = strtok_r(b, "\n", &sv); l && nstyles < 24; l = strtok_r(NULL, "\n", &sv)) {
			char *f[4] = {"", "", "", ""};
			int k = split(l, f, 4);
			if (k < 1 || !f[0][0]) continue;
			Sty *t = &styles[nstyles++];
			field(t->name, sizeof(t->name), f[0]), field(t->label, sizeof(t->label), k > 1 ? f[1] : f[0]);
			field(t->full, sizeof(t->full), k > 2 ? f[2] : "-"), field(t->line, sizeof(t->line), k > 3 ? f[3] : "-");
			if (!t->label[0]) snprintf(t->label, sizeof(t->label), "%s", t->name);
		}
	if (nstyles) return;
	for (int i = 0; i < (int)(sizeof(OURS) / sizeof(OURS[0])); i++)
		snprintf(styles[i].name, 32, "%s", OURS[i][0]), snprintf(styles[i].label, 48, "%s", OURS[i][1]), nstyles++;
}
static const char *style_label(const char *name) {
	if (!name || !name[0]) return "Suited to the book";
	if (!nstyles) load_styles();
	for (int i = 0; i < nstyles; i++)
		if (!strcmp(styles[i].name, name)) return styles[i].label;
	return name;
}

/* ---- the sync (storytime-sync.sh in a child) --------------------------------------------------------------------- */
static void covers_free(void);
static int syncing, building;
static char result[24] = "";   /* its last line's first word: ok, net, auth, server, config, busy */
static char result_code[8];
static double synced_at = -1e12;
static int was_online;
static void synced(int status, const char *out, void *ctx) {
	(void)status, (void)ctx;
	syncing = 0, synced_at = now_ms();
	const char *last = out ? out : "", *p;
	for (p = last; *p; p++)
		if (*p == '\n' && p[1]) last = p + 1;
	char w[24] = "";
	int a = 0, n = 0;
	if (sscanf(last, "%23s %d %d", w, &a, &n) >= 1) snprintf(result, sizeof(result), "%s", w);
	result_code[0] = 0;
	if (!strcmp(w, "server")) sscanf(last, "%*s %7s", result_code);
	if (!strcmp(w, "ok")) building = a, wifi_note_online();
	else if (!strcmp(w, "net")) wifi_check_soon();
	logm("storytime: sync: %.*s", (int)strcspn(last, "\n"), last);
	load();
	covers_free();
	if ((top() == &storytime_screen) && !redraw_pending()) redraw(RD_FAST);
}
static void sync_now(void) {
	if (syncing) return;
	if (!wifi_online()) return;   /* (it starts once Wi-Fi has an address: the tick) */
	char cmd[700];
	snprintf(cmd, sizeof(cmd), "sh %s/storytime-sync.sh 2>>%s/logs/storytime.txt", kapps_dir, kapps_home);
	syncing = 1;
	spawn(cmd, synced, NULL);
}

/* ---- the shelf: 3 × 2 grid of cards per page --------------------------------------------------------------------- */
/* Each card shows the source book, the cover (storytime/covers/ID.jpg toned for e-ink, or a printed jacket fallback),
 * and the title (or picture count and style for booklets). Pending items come first, showing stage and progress.
 * Tapping opens storytime_story_screen (or storytime_view_screen for finished booklets). */
enum { HOT_NEW = 1, HOT_STATUS, HOT_TAB0 = 50, HOT_CARD0 = 100 };
#define COLS 3
#define ROWS 2
#define PER_PAGE (COLS * ROWS)
#define GAP 24.0
#define CW ((DW - 2 * MARGIN - (COLS - 1) * GAP) / COLS)   /* a column */
/* Card layout (no date or length): italic source book at top, 3:4 cover, and full title in up to three whole-word lines */
#define TITLE_PT 10.0
#define TITLE_MIN 7.0
#define BOOK_PT 8.0
#define BOOK_ROOM (line_h(SERIF_I, BOOK_PT) + 6)
#define TITLE_ROOM (3 * line_h(SERIF_B, 8.0))
#define THICK_MAX 20.0
#define CVH (RH - BOOK_ROOM - THICK_MAX / 2 - 12 - TITLE_ROOM - 20)
#define CVW (CVH * 3 / 4)
#define GRID_Y (HEADER_H + 62)
#define PAGER_Y (DH - 74)
#define RH ((PAGER_Y - GRID_Y) / ROWS)
static int page, sel = -1, sel_pend;   /* sel: the story page's (an index in shelf[] or pend[]) */
static Gray covers[PER_PAGE];
static int covers_page = -1;
static int nslots(void) { return npend + nshelf; }
static int npages(void) { return nslots() ? (nslots() + PER_PAGE - 1) / PER_PAGE : 1; }
static void covers_free(void) {
	for (int k = 0; k < PER_PAGE; k++) gray_free(&covers[k]);
	covers_page = -1;
}
static void when(long t, char *o, size_t n) {
	if (t <= 0) { o[0] = 0; return; }
	time_t tt = (time_t)t;
	struct tm tm;
	localtime_r(&tt, &tm);
	strftime(o, n, "%b %e", &tm);
	char *dd = strstr(o, "  ");
	if (dd) memmove(dd, dd + 1, strlen(dd));
}
static int minutes_of(const Story *s) { return s->words > 0 ? (s->words + 75) / 150 : s->minutes; }
static void status_line(char *t, size_t n) {
	if (syncing) snprintf(t, n, "Syncing with ABVStudio…");
	else if (!wifi_online() && (npend || synced_at < 0)) snprintf(t, n, "Waiting for Wi-Fi");
	else if (!strcmp(result, "net")) snprintf(t, n, "ABVStudio isn't answering · tap to try again");
	else if (!strcmp(result, "auth")) snprintf(t, n, "ABVStudio refused the key (storytime.env, over SSH)");
	else if (!strcmp(result, "server")) snprintf(t, n, "ABVStudio answered %s · tap to try again", result_code);
	else if (!strcmp(result, "config")) snprintf(t, n, "Not connected to ABVStudio yet");
	else if (npend) snprintf(t, n, "%d being %s · checked %s", npend, tab ? "drawn" : "written",
				 now_ms() - synced_at < 90000 ? "just now" : "a while ago");
	else if (nshelf && tab) snprintf(t, n, "%d booklet%s", nshelf, nshelf == 1 ? "" : "s");
	else if (nshelf) snprintf(t, n, "%d stor%s", nshelf, nshelf == 1 ? "y" : "ies");
	else t[0] = 0;
}
/* ---- whole-word text wrapping: breaks only at spaces or after hyphens, picks the largest font size that fits, and
 * truncates with "…" only at a word boundary ---------------------------------------------------------------------- */
#define WB_LINES 6
typedef struct { int n; double pt; char line[WB_LINES][240]; } Words;
typedef struct { const char *s; int len, join; } Piece;   /* join: follows the one before without a space (after a "-") */
static int pieces_of(const char *s, Piece *pc, int max) {
	int n = 0;
	for (const char *p = s; *p && n < max;) {
		while (*p == ' ' || *p == '\n') p++;
		if (!*p) break;
		const char *e = p;
		while (*e && *e != ' ' && *e != '\n') e++;
		for (const char *q = p; q < e && n < max;) {   /* "High-Resolution": "High-" + "Resolution" */
			const char *h = q;
			while (h < e) {
				h++;
				if (h < e && h[-1] == '-' && h - q > 1) break;
			}
			pc[n++] = (Piece){q, (int)(h - q), q != p};
			q = h;
		}
		p = e;
	}
	return n;
}
/* lines of PC at PT in width W: each line's first piece in START; returns the count (>= 1), *LONG: a piece wider than W */
static int lay_pieces(int f, double pt, double w, const Piece *pc, int n, int *start, int *lng) {
	int lines = 0;
	char cur[240] = "";
	*lng = 0;
	for (int i = 0; i < n; i++) {
		char one[240], cand[480];
		snprintf(one, sizeof(one), "%.*s", pc[i].len, pc[i].s);
		if (text_w(f, pt, one) > w) *lng = 1;
		snprintf(cand, sizeof(cand), "%s%s%s", cur, cur[0] && !pc[i].join ? " " : "", one);
		if (!cur[0] || text_w(f, pt, cand) <= w) {
			if (!cur[0] && lines < 64) start[lines++] = i;
			snprintf(cur, sizeof(cur), "%s", cand);
		} else {
			if (lines < 64) start[lines++] = i;
			snprintf(cur, sizeof(cur), "%s", one);
		}
	}
	return lines ? lines : 1;
}
static void words_fit(Words *o, int f, double pt, double minpt, double w, double h, int maxl, const char *s) {
	Piece pc[120];
	int n = pieces_of(s, pc, 120), start[65], lng = 0, lines = 0;
	if (maxl > WB_LINES) maxl = WB_LINES;
	double p = pt;
	for (; p >= minpt - 0.01; p -= 0.25) {
		lines = lay_pieces(f, p, w, pc, n, start, &lng);
		if (!lng && lines <= maxl && lines * line_h(f, p) <= h + 0.5) break;
	}
	if (p < minpt - 0.01) p = minpt, lines = lay_pieces(f, p, w, pc, n, start, &lng);
	int room = (int)(h / line_h(f, p));
	if (room > maxl) room = maxl;
	if (room < 1) room = 1;
	o->pt = p, o->n = lines < room ? lines : room;
	start[lines] = n;
	for (int l = 0; l < o->n; l++) {
		int end = l == o->n - 1 ? n : start[l + 1];   /* the last line shown takes the rest, then is cut at a word */
		char *b = o->line[l];
		b[0] = 0;
		int cut = 0;
		for (int i = start[l]; i < end; i++) {
			char cand[480];
			snprintf(cand, sizeof(cand), "%s%s%.*s", b, b[0] && !pc[i].join ? " " : "", pc[i].len, pc[i].s);
			int more = i + 1 < end;
			char test[490];
			snprintf(test, sizeof(test), "%s%s", cand, more ? "…" : "");
			if (b[0] && text_w(f, p, test) > w) { cut = 1; break; }
			snprintf(b, 240, "%s", cand);
		}
		if (cut) {   /* (a hyphen, comma or the like before the "…" goes) */
			size_t k = strlen(b);
			while (k && strchr("-,;:", b[k - 1])) b[--k] = 0;
			strncat(b, "…", 239 - strlen(b));
		}
		if (text_w(f, p, b) > w) fit_text(b, 240, f, p, w);   /* (one word wider than W at the smallest size) */
	}
}
static double words_draw(const Words *o, int f, double x, double y, double w, int align, int g) {
	double lh = line_h(f, o->pt);
	for (int l = 0; l < o->n; l++, y += lh) {
		double tw = text_w(f, o->pt, o->line[l]);
		text(f, o->pt, align == CENTRE ? x + (w - tw) / 2 : align == RIGHT ? x + w - tw : x, y, g, o->line[l]);
	}
	return y;
}

/* a printed jacket for a story without a cover yet: two rules, the title in serif, "after BOOK" */
static void jacket(double x, double y, double w, double h, const char *title, const char *book, double pt) {
	round_rect(x, y, w, h, 3, WHITE);
	round_frame(x, y, w, h, 3, 1.5, BLACK);
	hline(x + w * 0.14, x + w * 0.86, y + h * 0.14, 2.5, BLACK), hline(x + w * 0.14, x + w * 0.86, y + h * 0.14 + 7, 1, BLACK);
	hline(x + w * 0.14, x + w * 0.86, y + h * 0.82, 1, BLACK), hline(x + w * 0.14, x + w * 0.86, y + h * 0.82 + 7, 2.5, BLACK);
	Words t;
	words_fit(&t, SERIF, pt, pt * 0.62, w * 0.78, h * 0.58, 5, title);
	words_draw(&t, SERIF, x + w * 0.11, y + h * 0.48 - t.n * line_h(SERIF, t.pt) / 2, w * 0.78, CENTRE, BLACK);
	char b[200];
	snprintf(b, sizeof(b), "after %s", book && *book ? book : "a book");
	Words a;
	words_fit(&a, SERIF_I, pt * 0.52, pt * 0.42, w * 0.8, line_h(SERIF_I, pt * 0.52), 1, b);
	words_draw(&a, SERIF_I, x + w * 0.1, y + h * 0.86 + (h * 0.12 - line_h(SERIF_I, a.pt)) / 2, w * 0.8, CENTRE, DARK);
}
/* a story being written: its book, the stage, the progress */
static void pending_card(double x, double y, double w, double h, const Story *s, double pt) {
	round_rect(x, y, w, h, 3, WHITE);
	dashed_line(x, y, x + w, y, 2, 10, GRAY), dashed_line(x, y + h, x + w, y + h, 2, 10, GRAY);
	dashed_line(x, y, x, y + h, 2, 10, GRAY), dashed_line(x + w, y, x + w, y + h, 2, 10, GRAY);
	if (tab) {   /* (a booklet: a little picture frame) */
		round_frame(x + w / 2 - h * 0.1, y + h * 0.1, h * 0.2, h * 0.15, 4, 2.5, GRAY);
		disc(x + w / 2 + h * 0.04, y + h * 0.14, h * 0.018, GRAY);
		line(x + w / 2 - h * 0.08, y + h * 0.23, x + w / 2 - h * 0.02, y + h * 0.16, 2.5, GRAY);
		line(x + w / 2 - h * 0.02, y + h * 0.16, x + w / 2 + h * 0.08, y + h * 0.23, 2.5, GRAY);
	} else icon_storytime(x + w / 2, y + h * 0.17, h * 0.17, GRAY);
	char b[80];
	if (tab) snprintf(b, sizeof(b), "%s", style_label(s->style));   /* (a booklet: its style) */
	else snprintf(b, sizeof(b), "%d minutes", s->minutes);   /* (the book is over the card) */
	Words a, st;
	words_fit(&a, SERIF_I, pt * 0.66, pt * 0.5, w - 28, h * 0.2, 1, b);
	words_draw(&a, SERIF_I, x + 14, y + h * 0.33, w - 28, CENTRE, DARK);
	int failed = !strcmp(s->status, "failed");
	char t[200];
	snprintf(t, sizeof(t), "%s%s", failed ? "Failed: " : "", s->stage[0] ? s->stage : s->status);
	words_fit(&st, SEMI, pt * 0.66, pt * 0.5, w - 28, h * 0.26, 4, t);
	words_draw(&st, SEMI, x + 14, y + h * 0.53, w - 28, CENTRE, BLACK);
	if (!failed && strcmp(s->status, "waiting") && strcmp(s->status, "sent"))
		progress_bar(x + 18, y + h * 0.84, w - 36, 18, s->progress / 100.0);
}
/* Closed-book page-edge thickness from word count: 2,400 words (16 min) → 6 units (pamphlet); 4,500 (30 min) → 11;
 * 13,500 (90 min) → 20. */
static double thickness(int words) {
	double t = words / 400.0;
	return t < 4 ? 4 : t > 20 ? 20 : t;
}
#define PAMPHLET_WORDS 3000   /* under it: stapled, no hard cover's hinge */
/* a story as a closed book: its pages' edges at its right and foot (THICK), the cover on them (the picture, or the
 * jacket) with a hardback's hinge, "New" until opened. X, Y, W, H: the cover; the pages go THICK right, THICK/2 down. */
static void cover_at(double x, double y, double w, double h, const Gray *img, const Story *s, double pt, int fresh, double thick) {
	double cw = w, ch = h;
	if (img && img->px) cw = img->w / U, ch = img->h / U;
	double cx = x + (w - cw) / 2, cy = y + h - ch;
	int n = (int)(thick / 2.2);
	if (n < 2) n = 2;
	round_rect(cx + thick + 5, cy + thick / 2 + 5, cw, ch, 2, LIGHT);   /* (its shadow) */
	for (int k = n; k >= 1; k--) {   /* the pages, from the back cover forward */
		double dx = thick * k / n, dy = thick / 2 * k / n;
		round_rect(cx + dx, cy + dy, cw, ch, 1.5, WHITE);
		round_frame(cx + dx, cy + dy, cw, ch, 1.5, k == n ? 1.4 : 0.7, k == n ? BLACK : GRAY);
	}
	if (img && img->px) {
		image_draw(img, (int)(X(cx) + 0.5), (int)(Y(cy) + 0.5));
		round_frame(cx - 1, cy - 1, cw + 2, ch + 2, 2, 1.4, BLACK);
	} else jacket(cx, cy, cw, ch, s->title[0] ? s->title : "Untitled", s->btitle, pt);
	if (s->words >= PAMPHLET_WORDS) {   /* a hardback's hinge, a little in from its spine */
		double hx = cx + cw * 0.045;
		line(hx, cy + 1, hx, cy + ch - 1, 2.2, WHITE);
		line(hx + 2, cy + 1, hx + 2, cy + ch - 1, 1, DARK);
	}
	if (fresh) {
		double tw = text_w(SEMI, pt * 0.55, "New") + 22, th = line_h(SEMI, pt * 0.55) + 8, bx = cx + cw * 0.045 + 10;
		round_rect(bx, cy + 8, tw, th, th / 2, BLACK);
		round_frame(bx, cy + 8, tw, th, th / 2, 1.5, WHITE);
		text(SEMI, pt * 0.55, bx + 11, cy + 12, WHITE, "New");
	}
}
/* a booklet as a few prints, the cover (its picture, else the first) on top with a white border, "New" until opened */
#define PRINT_EDGE 7.0
static void prints_at(double x, double y, double w, double h, const Gray *img, const Story *s, double pt, int fresh) {
	round_rect(x + 13, y + 9, w, h, 2, LIGHT);   /* (their shadow) */
	for (int k = 2; k >= 1; k--) {   /* the prints under it, a little askew to the right */
		round_rect(x + k * 5, y + k * 3, w, h, 2, WHITE);
		round_frame(x + k * 5, y + k * 3, w, h, 2, 0.9, GRAY);
	}
	round_rect(x, y, w, h, 2, WHITE);
	round_frame(x, y, w, h, 2, 1.4, BLACK);
	if (img && img->px) {
		double iw = img->w / U, ih = img->h / U;
		image_draw(img, (int)(X(x + (w - iw) / 2) + 0.5), (int)(Y(y + (h - ih) / 2) + 0.5));
	} else {   /* (no picture yet: the book's title, "illustrated") */
		Words t;
		words_fit(&t, SERIF, pt, pt * 0.6, w * 0.8, h * 0.5, 4, s->btitle[0] ? s->btitle : "A book");
		words_draw(&t, SERIF, x + w * 0.1, y + h * 0.42 - t.n * line_h(SERIF, t.pt) / 2, w * 0.8, CENTRE, BLACK);
		Words a;
		words_fit(&a, SERIF_I, pt * 0.6, pt * 0.45, w * 0.8, line_h(SERIF_I, pt * 0.6), 1, "illustrated");
		words_draw(&a, SERIF_I, x + w * 0.1, y + h * 0.7, w * 0.8, CENTRE, DARK);
	}
	if (fresh) {
		double tw = text_w(SEMI, pt * 0.55, "New") + 22, th = line_h(SEMI, pt * 0.55) + 8, bx = x + 12;
		round_rect(bx, y + 12, tw, th, th / 2, BLACK);
		round_frame(bx, y + 12, tw, th, th / 2, 1.5, WHITE);
		text(SEMI, pt * 0.55, bx + 11, y + 16, WHITE, "New");
	}
}
static double page_pt;   /* the page's title size: the largest at which every title on it shows all its words */
static const char *card_title(int k) {
	const Story *s = k < npend ? &pend[k] : &shelf[k - npend];
	if (tab) {   /* a booklet: "9 pictures · Crayon" */
		static char b[PER_PAGE][120];
		char *o = b[k % PER_PAGE];
		if (s->pics > 0) snprintf(o, 120, "%d picture%s · %s", s->pics, s->pics == 1 ? "" : "s", style_label(s->style));
		else snprintf(o, 120, "%s", k < npend ? "Illustrations" : style_label(s->style));
		return o;
	}
	return k < npend ? "A new story" : s->title[0] ? s->title : "Untitled";
}
static void draw_card(int slot, int k) {   /* k: the slot in the list (pending first) */
	int isp = k < npend;
	const Story *s = isp ? &pend[k] : &shelf[k - npend];
	double t = isp ? 0 : tab ? 10 : thickness(s->words);
	double col = MARGIN + (slot % COLS) * (CW + GAP), x = col + (CW - CVW - t) / 2, y = GRID_Y + (slot / COLS) * RH;
	Words bw;   /* source book title in italics (without "after") */
	words_fit(&bw, SERIF_I, BOOK_PT, 6.5, CW - 8, line_h(SERIF_I, BOOK_PT), 1, s->btitle[0] ? s->btitle : "A book");
	words_draw(&bw, SERIF_I, col + 4, y, CW - 8, CENTRE, DARK);
	double cy = y + BOOK_ROOM;
	if (isp) pending_card(x, cy, CVW, CVH, s, 12);
	else if (tab) prints_at(x, cy, CVW, CVH, &covers[slot], s, 12, !s->opened);
	else cover_at(x, cy, CVW, CVH, &covers[slot], s, 12, !s->opened, t);
	Words w;
	words_fit(&w, SERIF_B, page_pt, page_pt, CW - 4, TITLE_ROOM, 3, card_title(k));
	words_draw(&w, SERIF_B, col + 2, cy + CVH + THICK_MAX / 2 + 12, CW - 4, CENTRE, isp ? DARK : BLACK);
	/* (the title inverts, not the cover: artwork under a DU invert ghosts, as Podcasts' rows found) */
	hot_shape(HOT_CARD0 + k, col - 6, y - 6, CW + 12, RH - 4, col, cy + CVH + THICK_MAX / 2 + 8, CW, TITLE_ROOM + 6, 8);
}
static void shelf_draw(void) {
	clear_screen(WHITE);
	header("Storytime", "New", HOT_NEW);
	/* Stories / Illustrated tabs, with sync status on the right */
	static const char *const TABS[2] = {"Stories", "Illustrated"};
	double tx = text_tabs(HOT_TAB0, TABS, 2, tab);
	char st[200];
	status_line(st, sizeof(st));
	fit_text(st, sizeof(st), SANS, 9, DW - MARGIN - tx - 4);
	text_box(SANS, 9, tx, HEADER_H + 8, DW - MARGIN - tx, 40, RIGHT, DARK, st);
	hot_plain(HOT_STATUS, tx, HEADER_H, DW - MARGIN - tx, 52);
	if (!nslots()) {
		text_wrap(SANS, 12, MARGIN, GRID_Y + 60, DW - 2 * MARGIN, 8, 0, LEFT, DARK,
			  tab ? "No illustrations yet.\n\nTap New, pick a book, choose Illustrations and a style: an agent on "
				"ABVStudio finds the passages that would make good pictures, and draws them."
			      : "No stories yet.\n\nTap New, pick a book you love, and an agent on ABVStudio writes a new story in its "
				"world: its plot, its people and its ending are a surprise.");
		return;
	}
	if (page >= npages()) page = npages() - 1;
	if (covers_page != page) {
		covers_free();
		covers_page = page;
		for (int slot = 0; slot < PER_PAGE; slot++) {
			int k = page * PER_PAGE + slot;
			if (k >= npend && k < nslots() && shelf[k - npend].cover[0])
				covers[slot] = tab ? image_load(shelf[k - npend].cover, px(CVW - 2 * PRINT_EDGE), px(CVH - 2 * PRINT_EDGE))
						   : image_load(shelf[k - npend].cover, px(CVW), px(CVH));
		}
	}
	page_pt = TITLE_PT;
	for (int slot = 0; slot < PER_PAGE; slot++) {   /* (the smallest of the sizes each title needs) */
		int k = page * PER_PAGE + slot;
		if (k >= nslots()) break;
		Words w;
		words_fit(&w, SERIF_B, TITLE_PT, TITLE_MIN, CW - 4, TITLE_ROOM, 3, card_title(k));
		if (w.pt < page_pt) page_pt = w.pt;
	}
	for (int slot = 0; slot < PER_PAGE; slot++) {
		int k = page * PER_PAGE + slot;
		if (k < nslots()) draw_card(slot, k);
	}
	if (npages() > 1) pager(PAGER_Y, page, npages());
}
static void reload(void) { load(), covers_free(); }
static void shelf_event(const Ev *e) {
	int n = npages();
	if (e->type == EV_TAP && e->hot == HOT_BACK) { pop(); return; }
	if (pager_event(e, &page, n, PG_POP)) return;
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_NEW) { push(&storytime_new_screen); return; }
	if (e->hot == HOT_STATUS) { sync_now(), redraw(RD_FAST); return; }
	if (e->hot >= HOT_TAB0 && e->hot < HOT_TAB0 + 2 && e->hot - HOT_TAB0 != tab) {
		char p[600];
		tab = e->hot - HOT_TAB0, page = 0;
		sdir(p, sizeof(p), "tab"), write_file(p, tab ? "1" : "0");
		reload(), redraw(RD_FULL);
		return;
	}
	if (e->hot >= HOT_CARD0 && e->hot < HOT_CARD0 + nslots()) {
		int k = e->hot - HOT_CARD0;
		sel_pend = k < npend, sel = sel_pend ? k : k - npend;
		push(tab && !sel_pend ? &storytime_view_screen : &storytime_story_screen);   /* (a booklet: the viewer) */
	}
}
static void shelf_tick(void) {
	int on = wifi_online();
	double every = npend ? 60000 : 600000;
	if ((on && !was_online) || (on && now_ms() - synced_at > every)) sync_now();
	if (on != was_online && !redraw_pending()) redraw(RD_FAST);
	was_online = on;
}
static void shelf_enter(void) {
	char p[600], b[8] = "";
	sdir(p, sizeof(p), "tab");
	tab = read_file(p, b, sizeof(b)) > 0 && b[0] == '1';
	load_styles();
	page = 0;
	reload();
	was_online = wifi_online();
	synced_at = -1e12;
	sync_now();
}
static void shelf_resume(void) { reload(); }
static void shelf_leave(void) { covers_free(); }
Screen storytime_screen = {.name = "storytime", .enter = shelf_enter, .draw = shelf_draw, .event = shelf_event,
			   .tick = shelf_tick, .resume = shelf_resume, .leave = shelf_leave};

/* ---- story detail: cover, title, teaser, Listen and Read, Delete (with confirmation); pending shows stage & Cancel -- */
enum { HOT_LISTEN = 1, HOT_READ, HOT_DELETE };
#define SCV_W 262.0
#define SCV_H (SCV_W * 4 / 3)
static Gray big;
static char sel_id[40];
static const Story *cur(void) {   /* the story shown (found again by id after a reload) */
	Story *a = sel_pend ? pend : shelf;
	int n = sel_pend ? npend : nshelf;
	if (sel >= 0 && sel < n && !strcmp(a[sel].id, sel_id)) return &a[sel];
	for (int i = 0; i < n; i++)
		if (!strcmp(a[i].id, sel_id)) return sel = i, &a[i];
	return NULL;
}
static void cant_open(const char *why) { logm("storytime: can't open: %s", why ? why : "?"); }
static void open_story(const Story *c, int listen) {
	char p[700];
	snprintf(p, sizeof(p), "%s/storytime/opened", kapps_home);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/storytime/opened/%s", kapps_home, c->id);
	write_file(p, "");
	snprintf(reader_cover, sizeof(reader_cover), "%s", c->cover);   /* (the player shows it) */
	snprintf(reader_author, sizeof(reader_author), "Storytime · after %s", c->author[0] ? c->author : c->btitle);
	reader_listen_next = listen;
	logm("storytime: %s %s", listen ? "listen to" : "read", c->title);
	reader_open(c->path, c->title, cant_open);
}
static void delete_story(const Story *c) {   /* here only (the server keeps it; deleted/ID keeps the sync from fetching it again) */
	char p[700];
	logm("storytime: delete %s (%s)", c->id, c->title);
	snprintf(p, sizeof(p), "%s/storytime/deleted", kapps_home), mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/storytime/deleted/%s", kapps_home, c->id), write_file(p, "");
	unlink(c->path);
	if (c->cover[0]) unlink(c->cover);
	snprintf(p, sizeof(p), "%s/storytime/stories/%s.tsv", kapps_home, c->id), unlink(p);
	snprintf(p, sizeof(p), "%s/storytime/opened/%s", kapps_home, c->id), unlink(p);
}
static void cancel_story(const Story *c) {
	char p[700];
	snprintf(p, sizeof(p), "%s/storytime/requests/%s.cancel", kapps_home, c->id);
	write_file(p, "");
	logm("storytime: cancel %s", c->id);
}
static void model_name(const char *id, char *o, size_t n) {   /* cache/models.txt's name for it (ID \t NAME), else the id */
	char p[600], b[4096];
	snprintf(o, n, "%s", id);
	snprintf(p, sizeof(p), "%s/cache/models.txt", kapps_home);
	if (read_file(p, b, sizeof(b)) <= 0) return;
	for (char *sv, *l = strtok_r(b, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
		char *f[3];
		if (split(l, f, 3) >= 2 && !strcmp(f[0], id)) {
			snprintf(o, n, "%s", f[1]);
			char *q = strstr(o, " (");   /* "Gemma 4 26B (fast)" → "Gemma 4 26B" */
			if (q) *q = 0;
			return;
		}
	}
}
static void thousands(int v, char *o, size_t n) {
	if (v >= 1000) snprintf(o, n, "%d,%03d", v / 1000, v % 1000);
	else snprintf(o, n, "%d", v);
}
/* a details row: LABEL in grey, VALUE beside it in whole words (two lines at most); returns the y under it */
static double detail(double x, double y, double w, const char *label, const char *value) {
	if (!value || !*value) return y;
	double lw = 128;
	text(SANS, 8.5, x, y, GRAY, label);
	Words v;
	words_fit(&v, SANS, 9, 7.5, w - lw, line_h(SANS, 9) * 2, 2, value);
	return words_draw(&v, SANS, x + lw, y - (line_h(SANS, v.pt) - line_h(SANS, 8.5)) / 2, w - lw, LEFT, BLACK) + 8;
}
static void story_draw(void) {
	clear_screen(WHITE);
	const Story *c = cur();
	if (!c) { header("Story", NULL, 0); return; }
	int failed = sel_pend && !strcmp(c->status, "failed");
	header(sel_pend ? (tab ? "Being drawn" : "Being written") : "Story",
	       sel_pend ? (failed ? "Remove" : "Cancel") : "Delete", HOT_DELETE);
	/* the book, at the left */
	double x = MARGIN, y = HEADER_H + 30, t = sel_pend ? 0 : thickness(c->words) * 1.3;
	if (sel_pend) pending_card(x, y, SCV_W, SCV_H, c, 15);
	else cover_at(x, y, SCV_W, SCV_H, &big, c, 15, 0, t);
	double bottom = y + SCV_H + t / 2;
	/* its title, its book, its details, at the right */
	double rx = MARGIN + SCV_W + 26 + 26, rw = DW - MARGIN - rx, ry = y - 4;
	const char *ti = sel_pend ? (tab ? "Illustrations" : "A new story") : c->title[0] ? c->title : "Untitled";
	Words tw;
	words_fit(&tw, SERIF_B, 15, 10.5, rw, line_h(SERIF_B, 12) * 4, 4, ti);
	ry = words_draw(&tw, SERIF_B, rx, ry, rw, LEFT, BLACK) + 10;
	Words bk;
	words_fit(&bk, SERIF_I, 11, 9, rw, line_h(SERIF_I, 11) * 2, 2, c->btitle[0] ? c->btitle : "A book");
	ry = words_draw(&bk, SERIF_I, rx, ry, rw, LEFT, BLACK);
	if (c->author[0]) {
		char by[160];
		snprintf(by, sizeof(by), "by %s", c->author);
		Words au;
		words_fit(&au, SANS, 9, 7.5, rw, line_h(SANS, 9), 1, by);
		ry = words_draw(&au, SANS, rx, ry + 2, rw, LEFT, DARK);
	}
	ry += 16;
	hline(rx, rx + rw, ry, 1, LIGHT);
	ry += 18;
	char v[200], n1[16], d[32], mn[80];
	model_name(c->model, mn, sizeof(mn));
	if (sel_pend && tab) {
		ry = detail(rx, ry, rw, "Style", style_label(c->style));
		if (c->pics > 0) snprintf(v, sizeof(v), "%d", c->pics), ry = detail(rx, ry, rw, "Pictures", v);
		ry = detail(rx, ry, rw, "Now", failed ? c->stage : c->stage[0] ? c->stage : c->status);
	} else if (sel_pend) {
		snprintf(v, sizeof(v), "%d minutes", c->minutes), ry = detail(rx, ry, rw, "Length", v);
		ry = detail(rx, ry, rw, "Writer", mn);
		ry = detail(rx, ry, rw, "Now", failed ? c->stage : c->stage[0] ? c->stage : c->status);
	} else {
		thousands(c->words, n1, sizeof(n1));
		snprintf(v, sizeof(v), "%d min · %s words", minutes_of(c), n1), ry = detail(rx, ry, rw, "Length", v);
		when(c->finished, d, sizeof(d));
		snprintf(v, sizeof(v), "%s%s%s", mn, d[0] ? ", " : "", d), ry = detail(rx, ry, rw, "Writer", v);
		ry = detail(rx, ry, rw, "Method", !strcmp(c->mode, "oneshot") ? "In one go" :
					       c->mode[0] ? "In stages: ideas, a plan, scenes, an edit" : "");
		if (c->kind[0]) snprintf(v, sizeof(v), "%s", c->kind), v[0] = (char)toupper((unsigned char)v[0]), ry = detail(rx, ry, rw, "Kind", v);
		if (c->pics || c->picmodel[0]) {
			snprintf(v, sizeof(v), "%s%d%s%s", c->pics ? "Cover and " : "Cover", c->pics, c->picmodel[0] ? ", by " : "", c->picmodel);
			if (!c->pics) snprintf(v, sizeof(v), "Cover%s%s", c->picmodel[0] ? ", by " : "", c->picmodel);
			ry = detail(rx, ry, rw, "Pictures", v);
		}
	}
	/* the teaser under both, then Listen and Read */
	double by = DH - 30 - 96, ty = (bottom > ry ? bottom : ry) + 34;
	if (!sel_pend && c->teaser[0] && by - 24 - ty > line_h(SERIF_I, 9)) {
		Words tz;
		words_fit(&tz, SERIF_I, 12, 9, DW - 2 * MARGIN - 20, by - 24 - ty, WB_LINES, c->teaser);
		words_draw(&tz, SERIF_I, MARGIN + 10, ty, DW - 2 * MARGIN - 20, LEFT, BLACK);
	}
	if (!sel_pend) {
		double bw = (DW - 2 * MARGIN - 24) / 2;
		button(HOT_LISTEN, MARGIN, by, bw, 96, "Listen", 1);
		button(HOT_READ, MARGIN + bw + 24, by, bw, 96, "Read", 0);
	}
}
static void story_del_yes(void *ctx) {
	(void)ctx;
	const Story *c = cur();
	if (!c) return;
	if (sel_pend) { cancel_story(c), pop(), sync_now(); return; }
	delete_story(c);
	pop();
}
static void story_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_BACK) { pop(); return; }
	if (e->type != EV_TAP) return;
	const Story *c = cur();
	if (!c) return;
	if (e->hot == HOT_LISTEN && !sel_pend) { open_story(c, 1); return; }
	if (e->hot == HOT_READ && !sel_pend) { open_story(c, 0); return; }
	if (e->hot == HOT_DELETE) {
		int failed = sel_pend && !strcmp(c->status, "failed");
		ui_confirm(e->y,
			   sel_pend ? (failed ? "Remove this request?" : "Cancel this request?") : "Delete this story?",
			   sel_pend ? "Its progress on the server is discarded." : "Its file and cover are removed from the Kindle.",
			   sel_pend ? (failed ? "Remove" : "Cancel it") : "Delete", story_del_yes, NULL);
		return;
	}
}
static int story_look;
static int look_of(const Story *c) { return c ? c->progress * 31 + (int)strlen(c->stage) * 7 + (int)c->stage[0] : -1; }
static char want_id[40];   /* storytime_show's: a deep link's story, and Read on it */
static int want_read;
static void story_tick(void) {   /* being written: the sync keeps running underneath (shelf_tick) */
	if (want_read) {
		want_read = 0;
		const Story *c = cur();
		if (c && !sel_pend) { open_story(c, 0); return; }
	}
	shelf_tick();
	if (sel_pend) {
		const Story *c = cur();
		if (!c && !redraw_pending()) { pop(); return; }   /* (done: it moved to the shelf) */
		if (look_of(c) != story_look && !redraw_pending()) story_look = look_of(c), redraw(RD_FAST);
	}
}
void storytime_show(const char *id, int read) { snprintf(want_id, sizeof(want_id), "%s", id), want_read = read; }
static void story_enter(void) {
	if (want_id[0]) {   /* (a deep link: the shelf hasn't loaded yet) */
		load();
		for (int i = 0; i < nshelf; i++) if (!strcmp(shelf[i].id, want_id)) sel = i, sel_pend = 0;
		want_id[0] = 0;
		if (sel < 0) { sel = 0, sel_pend = 0; if (!nshelf) return; }
	}
	Story *a = sel_pend ? pend : shelf;
	snprintf(sel_id, sizeof(sel_id), "%s", a[sel].id);
	gray_free(&big);
	if (!sel_pend && a[sel].cover[0]) big = image_load(a[sel].cover, px(SCV_W), px(SCV_H));
	story_look = look_of(&a[sel]);
}
static void story_leave(void) { gray_free(&big); }
Screen storytime_story_screen = {.name = "storytime-story", .enter = story_enter, .draw = story_draw, .event = story_event,
				 .tick = story_tick, .leave = story_leave};

/* ---- New story ------------------------------------------------------------------------------------------------- */
/* Source book picker: any DRM-free book on the Kindle that the Reader supports (sideloaded and Send to Kindle),
 * queried from cc.db via LIBRARY_WHERE (KFX/AZW/MOBI/AZW3/EPUB with covers) plus unlisted files from reader_find_cmd,
 * ordered by most recently opened. Text is extracted via reader_prepare in a child process (which rejects DRM books).
 * Selection persists in storytime/book. */
typedef struct { char *title, *author, *loc, *thumb; long recent; int cached, words; } Src;
static Src *src;
static int nsrc, listing, spage;
static char pick_note[200];
static char book_loc[600], book_title[300], book_author[200], book_dir[600], book_sha[80], book_thumb[600];
static Gray book_cover;
static int minutes = 30;
static int new_kind;          /* New: 0 a story, 1 illustrations (storytime/new_kind) */
static char new_style[32];    /* Illustrations' style ("" suited to the book; storytime/style) */
static Gray style_thumb;      /* its sample, on New */
static char models[12][2][80];   /* id, name */
static int nmodels, model_i;

static void src_free(void) {
	for (int i = 0; i < nsrc; i++) free(src[i].title), free(src[i].author), free(src[i].loc), free(src[i].thumb);
	free(src), src = NULL, nsrc = 0;
}
static char *display_author(const char *json) {   /* j_credits: [{"name":{"display":"Last, First"…}}…] */
	char out[200] = "";
	for (const char *p = json; (p = strstr(p, "\"display\":\""));) {
		p += 11;
		size_t len = strcspn(p, "\"");
		char name[128], fixed[160];
		snprintf(name, sizeof(name), "%.*s", (int)len, p);
		p += len;
		if (!strcmp(name, "Unknown")) continue;
		char *c = strstr(name, ", ");
		if (c && !strstr(c + 2, ", ")) *c = 0, snprintf(fixed, sizeof(fixed), "%s %s", c + 2, name);
		else snprintf(fixed, sizeof(fixed), "%s", name);
		size_t k = strlen(out);
		snprintf(out + k, sizeof(out) - k, "%s%s", k ? ", " : "", fixed);
	}
	return strdup(out);
}
static char *clean(const char *t, const char *author) {   /* "Neuromancer - William Gibson" → "Neuromancer" */
	char b[400];
	snprintf(b, sizeof(b), "%s", t);
	int slug = !strchr(b, ' ') && strchr(b, '-');   /* a web article's slug: "the-mistake-of-conflating-…" */
	for (char *u = b; *u; u++)
		if (*u == '_' || (slug && *u == '-')) *u = ' ';
	if (slug && b[0] >= 'a' && b[0] <= 'z') b[0] -= 32;
	char *d = strstr(b, " - ");
	if (d && author[0] && !strcmp(d + 3, author)) *d = 0;
	return strdup(b);
}
static int by_recent_src(const void *a, const void *b) {
	long x = ((const Src *)a)->recent, y = ((const Src *)b)->recent;
	return x < y ? 1 : x > y ? -1 : strcasecmp(((const Src *)a)->title, ((const Src *)b)->title);
}
static int readable(const char *loc) {   /* (not a PDF that Send to Kindle made a KFX of: "NAME.pdf_ASIN.kfx") */
	if (strstr(loc, ".pdf_") || strstr(loc, ".PDF_")) return 0;
	const char *e = strrchr(loc, '.');
	return e && (!strcasecmp(e, ".kfx") || !strcasecmp(e, ".azw") || !strcasecmp(e, ".azw3") || !strcasecmp(e, ".mobi") ||
		     !strcasecmp(e, ".epub"));
}
static void listed(int st, const char *out, void *ctx) {   /* "TITLE \037 PATH \037 THUMB \037 CREDITS \037 LAST" then "\037 PATH" */
	(void)st, (void)ctx;
	listing = 0;
	src_free();
	int cap = 64;
	src = calloc((size_t)cap, sizeof(Src));
	for (const char *p = out ? out : ""; *p;) {
		size_t len = strcspn(p, "\n");
		char *row = strndup(p, len), *f[5] = {0};
		p += len + (p[len] == '\n');
		int n = 0;
		for (char *q = row; n < 5;) {
			f[n++] = q;
			char *x = strchr(q, '\037');
			if (!x) break;
			*x = 0, q = x + 1;
		}
		const char *loc = n >= 2 ? f[1] : "";
		int known = 0;
		for (int i = 0; i < nsrc && !known; i++) known = !strcmp(src[i].loc, loc);
		if (!loc[0] || known || !readable(loc) || strstr(loc, "/storytime/")) { free(row); continue; }
		if (nsrc == cap) cap *= 2, src = realloc(src, (size_t)cap * sizeof(Src));
		Src *s = &src[nsrc++];
		memset(s, 0, sizeof(*s));
		s->loc = strdup(loc);
		if (f[0][0]) {   /* the catalog's */
			s->author = display_author(n >= 4 ? f[3] : "");
			s->title = clean(f[0], s->author);
			int tw, th;
			if (n >= 3 && f[2][0] && image_size(f[2], &tw, &th) == 0) s->thumb = strdup(f[2]);
			s->recent = n >= 5 ? atol(f[4]) : 0;
		} else {   /* a file only: its name */
			const char *base = strrchr(loc, '/');
			char t[300];
			snprintf(t, sizeof(t), "%s", base ? base + 1 : loc);
			char *dot = strrchr(t, '.');
			if (dot) *dot = 0;
			s->author = strdup("");
			s->title = clean(t, "");
			struct stat sb;
			s->recent = stat(loc, &sb) == 0 ? (long)sb.st_mtime : 0;
		}
		char sha[65];
		s->cached = reader_cached(s->loc, sha);
		if (s->cached) {   /* its length, from the Reader's ingest */
			char mp[700], mb[1024];
			snprintf(mp, sizeof(mp), "%s/cache/books/%s/meta", kapps_home, sha);
			if (read_file(mp, mb, sizeof(mb)) > 0) {
				char *w = strstr(mb, "\nwords=");
				if (w) s->words = atoi(w + 7);
			}
		}
		if (s->words > 0 && s->words < 1000) {   /* (too short to learn a voice from: Listening Samples) */
			free(s->loc), free(s->author), free(s->title), free(s->thumb), nsrc--, free(row);
			continue;
		}
		long when = 0;
		if (s->cached && reader_progress(sha, &when) >= 0 && when > s->recent) s->recent = when;
		free(row);
	}
	qsort(src, (size_t)nsrc, sizeof(Src), by_recent_src);
	if (top() == &storytime_pick_screen) redraw(RD_FAST);
}
static void list_books(void) {
	char find[1400], cmd[4096];
	reader_find_cmd(find, sizeof(find));
	snprintf(cmd, sizeof(cmd),
		 "{ [ -f /var/local/cc.db ] && sqlite3 -separator \"$(printf '\\037')\" /var/local/cc.db \"SELECT "
		 "replace(replace(p_titles_0_nominal, char(10), ' '), char(31), ' '), p_location, ifnull(p_thumbnail, ''), "
		 "replace(ifnull(j_credits, ''), char(10), ' '), ifnull(p_lastAccess, 0) FROM Entries WHERE %s\" 2>/dev/null; "
		 "%s | while IFS= read -r f; do printf '\\037%%s\\n' \"$f\"; done; }",
		 LIBRARY_WHERE, find);
	listing = 1;
	spawn(cmd, listed, NULL);
}

/* the chosen book (storytime/book: PATH \n TITLE \n AUTHOR \n THUMB), its text made ready by the Reader's ingest */
static void book_save(void) {
	char p[700], b[2000];
	snprintf(p, sizeof(p), "%s/storytime", kapps_home), mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/storytime/book", kapps_home);
	snprintf(b, sizeof(b), "%s\n%s\n%s\n%s\n", book_loc, book_title, book_author, book_thumb);
	write_file(p, b);
}
static void book_set_dir(const char *dir) {
	snprintf(book_dir, sizeof(book_dir), "%s", dir ? dir : "");
	const char *b = dir ? strrchr(dir, '/') : NULL;
	snprintf(book_sha, sizeof(book_sha), "%s", b ? b + 1 : "");
}
static void book_load(void) {
	char p[700], b[2000];
	book_loc[0] = book_title[0] = book_author[0] = book_thumb[0] = 0;
	book_set_dir(NULL);
	snprintf(p, sizeof(p), "%s/storytime/book", kapps_home);
	if (read_file(p, b, sizeof(b)) <= 0) return;
	char *f[4] = {b, "", "", ""};
	for (int k = 1; k < 4; k++) {
		char *nl = strchr(f[k - 1], '\n');
		if (!nl) break;
		*nl = 0, f[k] = nl + 1;
	}
	f[3][strcspn(f[3], "\n")] = 0;
	snprintf(book_loc, sizeof(book_loc), "%s", f[0]), snprintf(book_title, sizeof(book_title), "%s", f[1]);
	snprintf(book_author, sizeof(book_author), "%s", f[2]), snprintf(book_thumb, sizeof(book_thumb), "%s", f[3]);
	char sha[65], dir[700];
	if (!exists(book_loc)) { book_loc[0] = 0; return; }
	if (reader_cached(book_loc, sha)) snprintf(dir, sizeof(dir), "%s/cache/books/%s", kapps_home, sha), book_set_dir(dir);
}
static void cover_load(void) {
	gray_free(&book_cover);
	if (book_thumb[0]) book_cover = image_load(book_thumb, px(84), px(124));
}

static void load_models(void) {   /* cache/models.txt (ID \t NAME \t …), excluding Claude models; selects the last
				   * chosen model, falling back to Gemma 26B, then the server's "default" */
	char p[600], b[4096];
	nmodels = 0;
	snprintf(p, sizeof(p), "%s/cache/models.txt", kapps_home);
	if (read_file(p, b, sizeof(b)) > 0)
		for (char *sv, *l = strtok_r(b, "\n", &sv); l && nmodels < 12; l = strtok_r(NULL, "\n", &sv)) {
			char *f[3];
			if (split(l, f, 3) < 2 || llm_is_claude(f[0])) continue;
			snprintf(models[nmodels][0], 80, "%s", f[0]), snprintf(models[nmodels][1], 80, "%s", f[1]);
			nmodels++;
		}
	if (!nmodels) snprintf(models[0][0], 80, "default"), snprintf(models[0][1], 80, "The server's default"), nmodels = 1;
	char want[80] = "";
	snprintf(p, sizeof(p), "%s/storytime/model", kapps_home);
	if (read_file(p, want, sizeof(want)) > 0) want[strcspn(want, "\n")] = 0;
	model_i = -1;
	for (int i = 0; i < nmodels && model_i < 0; i++)
		if (want[0] && !strcmp(models[i][0], want)) model_i = i;
	for (int i = 0; i < nmodels && model_i < 0; i++)   /* (none chosen, or the one chosen is gone from the list) */
		if (!strncmp(models[i][0], "gemma-4-26b", 11)) model_i = i;
	for (int i = 0; i < nmodels && model_i < 0; i++)
		if (!strcmp(models[i][0], "default")) model_i = i;
	if (model_i < 0) model_i = 0;
}

enum { HOT_BOOK = 1, HOT_LEN0 = 100, HOT_MODEL = 200, HOT_GO, HOT_KIND0 = 300, HOT_STYLE = 400 };   /* (KIND0 + 1 must not be STYLE) */
static void pick_ready(const char *dir, const char *title);
static void pick_failed(const char *why);
extern Screen storytime_model_screen;
static void go_button(double y, const char *label, int ready) {
	if (ready) { button(HOT_GO, MARGIN, y, DW - 2 * MARGIN, 96, label, 1); return; }
	round_rect(MARGIN, y, DW - 2 * MARGIN, 96, 16, WHITE);
	round_frame(MARGIN, y, DW - 2 * MARGIN, 96, 16, 2.5, GRAY);
	text_box(SANS, 13, MARGIN, y, DW - 2 * MARGIN, 96, CENTRE, GRAY, label);
	hot(HOT_GO, MARGIN, y, DW - 2 * MARGIN, 96, 16);
}
static void style_path(const char *name, char *o, size_t n) { snprintf(o, n, "%s/storytime/styles/%s.jpg", kapps_home, name); }
static const int LENS[3] = {30, 60, 90};
/* Default story length in minutes (config/storytime.conf minutes=, configured via Apps › hold Storytime) */
int storytime_minutes(void) {
	char p[700];
	cfg_path(p, sizeof(p), "storytime.conf");
	long n = cfg_int(p, "minutes", 30);
	return n == 60 || n == 90 ? (int)n : 30;
}
void storytime_set_minutes(int n) {
	char p[700];
	snprintf(p, sizeof(p), "%s/config", kapps_home);
	mkdir(p, 0755);
	cfg_path(p, sizeof(p), "storytime.conf");
	cfg_seti(p, "minutes", n);
}
#define CARD_Y (HEADER_H + 66)
#define CARD_H 148.0
static void new_draw(void) {
	clear_screen(WHITE);
	header("New", NULL, 0);
	text_box(SEMI, 9, MARGIN, HEADER_H + 20, DW - 2 * MARGIN, 40, LEFT, DARK, "IN THE WORLD OF");
	double y = CARD_Y, tx = MARGIN + 110, tw = DW - MARGIN - tx - 20;
	round_frame(MARGIN, y, DW - 2 * MARGIN, CARD_H, 16, 2.5, BLACK);
	const char *prep = reader_preparing();
	if (book_loc[0]) {
		double cx = MARGIN + 16, cy = y + 12;
		if (book_cover.px) image_draw(&book_cover, (int)(X(cx) + 0.5), (int)(Y(cy) + 0.5)),
				   round_frame(cx - 1, cy - 1, book_cover.w / U + 2, book_cover.h / U + 2, 2, 1.2, BLACK);
		else {
			char l[8];
			const char *t = book_title;
			utf8_decode(&t);
			snprintf(l, sizeof(l), "%.*s", (int)(t - book_title), book_title);
			round_frame(cx, cy, 84, 124, 6, 2, BLACK), text_box(SERIF, 26, cx, cy, 84, 124, CENTRE, BLACK, l);
		}
		text_wrap(SEMI, 14, tx, y + 14, tw, 2, 0, LEFT, BLACK, book_title);
		char a[200];
		snprintf(a, sizeof(a), "%s", book_author);
		fit_text(a, sizeof(a), SANS, 10, tw);
		text_box(SANS, 10, tx, y + 92, tw, 36, LEFT, DARK, a);
	} else
		text_box(SANS, 13, MARGIN + 30, y, DW - 2 * MARGIN - 60, CARD_H, LEFT, BLACK, "Choose a book");
	text_box(SANS, 16, DW - MARGIN - 50, y, 36, CARD_H, CENTRE, BLACK, "›");
	hot(HOT_BOOK, MARGIN, y, DW - 2 * MARGIN, CARD_H, 16);
	y += CARD_H + 10;
	if (prep) text_box(SANS, 10, MARGIN, y, DW - 2 * MARGIN, 36, LEFT, DARK, prep);
	else if (pick_note[0]) text_box(SANS, 10, MARGIN, y, DW - 2 * MARGIN, 36, LEFT, BLACK, pick_note);
	y += 56;
	/* mode toggle: write a new story in the book's world, or illustrate passages from the book */
	static const char *const KINDS[2] = {"A new story", "Illustrations"};
	double kw = (DW - 2 * MARGIN) / 2;
	round_frame(MARGIN, y, DW - 2 * MARGIN, 72, 36, 2.5, BLACK);
	for (int k = 0; k < 2; k++) {
		double x = MARGIN + k * kw;
		if (k == new_kind) round_rect(x + 4, y + 4, kw - 8, 64, 32, BLACK);
		text_box(k == new_kind ? SEMI : SANS, 12, x, y, kw, 72, CENTRE, k == new_kind ? WHITE : BLACK, KINDS[k]);
		hot(HOT_KIND0 + k, x, y, kw, 72, 32);
	}
	y += 108;
	if (new_kind) {   /* Illustrations: the style (its sample), then Illustrate */
		text_box(SEMI, 9, MARGIN, y, DW - 2 * MARGIN, 40, LEFT, DARK, "DRAWN AS");
		y += 46;
		double ch = 176, sx = MARGIN + 16, sw = 120, sh = 160, lx = sx + sw + 24, lw = DW - MARGIN - 50 - lx;
		round_frame(MARGIN, y, DW - 2 * MARGIN, ch, 16, 2.5, BLACK);
		if (style_thumb.px) {
			double iw = style_thumb.w / U, ih = style_thumb.h / U;
			image_draw(&style_thumb, (int)(X(sx + (sw - iw) / 2) + 0.5), (int)(Y(y + 8 + (sh - ih) / 2) + 0.5));
		} else if (!new_style[0] && book_cover.px) {   /* (suited to the book: the book's cover) */
			image_draw(&book_cover, (int)(X(sx + (sw - book_cover.w / U) / 2) + 0.5), (int)(Y(y + 8 + (sh - book_cover.h / U) / 2) + 0.5));
		} else {
			round_frame(sx, y + 8, sw, sh, 6, 1.5, GRAY);
			text_box(SERIF_I, 20, sx, y + 8, sw, sh, CENTRE, GRAY, "Aa");
		}
		text_wrap(SEMI, 14, lx, y + 30, lw, 2, 0, LEFT, BLACK, style_label(new_style));
		const char *ln = "";
		for (int i = 0; i < nstyles; i++)
			if (!strcmp(styles[i].name, new_style)) ln = styles[i].line;
		if (!new_style[0]) ln = "The agent picks a style for this book";
		text_wrap(SANS, 9.5, lx, y + 100, lw, 2, 0, LEFT, DARK, ln);
		text_box(SANS, 16, DW - MARGIN - 50, y, 36, ch, CENTRE, BLACK, "›");
		hot(HOT_STYLE, MARGIN, y, DW - 2 * MARGIN, ch, 16);
		y += ch + 24;
		text_wrap(SANS, 10, MARGIN, y, DW - 2 * MARGIN, 3, 0, LEFT, DARK,
			  "An agent on ABVStudio reads the book, finds the passages that would make good pictures, and draws as many "
			  "as it finds.");
		go_button(DH - 30 - 96, "Illustrate", book_dir[0] && !prep);
		return;
	}
	text_box(SEMI, 9, MARGIN, y, DW - 2 * MARGIN, 40, LEFT, DARK, "LENGTH (MINUTES OF LISTENING)");
	y += 46;
	double gw = (DW - 2 * MARGIN - 2 * 16) / 3;
	for (int k = 0; k < 3; k++) {
		char l[16];
		snprintf(l, sizeof(l), "%d min", LENS[k]);
		double x = MARGIN + k * (gw + 16);
		if (LENS[k] == minutes) round_rect(x, y, gw, 72, 14, BLACK), text_box(SEMI, 13, x, y, gw, 72, CENTRE, WHITE, l);
		else round_frame(x, y, gw, 72, 14, 2.5, BLACK), text_box(SANS, 13, x, y, gw, 72, CENTRE, BLACK, l);
		hot(HOT_LEN0 + k, x, y, gw, 72, 14);
	}
	y += 108;
	text_box(SEMI, 9, MARGIN, y, DW - 2 * MARGIN, 40, LEFT, DARK, "WRITTEN BY");
	y += 46;
	char m[120];
	snprintf(m, sizeof(m), "%s", models[model_i][1]);
	fit_text(m, sizeof(m), SANS, 13, DW - 2 * MARGIN - (nmodels > 1 ? 66 : 36));
	round_frame(MARGIN, y, DW - 2 * MARGIN, 68, 14, 2.5, nmodels > 1 ? BLACK : GRAY);
	text_box(SANS, 13, MARGIN + 20, y, DW - 2 * MARGIN - (nmodels > 1 ? 66 : 40), 68, LEFT, BLACK, m);
	if (nmodels > 1) {
		text_box(SANS, 16, DW - MARGIN - 46, y, 32, 68, CENTRE, BLACK, "›");
		hot(HOT_MODEL, MARGIN, y, DW - 2 * MARGIN, 68, 14);
	}
	y += 96;
	go_button(y, "Surprise me", book_dir[0] && !prep);
}
static void submit(void) {
	if (!book_loc[0]) {
		snprintf(pick_note, sizeof(pick_note), "Choose a book first.");
		redraw(RD_FAST);
		return;
	}
	if (reader_preparing()) {
		snprintf(pick_note, sizeof(pick_note), "Still preparing the book — try again in a moment.");
		redraw(RD_FAST);
		return;
	}
	if (!book_dir[0]) {
		pick_note[0] = 0;
		reader_prepare(book_loc, book_title, pick_ready, pick_failed);
		redraw(RD_FAST);
		return;
	}
	char id[40], p[700], body[3000];
	snprintf(id, sizeof(id), "%08lx%08lx", (unsigned long)time(NULL), (unsigned long)(rand() ^ ((long)now_ms() << 8)));
	char mk[800];
	snprintf(mk, sizeof(mk), "%s/storytime", kapps_home), mkdir(mk, 0755);
	snprintf(p, sizeof(p), "%s/storytime/requests", kapps_home), mkdir(p, 0755);
	if (new_kind)   /* Illustrations: kind=booklet, the style (the agent decides how many pictures) */
		snprintf(body, sizeof(body), "id=%s\nkind=booklet\nbook=%s\ndir=%s\nstyle=%s\nmodel=%s\nbook_title=%s\nauthor=%s\ncreated=%ld\n",
			 id, book_sha, book_dir, new_style, models[model_i][0], book_title, book_author, (long)time(NULL));
	else
		snprintf(body, sizeof(body), "id=%s\nbook=%s\ndir=%s\nminutes=%d\nmodel=%s\nbook_title=%s\nauthor=%s\ncreated=%ld\n", id,
			 book_sha, book_dir, minutes, models[model_i][0], book_title, book_author, (long)time(NULL));
	snprintf(p, sizeof(p), "%s/storytime/requests/%s.req", kapps_home, id);
	write_file(p, body);
	snprintf(p, sizeof(p), "%s/storytime/model", kapps_home);
	write_file(p, models[model_i][0]);
	if (new_kind) logm("storytime: asked for illustrations of %s (%s): %s", book_title, new_style[0] ? new_style : "suited", id);
	else logm("storytime: asked for %d min after %s (%s): %s", minutes, book_title, models[model_i][0], id);
	if (tab != new_kind) {   /* (the shelf it lands on) */
		tab = new_kind, page = 0;
		snprintf(p, sizeof(p), "%s/storytime/tab", kapps_home), write_file(p, tab ? "1" : "0");
	}
	pop();
	load();
	synced_at = -1e12;
	sync_now();
	redraw(RD_FAST);
}
static void new_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_BACK) { pop(); return; }
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BOOK) { push(&storytime_pick_screen); return; }
	if (e->hot == HOT_STYLE) { push(&storytime_style_screen); return; }
	if (e->hot >= HOT_KIND0 && e->hot < HOT_KIND0 + 2) {
		char p[600];
		new_kind = e->hot - HOT_KIND0;
		snprintf(p, sizeof(p), "%s/storytime/new_kind", kapps_home), write_file(p, new_kind ? "1" : "0");
		redraw(RD_FULL);
		return;
	}
	if (e->hot >= HOT_LEN0 && e->hot < HOT_LEN0 + 3) minutes = LENS[e->hot - HOT_LEN0];
	else if (e->hot == HOT_MODEL && nmodels > 1) { push(&storytime_model_screen); return; }
	else if (e->hot == HOT_GO) { submit(); return; }
	else return;
	redraw(RD_FAST);
}
static int prep_shown;
static void new_tick(void) {   /* the Reader's ingest of the chosen book: its line, then Surprise me */
	int p = reader_preparing() != NULL;
	if (p != prep_shown && !redraw_pending()) redraw(RD_FAST);
	prep_shown = p;
}
static void style_thumb_load(void) {
	char p[600];
	gray_free(&style_thumb);
	if (!new_style[0]) return;
	style_path(new_style, p, sizeof(p));
	if (exists(p)) style_thumb = image_load(p, px(120), px(160));
}
static void new_enter(void) {
	char p[600], b[40] = "";
	pick_note[0] = 0;
	minutes = storytime_minutes();
	book_load();
	if (book_loc[0] && !book_dir[0] && !reader_preparing()) reader_prepare(book_loc, book_title, pick_ready, pick_failed);
	cover_load();
	agent_models_refresh();   /* (the server's list as it is now: here by the next look, the one kept until then) */
	load_models();
	load_styles();
	snprintf(p, sizeof(p), "%s/storytime/new_kind", kapps_home);
	new_kind = read_file(p, b, sizeof(b)) > 0 && b[0] == '1';
	snprintf(p, sizeof(p), "%s/storytime/style", kapps_home), b[0] = 0;
	if (read_file(p, b, sizeof(b)) > 0) b[strcspn(b, "\n")] = 0;
	snprintf(new_style, sizeof(new_style), "%s", b);
	style_thumb_load();
}
static void new_resume(void) { cover_load(), style_thumb_load(); }
static void new_leave(void) { gray_free(&book_cover), gray_free(&style_thumb); }
Screen storytime_new_screen = {.name = "storytime-new", .enter = new_enter, .draw = new_draw, .event = new_event,
			       .tick = new_tick, .resume = new_resume, .leave = new_leave};

/* ---- the model picker ------------------------------------------------------------------------------------------- */
enum { HOT_MOD0 = 100 };
static void model_draw(void) {
	clear_screen(WHITE);
	header("Written by", NULL, 0);
	double y = HEADER_H + 12;
	for (int i = 0; i < nmodels && y + 76 < DH - 20; i++)
		y = setting_check(y, HOT_MOD0 + i, models[i][1], i == model_i);
}
static void model_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot >= HOT_MOD0 && e->hot < HOT_MOD0 + nmodels) {
		char p[700];
		model_i = e->hot - HOT_MOD0;
		snprintf(p, sizeof(p), "%s/storytime", kapps_home), mkdir(p, 0755);
		snprintf(p, sizeof(p), "%s/storytime/model", kapps_home);
		write_file(p, models[model_i][0]);
		pop();
		redraw(RD_FAST);
	}
}
Screen storytime_model_screen = {.name = "storytime-model", .draw = model_draw, .event = model_event};

/* ---- the book picker -------------------------------------------------------------------------------------------- */
enum { HOT_SRC0 = 100 };
#define PROW_H 116.0
#define PLIST_Y (HEADER_H + 14)
#define PPAGER_Y (DH - 70)
#define PER_PPAGE ((int)((PPAGER_Y - PLIST_Y) / PROW_H))
static Gray *pcov;   /* this page's covers */
static int pcov_page = -1, pcov_n;
static void pcov_free(void) {
	for (int i = 0; i < pcov_n; i++) gray_free(&pcov[i]);
	free(pcov), pcov = NULL, pcov_n = 0, pcov_page = -1;
}
static int spages(void) { return nsrc ? (nsrc + PER_PPAGE - 1) / PER_PPAGE : 1; }
static void pick_draw(void) {
	clear_screen(WHITE);
	header("Choose a book", NULL, 0);
	if (listing && !nsrc) { text_box(SANS, 12, MARGIN, PLIST_Y + 40, DW - 2 * MARGIN, 50, LEFT, DARK, "Looking for books…"); return; }
	if (!nsrc) {
		text_wrap(SANS, 12, MARGIN, PLIST_Y + 40, DW - 2 * MARGIN, 6, 0, LEFT, DARK,
			  "No books our Reader can read: send one with Send to Kindle, or copy an EPUB to the books folder.");
		return;
	}
	if (spage >= spages()) spage = spages() - 1;
	if (pcov_page != spage) {
		pcov_free();
		pcov_n = PER_PPAGE, pcov = calloc((size_t)pcov_n, sizeof(Gray)), pcov_page = spage;
		for (int k = 0; k < pcov_n; k++) {
			int i = spage * PER_PPAGE + k;
			if (i < nsrc && src[i].thumb) pcov[k] = image_load(src[i].thumb, px(64), px(94));
		}
	}
	double y = PLIST_Y;
	for (int k = 0; k < PER_PPAGE; k++, y += PROW_H) {
		int i = spage * PER_PPAGE + k;
		if (i >= nsrc) break;
		const Src *s = &src[i];
		double cx = MARGIN, cy = y + 10, tx = MARGIN + 88, tw = DW - MARGIN - tx;
		if (pcov[k].px) image_draw(&pcov[k], (int)(X(cx) + 0.5), (int)(Y(cy) + 0.5)),
				round_frame(cx - 1, cy - 1, pcov[k].w / U + 2, pcov[k].h / U + 2, 2, 1.2, BLACK);
		else {   /* no cover: a card with its first letter */
			char l[8] = "";
			const char *t = s->title;
			unsigned cp = utf8_decode(&t);
			snprintf(l, sizeof(l), "%.*s", (int)(t - s->title), s->title);
			(void)cp;
			round_frame(cx, cy, 64, 94, 5, 2, BLACK), text_box(SERIF, 20, cx, cy, 64, 94, CENTRE, BLACK, l);
		}
		int on = !strcmp(s->loc, book_loc);
		char t[300], a[240];
		snprintf(t, sizeof(t), "%s", s->title);
		fit_text(t, sizeof(t), on ? BOLD : SEMI, 12, tw);
		text_box(on ? BOLD : SEMI, 12, tx, y + 12, tw, 44, LEFT, BLACK, t);
		char len[40] = "";
		if (s->words >= 1000) snprintf(len, sizeof(len), "%dk words", (s->words + 500) / 1000);
		else if (s->words > 0) snprintf(len, sizeof(len), "%d words", s->words);
		snprintf(a, sizeof(a), "%s%s%s", s->author, s->author[0] && len[0] ? " · " : "", len);
		fit_text(a, sizeof(a), SANS, 9.5, tw);
		text_box(SANS, 9.5, tx, y + 56, tw, 34, LEFT, DARK, a);
		hot_shape(HOT_SRC0 + i, MARGIN - 10, y + 2, DW - 2 * MARGIN + 20, PROW_H - 6, tx - 10, y + 6, tw + 20, PROW_H - 14, 10);   /* (the text, not the thumbnail) */
		hline(MARGIN, DW - MARGIN, y + PROW_H - 2, 1, LIGHT);
	}
	if (spages() > 1) pager(PPAGER_Y, spage, spages());
}
static void pick_failed(const char *why) {
	snprintf(pick_note, sizeof(pick_note), "Can't use that one: %s", why && *why ? why : "the Reader can't read it");
	book_set_dir(NULL), book_loc[0] = 0;
	if (top() == &storytime_new_screen) redraw(RD_FAST);
}
static void pick_ready(const char *dir, const char *title) {
	(void)title;
	book_set_dir(dir);
	pick_note[0] = 0;
	logm("storytime: book ready: %s (%s)", book_title, dir);
	if (top() == &storytime_new_screen) redraw(RD_FAST);
}
static void pick(int i) {
	const Src *s = &src[i];
	snprintf(book_loc, sizeof(book_loc), "%s", s->loc), snprintf(book_title, sizeof(book_title), "%s", s->title);
	snprintf(book_author, sizeof(book_author), "%s", s->author), snprintf(book_thumb, sizeof(book_thumb), "%s", s->thumb ? s->thumb : "");
	book_set_dir(NULL);
	pick_note[0] = 0;
	book_save();
	pop();
	reader_prepare(book_loc, book_title, pick_ready, pick_failed);   /* (cached already: ready at once) */
}
static void pick_event(const Ev *e) {
	int n = spages();
	if (pager_event(e, &spage, n, PG_WRAP | PG_POP)) return;
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot >= HOT_SRC0 && e->hot < HOT_SRC0 + nsrc) pick(e->hot - HOT_SRC0);
}
static void pick_enter(void) {
	spage = 0;
	pcov_free();
	unsigned m = spawn_mark();
	list_books();
	ui_run_since(m, 1500);   /* (the list, before the first draw if it's quick) */
}
static void pick_leave(void) { pcov_free(); }
Screen storytime_pick_screen = {.name = "storytime-pick", .enter = pick_enter, .draw = pick_draw, .event = pick_event,
				.leave = pick_leave};

/* ---- Choose a style (Illustrated): 3-column grid of server style samples, with "Suited to the book" first (using
 * the book's cover); the selected style is framed in black and tapping picks it. ------------------------------------ */
enum { HOT_STY0 = 100 };
#define ST_COLS 3
#define ST_ROWS 2
#define ST_PER (ST_COLS * ST_ROWS)
#define ST_GAP 20.0
#define ST_W ((DW - 2 * MARGIN - (ST_COLS - 1) * ST_GAP) / ST_COLS)
#define ST_IH (ST_W * 4 / 3)   /* a sample: portrait 3:4, as the booklets' pictures */
#define ST_GRID_Y (HEADER_H + 24)
#define ST_ROW_H (ST_IH + 100)   /* (a label of two lines) */
static int stpage;
static Gray stimg[ST_PER];
static int stimg_page = -1;
static void stimg_free(void) {
	for (int k = 0; k < ST_PER; k++) gray_free(&stimg[k]);
	stimg_page = -1;
}
static int nstcells(void) { return nstyles + 1; }   /* (cell 0: suited to the book) */
static int stpages(void) { return (nstcells() + ST_PER - 1) / ST_PER; }
static const char *cell_name(int i) { return i == 0 ? "" : styles[i - 1].name; }
static void style_draw(void) {
	clear_screen(WHITE);
	header("Drawn as", NULL, 0);
	if (stpage >= stpages()) stpage = stpages() - 1;
	if (stimg_page != stpage) {
		stimg_free();
		stimg_page = stpage;
		for (int k = 0; k < ST_PER; k++) {
			int i = stpage * ST_PER + k;
			char p[600];
			if (i >= nstcells()) break;
			if (i == 0) snprintf(p, sizeof(p), "%s", book_thumb);
			else style_path(cell_name(i), p, sizeof(p));
			if (p[0] && exists(p)) stimg[k] = image_load(p, px(ST_W), px(ST_IH));
		}
	}
	for (int k = 0; k < ST_PER; k++) {
		int i = stpage * ST_PER + k;
		if (i >= nstcells()) break;
		double x = MARGIN + (k % ST_COLS) * (ST_W + ST_GAP), y = ST_GRID_Y + (k / ST_COLS) * ST_ROW_H;
		int on = !strcmp(cell_name(i), new_style);
		if (stimg[k].px) {
			double iw = stimg[k].w / U, ih = stimg[k].h / U;
			image_draw(&stimg[k], (int)(X(x + (ST_W - iw) / 2) + 0.5), (int)(Y(y + (ST_IH - ih) / 2) + 0.5));
		} else {   /* (no sample yet) */
			round_frame(x, y, ST_W, ST_IH, 6, 1.5, GRAY);
			Words w;
			words_fit(&w, SERIF_I, 13, 9, ST_W - 24, ST_IH * 0.6, 3, i == 0 ? "The agent's choice" : style_label(cell_name(i)));
			words_draw(&w, SERIF_I, x + 12, y + ST_IH / 2 - w.n * line_h(SERIF_I, w.pt) / 2, ST_W - 24, CENTRE, DARK);
		}
		if (on) round_frame(x - 6, y - 6, ST_W + 12, ST_IH + 12, 8, 5, BLACK);
		Words l;
		words_fit(&l, on ? SEMI : SANS, 10.5, 8, ST_W, line_h(SEMI, 10.5) * 2, 2, i == 0 ? "Suited to the book" : style_label(cell_name(i)));
		words_draw(&l, on ? SEMI : SANS, x, y + ST_IH + 12, ST_W, CENTRE, BLACK);
		hot_shape(HOT_STY0 + i, x - 6, y - 6, ST_W + 12, ST_ROW_H - 8, x - 6, y + ST_IH + 8, ST_W + 12, line_h(SEMI, 10.5) * 2 + 8, 8);   /* (its name, not the sample) */
	}
	if (stpages() > 1) pager(DH - 74, stpage, stpages());
}
static void style_event(const Ev *e) {
	int n = stpages();
	if (e->type == EV_TAP && e->hot == HOT_BACK) { pop(); return; }
	if (e->type == EV_SWIPE || e->type == EV_KEY) {
		int d = e->type == EV_KEY ? (!strcmp(e->key, "pageup") ? -1 : 1) : e->dir == 'l' || e->dir == 'u' ? 1 : -1;
		if (stpage + d >= 0 && stpage + d < n) stpage += d, redraw(RD_FULL);
		return;
	}
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_PREV || e->hot == HOT_NEXT) { stpage = (stpage + (e->hot == HOT_PREV ? -1 : 1) + n) % n; redraw(RD_FULL); return; }
	if (e->hot >= HOT_STY0 && e->hot < HOT_STY0 + nstcells()) {
		char p[600];
		snprintf(new_style, sizeof(new_style), "%s", cell_name(e->hot - HOT_STY0));
		snprintf(p, sizeof(p), "%s/storytime/style", kapps_home), write_file(p, new_style);
		pop();
	}
}
static void style_enter(void) {
	load_styles();
	stpage = 0, stimg_free();
	for (int i = 0; i < nstcells(); i++)   /* (the page with the chosen one) */
		if (!strcmp(cell_name(i), new_style)) stpage = i / ST_PER;
}
static void style_leave(void) { stimg_free(); }
Screen storytime_style_screen = {.name = "storytime-style", .enter = style_enter, .draw = style_draw, .event = style_event,
				 .leave = style_leave};

/* ---- Illustrated booklet viewer: shows the cover followed by each picture full-screen (GC16), with top ✕/Delete
 * buttons and a footer bar (‹, N / M, Caption, ›). Left/right-third taps or swipes turn pages; middle taps toggle
 * chrome. Caption opens a card over the footer with the caption, chapter/who/place, and source passage; any tap
 * closes it. --------------------------------------------------------------------------------------------------------- */
enum { HOT_V_PREV = 1, HOT_V_NEXT, HOT_V_CAP, HOT_V_DEL, HOT_V_CLOSE };
typedef struct { int n; char chapter[160], who[200], place[120], caption[400]; char *passage; } Pic;
static Pic *pics;
static int npics, vpage, has_cover, chrome = 1, cap_on, v_arm;
static Gray vimg;
static char vdir[440], vid[40];
static void unesc_tsv(char *s) {   /* \n \t \\ → as they are */
	int k = 0;
	for (int i = 0; s[i]; i++)
		if (s[i] == '\\' && s[i + 1]) i++, s[k++] = s[i] == 'n' ? '\n' : s[i] == 't' ? '\t' : s[i];
		else s[k++] = s[i];
	s[k] = 0;
}
static void pics_free(void) {
	for (int i = 0; i < npics; i++) free(pics[i].passage);
	free(pics), pics = NULL, npics = 0;
}
static void pics_load(void) {   /* pictures.tsv: n chapter para_from para_to chapter_title who place caption passage */
	char p[600];
	pics_free();
	snprintf(p, sizeof(p), "%s/pictures.tsv", vdir);
	static char b[256 * 1024];
	if (read_file(p, b, sizeof(b)) <= 0) return;
	int cap = 16;
	pics = calloc((size_t)cap, sizeof(Pic));
	for (char *sv, *l = strtok_r(b, "\n", &sv); l && pics; l = strtok_r(NULL, "\n", &sv)) {
		char *f[9];
		if (split(l, f, 9) < 9 || atoi(f[0]) <= 0) continue;
		if (npics == cap) cap *= 2, pics = realloc(pics, (size_t)cap * sizeof(Pic));
		Pic *q = &pics[npics++];
		memset(q, 0, sizeof(*q));
		q->n = atoi(f[0]);
		field(q->chapter, sizeof(q->chapter), f[4]), field(q->who, sizeof(q->who), f[5]);
		field(q->place, sizeof(q->place), f[6]), field(q->caption, sizeof(q->caption), f[7]);
		unesc_tsv(q->caption);
		q->passage = strdup(strcmp(f[8], "-") ? f[8] : "");
		if (q->passage) unesc_tsv(q->passage);
	}
}
static int vpages(void) { return has_cover + npics; }
static void vimg_load(void) {
	char p[600];
	gray_free(&vimg);
	if (has_cover && vpage == 0) snprintf(p, sizeof(p), "%s/cover.jpg", vdir);
	else snprintf(p, sizeof(p), "%s/%d.jpg", vdir, pics[vpage - has_cover].n);
	if (exists(p)) vimg = image_load(p, px(DW), px(DH));
}
static void bar_button(int id, double x, double y, double w, double h, const char *label) {   /* white, on the picture */
	round_rect(x, y, w, h, h / 2, WHITE);
	round_frame(x, y, w, h, h / 2, 2.5, BLACK);
	text_box(SEMI, 12, x, y, w, h, CENTRE, BLACK, label);
	hot(id, x, y, w, h, h / 2);
}
static void caption_card(void) {
	const Story *c = cur();
	double x = MARGIN, w = DW - 2 * MARGIN, iw = w - 56, bottom = DH - 124, top_min = HEADER_H + 40;
	char meta[480] = "", head[480] = "";
	const char *passage = "";
	if (has_cover && vpage == 0) {   /* the cover: the booklet itself */
		snprintf(head, sizeof(head), "%s, illustrated", c && c->btitle[0] ? c->btitle : "A book");
		snprintf(meta, sizeof(meta), "%d picture%s · %s%s%s", npics, npics == 1 ? "" : "s", style_label(c ? c->style : ""),
			 c && c->picmodel[0] ? " · " : "", c ? c->picmodel : "");
	} else {
		const Pic *q = &pics[vpage - has_cover];
		snprintf(head, sizeof(head), "%s", q->caption);
		snprintf(meta, sizeof(meta), "%s%s%s%s%s", q->chapter, q->chapter[0] && q->who[0] ? " · " : "", q->who,
			 (q->chapter[0] || q->who[0]) && q->place[0] ? " · " : "", q->place);
		passage = q->passage ? q->passage : "";
	}
	double hh = head[0] ? text_lines(SEMI, 13, iw, head) * line_h(SEMI, 13) : 0;
	double mh = meta[0] ? text_lines(SANS, 9, iw, meta) * line_h(SANS, 9) + 10 : 0;
	double room = bottom - top_min - 56 - hh - mh - 24;
	int plines = passage[0] ? text_lines(SERIF_I, 11, iw, passage) : 0, maxp = (int)(room / line_h(SERIF_I, 11));
	if (plines > maxp) plines = maxp;
	double ph = plines > 0 ? plines * line_h(SERIF_I, 11) + 20 : 0, h = 28 + hh + mh + ph + 28, y = bottom - h;
	round_rect(x, y, w, h, 20, WHITE);
	round_frame(x, y, w, h, 20, 3, BLACK);
	double ty = y + 28;
	if (head[0]) ty = text_wrap(SEMI, 13, x + 28, ty, iw, 0, 0, LEFT, BLACK, head);
	if (meta[0]) ty = text_wrap(SANS, 9, x + 28, ty + 6, iw, 0, 0, LEFT, DARK, meta) + 4;
	if (plines > 0) text_wrap(SERIF_I, 11, x + 28, ty + 16, iw, plines, 0, LEFT, BLACK, passage);
}
static void view_draw(void) {
	clear_screen(WHITE);
	if (!vpages()) {
		header("Illustrations", NULL, 0);
		text_box(SANS, 12, MARGIN, HEADER_H + 40, DW - 2 * MARGIN, 50, LEFT, DARK, "This booklet has no pictures.");
		return;
	}
	if (vimg.px) image_draw(&vimg, (int)((X(DW) - X(0) - vimg.w) / 2 + X(0)), (int)((Y(DH) - Y(0) - vimg.h) / 2 + Y(0)));
	else text_box(SANS, 12, MARGIN, DH / 2 - 25, DW - 2 * MARGIN, 50, CENTRE, DARK, "This picture is missing.");
	if (!chrome && !cap_on) return;
	/* ✕ and Delete at the top */
	disc(56, 56, 36, WHITE), round_frame(20, 20, 72, 72, 36, 2.5, BLACK);
	line(44, 44, 68, 68, 5, BLACK), line(68, 44, 44, 68, 5, BLACK);
	hot(HOT_V_CLOSE, 12, 12, 88, 88, 44);
	double dw = text_w(SEMI, 12, v_arm ? "Delete?" : "Delete") + 48;
	bar_button(HOT_V_DEL, DW - MARGIN - dw, 24, dw, 64, v_arm ? "Delete?" : "Delete");
	/* the bar at the foot: ‹  N / M  Caption  › */
	double by = DH - 104, bh = 76;
	bar_button(HOT_V_PREV, MARGIN, by, 96, bh, "");   /* (chevrons drawn: the font's ‹ › are small) */
	bar_button(HOT_V_NEXT, DW - MARGIN - 96, by, 96, bh, "");
	for (int k = 0; k < 2; k++) {
		double cx = k ? DW - MARGIN - 48 : MARGIN + 48, cy = by + bh / 2, d = k ? 7 : -7;
		int g = (k ? vpage < vpages() - 1 : vpage > 0) ? BLACK : LIGHT;
		line(cx - d, cy - 15, cx + d, cy, 5, g), line(cx + d, cy, cx - d, cy + 15, 5, g);
	}
	char n[32];
	if (has_cover && vpage == 0) snprintf(n, sizeof(n), "Cover");
	else snprintf(n, sizeof(n), "%d / %d", vpage - has_cover + 1, npics);
	double cw = 220, nw = text_w(SEMI, 11, n) + 40, mid = (DW - (nw + 16 + cw)) / 2;
	round_rect(mid, by + 8, nw, bh - 16, (bh - 16) / 2, WHITE), round_frame(mid, by + 8, nw, bh - 16, (bh - 16) / 2, 1.5, GRAY);
	text_box(SEMI, 11, mid, by + 8, nw, bh - 16, CENTRE, BLACK, n);
	bar_button(HOT_V_CAP, mid + nw + 16, by, cw, bh, cap_on ? "Hide" : "Caption");
	if (cap_on) caption_card();
}
static void turn(int d) {
	if (vpage + d < 0 || vpage + d >= vpages()) return;
	vpage += d, v_arm = 0;
	vimg_load();
	redraw(RD_FULL);
}
static void delete_booklet(void) {   /* here only: its folder (the server keeps it; deleted/ID: not fetched again) */
	char p[700];
	logm("storytime: delete booklet %s", vid);
	snprintf(p, sizeof(p), "%s/storytime/deleted", kapps_home), mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/storytime/deleted/%s", kapps_home, vid), write_file(p, "");
	snprintf(p, sizeof(p), "%s/storytime/opened/%s", kapps_home, vid), unlink(p);
	DIR *d = opendir(vdir);
	for (struct dirent *e; d && (e = readdir(d));) {
		if (e->d_name[0] == '.') continue;
		snprintf(p, sizeof(p), "%s/%s", vdir, e->d_name), unlink(p);
	}
	if (d) closedir(d);
	rmdir(vdir);
}
static void view_event(const Ev *e) {
	if (e->type == EV_SWIPE) {
		if (e->dir == 'l' || e->dir == 'u') turn(1);
		else if (e->dir == 'r' || e->dir == 'd') turn(-1);
		return;
	}
	if (e->type == EV_KEY) { turn(!strcmp(e->key, "pageup") ? -1 : 1); return; }
	if (e->type != EV_TAP) return;
	if (cap_on && e->hot != HOT_V_PREV && e->hot != HOT_V_NEXT) { cap_on = 0, redraw(RD_FULL); return; }   /* (any tap closes it) */
	if (e->hot == HOT_V_CLOSE || e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_V_PREV) { turn(-1); return; }
	if (e->hot == HOT_V_NEXT) { turn(1); return; }
	if (e->hot == HOT_V_CAP) { cap_on = 1, v_arm = 0, redraw(RD_FAST); return; }
	if (e->hot == HOT_V_DEL) {
		if (!v_arm) { v_arm = 1, redraw(RD_FAST); return; }
		delete_booklet();
		pop();
		return;
	}
	if (v_arm) { v_arm = 0, redraw(RD_FAST); return; }
	if (e->x < DW / 3) turn(-1);
	else if (e->x > DW * 2 / 3) turn(1);
	else chrome = !chrome, redraw(RD_FULL);
}
static void view_enter(void) {
	const Story *c = cur();
	vdir[0] = vid[0] = 0;
	if (sel >= 0 && sel < nshelf) {
		snprintf(sel_id, sizeof(sel_id), "%s", shelf[sel].id);
		c = cur();
	}
	if (c) {
		char p[700];
		snprintf(vdir, sizeof(vdir), "%s", c->path), snprintf(vid, sizeof(vid), "%s", c->id);
		snprintf(p, sizeof(p), "%s/storytime/opened", kapps_home), mkdir(p, 0755);
		snprintf(p, sizeof(p), "%s/storytime/opened/%s", kapps_home, c->id), write_file(p, "");
		logm("storytime: view booklet %s (%s)", c->id, c->btitle);
	}
	char cp[600];
	snprintf(cp, sizeof(cp), "%s/cover.jpg", vdir);
	has_cover = vdir[0] && exists(cp);
	pics_load();
	vpage = 0, chrome = 1, cap_on = 0, v_arm = 0;
	if (vpages()) vimg_load();
}
static void view_leave(void) { gray_free(&vimg), pics_free(); }
Screen storytime_view_screen = {.name = "storytime-view", .enter = view_enter, .draw = view_draw, .event = view_event,
				.leave = view_leave};

/* ---- Apps › hold Storytime: per-app settings (RApp.settings) -------------------------------------------------------- */
enum { HOT_SET_LEN0 = SETTING_HOT0 };
double storytime_settings(double y) {
	static const char *const L[] = {"30 min", "60 min", "90 min"};
	int m = storytime_minutes();
	y = setting_section(y, "A NEW STORY");
	y = setting_choice(y, "Length to start with", L, 3, m == 60 ? 1 : m == 90 ? 2 : 0, HOT_SET_LEN0);
	return y;
}
int storytime_settings_tap(const Ev *e) {
	if (e->hot < HOT_SET_LEN0 || e->hot >= HOT_SET_LEN0 + 3) return 0;
	storytime_set_minutes(30 * (e->hot - HOT_SET_LEN0 + 1));
	redraw(RD_FAST);
	return 1;
}
