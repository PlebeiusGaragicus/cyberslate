/*
 * agent_picker.c — Agent content picker (Books, Papers, Articles, Listening) and article cache.
 */
#include "agent_internal.h"

/* ---- choosing a book, a paper or an article --------------------------------------------------------------
 * Three tabs (the Kindle Basic 2024's, bookchat_papers; the user, 2026-12-03: "I want to be able to better sepearate
 * papers and books … perhaps we could search for saved articles that other apps have pulled with the SDK"):
 * Books: Amazon's catalog of your own documents (their titles, the last read first; formats our Reader ingests), then
 * files the catalog doesn't list (reader_find_cmd; without the catalog, the Mac: files). Papers: the ingested arXiv
 * papers (the cache dirs whose meta says kind=paper), the newest first. Articles: what the apps' kit.Library kept to
 * read offline (each app's data folder: library.json, articles/…json), and the articles an app's Ask gave the Agent
 * (cache dirs, kind=article), the newest first, each with its app or site and its date. One picked becomes a paper of
 * the cache as its app's Ask makes it (bookchat_article_cache): its chats are the same. The tab chosen last opens.
 * "No book (just chat)" heads each page when the picker is a chat's Change (not the home's Book chat). */
#define ROW_H 76.0
#define AROW_H 100.0          /* a paper's or an article's row: its title, then its authors or app, and a date */
#define TABS_H 82.0
#define LIST_Y (HEADER_H + 8)
#define PAGER_Y (DH - 74)
enum { HOT_TAB0 = 60, HOT_ROW0 = 100 };
enum { K_BOOK, K_PAPER, K_ARTICLE, K_LISTEN };   /* (K_LISTEN: a recording, PATH its key: podcast:ID, abook:ID; 2026-12-05) */
typedef struct { char *path, *name, *sub, *app, *key; int kind, cached; long when; } Pick;   /* (an article: PATH its kept
	JSON, APP the app's id, KEY its address; CACHED 1: PATH is already its cache dir) */
static Pick *picks;
static int nbook, cbook, bpage, bstate;   /* 0 listing, 1 the list, 2 preparing a book */
static int btab;                          /* the tab: K_BOOK, K_PAPER, K_ARTICLE (kept from one opening to the next) */
static int *bvis, nvis;                   /* the rows of the tab (indices in picks) */
static long listing_gen;   /* (each opening's listing: a late one from an earlier opening is dropped) */
static char bmsg[300], pending[1200];

