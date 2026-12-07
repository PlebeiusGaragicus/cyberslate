/*
 * kfx.c — the text of a DRM-free KFX book as HTML documents, for ingest.c (like mobi.c).
 *
 * KFX is what Send to Kindle delivers now (personal documents, "CONT" files under
 * documents/Downloads/Items01/). Store purchases are encrypted ("\xeaDRMION\xee"):
 * refused. Learnt from the Oasis's books (2026-10-15, NOTES.md):
 *
 *   container  "CONT", u16 version, u32 header length, u32+u32 container info
 *              (an Ion struct: $413/$414 = the entity index's offset/length)
 *   index      24-byte entries: u32 id, u32 type, u64 offset (after the header), u64 length
 *   entity     "ENTY", u16, u32 header length, then the payload: binary Ion
 *
 * Entity types ($N: Amazon's "YJ" shared symbols): $538 document data ($169 reading
 * orders → $170 section ids), $260 section ($141 page templates → $176 storyline),
 * $259 storyline ($146 content items, a tree), $145 content (a $146 list of
 * strings), $157 style ($13 weight: $361 bold; $12 style: $382 italic), $391
 * navigation ($235 $212 = the table of contents: entries $241 label, $246 target
 * {$155 item id}), $490 book metadata ("title", "author").
 *
 * A content item: $155 id, $159 type ($269 text, $270 container, $271 image, $276
 * list, $277 list item, $596 rule), $145 {$4 content id, $403 index} = its text,
 * $142 style runs ({$143 start, $144 length, $157 style}, in characters), $790 heading
 * level, $146 children. A new document (chapter) starts at each item the table of
 * contents points to; a short text there becomes its heading.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- binary Ion ------------------------------------------------------------------ */
enum { I_NULL, I_BOOL, I_INT, I_SYM, I_STR, I_LIST, I_STRUCT, I_OTHER };
typedef struct IV {
	int t;
	long long i;            /* int, symbol id, bool */
	const char *s;          /* string bytes (not NUL-terminated) */
	int sl, n;
	struct IV *v;           /* children (list, sexp, struct values) */
	unsigned *k;            /* struct field ids */
} IV;

static int varuint(const unsigned char *b, size_t n, size_t *i, unsigned long long *out) {
	unsigned long long v = 0;
	for (int k = 0; k < 10 && *i < n; k++) {
		unsigned char c = b[(*i)++];
		v = (v << 7) | (c & 0x7f);
		if (c & 0x80) { *out = v; return 0; }
	}
	return -1;
}
static void iv_free(IV *v) {
	if (!v) return;
	for (int i = 0; i < v->n; i++) iv_free(&v->v[i]);
	free(v->v), free(v->k);
	v->v = NULL, v->k = NULL, v->n = 0;
}
/* one value at *i; 1 = a value, 0 = padding, -1 = bad data */
static int ion_value(const unsigned char *b, size_t n, size_t *i, IV *out, int depth) {
	memset(out, 0, sizeof(*out));
	if (*i >= n || depth > 60) return -1;
	unsigned char td = b[(*i)++];
	int t = td >> 4, l = td & 15;
	unsigned long long len = l;
	if (t == 0 && l != 15) {   /* NOP padding */
		if (l == 14 && varuint(b, n, i, &len)) return -1;
		*i += len;
		return *i <= n ? 0 : -1;
	}
	if (l == 15) { out->t = I_NULL; return 1; }
	if (t == 1) { out->t = I_BOOL, out->i = l; return 1; }
	if (l == 14 || (t == 13 && l == 1))
		if (varuint(b, n, i, &len)) return -1;
	size_t s = *i, e = s + len;
	if (e > n) return -1;
	*i = e;
	switch (t) {
	case 2: case 3: case 7: {
		unsigned long long v = 0;
		for (size_t k = s; k < e && k < s + 8; k++) v = (v << 8) | b[k];
		out->t = t == 7 ? I_SYM : I_INT, out->i = t == 3 ? -(long long)v : (long long)v;
		return 1;
	}
	case 8: out->t = I_STR, out->s = (const char *)b + s, out->sl = (int)len; return 1;
	case 11: case 12: case 13: {
		out->t = t == 13 ? I_STRUCT : I_LIST;
		int cap = 0;
		for (size_t j = s; j < e;) {
			unsigned long long f = 0;
			if (t == 13 && varuint(b, e, &j, &f)) return -1;
			IV c;
			int r = ion_value(b, e, &j, &c, depth + 1);
			if (r < 0) return -1;
			if (!r) continue;
			if (out->n == cap) {
				cap = cap ? cap * 2 : 8;
				out->v = realloc(out->v, cap * sizeof(IV));
				if (t == 13) out->k = realloc(out->k, cap * sizeof(unsigned));
			}
			if (t == 13) out->k[out->n] = (unsigned)f;
			out->v[out->n++] = c;
		}
		return 1;
	}
	case 14: {   /* annotations: skip them, keep the value */
		size_t j = s;
		unsigned long long al;
		if (varuint(b, e, &j, &al)) return -1;
		j += al;
		return ion_value(b, e, &j, out, depth + 1);
	}
	default: out->t = I_OTHER; return 1;   /* floats, decimals, timestamps, blobs: not needed */
	}
}
/* the first value of an Ion stream (after the version marker) */
static int ion_first(const unsigned char *b, size_t n, IV *out) {
	size_t i = 0;
	while (i < n) {
		if (n - i >= 4 && !memcmp(b + i, "\xe0\x01\x00\xea", 4)) { i += 4; continue; }
		int r = ion_value(b, n, &i, out, 0);
		if (r < 0) return -1;
		if (r) return 0;
	}
	return -1;
}
static IV *get(IV *v, unsigned field) {
	if (!v || v->t != I_STRUCT) return NULL;
	for (int i = 0; i < v->n; i++)
		if (v->k[i] == field) return &v->v[i];
	return NULL;
}
static long long num(IV *v, long long def) { return v && (v->t == I_INT || v->t == I_SYM || v->t == I_BOOL) ? v->i : def; }

