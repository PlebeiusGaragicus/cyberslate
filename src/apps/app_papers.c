/*
 * app_papers.c — Papers: an arXiv browser showing the newest papers in followed topics, abstracts, full HTML papers in
 * the Reader (converted into books by latexml.c), and Blank Slate's chats about it (chatdoor.c) with the paper's
 * full text in context (bookctx.c).
 *
 * Topics: any followed arXiv categories (papers_topics.c, up to FOLLOW_MAX; defaults to eight cs.* topics), "All my
 * topics" (the union; default view), and Saved (reading list). Selected from the topic bar overlay under the header;
 * Choose topics › opens papers_choose_screen (also reachable via Apps › hold Papers › Topics).
 *
 * The list: fetched from arXiv's Atom API (export.arxiv.org/api/query; cat:… sorted by submission date descending,
 * 40 per page; arXiv asks for at most one request every 3 s). Each row shows the title (inline LaTeX rendered via
 * tex_inline; regular weight once opened), lead authors, "topic · HTML|PDF · published", and ★ if saved (HTML vs. PDF
 * comes from the downloaded book's meta, or HEAD requests to arxiv.org/html for visible papers cached in
 * cache/papers/html.tsv). A black dot marks papers newer than the previous session's newest entry. Turning past the
 * last loaded page fetches the next 40. Cached feeds (cache/papers/<topic>.<page>.xml) render immediately and refresh
 * in the background when older than 20 minutes with Wi-Fi online (or on Refresh); failed fetches keep the cached list.
 *
 * Paper view: title, authors, arXiv id · categories · date · comment, paginated abstract, Save/Saved in the header
 * (papers/saved.tsv), "PDF only" when arXiv has no HTML version, and Read · Chat · History. Read opens the Reader;
 * Chat starts a new Agent chat on the paper with starter prompts (Summarize, What's new?, …); History lists prior
 * chats (paper_chats_screen) to reopen. Read and Chat first download arxiv.org/html/<id> and ingest it into
 * cache/books/arxiv-<id>/ (`cyberslate paper-ingest`) if not cached; when arXiv has no HTML (roughly one in eight new
 * papers), the book contains the abstract alone so Chat still works from it.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "icons.h"
#include "json.h"
#include "papers_files.h"
#include "reader/reader.h"
#include "reader/xml.h"
#include "rich.h"
#include "cyberslate.h"
#include "settings.h"

#define PER_FETCH 40
#define STALE_S (20 * 60)
#define UA "KindlePapers/1.0 (a personal e-reader)"
#define BAR_H 58.0
#define STATUS_H 40.0
#define LIST_Y (HEADER_H + BAR_H + STATUS_H)
#define PAGER_Y (DH - 70)
#define GUT 22.0     /* the new-paper dot's gutter */
#define T_PT 10.5    /* a title in the list */
#define A_PT 8.5     /* its authors */
#define M_PT 8.0     /* its line of facts */
#define ROW_W (DW - 2 * MARGIN - GUT)
#define MAXPG 400

/* the topics: "All my topics" (any followed: the default), each followed one (papers_topics.c: Apps › hold Papers ›
 * Topics, or the topic bar's Choose topics ›; the eight above by default), Saved */
#define MAXT (FOLLOW_MAX + 2)
typedef struct { char key[24], name[100], query[FOLLOW_MAX * 26 + 8]; } Topic;   /* query "": Saved */
static Topic TOPICS[MAXT];
static int NTOPIC, SAVED, topics_rev = -1;
static void topics_build(void) {
	char f[FOLLOW_MAX][24];
	int n = papers_followed(f, FOLLOW_MAX);
	Topic *a = &TOPICS[0];
	memset(TOPICS, 0, sizeof(TOPICS));
	snprintf(a->key, sizeof(a->key), "all"), snprintf(a->name, sizeof(a->name), "All my topics");
	for (int i = 0; i < n; i++) {
		Topic *t = &TOPICS[i + 1];
		const char *nm = papers_cat_name(f[i]);
		snprintf(t->key, sizeof(t->key), "%s", f[i]);
		snprintf(t->name, sizeof(t->name), "%s", nm ? nm : f[i]);
		snprintf(t->query, sizeof(t->query), "cat:%s", f[i]);
		snprintf(a->query + strlen(a->query), sizeof(a->query) - strlen(a->query), "%scat:%s", i ? "+OR+" : "", f[i]);
	}
	NTOPIC = n + 2, SAVED = n + 1;
	snprintf(TOPICS[SAVED].key, sizeof(TOPICS[0].key), "saved"), snprintf(TOPICS[SAVED].name, sizeof(TOPICS[0].name), "Saved");
	topics_rev = papers_topics_rev;
}

typedef struct {
	char id[40], primary[24], cats[200], pub[24];
	char *title, *ptitle, *authors, *abstract, *comment;   /* title and abstract as arXiv has them (LaTeX in $…$) */
	long when;   /* submitted (epoch) */
	int saved, isnew;
	signed char opened_c;   /* cached opened(): 0 unknown, 1 no, 2 yes */
	signed char html_c;     /* cached paper_html(): 0 unknown, 1 none(-1), 2 pdf(0), 3 html(1) */
} Paper;
static Paper *list;
static int nlist, clist, topic, page, npg, pages_cached;
static int pstart[MAXPG];
static long total, seen_before[MAXT], list_time;
enum { WANT_P0 = 1, WANT_MORE = 2 };
static int fetching, want_fetch, fetch_failed;   /* fetching: the page being fetched + 1; want_fetch: WANT_* bitmask */
static char fetch_topic[24];   /* … of this topic (its key: the topics can change meanwhile) */
static int fetch_rev;          /* papers_topics_rev as it started */
static char **saved_ids;
static int nsaved;

enum { HOT_REFRESH = 1, HOT_BAR, HOT_SAVE, HOT_READ, HOT_NEWCHAT, HOT_HISTORY, HOT_ROW0 = 100, HOT_TOPIC0 = 200, HOT_CHAT0 = 300 };
extern Screen papers_topics_screen, paper_screen, paper_chats_screen;

static int p_tab;             /* 0 ArXiv, 1 Files (OCR) */
static int p_want_tab = -1;   /* deep-link target tab (papers_open_tab) */

void papers_open_tab(int tab) {
	if (tab == 0 || tab == 1) {
		p_want_tab = tab;
		p_tab = tab;
		if (top() == &papers_screen) redraw(RD_FAST);
	}
}