static int b_tabs(void) { return 1; }
static int b_ntabs(void);
static double b_list_y(void) { return LIST_Y + (b_tabs() ? TABS_H : 0); }
static double b_row_h(void) { return b_tabs() && btab != K_BOOK ? AROW_H : ROW_H; }
static int b_rows(void) { return (int)((PAGER_Y - b_list_y()) / b_row_h()); }   /* picks on a page */
static int b_pages(void) { return nvis ? (nvis + b_rows() - 1) / b_rows() : 1; }
static void b_build(void) {
	free(bvis);
	bvis = malloc((size_t)(nbook ? nbook : 1) * sizeof(int)), nvis = 0;
	for (int i = 0; bvis && i < nbook; i++)
		if (picks[i].kind == (b_tabs() ? btab : K_BOOK)) bvis[nvis++] = i;
	if (bpage >= b_pages()) bpage = b_pages() - 1;
}
static void books_free(void) {
	for (int i = 0; i < nbook; i++) free(picks[i].path), free(picks[i].name), free(picks[i].sub), free(picks[i].app), free(picks[i].key);
	free(picks), free(bvis);
	picks = NULL, bvis = NULL, nbook = cbook = nvis = 0;
}
static Pick *pick_add(const char *path, const char *name, int kind, long when) {
	if (nbook == cbook) cbook = cbook ? cbook * 2 : 64, picks = realloc(picks, cbook * sizeof(Pick));
	Pick *k = &picks[nbook++];
	memset(k, 0, sizeof(*k));
	k->path = strdup(path), k->name = strdup(name), k->kind = kind, k->when = when;
	return k;
}
static int by_when(const void *a, const void *b) {
	long x = ((const Pick *)a)->when, y = ((const Pick *)b)->when;
	return x < y ? 1 : x > y ? -1 : 0;
}
static const char *const MON[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
static void meta_line(const char *b, const char *key, char *o, size_t n) {   /* "key=…" of a cache dir's meta */
	char k[40];
	snprintf(k, sizeof(k), "\n%s=", key);
	const char *t = !strncmp(b, k + 1, strlen(k) - 1) ? b + strlen(k) - 1 : strstr(b, k);
	if (t && t != b + strlen(k) - 1) t += strlen(k);
	snprintf(o, n, "%.*s", t ? (int)strcspn(t, "\n") : 0, t ? t : "");
}
static void scan_papers(void) {   /* the ingested papers, newest first */
	char d[600];
	snprintf(d, sizeof(d), "%s/cache/books", kapps_home);
	DIR *dd = opendir(d);
	struct dirent *de;
	int first = nbook;
	while (dd && (de = readdir(dd))) {
		if (de->d_name[0] == '.') continue;
		char m[900], b[4096];
		snprintf(m, sizeof(m), "%s/%s/meta", d, de->d_name);
		struct stat st;
		if (stat(m, &st) != 0 || read_file(m, b, sizeof(b)) <= 0 || !strstr(b, "\nkind=paper")) continue;
		char title[300], au[300], dir[800], sub[340], when[40];
		meta_line(b, "title", title, sizeof(title));
		meta_line(b, "author", au, sizeof(au));
		snprintf(dir, sizeof(dir), "%s/%s", d, de->d_name);
		char *tt = tex_md_plain(title);   /* ("$\alpha$-Stable" → "α-Stable") */
		Pick *q = pick_add(dir, tt && *tt ? tt : title[0] ? title : de->d_name, K_PAPER, (long)st.st_mtime);
		free(tt);
		struct tm tm;   /* (its authors, the day it was opened: the cache's time) */
		time_t mt = st.st_mtime;
		localtime_r(&mt, &tm);
		snprintf(when, sizeof(when), "%s %d", MON[tm.tm_mon], tm.tm_mday);
		char *c2 = strchr(au, ','), *c1 = c2 ? strchr(c2 + 1, ',') : NULL;
		if (c1) snprintf(c2, sizeof(au) - (size_t)(c2 - au), " et al.");   /* (three or more: the first, et al.) */
		snprintf(sub, sizeof(sub), "%s%s%s", au, au[0] ? " \xc2\xb7 " : "", when);
		q->sub = strdup(sub);
	}
	if (dd) closedir(dd);
	qsort(picks + first, nbook - first, sizeof(Pick), by_when);
}
static long iso_day(const char *iso, char *label, size_t n) {   /* "2024-10-11" → its time, LABEL "Oct 11, 2024"; 0: none */
	int y = 0, m = 0, d = 0, k = sscanf(iso, "%4d-%2d-%2d", &y, &m, &d);
	if (label) label[0] = 0;
	if (k < 2 || m < 1 || m > 12 || y < 1900) return 0;
	if (label) {
		if (k == 3) snprintf(label, n, "%s %d, %d", MON[m - 1], d, y);
		else snprintf(label, n, "%s %d", MON[m - 1], y);
	}
	struct tm tm = {.tm_year = y - 1900, .tm_mon = m - 1, .tm_mday = k == 3 ? d : 1, .tm_hour = 12, .tm_isdst = -1};
	return (long)mktime(&tm);
}
jtok *ag_j_parse(const char *s, int *nt) {   /* all of S's tokens (malloc'd), NULL: not JSON */
	size_t len = strlen(s);
	for (int max = 4096;; max = (int)(len / 2 + 64)) {
		jtok *t = malloc((size_t)max * sizeof(jtok));
		if (!t) return NULL;
		*nt = json_parse(s, len, t, max);
		if (*nt > 0) return t;
		free(t);
		if (*nt != -2 || max >= (int)(len / 2 + 64)) return NULL;
	}
}
/* the articles the apps kept (kit.Library: DATA/library.json's posts with "kept"), then those an app's Ask gave the
 * Agent that no library lists (cache/books/article-*), newest first */
static void scan_articles(void) {
	int first = nbook;
	DIR *dd = opendir(kapps_home);
	struct dirent *de;
	while (dd && (de = readdir(dd))) {
		if (de->d_name[0] == '.' || strlen(de->d_name) > 60) continue;
		char ad[700], m[800];
		snprintf(ad, sizeof(ad), "%s/%s", kapps_home, de->d_name);
		snprintf(m, sizeof(m), "%s/.pyapp", ad);   /* (an app's data folder: pyapp.c's mark) */
		if (!exists(m)) continue;
		snprintf(m, sizeof(m), "%s/library.json", ad);
		char *all = ag_slurp(m, 16 << 20);
		int nt = 0;
		jtok *t = all ? ag_j_parse(all, &nt) : NULL;
		int ps = t && t[0].type == J_OBJ ? json_get(all, t, 0, "posts") : -1;
		char site[120] = "";
		int si = t && t[0].type == J_OBJ ? json_get(all, t, 0, "site") : -1;
		if (si >= 0 && t[si].type == J_STR) json_str(all, t, si, site, sizeof(site));
		const char *app = pyapp_name(de->d_name);
		if (!app || !*app) app = site[0] ? site : de->d_name;
		for (int i = 0; ps >= 0 && t[ps].type == J_ARR && i < t[ps].size; i++) {
			int p = json_at(t, ps, i), k;
			if (p < 0 || t[p].type != J_OBJ) continue;
			char kept[200] = "", url[600] = "", title[300] = "", date[40] = "", dl[40], sub[300], f[1000];
			if ((k = json_get(all, t, p, "kept")) >= 0 && t[k].type == J_STR) json_str(all, t, k, kept, sizeof(kept));
			if ((k = json_get(all, t, p, "url")) >= 0 && t[k].type == J_STR) json_str(all, t, k, url, sizeof(url));
			if ((k = json_get(all, t, p, "title")) >= 0 && t[k].type == J_STR) json_str(all, t, k, title, sizeof(title));
			if ((k = json_get(all, t, p, "date")) >= 0 && t[k].type == J_STR) json_str(all, t, k, date, sizeof(date));
			long mins = (k = json_get(all, t, p, "minutes")) >= 0 ? json_int(all, t, k) : 0;
			if (!kept[0] || kept[0] == '/' || strstr(kept, "..") || !url[0]) continue;   /* (kept, in its own folder) */
			snprintf(f, sizeof(f), "%s/%s", ad, kept);
			struct stat st;
			if (stat(f, &st) != 0) continue;
			for (char *c = title; *c; c++) if (*c == '\n' || *c == '\t' || *c == '\r') *c = ' ';
			long when = iso_day(date, dl, sizeof(dl));
			int n = snprintf(sub, sizeof(sub), "%s", app);
			if (dl[0]) n += snprintf(sub + n, sizeof(sub) - n, " \xc2\xb7 %s", dl);
			if (mins > 0 && n < (int)sizeof(sub)) snprintf(sub + n, sizeof(sub) - n, " \xc2\xb7 %ld min", mins);
			Pick *q = pick_add(f, title[0] ? title : url, K_ARTICLE, when ? when : (long)st.st_mtime);
			q->sub = strdup(sub), q->app = strdup(de->d_name), q->key = strdup(url);
		}
		free(t), free(all);
	}
	if (dd) closedir(dd);
	int libs = nbook;
	char d[600];
	snprintf(d, sizeof(d), "%s/cache/books", kapps_home);
	dd = opendir(d);
	while (dd && (de = readdir(dd))) {
		if (strncmp(de->d_name, "article-", 8)) continue;
		char m[900], b[4096], title[300], app[80], src[600], sub[300];
		snprintf(m, sizeof(m), "%s/%s/meta", d, de->d_name);
		struct stat st;
		if (stat(m, &st) != 0 || read_file(m, b, sizeof(b)) <= 0 || !strstr(b, "\nkind=article")) continue;
		meta_line(b, "title", title, sizeof(title));
		meta_line(b, "app", app, sizeof(app));
		meta_line(b, "source", src, sizeof(src));
		int dup = 0;
		for (int i = first; i < libs && !dup; i++) dup = src[0] && !strcmp(picks[i].app, app) && !strcmp(picks[i].key, src);
		if (dup) continue;
		const char *an = pyapp_name(app);
		snprintf(sub, sizeof(sub), "%s \xc2\xb7 asked about", an && *an ? an : app[0] ? app : "An app");
		char dir[800];
		snprintf(dir, sizeof(dir), "%s/%s", d, de->d_name);
		Pick *q = pick_add(dir, title[0] ? title : "Article", K_ARTICLE, (long)st.st_mtime);
		q->sub = strdup(sub), q->cached = 1;
	}
	if (dd) closedir(dd);
	qsort(picks + first, nbook - first, sizeof(Pick), by_when);
}
static int ingestible(const char *path) {   /* the formats our Reader ingests (not PDFs, not text) */
	const char *e = strrchr(path, '.');
	return e && (!strcasecmp(e, ".epub") || !strcasecmp(e, ".azw3") || !strcasecmp(e, ".mobi") || !strcasecmp(e, ".azw") ||
		     !strcasecmp(e, ".kfx"));
}
static void listed(int st, const char *out, void *ctx) {
	(void)st;
	if ((long)(intptr_t)ctx != listing_gen || top() != &agent_picker_screen) return;
	int first_book = nbook;
	/* lines: "TITLE \037 PATH" (the catalog's), then "\037 PATH" (the files) */
	for (const char *p = out; p && *p;) {
		size_t len = strcspn(p, "\n");
		char *line = strndup(p, len);
		p += len + (p[len] == '\n');
		char *sep = strchr(line, '\037'), *path = sep ? sep + 1 : line;
		if (sep) *sep = 0;
		int known = !*path || !ingestible(path);
		for (int i = first_book; i < nbook && !known; i++) known = !strcmp(picks[i].path, path);
		if (!known) {
			char name[400];
			if (sep && *line) snprintf(name, sizeof(name), "%s", line);
			else {   /* (a file: its name) */
				const char *base = strrchr(path, '/');
				snprintf(name, sizeof(name), "%s", base ? base + 1 : path);
				char *dot = strrchr(name, '.');
				if (dot) *dot = 0;
				for (char *c = name; *c; c++) if (*c == '_') *c = ' ';
			}
			char *dd = strstr(name, " -- ");   /* ("Title -- Author -- … -- Anna's Archive") */
			if (dd) *dd = 0;
			pick_add(path, name, K_BOOK, 0);
		}
		free(line);
	}
	bstate = 1;
	b_build();
	if (top() == &agent_picker_screen) redraw(RD_FAST);
}
/* the chat is about this book now. Another book: this chat is filed away with its book; RESTORE (the Reader's Ask):
 * the newest chat about the new one comes back. The picker doesn't (the user, 2026-10-31: choosing a book in a new
 * chat brought back the old chat about it; History has those) */

const char *(*ag_pick_for)(const char *dir, const char *title);
static void choose(const char *dir, const char *title) {   /* the picker's choice: added to the chat (a chat not begun) */
	const char *why = ag_pick_for ? ag_pick_for(dir, title) : ag_item_add(dir, title);
	if (why) { snprintf(bmsg, sizeof(bmsg), "%s", why); redraw(RD_FAST); return; }
	if (!ag_pick_for) ag_follow = 1, ag_pin = -1, ag_off = 0, ag_err_msg[0] = 0;
	pop();
}
/* (rossini.h) the picker (Books · Papers · Articles) for another screen: ADD takes the choice (NULL, or why not: the
 * picker says it and stays) */
void agent_pick(const char *(*add)(const char *dir, const char *title)) {
	ag_paths();
	ag_pick_for = add;   /* (before push: books_enter lists for it) */
	push(&agent_picker_screen);
}

/* (rossini.h) the article as a paper of the cache: cache/books/article-HASH/{meta (kind=article, app, source), paper.md},
 * HASH from APP and KEY (TITLE when KEY is ""): an app's Ask (pyapp.c chat_about) and the picker's Articles make the
 * same one, so the chats about it are the same (moved here from pyapp.c, 2026-12-03) */
int agent_article_cache(const char *app, const char *key, const char *title, const char *author, const char *url,
			   const char *md, char *dir, size_t dn, int *words) {
	char t[300], u[600], au[200], p[900];
	snprintf(t, sizeof(t), "%s", title && *title ? title : "Article");
	snprintf(u, sizeof(u), "%s", url ? url : "");
	snprintf(au, sizeof(au), "%s", author ? author : "");
	for (char *c = t; *c; c++) if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
	for (char *c = u; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
	for (char *c = au; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
	uint64_t h = 1469598103934665603ULL;
	for (const char *c = app; *c; c++) h = (h ^ (unsigned char)*c) * 1099511628211ULL;
	h = (h ^ 0) * 1099511628211ULL;
	for (const char *c = key && *key ? key : t; *c; c++) h = (h ^ (unsigned char)*c) * 1099511628211ULL;
	snprintf(dir, dn, "%s/cache", kapps_home), mkdir(dir, 0755);
	snprintf(dir, dn, "%s/cache/books", kapps_home), mkdir(dir, 0755);
	snprintf(dir, dn, "%s/cache/books/article-%016llx", kapps_home, (unsigned long long)h), mkdir(dir, 0755);
	int w = 0;
	for (const char *c = md; *c; c++) w += (c == md || c[-1] == ' ' || c[-1] == '\n') && *c != ' ' && *c != '\n';
	if (words) *words = w;
	char *meta = malloc(2400);
	if (!meta) return 1;
	snprintf(meta, 2400, "title=%s\nauthor=%s\nlang=en\ningest=1\nchapters=0\nwords=%d\nsource=%s\nkind=article\napp=%s\n", t, au, w, u, app);
	snprintf(p, sizeof(p), "%s/paper.md", dir);
	int bad = write_file(p, md);
	snprintf(p, sizeof(p), "%s/meta", dir);
	bad |= write_file(p, meta);
	free(meta);
	return bad != 0;
}

static void choose_sha(const char *sha) {
	char dir[700], meta[800], b[4096], title[256] = "";
	snprintf(dir, sizeof(dir), "%s/cache/books/%s", kapps_home, sha);
	snprintf(meta, sizeof(meta), "%s/meta", dir);
	if (read_file(meta, b, sizeof(b)) > 0) {
		char *t = strstr(b, "title=");
		if (t) snprintf(title, sizeof(title), "%.*s", (int)strcspn(t + 6, "\n"), t + 6);
	}
	choose(dir, title[0] ? title : "Untitled");
}
static void prepared(int st, const char *out, void *ctx) {
	(void)ctx;
	const char *h = out ? strstr(out, "sha256: ") : NULL;
	char sha[65] = "";
	if (h) snprintf(sha, sizeof(sha), "%.64s", h + 8);
	bstate = 1;
	if (st == 0 && strlen(sha) == 64) {
		reader_remember(pending, sha);
		if (top() == &agent_picker_screen) choose_sha(sha);
		return;
	}
	const char *why = out ? strstr(out, "REFUSED: ") : NULL;
	snprintf(bmsg, sizeof(bmsg), "Can't use this book: %.*s", why ? (int)strcspn(why + 9, "\n") : 20, why ? why + 9 : "it could not be read");
	if (top() == &agent_picker_screen) redraw(RD_FAST);
}
/* an app's kept article (PICKS[I]: its JSON, web.Article) as the Agent reads it, its byline first as the app's reader
 * shows it; then the chat about it. 0: it couldn't be read */
static int pick_article(const Pick *k) {
	char *all = ag_slurp(k->path, 8 << 20);
	int nt = 0;
	jtok *t = all ? ag_j_parse(all, &nt) : NULL;
	int mi = t && t[0].type == J_OBJ ? json_get(all, t, 0, "md") : -1, x;
	char *md = mi >= 0 && t[mi].type == J_STR ? json_strdup(all, t, mi) : NULL;
	char title[300] = "", au[200] = "", date[40] = "", dl[40], by[400] = "", dir[800];
	if ((x = t ? json_get(all, t, 0, "title") : -1) >= 0 && t[x].type == J_STR) json_str(all, t, x, title, sizeof(title));
	if ((x = t ? json_get(all, t, 0, "author") : -1) >= 0 && t[x].type == J_STR) json_str(all, t, x, au, sizeof(au));
	if ((x = t ? json_get(all, t, 0, "date") : -1) >= 0 && t[x].type == J_STR) json_str(all, t, x, date, sizeof(date));
	long mins = (x = t ? json_get(all, t, 0, "minutes") : -1) >= 0 ? json_int(all, t, x) : 0;
	free(t), free(all);
	if (!md || !*md) { free(md); return 0; }
	for (char *c = title; *c; c++) if (*c == '\n' || *c == '\t' || *c == '\r') *c = ' ';
	iso_day(date, dl, sizeof(dl));
	int n = 0;   /* ("*Dario Amodei · Oct 11, 2024 · 22 min read*": kit.Library's) */
	if (au[0]) n += snprintf(by + n, sizeof(by) - n, "%s", au);
	if (dl[0] && n < (int)sizeof(by)) n += snprintf(by + n, sizeof(by) - n, "%s%s", n ? " \xc2\xb7 " : "", dl);
	if (mins > 0 && n < (int)sizeof(by)) n += snprintf(by + n, sizeof(by) - n, "%s%ld min read", n ? " \xc2\xb7 " : "", mins);
	size_t l = strlen(md) + strlen(by) + 8;
	char *full = malloc(l);
	if (full) snprintf(full, l, "%s%s%s%s", by[0] ? "*" : "", by, by[0] ? "*\n\n" : "", md);
	const char *tt = title[0] ? title : k->name;
	int words, bad = !full || agent_article_cache(k->app, k->key, tt, au, k->key, full, dir, sizeof(dir), &words);
	free(full), free(md);
	if (bad) return 0;
	logm("bookchat: an article kept by %s (%d words)", k->app, words);
	choose(dir, tt);
	return 1;
}
static void pick(int i) {
	if (picks[i].kind == K_LISTEN) {   /* a recording: its transcript begun now (Send waits for it) */
		char dir[800];
		if (!audio_transcript_dir(picks[i].path, dir, sizeof(dir))) { snprintf(bmsg, sizeof(bmsg), "That recording isn't on the Kindle any more."); redraw(RD_FAST); return; }
		if (transcript_state(dir, NULL, NULL, 0) != TR_DONE && transcript_start(dir) == TR_START_NOKEY) {
			snprintf(bmsg, sizeof(bmsg), "Transcripts need ABVStudio's key."), redraw(RD_FAST);
			return;
		}
		choose(dir, picks[i].name);
		return;
	}
	if (picks[i].kind == K_PAPER || (picks[i].kind == K_ARTICLE && picks[i].cached)) { choose(picks[i].path, picks[i].name); return; }
	if (picks[i].kind == K_ARTICLE) {
		if (!pick_article(&picks[i])) snprintf(bmsg, sizeof(bmsg), "Can't open this article: its app's copy can't be read."), redraw(RD_FAST);
		return;
	}
	char sha[65];
	if (reader_cached(picks[i].path, sha)) { choose_sha(sha); return; }
	snprintf(pending, sizeof(pending), "%s", picks[i].path);
	char cache[1200], exe[700], ep[1400], ca[1300], cmd[3600];
	snprintf(cache, sizeof(cache), "%s/cache/books", kapps_home);
	sh_quote(exe, sizeof(exe), self_exe);
	sh_quote(ep, sizeof(ep), picks[i].path);
	sh_quote(ca, sizeof(ca), cache);
	snprintf(cmd, sizeof(cmd), "mkdir -p %s; %s reader-ingest %s %s", ca, exe, ep, ca);
	bstate = 2, bmsg[0] = 0;
	spawn(cmd, prepared, NULL);
	redraw(RD_FAST);
}
static void books_draw(void) {
	clear_screen(WHITE);
	header(b_tabs() ? "Reading chat" : "Choose a book", NULL, 0);
	if (b_tabs()) {
		const char *f[4] = {"Books", "Papers", "Articles", "Listening"};   /* (Listening: 2026-12-05, the user: "be able to open a new
			agent chat, then (+) to add content and be able to see our podcasts.. if I tap one it will be auto-transcribed") */
		ag_segmented(MARGIN, LIST_Y + 6, DW - 2 * MARGIN, 64, f, b_ntabs(), btab, HOT_TAB0);
	}
	int books = !b_tabs() || btab == K_BOOK;
	if (bstate == 2 || (bstate == 0 && books)) {
		text_box(SANS, 12, MARGIN, 420, DW - 2 * MARGIN, 60, CENTRE, DARK, bstate ? "Preparing the book…" : "Looking for books…");
		if (bstate == 2) text_box(SANS, 9, MARGIN, 480, DW - 2 * MARGIN, 50, CENTRE, GRAY, "The first time takes a few seconds.");
		return;
	}
	if (bmsg[0]) text_wrap(SANS, 10, MARGIN, PAGER_Y - 110, DW - 2 * MARGIN, 3, 0, CENTRE, BLACK, bmsg);
	double rh = b_row_h(), y = b_list_y();
	int first = bpage * b_rows();
	for (int k = 0; k < b_rows() && first + k < nvis; k++, y += rh) {
		const Pick *q = &picks[bvis[first + k]];
		double ix = MARGIN + 30, tx = ix + 26, tw = DW - MARGIN - 12 - tx;   /* a paper, an article or a book, by its icon */
		if (q->kind == K_PAPER) icon_paper(ix - 6, y + (rh - 8) / 2, 38, DARK);
		else if (q->kind == K_ARTICLE) icon_news(ix - 6, y + (rh - 8) / 2, 38, DARK);
		else if (q->kind == K_LISTEN) ag_icon_listen(ix - 6, y + (rh - 8) / 2 - 2, 38, DARK);
		else icon_kindle(ix - 6, y + (rh - 8) / 2, 38, DARK);
		if (q->sub) {
			text_box(SEMI, 11, tx, y + 8, tw, 46, LEFT, BLACK, q->name);
			text_box(SANS, 9, tx, y + 54, tw, 34, LEFT, DARK, q->sub);
		} else text_box(SEMI, 11, tx, y, tw, rh - 8, LEFT, BLACK, q->name);
		hot(HOT_ROW0 + k, MARGIN, y, DW - 2 * MARGIN, rh - 6, 12);
		hline(MARGIN, DW - MARGIN, y + rh - 4, 1, LIGHT);
	}
	if (!nvis) {
		const char *why = !b_tabs() ? "No books found. Put DRM-free .epub, .azw3, .mobi or .azw files in the documents folder (Calibre does)."
				  : btab == K_PAPER ? "No papers yet. A paper you open in Papers shows here."
				  : btab == K_ARTICLE ? "No articles yet. The articles an app keeps to read offline (a site's app from the Vibe store) show here, and any you asked the Agent about."
				  : btab == K_LISTEN ? "Nothing to listen to yet. Podcasts' downloaded episodes and your audiobooks show here: one added is transcribed by your Studio."
						      : "No books yet. Books you send to this Kindle (Send to Kindle, or DRM-free .epub, .azw3, .mobi files) show here.";
		text_wrap(SANS, 10, MARGIN + 30, y + 30, DW - 2 * MARGIN - 60, 0, 0, CENTRE, DARK, why);
	}
	if (b_pages() > 1) pager(PAGER_Y, bpage, b_pages());
}
static void books_event(const Ev *e) {
	if (pager_event(e, &bpage, b_pages(), PG_WRAP | PG_POP)) return;
	if (e->type != EV_TAP || bstate == 2) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot >= HOT_TAB0 && e->hot < HOT_TAB0 + b_ntabs()) { btab = e->hot - HOT_TAB0, bpage = 0, bmsg[0] = 0; b_build(); redraw(RD_FAST); return; }
	int k = e->hot - HOT_ROW0, i = bpage * b_rows() + k;
	if (k >= 0 && k < b_rows() && i < nvis) pick(bvis[i]);
}
static void listen_add(const char *key, const char *title, const char *sub, long when) {
	Pick *q = pick_add(key, title && *title ? title : "Recording", K_LISTEN, when);
	q->sub = strdup(sub);
}
static int b_ntabs(void) { return ag_pick_for ? 3 : 4; }   /* (Listening: the Agent's own chat; Voice mode's picker has three) */
static void scan_listening(void) {
	int first = nbook;
	if (!ag_pick_for) audio_recordings(listen_add);
	qsort(picks + first, nbook - first, sizeof(Pick), by_when);
}
static void books_enter(void) {
	bstate = 0, bpage = 0, bmsg[0] = 0;   /* (pick_for: as bookchat_pick set it, or NULL) */
	if (btab >= b_ntabs()) btab = 0;
	listing_gen++;
	books_free();
	scan_papers();
	scan_articles();
	scan_listening();
	b_build();
	char find[1400], cmd[4096];
	reader_find_cmd(find, sizeof(find));
	/* the catalog's "TITLE \037 PATH" lines, then the files as "\037 PATH" */
	snprintf(cmd, sizeof(cmd),
		 "{ [ -f /var/local/cc.db ] && sqlite3 -separator \"$(printf '\\037')\" /var/local/cc.db \"SELECT "
		 "replace(replace(p_titles_0_nominal, char(10), ' '), char(31), ' '), p_location FROM Entries WHERE %s "
		 "ORDER BY ifnull(p_lastAccess, 0) DESC\" 2>/dev/null; %s | while IFS= read -r f; do printf '\\037%%s\\n' \"$f\"; done; }",
		 LIBRARY_WHERE, find);
	spawn(cmd, listed, (void *)(intptr_t)listing_gen);
}
Screen agent_picker_screen = {
	.name = "bookchat_books", .enter = books_enter, .draw = books_draw, .event = books_event, .leave = books_free,
};