/* ---- the container ------------------------------------------------------------- */
typedef struct { unsigned id, type; size_t off, len; IV val; int parsed; } Ent;
typedef struct { const unsigned char *d; size_t n, hlen; Ent *e; int ne; } Kfx;

static uint32_t le32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t le64(const unsigned char *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }
static int ent_cmp(const void *a, const void *b) {
	const Ent *x = a, *y = b;
	if (x->type != y->type) return x->type < y->type ? -1 : 1;
	return x->id < y->id ? -1 : x->id > y->id;
}
/* the entity (ID, TYPE), parsed; NULL if missing or unreadable */
static IV *ent(Kfx *k, unsigned id, unsigned type) {
	Ent key = {.id = id, .type = type};
	Ent *e = bsearch(&key, k->e, k->ne, sizeof(Ent), ent_cmp);
	if (!e) return NULL;
	if (!e->parsed) {
		e->parsed = -1;
		size_t s = k->hlen + e->off;
		if (s + e->len <= k->n && e->len >= 10 && !memcmp(k->d + s, "ENTY", 4)) {
			size_t h = le32(k->d + s + 6);
			if (h <= e->len && ion_first(k->d + s + h, e->len - h, &e->val) == 0) e->parsed = 1;
		}
	}
	return e->parsed > 0 ? &e->val : NULL;
}
/* the first entity of a type (sorted by type, then id) */
static int first_of(Kfx *k, unsigned type) {
	for (int i = 0; i < k->ne; i++)
		if (k->e[i].type == type) return i;
	return -1;
}

/* ---- output ---------------------------------------------------------------------- */
typedef struct { char *s; size_t n, cap; } Buf;
static void put(Buf *b, const char *s, size_t n) {
	if (b->n + n + 1 > b->cap) {
		b->cap = (b->n + n + 1) * 2 + 4096;
		b->s = realloc(b->s, b->cap);
	}
	memcpy(b->s + b->n, s, n);
	b->n += n;
	b->s[b->n] = 0;
}
static void puts_(Buf *b, const char *s) { put(b, s, strlen(s)); }
static void put_esc(Buf *b, const char *s, size_t n) {   /* text → HTML */
	size_t from = 0;
	for (size_t i = 0; i < n; i++) {
		const char *r = s[i] == '&' ? "&amp;" : s[i] == '<' ? "&lt;" : s[i] == '>' ? "&gt;" : s[i] == '\n' ? "<br/>" : NULL;
		if (!r) continue;
		put(b, s + from, i - from);
		puts_(b, r);
		from = i + 1;
	}
	put(b, s + from, n - from);
}
static void logk(char *log, size_t logn, const char *fmt, ...) {
	if (!log || !logn) return;
	size_t l = strlen(log);
	if (l + 1 >= logn) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(log + l, logn - l, fmt, ap);
	va_end(ap);
}