/* ---- small things ------------------------------------------------------------------------------------------------- */
static void cpath(char *o, size_t n, const char *key, int pg, const char *ext) {   /* cache/papers/<topic>.<page>.<ext> */
	snprintf(o, n, "%s/cache/papers/%s.%d.%s", cs_home, key, pg, ext);
}
static void paper_dir(const Paper *p, char *o, size_t n) {   /* cache/books/arxiv-<id> (the Reader's and BookChat's cache) */
	char id[40];
	snprintf(id, sizeof(id), "%s", p->id);
	for (char *c = id; *c; c++)
		if (*c == '/') *c = '_';   /* (old-style ids: cs/0112017) */
	snprintf(o, n, "%s/cache/books/arxiv-%s", cs_home, id);
}
static int opened(const Paper *p) {   /* downloaded and made a book (cached on Paper) */
	if (p->opened_c > 0) return p->opened_c == 2;
	char d[700], m[760];
	paper_dir(p, d, sizeof(d));
	snprintf(m, sizeof(m), "%s/meta", d);
	int ok = exists(m);
	((Paper *)p)->opened_c = ok ? 2 : 1;
	return ok;
}
static void one_line(char *s) {   /* whitespace (tabs, newlines) → single spaces, trimmed */
	char *w = s;
	int sp = 0;
	for (char *r = s; *r; r++) {
		if (isspace((unsigned char)*r)) { sp = w > s; continue; }
		if (sp) *w++ = ' ';
		sp = 0;
		*w++ = *r;
	}
	*w = 0;
}
static long iso_time(const char *s) {
	struct tm tm;
	memset(&tm, 0, sizeof(tm));
	if (sscanf(s, "%d-%d-%dT%d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) < 3) return 0;
	tm.tm_year -= 1900, tm.tm_mon -= 1;
	return (long)timegm(&tm);
}
static void ago(long t, char *o, size_t n) {   /* "3 h ago", "yesterday", "Oct 29" */
	long d = (long)time(NULL) - t;
	if (d < 3600) snprintf(o, n, "%ld min ago", d < 60 ? 1 : d / 60);
	else if (d < 86400) snprintf(o, n, "%ld h ago", d / 3600);
	else if (d < 2 * 86400) snprintf(o, n, "yesterday");
	else if (d < 7 * 86400) snprintf(o, n, "%ld days ago", d / 86400);
	else {
		time_t tt = (time_t)t;
		struct tm tm;
		localtime_r(&tt, &tm);
		strftime(o, n, "%b %e", &tm);
		for (char *s = strstr(o, "  "); s; s = strstr(o, "  ")) memmove(s, s + 1, strlen(s));
	}
}
static void clock_of(long t, char *o, size_t n) {   /* "4:12 PM", or "Oct 29" if not today */
	time_t tt = (time_t)t, now = time(NULL);
	struct tm a, b;
	localtime_r(&tt, &a);
	localtime_r(&now, &b);
	if (a.tm_yday == b.tm_yday && a.tm_year == b.tm_year) strftime(o, n, "%I:%M %p", &a);
	else strftime(o, n, "%b %e", &a);
	if (o[0] == '0') memmove(o, o + 1, strlen(o));
	for (char *s = strstr(o, "  "); s; s = strstr(o, "  ")) memmove(s, s + 1, strlen(s));
}
static void authors_short(const char *a, char *o, size_t n) {   /* the first three, "+N" */
	int names = 1;
	for (const char *p = a; *p; p++) names += *p == ',';
	const char *p = a;
	for (int k = 0; k < 3 && p; k++) p = strchr(p + (k ? 1 : 0), ',');
	if (names <= 4 || !p) snprintf(o, n, "%s", a);
	else snprintf(o, n, "%.*s +%d", (int)(p - a), a, names - 3);
}

/* ---- the reading list (papers/saved.tsv: id, saved at, published, primary, cats, title, authors, comment, abstract) */
static void saved_path(char *o, size_t n) { snprintf(o, n, "%s/papers/saved.tsv", cs_home); }
static char *slurp(const char *p, long max) { return slurp_file(p, max > 0 ? (size_t)max : 0, NULL); }
static void saved_load(void) {
	for (int i = 0; i < nsaved; i++) free(saved_ids[i]);
	free(saved_ids);
	saved_ids = NULL, nsaved = 0;
	char p[600];
	saved_path(p, sizeof(p));
	char *all = slurp(p, 8 << 20);
	for (char *l = all ? strtok(all, "\n") : NULL; l; l = strtok(NULL, "\n")) {
		saved_ids = realloc(saved_ids, (nsaved + 1) * sizeof(char *));
		saved_ids[nsaved++] = strndup(l, strcspn(l, "\t"));
	}
	free(all);
}
static int is_saved(const char *id) {
	for (int i = 0; i < nsaved; i++)
		if (!strcmp(saved_ids[i], id)) return 1;
	return 0;
}
static void field(FILE *f, const char *s, int last) {   /* one TSV field: no tabs, no newlines */
	for (; s && *s; s++) fputc(*s == '\t' || *s == '\n' || *s == '\r' ? ' ' : *s, f);
	fputc(last ? '\n' : '\t', f);
}
static void save_toggle(Paper *p) {
	char path[600], tmp[620], d[600];
	saved_path(path, sizeof(path));
	snprintf(d, sizeof(d), "%s/papers", cs_home);
	mkdir(d, 0755);
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	char *all = slurp(path, 8 << 20);
	FILE *f = fopen(tmp, "wb");
	if (!f) { free(all); return; }
	size_t idl = strlen(p->id);
	for (char *l = all ? strtok(all, "\n") : NULL; l; l = strtok(NULL, "\n"))
		if (strncmp(l, p->id, idl) || l[idl] != '\t') fputs(l, f), fputc('\n', f);
	if (!p->saved) {
		char at[24];
		snprintf(at, sizeof(at), "%ld", (long)time(NULL));
		field(f, p->id, 0), field(f, at, 0), field(f, p->pub, 0), field(f, p->primary, 0), field(f, p->cats, 0);
		field(f, p->title, 0), field(f, p->authors, 0), field(f, p->comment, 0), field(f, p->abstract, 1);
	}
	int ok = fclose(f) == 0;
	free(all);
	if (ok && rename(tmp, path) == 0) p->saved = !p->saved, logm("papers: %s %s", p->saved ? "saved" : "unsaved", p->id);
	else unlink(tmp);
	saved_load();
}

/* ---- the list ------------------------------------------------------------------------------------------------------ */
static void paper_free(Paper *p) { free(p->title), free(p->ptitle), free(p->authors), free(p->abstract), free(p->comment); }
static void list_free(void) {
	for (int i = 0; i < nlist; i++) paper_free(&list[i]);
	free(list);
	list = NULL, nlist = clist = 0;
}
static Paper *list_add(void) {
	if (nlist == clist) clist = clist ? clist * 2 : 64, list = realloc(list, clist * sizeof(Paper));
	Paper *p = &list[nlist++];
	memset(p, 0, sizeof(*p));
	return p;
}
static void xtext_into(const XNode *x, char **o, size_t *l, size_t *c) {
	if (!x->tag) { json_put(o, l, c, x->text, strlen(x->text)); return; }
	for (int i = 0; i < x->nkids; i++) xtext_into(x->kids[i], o, l, c);
}
static char *xtext(const XNode *n) {   /* the text under N, on one line */
	char *o = NULL;
	size_t l = 0, c = 0;
	xtext_into(n, &o, &l, &c);
	if (!o) return strdup("");
	one_line(o);
	return o;
}
static const XNode *kid(const XNode *n, const char *tag) {
	for (int i = 0; i < n->nkids; i++)
		if (n->kids[i]->tag && xml_is(n->kids[i], tag)) return n->kids[i];
	return NULL;
}
/* an API page's entries, appended (not ones already in the list); *TOTAL arXiv's count; how many were added
 * (-1: not a feed, or arXiv's error entry) */
static int feed_parse(const char *path, long *tot) {
	char *b = slurp(path, 16 << 20);
	if (!b) return -1;
	XNode *root = xml_parse(b, strlen(b));
	free(b);
	XNode *feed = xml_find(root, "feed");
	if (!feed) { xml_free(root); return -1; }
	const XNode *tr = kid(feed, "totalResults");
	if (tr && tot) {
		char *t = xtext(tr);
		*tot = atol(t);
		free(t);
	}
	int added = 0, bad = 0;
	for (int i = 0; i < feed->nkids; i++) {
		const XNode *e = feed->kids[i];
		if (!e->tag || !xml_is(e, "entry")) continue;
		const XNode *idn = kid(e, "id");
		char *idu = idn ? xtext(idn) : strdup("");
		const char *abs = strstr(idu, "/abs/");
		if (!abs) { bad |= strstr(idu, "api/errors") != NULL; free(idu); continue; }
		int dup = 0;
		for (int k = 0; k < nlist && !dup; k++) dup = !strcmp(list[k].id, abs + 5);
		if (dup) { free(idu); continue; }
		Paper *p = list_add();
		snprintf(p->id, sizeof(p->id), "%s", abs + 5);
		free(idu);
		const XNode *x;
		p->title = (x = kid(e, "title")) ? xtext(x) : strdup("(untitled)");
		p->abstract = (x = kid(e, "summary")) ? xtext(x) : strdup("");
		p->comment = (x = kid(e, "comment")) ? xtext(x) : strdup("");
		if ((x = kid(e, "published"))) {
			char *t = xtext(x);
			snprintf(p->pub, sizeof(p->pub), "%s", t);
			free(t);
		}
		p->when = iso_time(p->pub);
		if ((x = kid(e, "primary_category")) && xml_attr(x, "term")) snprintf(p->primary, sizeof(p->primary), "%s", xml_attr(x, "term"));
		char *au = NULL;
		size_t al = 0, ac = 0;
		for (int k = 0; k < e->nkids; k++) {
			const XNode *c = e->kids[k];
			if (!c->tag) continue;
			if (xml_is(c, "author") && (x = kid(c, "name"))) {
				char *nm = xtext(x);
				if (al) json_put(&au, &al, &ac, ", ", 2);
				json_put(&au, &al, &ac, nm, strlen(nm));
				free(nm);
			} else if (xml_is(c, "category") && xml_attr(c, "term")) {
				size_t l = strlen(p->cats);
				snprintf(p->cats + l, sizeof(p->cats) - l, "%s%s", l ? " " : "", xml_attr(c, "term"));
			}
		}
		p->authors = au ? au : strdup("");
		p->ptitle = tex_inline(p->title, 0);
		added++;
	}
	xml_free(root);
	return bad && !added ? -1 : added;
}
static void load_saved_list(void) {
	char p[600];
	saved_path(p, sizeof(p));
	char *all = slurp(p, 8 << 20);
	for (char *l = all ? strtok(all, "\n") : NULL; l; l = strtok(NULL, "\n")) {
		char *f[9] = {0};
		int n = 0;
		for (char *q = l; q && n < 9;) {
			f[n++] = q;
			q = strchr(q, '\t');
			if (q) *q++ = 0;
		}
		if (n < 9) continue;
		Paper *x = list_add();
		snprintf(x->id, sizeof(x->id), "%s", f[0]);
		snprintf(x->pub, sizeof(x->pub), "%s", f[2]);
		snprintf(x->primary, sizeof(x->primary), "%s", f[3]);
		snprintf(x->cats, sizeof(x->cats), "%s", f[4]);
		x->title = strdup(f[5]), x->authors = strdup(f[6]), x->comment = strdup(f[7]), x->abstract = strdup(f[8]);
		x->ptitle = tex_inline(x->title, 0);
		x->when = iso_time(x->pub), x->saved = 1;
	}
	free(all);
	for (int i = 0; i < nlist / 2; i++) {   /* the last saved first */
		Paper t = list[i];
		list[i] = list[nlist - 1 - i], list[nlist - 1 - i] = t;
	}
}
/* the topic's newest paper last seen (papers/seen: "KEY EPOCH" lines) */
static long seen_get(const char *key) {
	char p[600], b[2048];
	snprintf(p, sizeof(p), "%s/papers/seen", cs_home);
	if (read_file(p, b, sizeof(b)) <= 0) return 0;
	size_t kl = strlen(key);
	for (char *l = strtok(b, "\n"); l; l = strtok(NULL, "\n"))
		if (!strncmp(l, key, kl) && l[kl] == ' ') return atol(l + kl + 1);
	return 0;
}
static void seen_set(const char *key, long t) {
	char p[600], b[2048] = "", o[2400] = "";
	snprintf(p, sizeof(p), "%s/papers/seen", cs_home);
	read_file(p, b, sizeof(b));
	size_t kl = strlen(key);
	for (char *l = strtok(b, "\n"); l; l = strtok(NULL, "\n"))
		if (strncmp(l, key, kl) || l[kl] != ' ') snprintf(o + strlen(o), sizeof(o) - strlen(o), "%s\n", l);
	snprintf(o + strlen(o), sizeof(o) - strlen(o), "%s %ld\n", key, t);
	char d[600];
	snprintf(d, sizeof(d), "%s/papers", cs_home);
	mkdir(d, 0755);
	write_file(p, o);
}
static double row_h(const Paper *p) {
	int tl = text_lines(SEMI, T_PT, ROW_W, p->ptitle);
	if (tl > 3) tl = 3;
	return 14 + tl * line_h(SEMI, T_PT) * 0.95 + 4 + line_h(SANS, A_PT) + line_h(SANS, M_PT) + 14;
}
static void paginate(void) {
	npg = 0;
	pstart[npg++] = 0;
	double y = LIST_Y;
	for (int i = 0; i < nlist; i++) {
		double h = row_h(&list[i]);
		if (y + h > PAGER_Y && i > pstart[npg - 1] && npg < MAXPG) pstart[npg++] = i, y = LIST_Y;
		y += h;
	}
	if (!nlist) npg = 1;
}
static int more_available(void) { return TOPICS[topic].query[0] && nlist > 0 && total > nlist; }
static int total_pages(void) { return npg + (more_available() ? 1 : 0); }
static void load_topic(void) {
	list_free();
	total = 0, pages_cached = 0, list_time = 0;
	if (!TOPICS[topic].query[0]) load_saved_list();
	else
		for (int pg = 0; pg < 100; pg++) {
			char p[700];
			cpath(p, sizeof(p), TOPICS[topic].key, pg, "xml");
			struct stat st;
			if (stat(p, &st) != 0) break;
			long t = 0;
			if (feed_parse(p, &t) < 0) break;
			if (!pg) total = t, list_time = (long)st.st_mtime;
			pages_cached = pg + 1;
		}
	long newest = 0;
	for (int i = 0; i < nlist; i++) {
		Paper *p = &list[i];
		if (TOPICS[topic].query[0]) p->saved = is_saved(p->id);
		p->isnew = TOPICS[topic].query[0] && seen_before[topic] > 0 && p->when > seen_before[topic];
		if (p->when > newest) newest = p->when;
	}
	if (TOPICS[topic].query[0] && newest > seen_get(TOPICS[topic].key)) seen_set(TOPICS[topic].key, newest);
	paginate();
	if (page >= total_pages()) page = total_pages() - 1;
	if (page < 0) page = 0;
}

/* ---- fetching ---------------------------------------------------------------------------------------------------- */
static void fetch_page(int pg);
static void fetch_page(int pg);
static void kick_wanted(void) {
	if (!want_fetch || fetching || !os_net_online() || !TOPICS[topic].query[0]) return;
	if (want_fetch & WANT_P0) { fetch_page(0); return; }
	if (want_fetch & WANT_MORE) {
		if (more_available()) fetch_page(pages_cached);
		else want_fetch &= ~WANT_MORE;
	}
}
static void list_fetched(int st, const char *out, void *ctx) {
	(void)out, (void)ctx;
	int pg = fetching - 1;
	char t[24];
	snprintf(t, sizeof(t), "%s", fetch_topic);
	fetching = 0;
	if (fetch_rev != papers_topics_rev && !strcmp(t, "all")) st = 9;   /* (the topics changed meanwhile: an old query's) */
	char tmp[700], file[700];
	cpath(tmp, sizeof(tmp), t, pg, "tmp");
	cpath(file, sizeof(file), t, pg, "xml");
	if (st == 0) {   /* a feed with papers in it (else arXiv's error, or a captive portal's page): keep the old list */
		Paper *keep = list;
		int kn = nlist, kc = clist;
		list = NULL, nlist = clist = 0;
		long tot = 0;
		int got = feed_parse(tmp, &tot);
		list_free();
		list = keep, nlist = kn, clist = kc;
		if (got <= 0) st = 9;
	}
	if (st != 0) {
		unlink(tmp);
		fetch_failed = 1;
		logm("papers: fetching %s page %d failed (%d)", t, pg, st);
		if (st != 9) os_net_check();
	} else {
		if (!pg)   /* a new first page: the later ones are stale */
			for (int k = 1; k < 100; k++) {
				char old[700];
				cpath(old, sizeof(old), t, k, "xml");
				if (unlink(old) != 0) break;
			}
		rename(tmp, file);
		fetch_failed = 0;
		os_net_reached();
		logm("papers: %s page %d fetched", t, pg);
	}
	if (strcmp(t, TOPICS[topic].key)) {
		if (stack_has(&papers_screen)) kick_wanted();
		if (top() == &papers_screen) redraw(RD_FAST);
		return;
	}
	int was = page;
	load_topic();
	page = was < total_pages() ? was : total_pages() - 1;
	if (st == 0 && stack_has(&papers_screen)) kick_wanted();
	else if (st != 0) want_fetch &= ~(pg ? WANT_MORE : WANT_P0);
	if (top() == &papers_screen) redraw(RD_FAST);
}
static void fetch_page(int pg) {
	if (!TOPICS[topic].query[0]) return;
	if (!os_net_online() || fetching) {   /* (offline or another fetch running: remember the wish until it can start) */
		want_fetch |= pg ? WANT_MORE : WANT_P0;
		return;
	}
	char d[600], tmp[700], url[1000], q1[700], q2[800], q3[1100], cmd[2800];   /* (url: 24 topics ORed, ~660) */
	snprintf(d, sizeof(d), "%s/cache/papers", cs_home);
	cpath(tmp, sizeof(tmp), TOPICS[topic].key, pg, "tmp");
	snprintf(url, sizeof(url),
		 "https://export.arxiv.org/api/query?search_query=%s&sortBy=submittedDate&sortOrder=descending&start=%d&max_results=%d",
		 TOPICS[topic].query, pg * PER_FETCH, PER_FETCH);
	sh_quote(q1, sizeof(q1), d);
	sh_quote(q2, sizeof(q2), tmp);
	sh_quote(q3, sizeof(q3), url);
	snprintf(cmd, sizeof(cmd), "mkdir -p %s && curl -sS -f -L --compressed -m 45 -A '%s' -o %s %s", q1, UA, q2, q3);
	fetching = pg + 1, want_fetch &= ~(pg ? WANT_MORE : WANT_P0);
	snprintf(fetch_topic, sizeof(fetch_topic), "%s", TOPICS[topic].key), fetch_rev = papers_topics_rev;
	spawn(cmd, list_fetched, NULL);
}
/* page 0 if the cached one is missing or old: now if Wi-Fi has an address, else as soon as it has one */
static void refresh_if_stale(int force) {
	if (!TOPICS[topic].query[0]) return;
	if (!force && list_time && time(NULL) - list_time < STALE_S) return;
	fetch_page(0);
}

/* ---- the list screen ------------------------------------------------------------------------------------------- */
static void draw_bar(void) {
	double y = HEADER_H;
	fill_rect(0, y, DW, BAR_H, WHITE);
	static const char *PTABS[2] = {"ArXiv", "Files"};
	double pw = 236.0, ph = 42.0;
	segmented_pill(HOT_PTAB0, MARGIN, y + (BAR_H - ph) / 2.0, pw, ph, PTABS, NULL, 2, p_tab);
	double x0 = MARGIN + pw + 22.0;
	if (p_tab == 1) {
		papers_files_draw_bar_right(x0, y, BAR_H);
		hline(0, DW, y + BAR_H - 1, 1.5, LIGHT);
		return;
	}
	const Topic *t = &TOPICS[topic];
	double x = x0;
	if (topic == SAVED) x = text(SEMI, 10.5, x, y + (BAR_H - line_h(SEMI, 10.5)) / 2, BLACK, "★ Saved");
	else {
		x = text(SEMI, 10.5, x, y + (BAR_H - line_h(SEMI, 10.5)) / 2, BLACK, t->name);
		if (strcmp(t->key, "all")) text(SANS, 9, x + 14, y + (BAR_H - line_h(SANS, 9)) / 2 + 2, GRAY, t->key);
	}
	text_box(SANS, 9.5, DW - MARGIN - 130, y, 130, BAR_H, RIGHT, DARK, "Topics ›");
	hline(0, DW, y + BAR_H - 1, 1.5, LIGHT);
	hot(HOT_BAR, x0 - 8.0, y, DW - (x0 - 8.0), BAR_H - 2, 0);
}
static void status_text(char *o, size_t n) {
	char when[32] = "", tot[32] = "";
	if (list_time) clock_of(list_time, when, sizeof(when));
	if (topic == SAVED) {
		if (nlist) snprintf(o, n, "%d saved, the last saved first", nlist);
		else o[0] = 0;
		return;
	}
	int same = fetching && !strcmp(fetch_topic, TOPICS[topic].key);
	if ((same && fetching == 1) || (fetching && (want_fetch & WANT_P0) && os_net_online())) snprintf(o, n, "Updating…");
	else if (same || (fetching && (want_fetch & WANT_MORE) && os_net_online())) snprintf(o, n, "Loading more…");
	else if (fetch_failed && nlist) snprintf(o, n, "Couldn't reach arXiv · the list from %s", when);
	else if (fetch_failed) snprintf(o, n, "Couldn't reach arXiv");
	else if (want_fetch && nlist) snprintf(o, n, "%s · the list from %s", os_net_mode_held() ? os_net_mode_held() : "Offline", when);
	else if (want_fetch) snprintf(o, n, "Waiting for Wi-Fi…");
	else if (nlist) {
		commas(tot, sizeof(tot), total);
		snprintf(o, n, "Newest first · %d of %s · updated %s", nlist, tot, when);
	} else o[0] = 0;
}
static void draw_status(void) {
	char s[160];
	status_text(s, sizeof(s));
	fill_rect(0, HEADER_H + BAR_H, DW, STATUS_H, WHITE);
	text_box(SANS, 8.5, MARGIN, HEADER_H + BAR_H, DW - 2 * MARGIN, STATUS_H, LEFT, GRAY, s);
}
/* HTML vs. PDF availability: taken from a downloaded paper's meta when present; otherwise probed with a HEAD request
 * to arxiv.org/html (~0.1 s each) for visible rows only and cached in cache/papers/html.tsv ("ID\t1|0"). */
typedef struct { char id[40]; int ok; } HtmlKnown;
static HtmlKnown *hk;
static int nhk, probing, probe_due;
static double probe_retry_at;
static int paper_html(const Paper *p);
static void hk_path(char *o, size_t n) { snprintf(o, n, "%s/cache/papers/html.tsv", cs_home); }
static void hk_load(void) {
	free(hk);
	hk = NULL, nhk = 0;
	char p[600];
	hk_path(p, sizeof(p));
	char *all = slurp(p, 4 << 20);
	for (char *l = all ? strtok(all, "\n") : NULL; l; l = strtok(NULL, "\n")) {
		char *t = strchr(l, '\t');
		if (!t) continue;
		hk = realloc(hk, (nhk + 1) * sizeof(HtmlKnown));
		snprintf(hk[nhk].id, sizeof(hk[nhk].id), "%.*s", (int)(t - l), l);
		hk[nhk++].ok = t[1] == '1';
	}
	free(all);
}
static int hk_get(const char *id) {
	for (int i = nhk - 1; i >= 0; i--)
		if (!strcmp(hk[i].id, id)) return hk[i].ok;
	return -1;
}
static void hk_put(const char *id, int ok) {
	hk = realloc(hk, (nhk + 1) * sizeof(HtmlKnown));
	snprintf(hk[nhk].id, sizeof(hk[nhk].id), "%s", id);
	hk[nhk++].ok = ok;
	char p[600];
	hk_path(p, sizeof(p));
	FILE *f = fopen(p, "a");
	if (f) fprintf(f, "%s\t%d\n", id, ok), fclose(f);
}
static int html_status(const Paper *p) {   /* 1 HTML, 0 PDF only, -1 not known yet */
	int h = paper_html(p);
	return h >= 0 ? h : hk_get(p->id);
}
static void probed(int st, const char *out, void *ctx) {
	(void)st, (void)ctx;
	probing = 0;
	int got = 0, failed = 0;
	for (const char *l = out ? out : ""; *l;) {
		size_t n = strcspn(l, "\n");
		char id[48] = "";
		int code = 0;
		char line[120];
		snprintf(line, sizeof(line), "%.*s", (int)(n < 119 ? n : 119), l);
		if (sscanf(line, "%47s %d", id, &code) == 2 && (code == 200 || code == 404)) hk_put(id, code == 200), got++;
		else if (id[0]) failed++;
		l += n + (l[n] == '\n');
	}
	if (failed) probe_retry_at = now_ms() + 60000;   /* (no answer: again in a minute) */
	if (got && top() == &papers_screen) redraw(RD_FAST);
}
static void probe_page(void) {   /* the visible papers not known yet, asked of arXiv in one child */
	if (probing || page >= npg || !nlist) { probe_due = 0; return; }
	if (!os_net_online() || now_ms() < probe_retry_at) return;   /* (still due: the tick tries again) */
	char cmd[4096] = "for i in", q[80];
	int n = 0, end = page + 1 < npg ? pstart[page + 1] : nlist;
	for (int i = pstart[page]; i < end; i++) {
		if (html_status(&list[i]) >= 0) continue;
		sh_quote(q, sizeof(q), list[i].id);
		snprintf(cmd + strlen(cmd), sizeof(cmd) - strlen(cmd), " %s", q);
		n++;
	}
	probe_due = 0;
	if (!n) return;
	snprintf(cmd + strlen(cmd), sizeof(cmd) - strlen(cmd),
		 "; do printf '%%s ' \"$i\"; curl -sI -o /dev/null -m 15 -A '%s' -w '%%{http_code}\\n' \"https://arxiv.org/html/$i\" "
		 "2>/dev/null || echo 0; done", UA);
	probing = 1;
	spawn(cmd, probed, NULL);
}
static void draw_row(const Paper *p, double y, double h, int hot_id) {
	double lh = line_h(SEMI, T_PT) * 0.95, x = MARGIN + GUT, ty = y + 14;
	if (p->isnew) disc(MARGIN + 6, ty + lh * 0.55, 5, BLACK);
	/* Opened papers render in regular weight (row_h always measures semibold, which is wider, so opening a paper
	 * never shifts pagination). */
	ty = text_wrap(opened(p) ? SANS : SEMI, T_PT, x, ty, ROW_W, 3, lh, LEFT, BLACK, p->ptitle) + 4;
	char a[600], w[32];
	authors_short(p->authors, a, sizeof(a));
	fit_text(a, sizeof(a), SANS, A_PT, ROW_W);
	text(SANS, A_PT, x, ty, DARK, a);
	ty += line_h(SANS, A_PT);
	/* topic · HTML|PDF · published (PDF in darker semibold to flag abstract-only papers); ★ at right if saved
	 * (omitted in the Saved view, where every row is saved) */
	int hs = html_status(p);
	if (hs < 0) probe_due = 1;
	ago(p->when, w, sizeof(w));
	double mx = text(SANS, M_PT, x, ty, GRAY, p->primary);
	if (hs >= 0) mx = text(SANS, M_PT, mx, ty, GRAY, " · "), mx = text(hs ? SANS : SEMI, M_PT, mx, ty, hs ? GRAY : DARK, hs ? "HTML" : "PDF");
	mx = text(SANS, M_PT, mx, ty, GRAY, " · ");
	text(SANS, M_PT, mx, ty, GRAY, w);
	if (p->saved && topic != SAVED) text_box(SANS, 11, x + ROW_W - 40, ty - 4, 40, line_h(SANS, M_PT) + 6, RIGHT, BLACK, "★");
	hline(MARGIN, DW - MARGIN, y + h - 1, 1, LIGHT);
	hot(hot_id, MARGIN - 10, y + 4, DW - 2 * MARGIN + 20, h - 8, 10);
}
static void list_draw(void) {
	clear_screen(WHITE);
	if (p_tab == 1) {
		header("Papers", papers_files_syncing() ? "Syncing\xe2\x80\xa6" : "Refresh", HOT_REFRESH);
		draw_bar();
		papers_files_draw_status(HEADER_H + BAR_H, STATUS_H);
		papers_files_draw_body(LIST_Y, PAGER_Y);
		return;
	}
	header("Papers", topic == SAVED ? NULL : "Refresh", HOT_REFRESH);
	draw_bar();
	draw_status();
	if (page < npg && nlist) {
		double y = LIST_Y;
		int end = page + 1 < npg ? pstart[page + 1] : nlist;
		for (int i = pstart[page]; i < end; i++) {
			double h = row_h(&list[i]);
			draw_row(&list[i], y, h, HOT_ROW0 + i - pstart[page]);
			y += h;
		}
	} else if (page >= npg && nlist) {
		int loading = fetching || ((want_fetch & WANT_MORE) && os_net_online());
		text_box(SANS, 11, MARGIN, 420, DW - 2 * MARGIN, 60, CENTRE, DARK,
			 loading ? "Loading more…" : fetch_failed ? "Couldn't reach arXiv." : "More papers load here when Wi-Fi is connected.");
		if (!loading && fetch_failed) text_box(SANS, 9, MARGIN, 480, DW - 2 * MARGIN, 50, CENTRE, GRAY, "(arXiv didn't answer: swipe back and forth to try again)");
	} else {
		const char *a = topic == SAVED ? "No saved papers yet" : fetching ? "Getting the newest papers…" : "No papers yet";
		const char *b = topic == SAVED ? "Open a paper and tap Save: it's kept here, and its chat with the Agent too."
			      : fetching ? "From arXiv, a few seconds." : "They come from arXiv as soon as Wi-Fi is connected.";
		text_box(SEMI, 13, MARGIN, 380, DW - 2 * MARGIN, 60, CENTRE, BLACK, a);
		text_wrap(SANS, 10, MARGIN + 50, 450, DW - 2 * MARGIN - 100, 0, 0, CENTRE, DARK, b);
	}
	pager(PAGER_Y, page, total_pages());   /* (with its ‹ › buttons: ui.c) */
}
static void go_page(int d) {
	int n = total_pages(), np = page + d;
	if (np < 0) np = 0;
	if (np >= n) np = n - 1;
	if (np == page && !(np >= npg && !fetching)) return;
	page = np;
	if (page >= npg && more_available()) fetch_page(pages_cached);
	redraw(RD_FAST);
}
/* Deep copy of the currently open paper so a background list refresh cannot invalidate it while open. */
static Paper shown;
static void show_paper(const Paper *p) {
	paper_free(&shown);
	shown = *p;
	shown.title = strdup(p->title), shown.ptitle = strdup(p->ptitle), shown.authors = strdup(p->authors);
	shown.abstract = strdup(p->abstract), shown.comment = strdup(p->comment);
	push(&paper_screen);
}
static char shown_status[160];
static void list_event(const Ev *e) {
	if (e->type == EV_TAP && (e->hot == HOT_PTAB0 || e->hot == HOT_PTAB0 + 1)) {
		int nt = e->hot - HOT_PTAB0;
		if (nt != p_tab) {
			p_tab = nt;
			shown_status[0] = 0;
			redraw(RD_FAST);
		}
		return;
	}
	if (p_tab == 1) {
		if (e->type == EV_TAP && e->hot == HOT_BACK) { pop(); return; }
		if (e->type == EV_TAP && e->hot == HOT_REFRESH) {
			papers_files_refresh_tap();
			redraw(RD_FAST);
			return;
		}
		papers_files_event(e);
		return;
	}
	if (e->type == EV_SWIPE) {
		if (e->dir == 'l' || e->dir == 'u') go_page(1);
		else if (e->dir == 'r' || e->dir == 'd') go_page(-1);
		return;
	}
	if (e->type == EV_KEY) { go_page(!strcmp(e->key, "pageup") ? -1 : 1); return; }
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_REFRESH) {
		fetch_failed = 0;
		refresh_if_stale(1);
		draw_status();
		update(drect(0, HEADER_H + BAR_H, DW, STATUS_H), WF_GL16, 0);
		return;
	}
	if (e->hot == HOT_BAR) { push(&papers_topics_screen); return; }
	if (e->hot == HOT_PREV || e->hot == HOT_NEXT) { go_page(e->hot == HOT_PREV ? -1 : 1); return; }
	if (e->hot >= HOT_ROW0 && page < npg) {
		int i = pstart[page] + e->hot - HOT_ROW0;
		if (i >= 0 && i < nlist) show_paper(&list[i]);
	}
}
static void list_tick(void) {
	papers_files_tick();
	if (p_tab == 1) return;
	kick_wanted();   /* (Wi-Fi came up, or a previous fetch finished while another was queued) */
	if (probe_due) probe_page();   /* (the page drawn has papers not known as HTML or PDF yet) */
	char s[160];
	status_text(s, sizeof(s));
	if (strcmp(s, shown_status) && !redraw_pending()) {   /* (the status changed: its strip) */
		snprintf(shown_status, sizeof(shown_status), "%s", s);
		draw_status();
		update(drect(0, HEADER_H + BAR_H, DW, STATUS_H), WF_GL16, 0);
	}
}
static void topic_state(int save) {   /* papers/topic: the topic last chosen */
	char p[600], b[32];
	snprintf(p, sizeof(p), "%s/papers/topic", cs_home);
	if (save) {
		char d[600];
		snprintf(d, sizeof(d), "%s/papers", cs_home);
		mkdir(d, 0755);
		write_file(p, TOPICS[topic].key);
		return;
	}
	topic = 0;
	if (read_file(p, b, sizeof(b)) <= 0) return;
	b[strcspn(b, "\n")] = 0;
	for (int i = 0; i < NTOPIC; i++)
		if (!strcmp(b, TOPICS[i].key)) topic = i;
}
static void set_topic(int t) {
	topic = t, page = 0, fetch_failed = 0, want_fetch = 0;
	if (seen_before[topic] < 0) seen_before[topic] = TOPICS[topic].query[0] ? seen_get(TOPICS[topic].key) : 0;
	topic_state(1);
	load_topic();
	refresh_if_stale(0);
}
static void list_enter(void) {
	p_tab = p_want_tab >= 0 ? p_want_tab : 0;
	p_want_tab = -1;
	if (getenv("CYBERSLATE_PAPERS_TAB")) {
		int t = atoi(getenv("CYBERSLATE_PAPERS_TAB"));
		if (t == 0 || t == 1) p_tab = t;
	}
	papers_files_enter();
	topics_build();
	for (int i = 0; i < MAXT; i++) seen_before[i] = -1;   /* (read once a session: the dots last while it's open) */
	hk_load();
	saved_load();
	topic_state(0);
	shown_status[0] = 0;
	set_topic(topic);
	logm("papers: %s, %d cached (%d pages)%s", TOPICS[topic].key, nlist, pages_cached, want_fetch ? ", waiting for Wi-Fi" : "");
}
static void list_resume(void) {   /* back from a paper (it may have been saved, or opened), or from choosing topics */
	papers_files_resume();
	saved_load();
	if (topics_rev != papers_topics_rev) {   /* (the topics changed: this one kept if it's still there) */
		char was[24];
		snprintf(was, sizeof(was), "%s", TOPICS[topic].key);
		topics_build();
		int t = 0;
		for (int i = 0; i < NTOPIC; i++)
			if (!strcmp(was, TOPICS[i].key)) t = i;
		for (int i = 0; i < MAXT; i++) seen_before[i] = -1;
		set_topic(t);
		return;
	}
	for (int i = 0; i < nlist; i++)
		if (TOPICS[topic].query[0]) list[i].saved = is_saved(list[i].id);
}
static void list_leave(void) {
	papers_files_leave();
	want_fetch = 0;
	list_free();
}
Screen papers_screen = {
	.name = "papers", .enter = list_enter, .draw = list_draw, .event = list_event, .tick = list_tick, .leave = list_leave,
	.resume = list_resume,
};

/* ---- choosing a topic (an overlay under the bar) ------------------------------------------------------------------ */
/* Followed topics plus Choose topics › (papers_topics.c); row height tightens when many are shown. Above 12 followed
 * (up to FOLLOW_MAX = 24), followed topics lay out two across between All my topics and Saved, which keep full rows. */
#define TROW (NTOPIC + 1 > 12 ? 56.0 : 66.0)
#define HOT_CHOOSE (HOT_TOPIC0 + MAXT)
static int two_across(void) { return NTOPIC - 2 > 12; }
static int topic_rows(void) { return two_across() ? 2 + (NTOPIC - 1) / 2 : NTOPIC; }   /* (All, the followed, Saved) */
static void topic_cell(int i, double *x, double *y, double *w) {   /* topic I's row (or half row) under Y0 = 0 */
	double half = (DW - 2 * MARGIN) / 2;
	*x = 0, *w = DW, *y = i * TROW;
	if (!two_across() || i == 0) return;
	if (i == SAVED) { *y = (topic_rows() - 1) * TROW; return; }
	*y = (1 + (i - 1) / 2) * TROW;
	*x = (i - 1) % 2 ? MARGIN + half : 0, *w = (i - 1) % 2 ? DW - MARGIN - half : MARGIN + half;
}
static Rect topics_area(void) { return drect(0, HEADER_H + BAR_H - 2, DW, (topic_rows() + 1) * TROW + 24); }
static void topics_draw(void) {
	double y0 = HEADER_H + BAR_H - 2, rows = topic_rows();
	fill_rect(0, y0, DW, (rows + 1) * TROW + 24, WHITE);
	hline(0, DW, y0 + (rows + 1) * TROW + 22, 2.5, BLACK);
	for (int i = 0; i < NTOPIC; i++) {
		double cx, cy, cw;
		topic_cell(i, &cx, &cy, &cw);
		double y = y0 + 8 + cy, lx = (cx ? cx : MARGIN) + 18, rx = cx + cw - (cx + cw >= DW ? MARGIN : 14);
		int half = cw < DW;
		if (i == topic) round_rect(lx - 22, y + 14, 6, TROW - 28, 3, BLACK);
		const char *name = TOPICS[i].name;
		char lab[64] = "", nm[100];
		if (i == SAVED) snprintf(lab, sizeof(lab), "%d", nsaved);
		else if (strcmp(TOPICS[i].key, "all")) snprintf(lab, sizeof(lab), "%s", TOPICS[i].key);
		else snprintf(lab, sizeof(lab), NTOPIC - 2 == 1 ? "the one below" : "the %d below", NTOPIC - 2);
		double lw = 190, fs = half ? 10 : 11;
		if (half) fit_text(lab, sizeof(lab), SANS, 8, 96), lw = text_w(SANS, 8, lab) + 8;   /* (the name first: "cond-mat.st…") */
		snprintf(nm, sizeof(nm), "%s", i == SAVED ? "★ Saved" : name);
		fit_text(nm, sizeof(nm), i == topic ? SEMI : SANS, fs, rx - lx - lw - 8);
		text_box(i == topic ? SEMI : SANS, fs, lx, y, rx - lx - lw - 8, TROW, LEFT, BLACK, nm);
		text_box(SANS, half ? 8 : 9, rx - lw, y, lw, TROW, RIGHT, GRAY, lab);
		int last = i == SAVED || (two_across() ? i == 0 || cy == (topic_rows() - 2) * TROW : i == SAVED - 1);   /* (gray: around the followed) */
		hline(lx, rx, y + TROW, 1, last ? GRAY : LIGHT);
		if (half && cx) fill_rect(cx - 1, y + 12, 1.5, TROW - 24, LIGHT);   /* (between the two) */
		hot(HOT_TOPIC0 + i, cx, y, cw, TROW, 0);
	}
	double y = y0 + 8 + rows * TROW;
	text_box(SANS, 11, MARGIN + 18, y, DW - 2 * MARGIN - 60, TROW, LEFT, BLACK, "Choose topics");
	text_box(SANS, 9, DW - MARGIN - 230, y, 200, TROW, RIGHT, GRAY, "all of arXiv's");
	text_box(SEMI, 12, DW - MARGIN - 26, y, 26, TROW, RIGHT, BLACK, "\xe2\x80\xba");
	hot(HOT_CHOOSE, 0, y, DW, TROW, 0);
}
static void topics_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	int i = e->hot - HOT_TOPIC0;
	pop();   /* (a tap outside: just closes) */
	if (e->hot == HOT_CHOOSE) { push(&papers_choose_screen); return; }
	if (i >= 0 && i < NTOPIC && i != topic) {
		set_topic(i);
		redraw(RD_FULL);
	}
}
Screen papers_topics_screen = {
	.name = "papers_topics", .draw = topics_draw, .event = topics_event, .overlay = 1, .area = topics_area,
};

