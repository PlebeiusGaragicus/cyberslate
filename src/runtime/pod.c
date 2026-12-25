/*
 * pod.c — Podcasts' shows and episodes: see pod.h. The files are tab-separated lines (tabs and line breaks
 * in a title become spaces); a notes line keeps its paragraphs as \x1e. `pod-feed` (a child, after curl) reads an RSS
 * feed with the Reader's forgiving XML parser: the channel's title, author (itunes:author) and artwork (itunes:image,
 * else image/url); each item's guid, title, pubDate (RFC 822, or ISO 8601), enclosure (url, length), itunes:duration
 * (s, M:S or H:M:S) and notes (the longest of content:encoded, description, itunes:summary: HTML made text). The newest
 * 300 are kept.
 */
#include <ctype.h>
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "pod.h"
#include "reader/xml.h"
#include "ui.h"

#define MAX_EPS 300
#define MAX_NOTES 8000

const char *pod_root(void) {
	const char *e = getenv("PODCASTS_DIR");
	return e && *e ? e : CS_DEFAULT_STORAGE "/podcasts";
}
void pod_path(char *o, size_t n, const char *name) { snprintf(o, n, "%s/podcasts/%s", cs_home, name); }
void pod_id(const char *s, char *out) {
	uint64_t h = 1469598103934665603ULL;
	for (; *s; s++) h = (h ^ (unsigned char)*s) * 1099511628211ULL;
	snprintf(out, 17, "%016llx", (unsigned long long)h);
}
static char *dup0(const char *s) { return strdup(s ? s : ""); }
static void clean(char *s) {   /* (one line: tabs and line breaks as spaces, spaces at the ends gone) */
	for (char *c = s; *c; c++) if (*c == '\t' || *c == '\n' || *c == '\r') *c = ' ';
	char *b = s;
	while (*b == ' ') b++;
	memmove(s, b, strlen(b) + 1);
	size_t k = strlen(s);
	while (k && s[k - 1] == ' ') s[--k] = 0;
}
static int split(char *l, char **f, int max) {   /* the line's tab-separated fields, in place */
	size_t k = strlen(l);
	while (k && (l[k - 1] == '\n' || l[k - 1] == '\r')) l[--k] = 0;
	int n = 0;
	f[n++] = l;
	for (char *c = l; *c && n < max; c++)
		if (*c == '\t') *c = 0, f[n++] = c + 1;
	return n;
}
static void put_field(FILE *f, const char *s, int last) {
	for (; s && *s; s++) fputc(*s == '\t' || *s == '\n' || *s == '\r' ? ' ' : *s, f);
	fputc(last ? '\n' : '\t', f);
}
static void mkdirs(void) {
	char p[1200];
	snprintf(p, sizeof(p), "%s/podcasts", cs_home);
	mkdir(p, 0755);
}
static FILE *open_tmp(const char *name, char *tmp, size_t n) {   /* NAME.tmp, renamed by close_tmp */
	mkdirs();
	char p[1200];
	pod_path(p, sizeof(p), name);
	snprintf(tmp, n, "%s.tmp", p);
	return fopen(tmp, "w");
}
static void close_tmp(FILE *f, const char *tmp) {
	if (!f) return;
	fclose(f);
	char to[1200];
	snprintf(to, sizeof(to), "%s", tmp);
	to[strlen(to) - 4] = 0;
	rename(tmp, to);
}

