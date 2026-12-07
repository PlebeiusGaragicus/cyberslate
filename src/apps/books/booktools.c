/*
 * booktools.c — see booktools.h. The tools keep pi's names, arguments and
 * output strings (as the user's PlebChat does: models are trained on them):
 *
 *   ls        the chapters: "ch/NN-slug.md  Title  (N words)"
 *   read      a slice of a chapter (or toc.md), "path:N: text" per paragraph,
 *             at most 250 lines or 40 KB, with a footer saying how to go on
 *   grep      a regular expression (or literal text) over the paragraphs,
 *             "path:N: text", 20 matches, lines cut at 500 characters
 *   search    ranked paragraph search (BM25+, k 1.2, b 0.7, d 0.5) for themes
 *             and paraphrase: paragraphs of ≥ 8 words, their first 100 words,
 *             stopwords dropped, a prefix match counts half
 *
 * No summarize tool (removed 2026-10-15, the user's call): to summarize, the
 * model reads the chapters itself (llm.c keeps it inside the context window).
 *
 * Chapter NN is the ingest's chapter number (1-based); the slug comes from its
 * title (the TOC's entry for it, else its first heading).
 */
#include <ctype.h>
#include <math.h>
#include <regex.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "booktools.h"
#include "json.h"
#include "reader/reader.h"

#define READ_LINES 250
#define READ_BYTES (40 * 1024)
#define GREP_LIMIT 20
#define SEARCH_DEFAULT 8
#define SEARCH_MAX 15

/* ---- loading ------------------------------------------------------------------------------- */
static char *plain(const char *s) {   /* block text without \x1f style marks; \x1e → space */
	char *o = malloc(strlen(s) + 1), *p = o;
	for (; *s; s++) {
		if (*s == '\x1f') { if (s[1]) s++; continue; }
		*p++ = *s == '\x1e' ? ' ' : *s;
	}
	*p = 0;
	char *t = o;   /* trim */
	while (*t == ' ') t++;
	size_t n = strlen(t);
	while (n && t[n - 1] == ' ') t[--n] = 0;
	if (t != o) memmove(o, t, n + 1);
	return o;
}
static int count_words(const char *s) {
	int n = 0, in = 0;
	for (; *s; s++) {
		if (isspace((unsigned char)*s)) in = 0;
		else if (!in) in = 1, n++;
	}
	return n;
}
static void slug(const char *t, char *o, size_t n) {
	size_t k = 0;
	int dash = 0;
	for (; *t && k + 2 < n && k < 40; t++) {
		unsigned char c = *t;
		if (isalnum(c)) {
			if (dash && k) o[k++] = '-';
			o[k++] = tolower(c), dash = 0;
		} else dash = 1;
	}
	o[k] = 0;
	if (!k) snprintf(o, n, "section");
}
static int meta_get(const char *buf, const char *key, char *out, size_t n) {
	size_t kl = strlen(key);
	for (const char *p = buf; *p;) {
		size_t len = strcspn(p, "\n");
		if (!strncmp(p, key, kl) && p[kl] == '=') {
			snprintf(out, n, "%.*s", (int)(len - kl - 1), p + kl + 1);
			return 1;
		}
		p += len + (p[len] == '\n');
	}
	return 0;
}
static char *slurp(const char *p) {
	FILE *f = fopen(p, "rb");
	if (!f) return NULL;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	char *b = malloc(n + 1);
	n = (long)fread(b, 1, n, f);
	fclose(f);
	b[n < 0 ? 0 : n] = 0;
	return b;
}