/* ---- the walk ------------------------------------------------------------------------ */
typedef struct {
	Kfx *k;
	Buf doc;            /* the document being written */
	int doc_text;       /* it has text */
	char **docs;
	int ndocs, cap;
	unsigned *targets;  /* the table of contents' item ids */
	int ntargets;
	long paras;
} Walk;

static int is_target(Walk *w, long long id) {
	for (int i = 0; i < w->ntargets; i++)
		if (w->targets[i] == id) return 1;
	return 0;
}
static void doc_end(Walk *w) {
	if (w->doc_text) {
		puts_(&w->doc, "</body></html>");
		if (w->ndocs == w->cap) w->cap = w->cap ? w->cap * 2 : 32, w->docs = realloc(w->docs, w->cap * sizeof(char *));
		w->docs[w->ndocs++] = w->doc.s;
		w->doc = (Buf){0};
	} else free(w->doc.s), w->doc = (Buf){0};
	w->doc_text = 0;
}
static void doc_begin(Walk *w) {
	if (!w->doc.s) puts_(&w->doc, "<html><body>");
}
/* the text an item points to ($145 {$4 content, $403 index}) */
static IV *item_text(Walk *w, IV *item) {
	IV *ref = get(item, 145);
	if (!ref) return NULL;
	IV *c = ent(w->k, (unsigned)num(get(ref, 4), -1), 145);
	IV *list = get(c, 146);
	long long ix = num(get(ref, 403), -1);
	if (!list || list->t != I_LIST || ix < 0 || ix >= list->n || list->v[ix].t != I_STR) return NULL;
	return &list->v[ix];
}
static int style_flags(Walk *w, long long style) {   /* 1 bold, 2 italic */
	IV *s = ent(w->k, (unsigned)style, 157);
	long long wt = num(get(s, 13), 0), st = num(get(s, 12), 0);
	return (wt == 361 || wt == 362 ? 1 : 0) | (st == 382 ? 2 : 0);
}
/* a text with its style runs ($142, in characters) as <b>/<i> */
static void put_styled(Walk *w, IV *item, IV *t) {
	IV *runs = get(item, 142);
	int base = style_flags(w, num(get(item, 157), 0));   /* the paragraph's own style (a whole italic paragraph) */
	if ((!runs || runs->t != I_LIST || !runs->n) && !base) { put_esc(&w->doc, t->s, t->sl); return; }
	int nch = 0;
	for (int i = 0; i < t->sl; i++) nch += ((unsigned char)t->s[i] & 0xC0) != 0x80;
	unsigned char *fl = malloc(nch + 1);
	memset(fl, base, nch + 1);
	for (int r = 0; runs && runs->t == I_LIST && r < runs->n; r++) {
		long long a = num(get(&runs->v[r], 143), 0), l = num(get(&runs->v[r], 144), 0);
		int f = style_flags(w, num(get(&runs->v[r], 157), 0));
		for (long long c = a; c < a + l && c < nch; c++) if (c >= 0) fl[c] |= f;
	}
	int cur = 0, ch = 0;
	size_t from = 0;
	for (int i = 0; i <= t->sl; i++) {
		if (i < t->sl && ((unsigned char)t->s[i] & 0xC0) == 0x80) continue;   /* (inside a character) */
		int f = i < t->sl ? fl[ch] : 0;
		if (f != cur) {
			put_esc(&w->doc, t->s + from, i - from), from = i;
			if (cur & 2) puts_(&w->doc, "</i>");
			if (cur & 1) puts_(&w->doc, "</b>");
			if (f & 1) puts_(&w->doc, "<b>");
			if (f & 2) puts_(&w->doc, "<i>");
			cur = f;
		}
		ch++;
	}
	put_esc(&w->doc, t->s + from, t->sl - from);
	free(fl);
}
static void gather(Walk *w, IV *item, Buf *out) {   /* every text under an item, space-joined */
	IV *t = item_text(w, item);
	if (t) {
		if (out->n) puts_(out, " ");
		put(out, t->s, t->sl);
	}
	IV *kids = get(item, 146);
	for (int i = 0; kids && kids->t == I_LIST && i < kids->n; i++) gather(w, &kids->v[i], out);
}
static void walk_item(Walk *w, IV *item, int depth) {
	if (!item || item->t != I_STRUCT || depth > 40) return;
	long long id = num(get(item, 155), -1), type = num(get(item, 159), 0);
	int target = id >= 0 && is_target(w, id);
	if (target && w->doc_text) doc_end(w);   /* a chapter starts here */
	doc_begin(w);
	long long level = num(get(item, 790), 0);
	IV *t = item_text(w, item);
	IV *kids = get(item, 146);
	if (level > 0 || (target && t && t->sl <= 80 && !kids)) {   /* a heading: all its text on one line */
		Buf h = {0};
		gather(w, item, &h);
		if (h.n) {
			int lv = level > 0 ? (int)(level > 6 ? 6 : level) : 2;
			char tag[8];
			snprintf(tag, sizeof(tag), "<h%d>", lv);
			puts_(&w->doc, tag);
			put_esc(&w->doc, h.s, h.n);
			snprintf(tag, sizeof(tag), "</h%d>", lv);
			puts_(&w->doc, tag);
			w->doc_text = 1;
		}
		free(h.s);
		return;
	}
	if (type == 596) { puts_(&w->doc, "<hr/>"); return; }
	if (t) {
		puts_(&w->doc, type == 277 ? "<li>" : "<p>");
		put_styled(w, item, t);
		puts_(&w->doc, type == 277 ? "</li>" : "</p>");
		w->doc_text = 1, w->paras++;
	}
	if (type == 276) puts_(&w->doc, "<ul>");
	for (int i = 0; kids && kids->t == I_LIST && i < kids->n; i++) walk_item(w, &kids->v[i], depth + 1);
	if (type == 276) puts_(&w->doc, "</ul>");
}
static void nav_targets(Walk *w, IV *entries) {
	for (int i = 0; entries && entries->t == I_LIST && i < entries->n; i++) {
		IV *e = &entries->v[i];
		long long id = num(get(get(e, 246), 155), -1);
		if (id >= 0) {
			w->targets = realloc(w->targets, (w->ntargets + 1) * sizeof(unsigned));
			w->targets[w->ntargets++] = (unsigned)id;
		}
		nav_targets(w, get(e, 247));
	}
}
static void meta(Kfx *k, char *title, size_t tn, char *author, size_t an) {
	int i0 = first_of(k, 490);
	IV *m = i0 >= 0 ? ent(k, k->e[i0].id, 490) : NULL, *cats = get(m, 491);
	for (int c = 0; cats && cats->t == I_LIST && c < cats->n; c++) {
		IV *kv = get(&cats->v[c], 258);
		for (int j = 0; kv && kv->t == I_LIST && j < kv->n; j++) {
			IV *key = get(&kv->v[j], 492), *val = get(&kv->v[j], 307);
			if (!key || key->t != I_STR || !val || val->t != I_STR) continue;
			if (key->sl == 5 && !memcmp(key->s, "title", 5) && !title[0]) snprintf(title, tn, "%.*s", val->sl, val->s);
			if (key->sl == 6 && !memcmp(key->s, "author", 6) && !author[0]) snprintf(author, an, "%.*s", val->sl, val->s);
		}
	}
}