/* ---- the files ------------------------------------------------------------------------------------------------- */
static void free_eps(PodShow *s) {
	for (int i = 0; i < s->nep; i++) free(s->ep[i].url), free(s->ep[i].title);
	free(s->ep), s->ep = NULL, s->nep = 0;
}
static PodEp *find_ep(PodShow *s, const char *id) {
	for (int i = 0; i < s->nep; i++)
		if (!strcmp(s->ep[i].id, id)) return &s->ep[i];
	return NULL;
}
static PodEp *read_eps(const PodShow *s, int *n) {
	char p[1200], name[40];
	snprintf(name, sizeof(name), "%s.eps", s->id);
	pod_path(p, sizeof(p), name);
	*n = 0;
	FILE *f = fopen(p, "r");
	if (!f) return NULL;
	PodEp *ep = NULL;
	int cap = 0;
	char *l = NULL;
	size_t ln = 0;
	while (getline(&l, &ln, f) > 0) {
		char *v[6];
		if (split(l, v, 6) < 6 || strlen(v[0]) != 16) continue;
		if (*n == cap) cap = cap ? cap * 2 : 64, ep = realloc(ep, sizeof(PodEp) * (size_t)cap);
		PodEp *e = &ep[(*n)++];
		memset(e, 0, sizeof(*e));
		snprintf(e->id, sizeof(e->id), "%s", v[0]);
		e->pub = atol(v[1]), e->ms = atof(v[2]), e->size = atoll(v[3]);
		e->url = strdup(v[4]), e->title = strdup(v[5]);
	}
	free(l);
	fclose(f);
	return ep;
}
int pod_read_eps(PodShow *s) {
	int n;
	PodEp *ep = read_eps(s, &n);
	if (!ep && !n) return -1;
	for (int i = 0; i < n; i++) {   /* (what was ours, kept) */
		PodEp *o = find_ep(s, ep[i].id);
		if (!o) continue;
		ep[i].played = o->played, ep[i].at = o->at, ep[i].when = o->when, ep[i].added = o->added;
		if (o->ms > 0 && ep[i].ms <= 0) ep[i].ms = o->ms;
	}
	for (int i = 0; i < s->nep; i++) {   /* (in Episodes and gone from the feed: stays, at the end) */
		PodEp *o = &s->ep[i];
		int found = 0;
		for (int k = 0; k < n && !found; k++) found = !strcmp(ep[k].id, o->id);
		if (found || !o->added || o->played) continue;
		ep = realloc(ep, sizeof(PodEp) * (size_t)(n + 1));
		ep[n] = *o, ep[n].url = strdup(o->url), ep[n].title = strdup(o->title);
		n++;
	}
	free_eps(s);
	s->ep = ep, s->nep = n;
	return n;
}
void pod_write_eps(const PodShow *s) {
	char tmp[1200], name[40];
	snprintf(name, sizeof(name), "%s.eps", s->id);
	FILE *f = open_tmp(name, tmp, sizeof(tmp));
	if (!f) return;
	for (int i = 0; i < s->nep; i++) {
		const PodEp *e = &s->ep[i];
		fprintf(f, "%s\t%ld\t%.0f\t%lld\t", e->id, e->pub, e->ms, e->size);
		put_field(f, e->url, 0), put_field(f, e->title, 1);
	}
	close_tmp(f, tmp);
}
void pod_load(Pods *p) {
	memset(p, 0, sizeof(*p));
	char path[1200], b[64];
	pod_path(path, sizeof(path), "shows.tsv");
	FILE *f = fopen(path, "r");
	char *l = NULL;
	size_t ln = 0;
	int cap = 0;
	while (f && getline(&l, &ln, f) > 0) {
		char *v[8];
		if (split(l, v, 8) < 8 || strlen(v[0]) != 16) continue;
		if (p->n == cap) cap = cap ? cap * 2 : 16, p->s = realloc(p->s, sizeof(PodShow) * (size_t)cap);
		PodShow *s = &p->s[p->n++];
		memset(s, 0, sizeof(*s));
		snprintf(s->id, sizeof(s->id), "%s", v[0]);
		s->since = atol(v[1]), s->checked = atol(v[2]), s->latest = atol(v[3]);
		s->feed = strdup(v[4]), s->art = strdup(v[5]), s->title = strdup(v[6]), s->author = strdup(v[7]);
		s->ep = read_eps(s, &s->nep);
	}
	if (f) fclose(f);
	pod_path(path, sizeof(path), "state.tsv");
	f = fopen(path, "r");
	while (f && getline(&l, &ln, f) > 0) {
		char *v[6];
		if (split(l, v, 6) < 6) continue;
		for (int i = 0; i < p->n; i++) {
			if (strcmp(p->s[i].id, v[0])) continue;
			PodEp *e = find_ep(&p->s[i], v[1]);
			if (e) e->played = atoi(v[2]), e->at = atof(v[3]), e->when = atol(v[4]), e->added = atol(v[5]);
			break;
		}
	}
	if (f) fclose(f);
	free(l);
	pod_path(path, sizeof(path), "saved.txt");
	if (read_file(path, b, sizeof(b)) > 0) p->saved = atof(b);
}
void pod_free(Pods *p) {
	for (int i = 0; i < p->n; i++) {
		PodShow *s = &p->s[i];
		free_eps(s);
		free(s->feed), free(s->title), free(s->author), free(s->art);
	}
	free(p->s);
	memset(p, 0, sizeof(*p));
}
/* the places only (state.tsv, saved.txt): what changes while something plays. Called every 10 s while playing, so
 * shows.tsv isn't rewritten on each save */