/* ---- a paper -------------------------------------------------------------------------------------------------------- */
#define BTN_H 80.0
#define BTN_Y (DH - BTN_H - 24)
#define MSG_Y (BTN_Y - 50)      /* a line of news (downloading, no HTML version…) above the buttons */
#define TOP_Y (HEADER_H + 22)
static Rich *abs_r;
static int apage, busy;   /* busy: the action waiting for the download (HOT_READ/HOT_NEWCHAT) */
static int allchats;   /* count of Agent chats about this paper (enables History button) */
static double chats_top(void) { return MSG_Y - 8; }
static char busy_id[40];  /* … of this paper */
static char pmsg[300];
static double head_h;     /* the title block above the abstract (page 1) */
static Paper *P(void) { return &shown; }
static int busy_here(void) { return busy && shown.id[0] && !strcmp(busy_id, shown.id); }
static void meta_line(const Paper *p, char *o, size_t n) {   /* arXiv:ID · cs.LG (also cs.AI …) · Oct 29, 2026 · comment */
	char date[32] = "", also[200] = "";
	if (p->when) {
		time_t t = (time_t)p->when;
		struct tm tm;
		localtime_r(&t, &tm);
		strftime(date, sizeof(date), "%b %e, %Y", &tm);
		for (char *s = strstr(date, "  "); s; s = strstr(date, "  ")) memmove(s, s + 1, strlen(s));
	}
	for (const char *c = p->cats; *c;) {   /* the other categories */
		size_t l = strcspn(c, " ");
		if (strncmp(c, p->primary, l) || strlen(p->primary) != l)
			snprintf(also + strlen(also), sizeof(also) - strlen(also), "%s%.*s", also[0] ? ", " : "", (int)l, c);
		c += l + (c[l] == ' ');
	}
	snprintf(o, n, "arXiv:%s · %s%s%s%s · %s%s%s", p->id, p->primary, also[0] ? " (also " : "", also, also[0] ? ")" : "", date,
		 p->comment[0] ? " · " : "", p->comment);
}
static double title_block(int draw) {   /* returns its height */
	const Paper *p = P();
	double y = TOP_Y, w = DW - 2 * MARGIN;
	if (draw) y = text_wrap(SEMI, 13, MARGIN, y, w, 6, 0, LEFT, BLACK, p->ptitle);
	else y += text_lines(SEMI, 13, w, p->ptitle) * line_h(SEMI, 13);
	y += 10;
	if (draw) y = text_wrap(SANS, 9, MARGIN, y, w, 3, 0, LEFT, DARK, p->authors);
	else y += (text_lines(SANS, 9, w, p->authors) > 3 ? 3 : text_lines(SANS, 9, w, p->authors)) * line_h(SANS, 9);
	y += 6;
	char m[1000];
	meta_line(p, m, sizeof(m));
	if (draw) y = text_wrap(SANS, 8.5, MARGIN, y, w, 3, 0, LEFT, GRAY, m);
	else y += (text_lines(SANS, 8.5, w, m) > 3 ? 3 : text_lines(SANS, 8.5, w, m)) * line_h(SANS, 8.5);
	y += 18;
	if (draw) text(SEMI, 9, MARGIN, y, DARK, "Abstract");
	if (draw && html_status(p) == 0) text_box(SEMI, 9, DW - MARGIN - 200, y, 200, line_h(SEMI, 9), RIGHT, DARK, "PDF only");
	y += line_h(SEMI, 9) + 6;
	return y - TOP_Y;
}
static void layout_abstract(void) {
	rich_free(abs_r);
	head_h = title_block(0);
	char *a = tex_inline(P()->abstract, 0);
	RichOpts o = {.markdown = 0, .pt = 9.5, .x = MARGIN, .w = DW - 2 * MARGIN, .first_top = TOP_Y + head_h, .top = TOP_Y,
		      .bottom = chats_top() - 66};
	abs_r = rich_layout(a, &o);
	free(a);
}
static int paper_html(const Paper *p) {   /* the book's meta: 1 the paper itself, 0 the abstract alone, -1 not made yet */
	if (p->html_c > 0) return p->html_c - 2;
	char d[700], m[760], b[4096];
	paper_dir(p, d, sizeof(d));
	snprintf(m, sizeof(m), "%s/meta", d);
	int r = read_file(m, b, sizeof(b)) <= 0 ? -1 : (strstr(b, "\nhtml=1") ? 1 : 0);
	((Paper *)p)->html_c = (signed char)(r + 2);
	return r;
}
static void when_of(long t, char *o, size_t n) {   /* "Today 5:57 PM", "Yesterday 9:10 AM", "Oct 29" */
	time_t tt = (time_t)t, now = time(NULL);
	struct tm a, b;
	localtime_r(&tt, &a);
	localtime_r(&now, &b);
	char h[16];
	strftime(h, sizeof(h), "%I:%M %p", &a);
	long days = ((long)now - (long)t + (a.tm_hour * 3600L + a.tm_min * 60) - (b.tm_hour * 3600L + b.tm_min * 60)) / 86400;
	if (a.tm_yday == b.tm_yday && a.tm_year == b.tm_year) snprintf(o, n, "Today %s", h[0] == '0' ? h + 1 : h);
	else if (days <= 1) snprintf(o, n, "Yesterday %s", h[0] == '0' ? h + 1 : h);
	else {
		strftime(o, n, "%b %e", &a);
		for (char *s2 = strstr(o, "  "); s2; s2 = strstr(o, "  ")) memmove(s2, s2 + 1, strlen(s2));
	}
}
static void load_chats(void) {
	char d[700];
	char key[200];
	paper_dir(P(), d, sizeof(d));
	chat_key_of(d, key, sizeof(key));
	allchats = chat_list(key, NULL, 0);
}
static void paper_draw(void) {
	clear_screen(WHITE);
	header("Paper", P()->saved ? "★ Saved" : "☆ Save", HOT_SAVE);
	if (apage == 0) title_block(1);
	rich_draw(abs_r, apage);
	int pages = rich_pages(abs_r);
	if (pages > 1) pager(chats_top() - 66, apage, pages);
	if (pmsg[0]) text_wrap(SANS, 8.5, MARGIN, MSG_Y, DW - 2 * MARGIN, 2, 0, CENTRE, DARK, pmsg);
	/* Read · Chat (new chat) · History (list of earlier chats) */
	double gap = 16, bw = (DW - 2 * MARGIN - 2 * gap) / 3, x = MARGIN;
	static const char *L[] = {"Read", "Chat", "History"};
	static const int H[] = {HOT_READ, HOT_NEWCHAT, HOT_HISTORY};
	for (int i = 0; i < 3; i++, x += bw + gap) {
		int off = busy_here() || (H[i] == HOT_HISTORY && !allchats);
		if (off) {
			round_frame(x, BTN_Y, bw, BTN_H, 18, 2.5, busy_here() && busy == H[i] ? BLACK : LIGHT);
			text_box(SEMI, 11, x, BTN_Y, bw, BTN_H, CENTRE, busy_here() && busy == H[i] ? BLACK : GRAY, L[i]);
		} else button(H[i], x, BTN_Y, bw, BTN_H, L[i], i == 0);
	}
}
static void act(int what);
static void act_now(int what) {   /* the paper's book is there: open it, or the Agent on it */
	const Paper *p = P();
	char d[700];
	paper_dir(p, d, sizeof(d));
	pmsg[0] = 0;
	if (what == HOT_READ) reader_open_dir(d);
	else chat_about(d, p->ptitle, 1);   /* (a new chat about it) */
}
static void prepared(int st, const char *out, void *ctx) {
	(void)ctx;
	int what = busy, mine = busy_here();   /* (the paper on screen is the one downloaded) */
	busy = 0;
	for (int i = 0; i < nlist; i++)
		if (!strcmp(list[i].id, busy_id)) { list[i].opened_c = 0; list[i].html_c = 0; }
	logm("papers: %s %s (%d)", busy_id, st == 0 ? "ready" : "failed", st);
	if (!mine || top() != &paper_screen) return;   /* (it's in the cache for next time) */
	if (st == 0) { act_now(what); return; }
	if (st == 3) snprintf(pmsg, sizeof(pmsg), "Couldn't reach arXiv (%s). Is the Wi-Fi connected to the internet?",
			      out && strstr(out, "NET ") ? strstr(out, "NET ") + 4 : "no answer");
	else snprintf(pmsg, sizeof(pmsg), "Couldn't make a book of this paper (its ingest.log says why).");
	pmsg[strcspn(pmsg, "\n")] = 0;
	if (st == 3) os_net_check();
	redraw(RD_FAST);
}
/* download arxiv.org/html/<id> (if it's there: a 404 means PDF only) and make the book, in a child; then WHAT */
static void act(int what) {
	if (busy) {
		if (!busy_here()) snprintf(pmsg, sizeof(pmsg), "Another paper is downloading: a moment."), redraw(RD_FAST);
		return;
	}
	const Paper *p = P();
	int h = paper_html(p);
	if (h == 1 || (h == 0 && what != HOT_READ) || (h == 0 && !os_net_online())) { act_now(what); return; }
	if (!os_net_online()) {
		snprintf(pmsg, sizeof(pmsg), "%s", os_net_off_say("No Wi-Fi yet: the paper downloads once it's connected."));
		redraw(RD_FAST);
		return;
	}
	char d[700], info[760], q1[760], q2[800], q3[200], q4[600], cmd[3000];
	paper_dir(p, d, sizeof(d));
	for (char *c = d + strlen(cs_home) + 1; *c; c++)   /* (cache/, cache/books/, then its own) */
		if (*c == '/') *c = 0, mkdir(d, 0755), *c = '/';
	mkdir(d, 0755);
	snprintf(info, sizeof(info), "%s/info", d);
	FILE *f = fopen(info, "wb");
	if (!f) { snprintf(pmsg, sizeof(pmsg), "Can't write %s", info); redraw(RD_FAST); return; }
	fputs("id=", f), field(f, p->id, 1);
	fputs("title=", f), field(f, p->title, 1);
	fputs("authors=", f), field(f, p->authors, 1);
	fputs("published=", f), field(f, p->pub, 1);
	fputs("primary=", f), field(f, p->primary, 1);
	fputs("cats=", f), field(f, p->cats, 1);
	fputs("comment=", f), field(f, p->comment, 1);
	fputs("abstract=", f), field(f, p->abstract, 1);
	fclose(f);
	char url[200];
	snprintf(url, sizeof(url), "https://arxiv.org/html/%s", p->id);
	sh_quote(q1, sizeof(q1), d);
	sh_quote(q2, sizeof(q2), self_exe);
	sh_quote(q3, sizeof(q3), url);
	snprintf(q4, sizeof(q4), "%s", UA);
	snprintf(cmd, sizeof(cmd),
		 "d=%s; code=$(curl -sS -L --compressed -m 90 -A '%s' -o \"$d/source.tmp\" -w '%%{http_code}' %s 2>/dev/null); "
		 "case \"$code\" in 200) mv -f \"$d/source.tmp\" \"$d/source.html\" ;; 404) rm -f \"$d/source.tmp\" \"$d/source.html\" ;; "
		 "*) rm -f \"$d/source.tmp\"; echo \"NET $code\"; exit 3 ;; esac; exec %s paper-ingest \"$d\"",
		 q1, q4, q3, q2);
	busy = what;
	snprintf(busy_id, sizeof(busy_id), "%s", p->id);
	snprintf(pmsg, sizeof(pmsg), "Downloading the paper from arXiv…");
	logm("papers: downloading %s", p->id);
	spawn(cmd, prepared, NULL);
	redraw(RD_FAST);
}
static void paper_event(const Ev *e) {
	int pages = rich_pages(abs_r);
	if (pager_event(e, &apage, pages, PG_POP)) return;
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }   /* (a download carries on, and lands in the cache) */
	if (e->hot == HOT_SAVE) {
		save_toggle(P());
		for (int i = 0; i < nlist; i++)   /* (the list's copy too) */
			if (!strcmp(list[i].id, shown.id)) list[i].saved = shown.saved;
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_READ || e->hot == HOT_NEWCHAT) act(e->hot);
	if (e->hot == HOT_HISTORY && allchats && !busy_here()) pmsg[0] = 0, push(&paper_chats_screen);
}
static void paper_enter(void) {
	apage = 0, pmsg[0] = 0;
	if (busy_here()) snprintf(pmsg, sizeof(pmsg), "Downloading the paper from arXiv…");
	load_chats();
	layout_abstract();
}
static void paper_resume(void) {   /* back from the Reader or the Agent: its chats may have changed */
	pmsg[0] = 0;
	load_chats();
	layout_abstract();
	if (apage >= rich_pages(abs_r)) apage = rich_pages(abs_r) - 1;
}
static void paper_leave(void) {
	rich_free(abs_r);
	abs_r = NULL;
	paper_free(&shown);
	memset(&shown, 0, sizeof(shown));   /* (a download finishing later finds no paper: busy_here 0) */
}
Screen paper_screen = {
	.name = "paper", .enter = paper_enter, .draw = paper_draw, .event = paper_event, .leave = paper_leave, .resume = paper_resume,
};