/* ---- the interface (ingest.c) ----------------------------------------------------- */
int kfx_is(const char *path) {   /* a KFX file: a container, or Amazon's encrypted wrapper */
	FILE *f = fopen(path, "rb");
	if (!f) return 0;
	unsigned char h[8];
	int ok = fread(h, 1, 8, f) == 8 && (!memcmp(h, "CONT", 4) || !memcmp(h, "\xea" "DRMION\xee", 8));
	fclose(f);
	return ok;
}
char **kfx_documents(const char *path, int *n, char *title, size_t tn, char *author, size_t an, char *log, size_t logn) {
	*n = 0;
	title[0] = author[0] = 0;
	FILE *f = fopen(path, "rb");
	if (!f) { logk(log, logn, "REFUSED: can't open %s\n", path); return NULL; }
	fseek(f, 0, SEEK_END);
	long fl = ftell(f);
	fseek(f, 0, SEEK_SET);
	unsigned char *d = malloc(fl > 0 ? fl : 1);
	if (fl < 18 || fread(d, 1, fl, f) != (size_t)fl) { fclose(f); free(d); logk(log, logn, "REFUSED: can't read %s\n", path); return NULL; }
	fclose(f);
	if (!memcmp(d, "\xea" "DRMION\xee", 8)) { free(d); logk(log, logn, "REFUSED: DRM-protected (an Amazon store book)\n"); return NULL; }
	Kfx k = {.d = d, .n = (size_t)fl, .hlen = le32(d + 6)};
	size_t ci = le32(d + 10), cl = le32(d + 14);
	IV info;
	if (memcmp(d, "CONT", 4) || ci + cl > k.n || ion_first(d + ci, cl, &info)) {
		free(d);
		logk(log, logn, "REFUSED: not a KFX container\n");
		return NULL;
	}
	size_t io = (size_t)num(get(&info, 413), 0), il = (size_t)num(get(&info, 414), 0);
	iv_free(&info);
	if (io + il > k.n || il % 24) { free(d); logk(log, logn, "REFUSED: bad KFX index\n"); return NULL; }
	k.ne = (int)(il / 24);
	k.e = calloc(k.ne ? k.ne : 1, sizeof(Ent));
	for (int i = 0; i < k.ne; i++) {
		const unsigned char *p = d + io + 24 * i;
		k.e[i] = (Ent){le32(p), le32(p + 4), (size_t)le64(p + 8), (size_t)le64(p + 16), {0}, 0};
	}
	qsort(k.e, k.ne, sizeof(Ent), ent_cmp);
	logk(log, logn, "KFX: %d entities\n", k.ne);
	meta(&k, title, tn, author, an);

	Walk w = {.k = &k};
	for (int i = 0; i < k.ne; i++) {   /* the table of contents ($391 with $235 = $212) */
		if (k.e[i].type != 391) continue;
		IV *nav = ent(&k, k.e[i].id, 391);
		if (num(get(nav, 235), 0) == 212) nav_targets(&w, get(nav, 247));
	}
	int i0 = first_of(&k, 538);   /* the reading order: document data, else the old metadata */
	IV *dd = i0 >= 0 ? ent(&k, k.e[i0].id, 538) : NULL, *ro = get(dd, 169);
	if (!ro) {
		i0 = first_of(&k, 258);
		ro = get(i0 >= 0 ? ent(&k, k.e[i0].id, 258) : NULL, 169);
	}
	IV *secs = ro && ro->t == I_LIST && ro->n ? get(&ro->v[0], 170) : NULL;
	int nsec = secs && secs->t == I_LIST ? secs->n : 0;
	for (int s = 0; s < nsec; s++) {
		IV *sec = ent(&k, (unsigned)num(&secs->v[s], -1), 260), *pts = get(sec, 141);
		for (int p = 0; pts && pts->t == I_LIST && p < pts->n; p++) {
			IV *story = ent(&k, (unsigned)num(get(&pts->v[p], 176), -1), 259), *items = get(story, 146);
			for (int i = 0; items && items->t == I_LIST && i < items->n; i++) walk_item(&w, &items->v[i], 0);
		}
		if (!w.ntargets) doc_end(&w);   /* no table of contents: a document per section */
	}
	doc_end(&w);
	logk(log, logn, "KFX: %d sections, %d contents entries, %ld paragraphs → %d documents\n", nsec, w.ntargets, w.paras,
	     w.ndocs);
	for (int i = 0; i < k.ne; i++) iv_free(&k.e[i].val);
	free(k.e), free(w.targets), free(d);
	if (!w.ndocs) { logk(log, logn, "REFUSED: no text found in this KFX\n"); free(w.docs); return NULL; }
	*n = w.ndocs;
	return w.docs;
}