void pod_save_state(const Pods *p) {
	char tmp[1200], b[64];
	FILE *f = open_tmp("state.tsv", tmp, sizeof(tmp));
	for (int i = 0; f && i < p->n; i++)
		for (int k = 0; k < p->s[i].nep; k++) {
			const PodEp *e = &p->s[i].ep[k];
			if (e->played || e->at > 0 || e->when || e->added)
				fprintf(f, "%s\t%s\t%d\t%.0f\t%ld\t%ld\n", p->s[i].id, e->id, e->played, e->at, e->when, e->added);
		}
	close_tmp(f, tmp);
	pod_path(tmp, sizeof(tmp), "saved.txt");
	snprintf(b, sizeof(b), "%.0f\n", p->saved);
	write_file(tmp, b);
}
void pod_save(const Pods *p) {
	char tmp[1200];
	FILE *f = open_tmp("shows.tsv", tmp, sizeof(tmp));
	for (int i = 0; f && i < p->n; i++) {
		const PodShow *s = &p->s[i];
		fprintf(f, "%s\t%ld\t%ld\t%ld\t", s->id, s->since, s->checked, s->latest);
		put_field(f, s->feed, 0), put_field(f, s->art, 0), put_field(f, s->title, 0), put_field(f, s->author, 1);
	}
	close_tmp(f, tmp);
	pod_save_state(p);
}
int pod_add(Pods *p, const char *feed, const char *title, const char *author, const char *art) {
	char id[17];
	pod_id(feed, id);
	for (int i = 0; i < p->n; i++)
		if (!strcmp(p->s[i].id, id)) return i;
	p->s = realloc(p->s, sizeof(PodShow) * (size_t)(p->n + 1));
	PodShow *s = &p->s[p->n];
	memset(s, 0, sizeof(*s));
	snprintf(s->id, sizeof(s->id), "%s", id);
	s->feed = dup0(feed), s->title = dup0(title), s->author = dup0(author), s->art = dup0(art);
	clean(s->title), clean(s->author);
	s->since = (long)time(NULL);
	return p->n++;
}
void pod_file(const PodShow *s, const PodEp *e, char *o, size_t n) {
	const char *u = e->url ? e->url : "", *q = u + strcspn(u, "?#"), *dot = q;
	while (dot > u && dot[-1] != '.' && dot[-1] != '/') dot--;
	int m4a = dot > u && dot[-1] == '.' && (!strncasecmp(dot, "m4a", 3) || !strncasecmp(dot, "mp4", 3) || !strncasecmp(dot, "m4b", 3));
	snprintf(o, n, "%s/%s/%s.%s", pod_root(), s->id, e->id, m4a ? "m4a" : "mp3");
}
int pod_have(const PodShow *s, const PodEp *e) {
	if (e->have > 0) return e->have == 2;
	char p[1200];
	struct stat st;
	pod_file(s, e, p, sizeof(p));
	int ok = stat(p, &st) == 0 && st.st_size > 0;
	((PodEp *)e)->have = ok ? 2 : 1;
	return ok;
}
void pod_have_reset(Pods *p) {
	for (int i = 0; i < p->n; i++)
		for (int k = 0; k < p->s[i].nep; k++) p->s[i].ep[k].have = 0;
}
long long pod_part(const PodShow *s, const PodEp *e) {
	char p[1200];
	struct stat st;
	pod_file(s, e, p, sizeof(p));
	strncat(p, ".part", sizeof(p) - strlen(p) - 1);
	return stat(p, &st) == 0 ? (long long)st.st_size : -1;
}
void pod_drop_file(const PodShow *s, const PodEp *e) {
	char p[1200];
	pod_file(s, e, p, sizeof(p));
	unlink(p);
	strncat(p, ".part", sizeof(p) - strlen(p) - 1);
	unlink(p);
	((PodEp *)e)->have = 1;
}
void pod_art(const PodShow *s, char *o, size_t n) {
	char name[40];
	snprintf(name, sizeof(name), "%s.jpg", s->id);
	pod_path(o, n, name);
}
void pod_art_big(const PodShow *s, char *o, size_t n) {
	char name[40];
	snprintf(name, sizeof(name), "%s.big.jpg", s->id);
	pod_path(o, n, name);
}
void pod_remove(Pods *p, int i) {
	if (i < 0 || i >= p->n) return;
	PodShow *s = &p->s[i];
	char d[1200], f[1400];
	snprintf(d, sizeof(d), "%s/%s", pod_root(), s->id);   /* (only our own folder of this show's files) */
	DIR *dir = opendir(d);
	struct dirent *de;
	while (dir && (de = readdir(dir)))
		if (de->d_name[0] != '.') snprintf(f, sizeof(f), "%s/%s", d, de->d_name), unlink(f);
	if (dir) closedir(dir);
	rmdir(d);
	static const char *EXT[] = {"eps", "notes", "info", "jpg", "big.jpg"};
	for (int k = 0; k < 5; k++) {
		char name[40];
		snprintf(name, sizeof(name), "%s.%s", s->id, EXT[k]);
		pod_path(f, sizeof(f), name);
		unlink(f);
	}
	free_eps(s);
	free(s->feed), free(s->title), free(s->author), free(s->art);
	memmove(&p->s[i], &p->s[i + 1], sizeof(PodShow) * (size_t)(p->n - i - 1));
	p->n--;
}
char *pod_notes(const PodShow *s, const PodEp *e) {
	char p[1200], name[40];
	snprintf(name, sizeof(name), "%s.notes", s->id);
	pod_path(p, sizeof(p), name);
	FILE *f = fopen(p, "r");
	if (!f) return NULL;
	char *l = NULL, *out = NULL;
	size_t ln = 0;
	while (!out && getline(&l, &ln, f) > 0)
		if (!strncmp(l, e->id, 16) && l[16] == '\t') {
			out = strdup(l + 17);
			size_t k = strlen(out);
			while (k && (out[k - 1] == '\n' || out[k - 1] == '\r')) out[--k] = 0;
			for (char *c = out; *c; c++) if (*c == '\x1e') *c = '\n';
		}
	free(l);
	fclose(f);
	return out;
}
int pod_info(PodShow *s) {
	char p[1200], name[40], b[4096];
	snprintf(name, sizeof(name), "%s.info", s->id);
	pod_path(p, sizeof(p), name);
	if (read_file(p, b, sizeof(b)) <= 0) return 0;
	char *v[3];
	if (split(b, v, 3) < 3) return 0;
	int ch = 0;
	if (!s->title[0] && v[0][0]) free(s->title), s->title = strdup(v[0]), ch = 1;
	if (!s->author[0] && v[1][0]) free(s->author), s->author = strdup(v[1]), ch = 1;
	if (!s->art[0] && v[2][0]) free(s->art), s->art = strdup(v[2]), ch = 1;
	return ch;
}