Book *book_load(const char *dir, const char *home) {
	char p[1400];
	snprintf(p, sizeof(p), "%s/meta", dir);
	char *meta = slurp(p);
	if (!meta) return NULL;
	Book *b = calloc(1, sizeof(Book));
	snprintf(b->dir, sizeof(b->dir), "%s", dir);
	meta_get(meta, "title", b->title, sizeof(b->title));
	meta_get(meta, "author", b->author, sizeof(b->author));
	char v[32] = "0";
	meta_get(meta, "chapters", v, sizeof(v));
	free(meta);
	int n = atoi(v);
	b->ch = calloc(n > 0 ? n : 1, sizeof(BChap));
	/* titles from the TOC: the first entries pointing at a chapter ("1." + "God Himself…" → one) */
	snprintf(p, sizeof(p), "%s/toc", dir);
	char *toc = slurp(p);
	for (char *l = toc ? strtok(toc, "\n") : NULL; l; l = strtok(NULL, "\n")) {
		int lv, ch, off;
		char t[256] = "";
		if (sscanf(l, "%d\t%d\t%d\t%255[^\n]", &lv, &ch, &off, t) < 4 || ch < 0 || ch >= n) continue;
		char *title = b->ch[ch].title;
		size_t tl = strlen(title);
		if (!tl) snprintf(title, sizeof(b->ch[ch].title), "%s", t);
		else if (tl <= 5) snprintf(title + tl, sizeof(b->ch[ch].title) - tl, " %s", t);
	}
	free(toc);
	/* where the Reader is: CHAPTER PAGE PT FIRST_BLOCK LAST_BLOCK (app_reader.c) */
	int rb0 = -1, rb1 = -1;
	b->reading = b->reading_from = b->reading_to = b->reading_pct = -1;
	const char *sha = strrchr(dir, '/');
	if (sha && home) {
		char sp[1400], sb[96];
		snprintf(sp, sizeof(sp), "%s/books/%s.state", home, sha + 1);
		FILE *f = fopen(sp, "r");
		if (f) {
			float pt;
			int pg;
			if (fgets(sb, sizeof(sb), f)) sscanf(sb, "%d\t%d\t%f\t%d\t%d\t%d", &b->reading, &pg, &pt, &rb0, &rb1, &b->reading_pct);
			fclose(f);
		}
	}
	for (int i = 0; i < n; i++) {
		BChap *c = &b->ch[i];
		snprintf(p, sizeof(p), "%s/ch/%04d.blk", dir, i + 1);
		Chapter *cc = chapter_load(p);
		if (!cc) continue;
		c->line = malloc((cc->n ? cc->n : 1) * sizeof(char *));
		for (int k = 0; k < cc->n; k++) {
			if (!cc->b[k].text) continue;
			char *t = plain(cc->b[k].text);
			if (!*t) { free(t); continue; }
			if (!c->title[0] && cc->b[k].kind >= BK_H1 && cc->b[k].kind <= BK_H3) snprintf(c->title, sizeof(c->title), "%s", t);
			if (i == b->reading && rb0 >= 0) {   /* the Reader's blocks → our lines (empty blocks aren't lines) */
				if (k >= rb0 && b->reading_from < 0) b->reading_from = c->nlines;
				if (k <= rb1) b->reading_to = c->nlines;
			}
			c->line[c->nlines++] = t;
			c->words += count_words(t);
		}
		chapter_free(cc);
		/* no TOC entry or heading (old MOBI marks headings with font sizes): a short first paragraph is the
		 * title, with the next one after a bare "CHAPTER 2" → "CHAPTER 2: Outside Window Brainspotting" */
		if (!c->title[0] && c->nlines > 1 && strlen(c->line[0]) <= 60 && count_words(c->line[0]) <= 10) {
			const char *f = c->line[0];
			int bare = strlen(f) <= 12 && (!strncasecmp(f, "chapter", 7) || !strncasecmp(f, "part", 4) ||
						       !strncasecmp(f, "book", 4) || isdigit((unsigned char)*f));
			if (bare && strlen(c->line[1]) <= 80 && count_words(c->line[1]) <= 12)
				snprintf(c->title, sizeof(c->title), "%s: %s", c->line[0], c->line[1]);
			else snprintf(c->title, sizeof(c->title), "%s", c->line[0]);
		}
		if (!c->title[0]) snprintf(c->title, sizeof(c->title), "Section %d", i + 1);
		char s[48];
		slug(c->title, s, sizeof(s));
		snprintf(c->path, sizeof(c->path), "ch/%02d-%s.md", i + 1, s);
		b->words += c->words;
	}
	b->nch = n;
	if (b->reading >= n) b->reading = -1;

	return b;
}