/* ---- the chats about a paper (its History button): the first question and when; a tap reopens one ---------------- */
#define HROW 100.0
#define H_LIST_Y (HEADER_H + 8)
#define H_PAGER_Y (DH - 74)
#define H_PER ((int)((H_PAGER_Y - H_LIST_Y) / HROW))
static ChatRef hchats[60];
static int nh, hpage;
static int h_pages(void) { return nh ? (nh + H_PER - 1) / H_PER : 1; }
static void hist_enter(void) {
	char d[700], key[200];
	paper_dir(P(), d, sizeof(d));
	chat_key_of(d, key, sizeof(key));
	nh = chat_list(key, hchats, 60);
	if (nh > 60) nh = 60;
	hpage = 0;
}
static void hist_draw(void) {
	clear_screen(WHITE);
	header("Chats about this paper", NULL, 0);
	int first = hpage * H_PER;
	for (int k = 0; k < H_PER && first + k < nh; k++) {
		const ChatRef *c = &hchats[first + k];
		double y = H_LIST_Y + k * HROW;
		char q[200], w[48];
		snprintf(q, sizeof(q), "“%s”", c->title[0] ? c->title : "(no question yet)");
		when_of(c->when, w, sizeof(w));
		text_wrap(SANS, 10.5, MARGIN, y + 12, DW - 2 * MARGIN - 30, 2, 0, LEFT, BLACK, q);
		text(SANS, 8.5, MARGIN, y + HROW - 38, GRAY, w);
		text_box(SANS, 12, DW - MARGIN - 24, y, 24, HROW, RIGHT, DARK, "›");
		hline(MARGIN, DW - MARGIN, y + HROW - 2, 1, LIGHT);
		hot(HOT_CHAT0 + k, MARGIN - 10, y + 2, DW - 2 * MARGIN + 20, HROW - 6, 10);
	}
	pager(H_PAGER_Y, hpage, h_pages());
}
static void hist_event(const Ev *e) {
	int np = h_pages();
	if (pager_event(e, &hpage, np, PG_POP)) return;
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	int i = hpage * H_PER + e->hot - HOT_CHAT0;
	if (e->hot >= HOT_CHAT0 && i < nh) {   /* that chat, over the paper (Back from it returns to the paper) */
		char id[40];
		snprintf(id, sizeof(id), "%s", hchats[i].id);
		pop();
		chat_take(id);
	}
}
Screen paper_chats_screen = {.name = "paper_chats", .enter = hist_enter, .draw = hist_draw, .event = hist_event};

/* ---- Apps › hold Papers: per-app settings (RApp.settings) ----------------------------------------------------------- */
enum { HOT_SET_TOPICS = SETTING_HOT0 };
double papers_settings(double y) {
	char f[FOLLOW_MAX][24], v[FOLLOW_MAX * 26 + 8] = "";
	int n = papers_followed(f, FOLLOW_MAX);
	for (int i = 0; i < n; i++) snprintf(v + strlen(v), sizeof(v) - strlen(v), "%s%s", i ? ", " : "", f[i]);
	y = setting_section(y, "TOPICS");
	char lab[24];
	snprintf(lab, sizeof(lab), "%d followed", n);
	y = setting_row(y, HOT_SET_TOPICS, lab, v);
	text_wrap(SANS, 8.5, MARGIN, y + 10, DW - 2 * MARGIN, 3, 0, LEFT, GRAY,
		  "Any of arXiv's categories, 24 at most: each has its tab in Papers, and All my topics has them all.");
	return y;
}
int papers_settings_tap(const Ev *e) {
	if (e->hot != HOT_SET_TOPICS) return 0;
	push(&papers_choose_screen);
	return 1;
}