/* ---- pod-feed: the feed read (a child) ------------------------------------------------------------------------------- */
typedef struct { char *s; size_t n, c; } Buf;
static void bput(Buf *b, const char *s, size_t n) {
	if (b->n + n + 1 > b->c) b->c = (b->n + n + 1) * 2, b->s = realloc(b->s, b->c);
	memcpy(b->s + b->n, s, n), b->n += n, b->s[b->n] = 0;
}
static void all_text(const XNode *n, Buf *b) {   /* every text under N, as it is */
	if (!n->tag) { if (n->text) bput(b, n->text, strlen(n->text)); return; }
	for (int i = 0; i < n->nkids; i++) all_text(n->kids[i], b);
}
static char *text_of(const XNode *n) {   /* N's text, one line */
	Buf b = {0};
	if (n) all_text(n, &b);
	char *s = b.s ? b.s : strdup("");
	for (char *c = s; *c; c++) if (isspace((unsigned char)*c)) *c = ' ';
	char *w = s;   /* (runs of spaces as one) */
	for (char *c = s; *c; c++)
		if (*c != ' ' || (w > s && w[-1] != ' ')) *w++ = *c;
	*w = 0;
	clean(s);
	return s;
}
static XNode *kid(const XNode *n, const char *tag) {   /* the first child whose tag is exactly TAG (any case) */
	for (int i = 0; n && i < n->nkids; i++)
		if (n->kids[i]->tag && !strcasecmp(n->kids[i]->tag, tag)) return n->kids[i];
	return NULL;
}
static int is_block(const char *t) {
	static const char *B[] = {"p", "div", "br", "li", "ul", "ol", "h1", "h2", "h3", "h4", "h5", "h6", "tr", "blockquote",
				  "section", "article", "pre", "table", "hr", "dd", "dt"};
	for (size_t i = 0; i < sizeof(B) / sizeof(B[0]); i++)
		if (!strcasecmp(t, B[i])) return 1;
	return 0;
}
static void para_end(Buf *b) { if (b->n && b->s[b->n - 1] != '\n') bput(b, "\n", 1); }
static void html_walk(const XNode *n, Buf *b, int keep_nl) {   /* HTML → paragraphs (\n between them) */
	if (!n->tag) {
		for (const char *c = n->text ? n->text : ""; *c; c++) {
			if (*c == '\n' && keep_nl) { para_end(b); continue; }
			if (isspace((unsigned char)*c)) {
				if (b->n && b->s[b->n - 1] != ' ' && b->s[b->n - 1] != '\n') bput(b, " ", 1);
				continue;
			}
			bput(b, c, 1);
		}
		return;
	}
	if (!strcasecmp(n->tag, "script") || !strcasecmp(n->tag, "style")) return;
	int blk = is_block(n->tag);
	if (blk) para_end(b);
	if (!strcasecmp(n->tag, "li")) bput(b, "• ", 4);
	for (int i = 0; i < n->nkids; i++) html_walk(n->kids[i], b, keep_nl);
	if (blk) para_end(b);
}
static char *notes_text(const char *html) {
	XNode *d = xml_parse(html, strlen(html));
	Buf b = {0};
	if (d) html_walk(d, &b, !strchr(html, '<')), xml_free(d);
	char *s = b.s ? b.s : strdup("");
	char *w = s;   /* (spaces at a paragraph's ends, and empty paragraphs, gone) */
	for (char *c = s; *c; c++) {
		if (*c == ' ' && (w == s || w[-1] == '\n' || c[1] == '\n' || !c[1])) continue;
		if (*c == '\n' && (w == s || w[-1] == '\n')) continue;
		*w++ = *c;
	}
	while (w > s && w[-1] == '\n') w--;
	*w = 0;
	if (strlen(s) > MAX_NOTES) {   /* (cut at a character's start, room for the "…") */
		size_t k = MAX_NOTES - 4;
		while (k && ((unsigned char)s[k] & 0xC0) == 0x80) k--;
		strcpy(s + k, "…");
	}
	return s;
}
static long days_civil(int y, int m, int d) {   /* days since 1970-01-01 (Howard Hinnant's) */
	y -= m <= 2;
	long era = (y >= 0 ? y : y - 399) / 400;
	unsigned yoe = (unsigned)(y - era * 400), doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
	unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + (long)doe - 719468;
}
static long parse_date(const char *s) {   /* "Tue, 04 Nov 2025 18:00:00 +0000" (or GMT, PST, …), or ISO 8601 */
	int y, mo, d, hh = 0, mm = 0, ss = 0;
	const char *z = "";
	if (sscanf(s, "%4d-%2d-%2d", &y, &mo, &d) == 3) {
		const char *t = strchr(s, 'T');
		if (t) sscanf(t + 1, "%d:%d:%d", &hh, &mm, &ss), z = t + 9;
	} else {
		static const char *M = "janfebmaraprmayjunjulaugsepoctnovdec";
		while (*s && !isdigit((unsigned char)*s)) s++;
		d = (int)strtol(s, (char **)&s, 10);
		while (*s == ' ') s++;
		char mon[4] = {0};
		for (int i = 0; i < 3 && isalpha((unsigned char)s[i]); i++) mon[i] = (char)tolower((unsigned char)s[i]);
		const char *f = strlen(mon) == 3 ? strstr(M, mon) : NULL;
		if (!f || (f - M) % 3) return 0;
		mo = (int)(f - M) / 3 + 1;
		while (*s && !isdigit((unsigned char)*s)) s++;
		y = (int)strtol(s, (char **)&s, 10);
		if (y < 100) y += 2000;
		while (*s == ' ') s++;
		hh = (int)strtol(s, (char **)&s, 10);
		if (*s == ':') mm = (int)strtol(s + 1, (char **)&s, 10);
		if (*s == ':') ss = (int)strtol(s + 1, (char **)&s, 10);
		while (*s == ' ') s++;
		z = s;
	}
	if (y < 1971 || mo < 1 || mo > 12 || d < 1 || d > 31) return 0;
	long off = 0;   /* (the zone: east of Greenwich +) */
	while (*z == ' ' || *z == '.' || isdigit((unsigned char)*z)) z++;   /* (fractions of a second) */
	if ((*z == '+' || *z == '-') && isdigit((unsigned char)z[1])) {
		int v = atoi(z + 1), h = v, m = 0;
		if (strlen(z + 1) >= 4 && z[3] != ':') h = v / 100, m = v % 100;
		else if (z[3] == ':') h = atoi(z + 1), m = atoi(z + 4);
		off = (h * 60 + m) * 60L * (*z == '-' ? -1 : 1);
	} else {
		static const struct { const char *n; int h; } Z[] = {{"EST", -5}, {"EDT", -4}, {"CST", -6}, {"CDT", -5},
								     {"MST", -7}, {"MDT", -6}, {"PST", -8}, {"PDT", -7}};
		for (size_t i = 0; i < sizeof(Z) / sizeof(Z[0]); i++)
			if (!strncasecmp(z, Z[i].n, 3)) off = Z[i].h * 3600L;
	}
	return days_civil(y, mo, d) * 86400L + hh * 3600L + mm * 60L + ss - off;
}
static double parse_dur(const char *s) {   /* "3723", "62:03", "1:02:03" → ms */
	double v = 0;
	for (const char *c = s; *c;) {
		v = v * 60 + strtod(c, (char **)&c);
		if (*c != ':') break;
		c++;
	}
	return v > 0 ? v * 1000 : 0;
}
typedef struct { PodEp e; char *notes; } Item;
static int by_pub(const void *a, const void *b) {
	long x = ((const Item *)a)->e.pub, y = ((const Item *)b)->e.pub;
	return (x < y) - (x > y);
}
/* `pod-art DL DST BIG SMALL_PX BIG_PX [color]` (run in a child after curl so decoding 1400–3000 px feed artwork doesn't
 * stall the UI loop): DL decoded no larger than BIG_PX, saved as BIG, and fitted into SMALL_PX as DST (colour on colour
 * panels). 0: both written */