void book_free(Book *b) {
	if (!b) return;
	for (int i = 0; i < b->nch; i++) {
		for (int k = 0; k < b->ch[i].nlines; k++) free(b->ch[i].line[k]);
		free(b->ch[i].line);
	}
	free(b->ch);
	free(b);
}

/* ---- output -------------------------------------------------------------------------------- */
typedef struct { char *s; size_t n, cap; } Out;
static void put(Out *o, const char *s, size_t n) { json_put(&o->s, &o->n, &o->cap, s, n); }
static void puts_(Out *o, const char *s) { put(o, s, strlen(s)); }
static void putf(Out *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void putf(Out *o, const char *fmt, ...) {
	char b[2048];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	puts_(o, b);
}
static void put_cut(Out *o, const char *s, size_t max) {   /* at most MAX bytes, whole UTF-8 characters */
	size_t n = strlen(s);
	if (n <= max) { put(o, s, n); return; }
	while (max && ((unsigned char)s[max] & 0xC0) == 0x80) max--;
	put(o, s, max);
	puts_(o, "... [truncated]");
}

char *book_inventory(const Book *b) {
	Out o = {0};
	puts_(&o, "");
	for (int i = 0; i < b->nch; i++) putf(&o, "- %s — %s (%d words)\n", b->ch[i].path, b->ch[i].title, b->ch[i].words);
	return o.s;
}

/* ---- arguments ------------------------------------------------------------------------------- */
typedef struct { const char *s; jtok t[64]; int n; char *own; } Args;
/* some models send the arguments as a JSON string, sometimes with a ")" or ")," after it */
static int args_parse(Args *a, const char *s) {
	a->own = NULL;
	char *c = strdup(s ? s : "{}");
	size_t n = strlen(c);
	while (n && (isspace((unsigned char)c[n - 1]) || c[n - 1] == ')' || c[n - 1] == ',')) c[--n] = 0;
	a->n = json_parse(c, n, a->t, 64);
	if (a->n > 0 && a->t[0].type == J_STR) {   /* a string holding the object */
		char *inner = json_strdup(c, a->t, 0);
		free(c);
		c = inner, n = strlen(c);
		a->n = json_parse(c, n, a->t, 64);
	}
	a->own = c, a->s = c;
	if (n == 0) return 0;
	return a->n > 0 && a->t[0].type == J_OBJ ? 0 : -1;
}
static int arg_str(Args *a, const char *k, char *out, size_t n) {
	out[0] = 0;
	if (a->n <= 0) return 0;
	int i = json_get(a->s, a->t, 0, k);
	if (i < 0) return 0;
	if (a->t[i].type == J_STR) json_str(a->s, a->t, i, out, n);
	else snprintf(out, n, "%.*s", a->t[i].end - a->t[i].start, a->s + a->t[i].start);
	return 1;
}
static long arg_int(Args *a, const char *k, long def) {
	char v[32];
	return arg_str(a, k, v, sizeof(v)) && v[0] ? atol(v) : def;
}
static int arg_bool(Args *a, const char *k) {
	char v[16];
	return arg_str(a, k, v, sizeof(v)) && (!strcmp(v, "true") || !strcmp(v, "1"));
}

/* the chapter a path names ("ch/09-x.md", "./ch/09-x.md", "09", "ch/09"); -1 */
static int chapter_of(const Book *b, const char *path) {
	while (*path == '.' || *path == '/') path++;
	for (int i = 0; i < b->nch; i++)
		if (!strcmp(b->ch[i].path, path)) return i;
	const char *d = path;
	if (!strncmp(d, "ch/", 3)) d += 3;
	if (isdigit((unsigned char)*d)) {
		int k = atoi(d) - 1;
		if (k >= 0 && k < b->nch) return k;
	}
	return -1;
}
static int in_prefix(const Book *b, int ch, const char *prefix) {
	if (!prefix || !*prefix) return 1;
	while (*prefix == '.' || *prefix == '/') prefix++;
	if (!*prefix || !strcmp(prefix, "ch") || !strcmp(prefix, "ch/")) return 1;
	int k = chapter_of(b, prefix);
	if (k >= 0) return k == ch;
	return !strncmp(b->ch[ch].path, prefix, strlen(prefix));
}
static char *not_found(const Book *b, const char *path) {
	(void)b;
	Out o = {0};
	putf(&o, "File not found: %s. Run ls to see the book's chapters.", path);
	return o.s;
}

/* ---- the tools --------------------------------------------------------------------------------- */
static char *t_ls(Book *b) {
	Out o = {0};
	puts_(&o, "toc.md\n");
	for (int i = 0; i < b->nch; i++) putf(&o, "%s  %s  (%d words)\n", b->ch[i].path, b->ch[i].title, b->ch[i].words);
	return o.s;
}

static char *t_read(Book *b, Args *a) {
	char path[200];
	arg_str(a, "path", path, sizeof(path));
	const char *p = path;
	while (*p == '.' || *p == '/') p++;
	if (!*p || !strcmp(p, "toc.md")) {
		char *inv = book_inventory(b);
		Out o = {0};
		putf(&o, "# %s%s%s\n\n", b->title, b->author[0] ? " — " : "", b->author);
		puts_(&o, inv);
		free(inv);
		return o.s;
	}
	int ch = chapter_of(b, p);
	if (ch < 0) return not_found(b, path);
	BChap *c = &b->ch[ch];
	long off = arg_int(a, "offset", 1), lim = arg_int(a, "limit", READ_LINES);
	if (off < 1) off = 1;
	if (lim < 1 || lim > READ_LINES) lim = READ_LINES;
	Out o = {0};
	if (off > c->nlines) {
		putf(&o, "Offset %ld is beyond end of file (%d lines total)", off, c->nlines);
		return o.s;
	}
	long last = off - 1;
	for (long i = off - 1; i < c->nlines && i < off - 1 + lim; i++) {
		if (o.n + strlen(c->line[i]) + 120 > READ_BYTES && i > off - 1) break;
		putf(&o, "%s:%ld: ", c->path, i + 1);
		puts_(&o, c->line[i]);
		puts_(&o, "\n");
		last = i + 1;
	}
	if (last < c->nlines) putf(&o, "\n[Showing lines %ld-%ld of %d. Use offset=%ld to continue.]", off, last, c->nlines, last + 1);
	return o.s;
}

static const char *ci_find(const char *h, const char *n, int icase) {
	size_t nl = strlen(n);
	if (!nl) return h;
	for (; *h; h++)
		if (icase ? !strncasecmp(h, n, nl) : !strncmp(h, n, nl)) return h;
	return NULL;
}
static char *t_grep(Book *b, Args *a) {
	char pat[400], path[200];
	arg_str(a, "pattern", pat, sizeof(pat));
	arg_str(a, "path", path, sizeof(path));
	int icase = arg_bool(a, "ignoreCase"), lit = arg_bool(a, "literal");
	long ctx = arg_int(a, "context", 0), lim = arg_int(a, "limit", GREP_LIMIT);
	if (ctx < 0) ctx = 0;
	if (ctx > 3) ctx = 3;
	if (lim < 1) lim = GREP_LIMIT;
	if (lim > 100) lim = 100;
	Out o = {0};
	if (!pat[0]) { puts_(&o, "Give a pattern to search for."); return o.s; }
	regex_t re;
	if (!lit) {
		int r = regcomp(&re, pat, REG_EXTENDED | REG_NOSUB | (icase ? REG_ICASE : 0));
		if (r) {
			char e[160];
			regerror(r, &re, e, sizeof(e));
			putf(&o, "Invalid regex pattern: %s. Pass literal=true to search for the exact string.", e);
			return o.s;
		}
	}
	int found = 0, any_file = 0;
	puts_(&o, "");
	for (int i = 0; i < b->nch && found < lim; i++) {
		if (!in_prefix(b, i, path)) continue;
		any_file = 1;
		BChap *c = &b->ch[i];
		for (int k = 0; k < c->nlines && found < lim; k++) {
			int hit = lit ? ci_find(c->line[k], pat, icase) != NULL : regexec(&re, c->line[k], 0, NULL, 0) == 0;
			if (!hit) continue;
			for (int j = k - ctx; j < k; j++)
				if (j >= 0) putf(&o, "%s-%d- ", c->path, j + 1), put_cut(&o, c->line[j], 500), puts_(&o, "\n");
			putf(&o, "%s:%d: ", c->path, k + 1), put_cut(&o, c->line[k], 500), puts_(&o, "\n");
			for (int j = k + 1; j <= k + ctx && j < c->nlines; j++)
				putf(&o, "%s-%d- ", c->path, j + 1), put_cut(&o, c->line[j], 500), puts_(&o, "\n");
			found++;
		}
	}
	if (!lit) regfree(&re);
	if (!any_file) { free(o.s); return not_found(b, path); }
	if (!found) { free(o.s); o = (Out){0}; puts_(&o, "No matches found"); }
	else if (found >= lim) putf(&o, "\n[Truncated: %ld matches limit reached. Use limit=%ld for more.]", lim, lim * 2);
	return o.s;
}

/* ---- search (BM25+) ------------------------------------------------------------------------------ */
static const char *STOP[] = {"the", "a", "an", "of", "and", "or", "to", "in", "on", "for", "is", "it", "as", "at",
			     "by", "be", "this", "that", "with", "from", NULL};
static int stopword(const char *w) {
	for (int i = 0; STOP[i]; i++)
		if (!strcmp(STOP[i], w)) return 1;
	return 0;
}
/* the next word of S (lower case, letters/digits/UTF-8) into W; returns the position after it, NULL at the end */
static const char *next_word(const char *s, char *w, size_t n) {
	while (*s && !(isalnum((unsigned char)*s) || (unsigned char)*s >= 0x80)) s++;
	if (!*s) return NULL;
	size_t k = 0;
	while (*s && (isalnum((unsigned char)*s) || (unsigned char)*s >= 0x80 || (*s == '\'' && isalpha((unsigned char)s[1])))) {
		if (k + 1 < n) w[k++] = tolower((unsigned char)*s);
		s++;
	}
	w[k] = 0;
	if (k > 2 && w[k - 2] == '\'' && w[k - 1] == 's') w[k - 2] = 0;   /* "gage's" → "gage" */
	return s;
}
typedef struct { int ch, line; double score; } Hit;
static char *t_search(Book *b, Args *a) {
	char q[400], path[200];
	arg_str(a, "query", q, sizeof(q));
	arg_str(a, "path", path, sizeof(path));
	long lim = arg_int(a, "limit", SEARCH_DEFAULT);
	if (lim < 1) lim = SEARCH_DEFAULT;
	if (lim > SEARCH_MAX) lim = SEARCH_MAX;
	char terms[16][48];
	int nt = 0;
	char w[48];
	for (const char *s = q; nt < 16 && (s = next_word(s, w, sizeof(w)));) {
		if (stopword(w) || !w[0]) continue;
		int dup = 0;
		for (int i = 0; i < nt; i++) dup |= !strcmp(terms[i], w);
		if (!dup) snprintf(terms[nt++], sizeof(terms[0]), "%s", w);
	}
	Out o = {0};
	if (!nt) { puts_(&o, "No matches found. Try grep for a name or an exact quote, or a shorter query."); return o.s; }
	/* pass 1: document frequencies and lengths; pass 2: scores */
	int ndocs = 0, df[16] = {0};
	double total_len = 0;
	for (int pass = 0; pass < 2; pass++) {
		Hit *best = pass ? calloc(lim, sizeof(Hit)) : NULL;
		int nbest = 0;
		double avg = ndocs ? total_len / ndocs : 1, idf[16];
		for (int t = 0; pass && t < nt; t++) idf[t] = log(1 + (ndocs - df[t] + 0.5) / (df[t] + 0.5));
		for (int i = 0; i < b->nch; i++) {
			if (!in_prefix(b, i, path)) continue;
			BChap *c = &b->ch[i];
			char title_l[200];
			snprintf(title_l, sizeof(title_l), "%s", c->title);
			for (char *p = title_l; *p; p++) *p = tolower((unsigned char)*p);
			for (int k = 0; k < c->nlines; k++) {
				if (count_words(c->line[k]) < 8) continue;
				double tf[16] = {0};
				int len = 0;
				for (const char *s = c->line[k]; len < 100 && (s = next_word(s, w, sizeof(w)));) {
					if (stopword(w)) continue;
					len++;
					for (int t = 0; t < nt; t++) {
						size_t tl = strlen(terms[t]);
						if (!strcmp(w, terms[t])) tf[t] += 1;
						else if (tl >= 3 && !strncmp(w, terms[t], tl)) tf[t] += 0.5;   /* prefix */
					}
				}
				if (!pass) {
					ndocs++, total_len += len;
					for (int t = 0; t < nt; t++) df[t] += tf[t] > 0;
					continue;
				}
				double sc = 0;
				for (int t = 0; t < nt; t++) {
					if (tf[t] <= 0) continue;
					sc += idf[t] * (0.5 + tf[t] * 2.2 / (tf[t] + 1.2 * (1 - 0.7 + 0.7 * len / avg)));
					if (strstr(title_l, terms[t])) sc += idf[t] * 0.5;   /* the chapter's title */
				}
				if (sc <= 0) continue;
				int pos;
				if (nbest < lim) pos = nbest++;
				else if (sc > best[lim - 1].score) pos = lim - 1;
				else continue;
				best[pos] = (Hit){i, k, sc};
				for (int j = pos; j > 0 && best[j].score > best[j - 1].score; j--) {
					Hit h = best[j];
					best[j] = best[j - 1], best[j - 1] = h;
				}
			}
		}
		if (!pass) continue;
		if (!nbest) {
			puts_(&o, "No matches found. Try grep for a name or an exact quote, or a shorter query.");
		} else {
			putf(&o, "%d results for \"%s\"\n\n", nbest, q);
			for (int j = 0; j < nbest; j++) {
				BChap *c = &b->ch[best[j].ch];
				putf(&o, "%s:%d: ", c->path, best[j].line + 1);
				put_cut(&o, c->line[best[j].line], 300);
				puts_(&o, "\n");
			}
		}
		free(best);
	}
	return o.s;
}

/* ---- dispatch ------------------------------------------------------------------------------------- */
char *book_tool(Book *b, const char *name, const char *args) {
	Args a;
	if (args_parse(&a, args) < 0) {
		free(a.own);
		Out o = {0};
		putf(&o, "Invalid arguments for tool '%s': expected a JSON object. Retry with a proper JSON object.", name);
		return o.s;
	}
	char *r;
	if (!strcmp(name, "ls")) r = t_ls(b);
	else if (!strcmp(name, "read")) r = t_read(b, &a);
	else if (!strcmp(name, "grep")) r = t_grep(b, &a);
	else if (!strcmp(name, "search")) r = t_search(b, &a);
	else {
		Out o = {0};
		putf(&o, "Tool %s not found", name);
		r = o.s;
	}
	free(a.own);
	if (!r || !*r) free(r), r = strdup("(no tool output)");
	return r;
}

void book_tool_chip(const char *name, const char *args, char *out, int n) {
	Args a;
	char v[120] = "", path[120] = "", in[24] = "";
	args_parse(&a, args);
	arg_str(&a, "path", path, sizeof(path));
	const char *p = strstr(path, "ch/");
	if (p) snprintf(in, sizeof(in), "%.5s", p);
	if (!strcmp(name, "read")) {
		if (!p) snprintf(out, n, "contents");
		else snprintf(out, n, "%s%s", in, arg_int(&a, "offset", 1) > 1 ? " (more)" : "");
	} else if (!strcmp(name, "grep") || !strcmp(name, "search")) {
		arg_str(&a, !strcmp(name, "grep") ? "pattern" : "query", v, sizeof(v));
		int cut = strlen(v) > 32;
		if (cut) {   /* at a word, whole UTF-8 characters */
			int k = 32;
			while (k > 12 && v[k] != ' ') k--;
			if (v[k] != ' ') for (k = 32; k > 0 && ((unsigned char)v[k] & 0xC0) == 0x80; k--) {}
			v[k] = 0;
		}
		snprintf(out, n, "“%s%s”%s%s", v, cut ? "…" : "", p ? " in " : "", in);
	} else if (!strcmp(name, "ls")) snprintf(out, n, "chapters");
	else snprintf(out, n, "%s", name);
	free(a.own);
}

const char *book_tools_json(void) {
	return "["
	       "{\"type\":\"function\",\"function\":{\"name\":\"ls\",\"description\":\"List the book's chapters. Returns paths, "
	       "titles, and word counts.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\","
	       "\"description\":\"Directory to list (default: current directory)\"}}}}},"
	       "{\"type\":\"function\",\"function\":{\"name\":\"read\",\"description\":\"Read a chapter. Each line is one "
	       "paragraph, prefixed path:N: so you can refer to it. Output is truncated to 250 lines or 40KB (whichever is hit "
	       "first). Use offset/limit for large chapters.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":"
	       "{\"type\":\"string\",\"description\":\"Path of the chapter to read, e.g. ch/09-god-himself-our-captain.md, or "
	       "toc.md\"},\"offset\":{\"type\":\"number\",\"description\":\"Line number to start reading from (1-indexed)\"},"
	       "\"limit\":{\"type\":\"number\",\"description\":\"Maximum number of lines to read\"}},\"required\":[\"path\"]}}},"
	       "{\"type\":\"function\",\"function\":{\"name\":\"grep\",\"description\":\"Search chapter text for a pattern. "
	       "Returns matching lines with paths and line numbers. Output is truncated to 20 matches. Long lines are "
	       "truncated to 500 chars.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"pattern\":{\"type\":\"string\","
	       "\"description\":\"Search pattern (regex or literal string)\"},\"path\":{\"type\":\"string\",\"description\":"
	       "\"Restrict to a chapter path\"},\"ignoreCase\":{\"type\":\"boolean\",\"description\":\"Case-insensitive search "
	       "(default: false)\"},\"literal\":{\"type\":\"boolean\",\"description\":\"Treat pattern as literal string instead "
	       "of regex (default: false)\"},\"context\":{\"type\":\"number\",\"description\":\"Number of lines to show before "
	       "and after each match (default: 0)\"},\"limit\":{\"type\":\"number\",\"description\":\"Maximum number of matches "
	       "to return (default: 20)\"}},\"required\":[\"pattern\"]}}},"
	       "{\"type\":\"function\",\"function\":{\"name\":\"search\",\"description\":\"Ranked paragraph search across the "
	       "book (BM25). Use for themes and paraphrase. Use grep for a name or an exact quote.\",\"parameters\":{\"type\":"
	       "\"object\",\"properties\":{\"query\":{\"type\":\"string\",\"description\":\"Natural-language or keyword "
	       "query\"},\"path\":{\"type\":\"string\",\"description\":\"Restrict to a chapter path\"},\"limit\":{\"type\":"
	       "\"number\",\"description\":\"Max results, 1-15 (default 8)\"}},\"required\":[\"query\"]}}}"
	       "]";
}