int pod_art_main(int argc, char **argv) {
	if (argc < 7) return 2;
	int sp = atoi(argv[5]), bp = atoi(argv[6]);
	if (sp < 16 || bp < sp) return 2;
	if (argc > 7 && !strcmp(argv[7], "color")) fb_color = 1;
	Gray g = image_load_shrunk(argv[2], bp, bp);
	if (!g.px) return 1;
	if (fb_color && !g.rgb) {
		size_t np = (size_t)g.w * (size_t)g.h;
		g.rgb = malloc(np * 3u);
		if (g.rgb)
			for (size_t i = 0; i < np; i++)
				g.rgb[i * 3u] = g.rgb[i * 3u + 1u] = g.rgb[i * 3u + 2u] = g.px[i];
	}
	Gray t = g.w > sp || g.h > sp ? gray_fit(&g, sp, sp) : (Gray){0};
	int ok = image_save_jpg(t.px ? &t : &g, argv[3], 88) == 0;
	ok = image_save_jpg(&g, argv[4], 85) == 0 && ok;
	gray_free(&t), gray_free(&g);
	return ok ? 0 : 1;
}
int pod_feed_main(int argc, char **argv) {
	if (argc < 4) { fprintf(stderr, "usage: pod-feed SHOWID FILE\n"); return 2; }
	alarm(60);   /* (a malformed feed that hangs the parser mustn't hold the checks up) */
	const char *sid = argv[2];
	FILE *in = fopen(argv[3], "rb");
	if (!in) { printf("err the feed didn't download\n"); return 1; }
	Buf raw = {0};
	char chunk[65536];
	size_t r;
	while ((r = fread(chunk, 1, sizeof(chunk), in)) > 0) bput(&raw, chunk, r);
	fclose(in);
	XNode *doc = raw.s ? xml_parse(raw.s, raw.n) : NULL;
	XNode *ch = doc ? xml_find(doc, "channel") : NULL;
	if (!ch) { printf("err not a podcast feed\n"); return 1; }
	char *title = text_of(kid(ch, "title")), *author = text_of(kid(ch, "itunes:author") ? kid(ch, "itunes:author") : kid(ch, "author"));
	const XNode *im = kid(ch, "itunes:image");
	char *art = im && xml_attr(im, "href") ? strdup(xml_attr(im, "href")) : text_of(kid(kid(ch, "image"), "url"));
	clean(art);
	Item *it = NULL;
	int n = 0, cap = 0;
	for (int i = 0; i < ch->nkids; i++) {
		XNode *x = ch->kids[i];
		if (!x->tag || strcasecmp(x->tag, "item")) continue;
		XNode *enc = kid(x, "enclosure");
		if (!enc) enc = kid(x, "media:content");
		const char *url = enc ? xml_attr(enc, "url") : NULL;
		if (!url || !*url) continue;   /* (no audio: not an episode) */
		if (n == cap) cap = cap ? cap * 2 : 64, it = realloc(it, sizeof(Item) * (size_t)cap);
		Item *t = &it[n++];
		memset(t, 0, sizeof(*t));
		char *g = text_of(kid(x, "guid"));
		pod_id(g[0] ? g : url, t->e.id);
		free(g);
		t->e.url = strdup(url), clean(t->e.url);
		t->e.title = text_of(kid(x, "title") ? kid(x, "title") : kid(x, "itunes:title"));
		char *pd = text_of(kid(x, "pubDate"));
		t->e.pub = parse_date(pd);
		free(pd);
		const char *len = xml_attr(enc, "length");
		t->e.size = len ? atoll(len) : 0;
		char *du = text_of(kid(x, "itunes:duration"));
		t->e.ms = parse_dur(du);
		free(du);
		static const char *NT[] = {"content:encoded", "description", "itunes:summary"};
		Buf best = {0};
		for (int k = 0; k < 3; k++) {
			Buf b = {0};
			XNode *nn = kid(x, NT[k]);
			if (nn) all_text(nn, &b);
			if (b.n > best.n) free(best.s), best = b;
			else free(b.s);
		}
		t->notes = best.s ? notes_text(best.s) : strdup("");
		free(best.s);
	}
	qsort(it, (size_t)n, sizeof(Item), by_pub);
	if (n > MAX_EPS) {
		for (int i = MAX_EPS; i < n; i++) free(it[i].e.url), free(it[i].e.title), free(it[i].notes);
		n = MAX_EPS;
	}
	char tmp[1200], name[40];
	snprintf(name, sizeof(name), "%s.eps", sid);
	FILE *f = open_tmp(name, tmp, sizeof(tmp));
	for (int i = 0; f && i < n; i++) {
		PodEp *e = &it[i].e;
		fprintf(f, "%s\t%ld\t%.0f\t%lld\t", e->id, e->pub, e->ms, e->size);
		put_field(f, e->url, 0), put_field(f, e->title, 1);
	}
	close_tmp(f, tmp);
	snprintf(name, sizeof(name), "%s.notes", sid);
	f = open_tmp(name, tmp, sizeof(tmp));
	for (int i = 0; f && i < n; i++) {
		if (!it[i].notes[0]) continue;
		for (char *c = it[i].notes; *c; c++) if (*c == '\n') *c = '\x1e'; else if (*c == '\t' || *c == '\r') *c = ' ';
		fprintf(f, "%s\t%s\n", it[i].e.id, it[i].notes);
	}
	close_tmp(f, tmp);
	snprintf(name, sizeof(name), "%s.info", sid);
	f = open_tmp(name, tmp, sizeof(tmp));
	if (f) put_field(f, title, 0), put_field(f, author, 0), put_field(f, art, 1);
	close_tmp(f, tmp);
	printf("ok %d %s\n", n, title);
	return 0;
}
