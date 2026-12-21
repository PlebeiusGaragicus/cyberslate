/*
 * ingest.c — one pass over an EPUB into our normalised format:
 *
 *   unzip → container.xml → OPF (metadata/manifest/spine) → DRM check →
 *   TOC (nav.xhtml, else toc.ncx, else generated from headings) →
 *   each spine XHTML → block model → ch/NNNN.blk → meta/toc/ingest.log
 *
 * A MOBI/AZW3 (KF8) book goes through mobi.c, which gives its HTML documents in
 * reading order; they become chapters the same way (TOC from the headings).
 *
 * Same code runs on the Mac host and on the device.
 */
#include "reader.h"
#include "xml.h"
#include "zip.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define MAXITEM 1024

typedef struct { char id[80], href[600], media[128], props[160]; } Item;
typedef struct { char idref[80]; } Ref;
typedef struct { int level, chapter, off; char title[256]; } Toc;

static int mkdir_p(const char *path) {
	char tmp[1024];
	snprintf(tmp, sizeof(tmp), "%s", path);
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') { *p = 0; mkdir(tmp, 0755); *p = '/'; }
	}
	mkdir(tmp, 0755);
	return 0;
}
static void logf(char *log, size_t logn, const char *fmt, ...) {
	if (!log || !logn) return;
	size_t have = strlen(log);
	if (have >= logn - 1) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(log + have, logn - have, fmt, ap);
	va_end(ap);
}

/* ---- path helpers ------------------------------------------------------------ */
static void norm_path(const char *in, char *out, size_t n) {
	char tmp[1200];
	snprintf(tmp, sizeof(tmp), "%s", in);
	char *parts[160];
	int np = 0;
	char *p = tmp;
	while (*p) {
		char *s = p;
		while (*p && *p != '/') p++;
		if (*p) *p++ = 0;
		if (!*s) continue;
		if (!strcmp(s, ".")) continue;
		if (!strcmp(s, "..")) { if (np) np--; continue; }
		if (np < 160) parts[np++] = s;
	}
	out[0] = 0;
	for (int i = 0; i < np; i++) {
		if (i) strncat(out, "/", n - strlen(out) - 1);
		strncat(out, parts[i], n - strlen(out) - 1);
	}
}
/* BASE ends with '/' or is empty; HREF is relative to it; fragment dropped */
static void resolve(const char *base, const char *href, char *out, size_t n) {
	char h[600];
	snprintf(h, sizeof(h), "%s", href);
	char *frag = strchr(h, '#');
	if (frag) *frag = 0;
	char full[1200];
	snprintf(full, sizeof(full), "%s%s", base, h);
	norm_path(full, out, n);
}

/* ---- pictures --------------------------------------------------------------------- */
#define PICS_MAX 400                    /* a book's pictures kept (a comic's pages: the first 400) */
#define PIC_MAX_BYTES (8u << 20)
static void url_decode(char *s) {
	char *o = s;
	for (; *s; s++) {
		if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
			char h[3] = {s[1], s[2], 0};
			*o++ = (char)strtol(h, NULL, 16), s += 2;
		} else *o++ = *s;
	}
	*o = 0;
}
/* a chapter's pictures (html.c's "SRC\x1dALT" blocks) out of the EPUB (Z, the chapter's file DOC) into OUT/img/:
 * each block becomes "img/NNNN.ext\x1dALT", or plain ALT when there is no picture to keep (Z NULL: MOBI, KFX) */
static void pictures(Chapter *c, Zip *z, const char *doc, const char *out_dir, int *npics, char *log, size_t logn) {
	char base[600] = "";
	const char *sl = doc ? strrchr(doc, '/') : NULL;
	if (sl) snprintf(base, sizeof(base), "%.*s", (int)(sl - doc) + 1, doc);
	for (int i = 0; i < c->n; i++) {
		Block *b = &c->b[i];
		char *sep = b->kind == BK_IMG && b->text ? strchr(b->text, '\x1d') : NULL;
		if (!sep) continue;
		*sep = 0;
		char src[600], path[1200], *alt = strdup(sep + 1), *kept = NULL;
		snprintf(src, sizeof(src), "%s", b->text);
		url_decode(src);
		const char *dot = strrchr(src, '.');
		int ok_ext = dot && (!strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg") || !strcasecmp(dot, ".png") ||
				     !strcasecmp(dot, ".gif"));
		if (z && src[0] && ok_ext && strncmp(src, "data:", 5) && *npics < PICS_MAX) {
			resolve(base, src, path, sizeof(path));
			int idx = zip_find(z, path);
			const ZipEntry *e = idx >= 0 ? zip_entry(z, idx) : NULL;
			size_t len;
			char err[200];
			unsigned char *buf = e && e->usize <= PIC_MAX_BYTES ? zip_read(z, idx, &len, err, sizeof(err)) : NULL;
			if (buf) {
				char rel[40], full[1400];
				snprintf(rel, sizeof(rel), "img/%04d%s", ++*npics, !strcasecmp(dot, ".jpeg") ? ".jpg" : dot);
				for (char *p = rel; *p; p++) *p = (char)tolower((unsigned char)*p);
				snprintf(full, sizeof(full), "%s/img", out_dir);
				mkdir_p(full);
				snprintf(full, sizeof(full), "%s/%s", out_dir, rel);
				FILE *f = fopen(full, "wb");
				if (f && fwrite(buf, 1, len, f) == len && fclose(f) == 0) kept = strdup(rel);
				else if (f) fclose(f);
				free(buf);
			}
		}
		free(b->text);
		if (kept) {
			size_t n = strlen(kept) + strlen(alt) + 2;
			b->text = malloc(n);
			snprintf(b->text, n, "%s\x1d%s", kept, alt);
			free(kept), free(alt);
		} else b->text = alt;
	}
	(void)log, (void)logn;
}

/* ---- encoding ------------------------------------------------------------------ */
/* *BUF (malloc'd) replaced by its UTF-8 in a fresh buffer (UTF-8 can expand up to 3x) */
static void cp1252_to_utf8(unsigned char **bufp, size_t *len) {
	unsigned char *buf = *bufp;
	static const unsigned short hi[32] = {0x20AC, 0x81, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021,
					      0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0x8D, 0x17D, 0x8F,
					      0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
					      0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0x9D, 0x17E, 0x178};
	unsigned char *o = malloc(*len * 3 + 1);   /* (0x80–0x9F become 3 bytes) */
	size_t on = 0;
	if (!o) return;
	for (size_t i = 0; i < *len; i++) {
		unsigned c = buf[i];
		if (c >= 0x80 && c < 0xA0) {
			unsigned cp = hi[c - 0x80];
			if (cp < 0x800) {
				o[on++] = 0xC0 | (cp >> 6);
				o[on++] = 0x80 | (cp & 0x3F);
			} else {
				o[on++] = 0xE0 | (cp >> 12);
				o[on++] = 0x80 | ((cp >> 6) & 0x3F);
				o[on++] = 0x80 | (cp & 0x3F);
			}
		} else if (c >= 0xA0) {
			o[on++] = 0xC0 | (c >> 6);
			o[on++] = 0x80 | (c & 0x3F);
		} else {
			o[on++] = c;
		}
	}
	o[on] = 0;
	free(buf);
	*bufp = o, *len = on;
}
static void fix_encoding(unsigned char **bufp, size_t *len, char *log, size_t logn) {
	unsigned char *buf = *bufp;
	char head[256];
	size_t hn = *len < sizeof(head) - 1 ? *len : sizeof(head) - 1;
	memcpy(head, buf, hn);
	head[hn] = 0;
	if (strstr(head, "UTF-16")) {
		logf(log, logn, "  encoding: UTF-16 not supported; bytes may be garbled\n");
		return;
	}
	char *e = strstr(head, "encoding=");
	if (!e) return;
	char q = e[9];
	if (q != '"' && q != '\'') return;
	char *s = e + 10, *end = strchr(s, q);
	if (!end) return;
	char enc[32];
	int n = (int)(end - s);
	if (n >= (int)sizeof(enc)) n = sizeof(enc) - 1;
	memcpy(enc, s, n);
	enc[n] = 0;
	if (!strcasecmp(enc, "utf-8") || !strcasecmp(enc, "utf8") || !strcasecmp(enc, "us-ascii")) return;
	cp1252_to_utf8(bufp, len);
	logf(log, logn, "  encoding: converted %s → UTF-8\n", enc);
}

/* ---- DRM ----------------------------------------------------------------------- */
/* 0 = fine (only font obfuscation or nothing), -1 = DRM-protected */
static int drm_check(Zip *z, char *log, size_t logn) {
	int idx = zip_find(z, "META-INF/encryption.xml");
	if (idx < 0) return 0;
	size_t len;
	char err[128];
	unsigned char *buf = zip_read(z, idx, &len, err, sizeof(err));
	if (!buf) { logf(log, logn, "  encryption.xml: %s (treated as DRM)\n", err); return -1; }
	XNode *root = xml_parse((char *)buf, len);
	int drm = 0, fonts = 0;
	/* walk every EncryptionMethod and inspect its Algorithm */
	XNode *stack[512];
	int sp = 0;
	stack[sp++] = root;
	while (sp) {
		XNode *n = stack[--sp];
		if (xml_is(n, "EncryptionMethod")) {
			const char *alg = xml_attr(n, "Algorithm");
			if (alg && (strstr(alg, "idpf.org/2008/embedding") || strstr(alg, "ns.adobe.com/pdf/enc"))) fonts++;
			else { drm = 1; logf(log, logn, "  DRM: encryption algorithm %s\n", alg ? alg : "(none)"); }
		}
		for (int i = 0; i < n->nkids; i++) if (sp < 512) stack[sp++] = n->kids[i];
	}
	xml_free(root);
	free(buf);
	if (drm) return -1;
	if (fonts) logf(log, logn, "  fonts: %d obfuscated embedded font(s); ignored (we use our own)\n", fonts);
	return 0;
}

/* ---- TOC ----------------------------------------------------------------------- */
typedef struct { Toc *t; int n, cap; } TocList;
static void toc_add(TocList *l, int level, const char *title, int chapter) {
	if (l->n == l->cap) { l->cap = l->cap ? l->cap * 2 : 64; l->t = realloc(l->t, l->cap * sizeof(Toc)); }
	Toc *e = &l->t[l->n++];
	memset(e, 0, sizeof(*e));
	e->level = level;
	e->chapter = chapter;
	snprintf(e->title, sizeof(e->title), "%s", title ? title : "");
}
static void collect_text(XNode *n, char *out, size_t on) {
	for (int i = 0; i < n->nkids; i++) {
		if (!n->kids[i]->tag) {
			strncat(out, n->kids[i]->text, on - strlen(out) - 1);
		} else collect_text(n->kids[i], out, on);
	}
}
static int spine_pos(int m, const int *spine, int nspine) {
	for (int i = 0; i < nspine; i++) if (spine[i] == m) return i;
	return -1;
}
static void nav_walk(XNode *ol, int level, const char *base, Item *items, int ni, const int *spine, int nspine, TocList *tl) {
	for (int i = 0; i < ol->nkids; i++) {
		XNode *li = ol->kids[i];
		if (!xml_is(li, "li")) continue;
		char title[256] = "";
		char href[600] = "";
		for (int j = 0; j < li->nkids; j++) {
			XNode *k = li->kids[j];
			if (xml_is(k, "a")) {
				collect_text(k, title, sizeof(title));
				const char *h = xml_attr(k, "href");
				if (h) snprintf(href, sizeof(href), "%s", h);
			}
		}
		int chapter = -1;
		if (href[0]) {
			char path[600];
			resolve(base, href, path, sizeof(path));
			for (int m = 0; m < ni; m++) if (!strcmp(items[m].href, path)) { chapter = spine_pos(m, spine, nspine); break; }
		}
		toc_add(tl, level, title, chapter);
		for (int j = 0; j < li->nkids; j++)
			if (xml_is(li->kids[j], "ol")) nav_walk(li->kids[j], level + 1, base, items, ni, spine, nspine, tl);
	}
}
static XNode *find_toc_nav(XNode *n) {
	if (xml_is(n, "nav")) {
		const char *t = xml_attr(n, "epub:type");
		if (t && strstr(t, "toc")) return n;
	}
	for (int i = 0; i < n->nkids; i++) {
		XNode *r = find_toc_nav(n->kids[i]);
		if (r) return r;
	}
	return NULL;
}
static void ncx_walk(XNode *np, int level, const char *base, Item *items, int ni, const int *spine, int nspine, TocList *tl) {
	char title[256] = "", href[600] = "";
	for (int i = 0; i < np->nkids; i++) {
		XNode *k = np->kids[i];
		if (xml_is(k, "navLabel")) { XNode *t = xml_find(k, "text"); if (t) collect_text(t, title, sizeof(title)); }
		if (xml_is(k, "content")) { const char *s = xml_attr(k, "src"); if (s) snprintf(href, sizeof(href), "%s", s); }
	}
	int chapter = -1;
	if (href[0]) {
		char path[600];
		resolve(base, href, path, sizeof(path));
		for (int m = 0; m < ni; m++) if (!strcmp(items[m].href, path)) { chapter = spine_pos(m, spine, nspine); break; }
	}
	if (title[0] || chapter >= 0) toc_add(tl, level, title, chapter);
	for (int i = 0; i < np->nkids; i++)
		if (xml_is(np->kids[i], "navPoint")) ncx_walk(np->kids[i], level + 1, base, items, ni, spine, nspine, tl);
}

/* ---- word counting -------------------------------------------------------------- */
int reader_words(const char *s) {
	int n = 0, in = 0;
	for (; *s; s++) {
		if (*s == '\x1f') { if (s[1]) s++; continue; }
		if (*s == '\x1e' || isspace((unsigned char)*s)) in = 0;
		else if (!in) in = 1, n++;
	}
	return n;
}

/* ---- the end of an ingest: TOC from the headings if there was none, meta, toc, the log ---------- */
static void finish(const char *src, const char *out_dir, TocList *tl, int written, int words, const char *title,
		   const char *author, const char *lang, char *log, size_t logn) {
	char path[1400];
	if (!tl->n) {
		for (int ch = 1; ch <= written; ch++) {
			snprintf(path, sizeof(path), "%s/ch/%04d.blk", out_dir, ch);
			Chapter *c = chapter_load(path);
			if (!c) continue;
			for (int i = 0; i < c->n; i++) {
				Block *b = &c->b[i];
				if (b->kind >= BK_H1 && b->kind <= BK_H3) {
					char t[256];
					int k = 0;   /* the text without its style marks (\x1f + a letter) and line breaks */
					for (const char *p = b->text; *p && k < (int)sizeof(t) - 1; p++) {
						if (*p == '\x1f') { if (p[1]) p++; continue; }
						t[k++] = *p == '\x1e' ? ' ' : *p;
					}
					t[k] = 0;
					char *s = t;
					while (*s == ' ') s++;
					toc_add(tl, b->kind - BK_H1, s, ch - 1);
					tl->t[tl->n - 1].off = i;   /* (its paragraph: a book in one document has its sections in one chapter) */
				}
			}
			chapter_free(c);
		}
		logf(log, logn, "TOC: generated from headings, %d entries\n", tl->n);
	}
	snprintf(path, sizeof(path), "%s/meta", out_dir);
	FILE *f = fopen(path, "wb");
	if (f) {
		char t1[256], a1[256], l1[64], s1[1024];
		snprintf(t1, sizeof(t1), "%s", title), snprintf(a1, sizeof(a1), "%s", author);
		snprintf(l1, sizeof(l1), "%s", lang[0] ? lang : "en"), snprintf(s1, sizeof(s1), "%s", src);
		char *fs[] = {t1, a1, l1, s1};
		for (int i = 0; i < 4; i++)
			for (char *p = fs[i]; *p; p++)
				if (*p == '\r' || *p == '\n') *p = ' ';
		fprintf(f, "title=%s\nauthor=%s\nlang=%s\ningest=1\nchapters=%d\nwords=%d\nsource=%s\n",
			t1, a1, l1, written, words, s1);
		fclose(f);
	}
	snprintf(path, sizeof(path), "%s/toc", out_dir);
	f = fopen(path, "wb");
	if (f) {
		for (int i = 0; i < tl->n; i++) {
			for (char *p = tl->t[i].title; *p; p++)
				if (*p == '\r' || *p == '\n' || *p == '\t') *p = ' ';
			fprintf(f, "%d\t%d\t%d\t%s\n", tl->t[i].level, tl->t[i].chapter, tl->t[i].off, tl->t[i].title);
		}
		fclose(f);
	}
	logf(log, logn, "wrote %d chapter(s), %d words → %s\n", written, words, out_dir);
	snprintf(path, sizeof(path), "%s/ingest.log", out_dir);
	f = fopen(path, "wb");
	if (f) { fputs(log ? log : "", f); fclose(f); }
	free(tl->t);
}

/* ---- MOBI / AZW3 and KFX: the book as HTML documents (mobi.c, kfx.c) ------------------- */
typedef char **(*docs_fn)(const char *path, int *n, char *title, size_t tn, char *author, size_t an, char *log, size_t logn);
int mobi_is(const char *path);
char **mobi_documents(const char *path, int *n, char *title, size_t tn, char *author, size_t an, char *log, size_t logn);
int kfx_is(const char *path);
char **kfx_documents(const char *path, int *n, char *title, size_t tn, char *author, size_t an, char *log, size_t logn);
static int ingest_docs(const char *src, const char *out_dir, const char *kind, docs_fn documents, char *log, size_t logn) {
	logf(log, logn, "%s: %s\n", kind, src);
	char title[256], author[256], path[1400];
	int n;
	char **docs = documents(src, &n, title, sizeof(title), author, sizeof(author), log, logn);
	if (!docs) return -1;
	logf(log, logn, "title: %s\nauthor: %s\n", title[0] ? title : "(none)", author[0] ? author : "(none)");
	mkdir_p(out_dir);
	snprintf(path, sizeof(path), "%s/ch", out_dir);
	mkdir_p(path);
	int words = 0, written = 0;
	for (int d = 0; d < n; d++) {
		XNode *root = xml_parse(docs[d], strlen(docs[d]));
		Chapter *c = chapter_new();
		html_to_blocks(root, c, log, logn);
		int npics = 0;
		pictures(c, NULL, NULL, out_dir, &npics, log, logn);
		int w = 0;
		for (int i = 0; i < c->n; i++) w += reader_words(c->b[i].text);
		if (w) {   /* (a cover or an image-only page: no chapter) */
			words += w, written++;
			snprintf(path, sizeof(path), "%s/ch/%04d.blk", out_dir, written);
			if (chapter_write(c, path) != 0) logf(log, logn, "  cannot write %s\n", path);
		}
		chapter_free(c);
		xml_free(root);
		free(docs[d]);
	}
	free(docs);
	TocList tl = {0};
	finish(src, out_dir, &tl, written, words, title, author, "en", log, logn);
	return written ? 0 : -1;
}

/* ---- the ingest ----------------------------------------------------------------- */
int reader_ingest(const char *epub_path, const char *out_dir, char *log, size_t logn) {
	if (mobi_is(epub_path)) return ingest_docs(epub_path, out_dir, "MOBI/AZW3", mobi_documents, log, logn);
	if (kfx_is(epub_path)) return ingest_docs(epub_path, out_dir, "KFX", kfx_documents, log, logn);
	char err[256];
	Zip *z = zip_open(epub_path, err, sizeof(err));
	if (!z) { logf(log, logn, "REFUSED: %s\n", err); return -1; }
	logf(log, logn, "EPUB: %s\n", epub_path);
	logf(log, logn, "ZIP: %d entries\n", zip_count(z));

	if (drm_check(z, log, logn) < 0) {
		logf(log, logn, "REFUSED: DRM-protected (a non-font entry in encryption.xml)\n");
		zip_close(z);
		return -1;
	}

	/* container.xml → OPF path; fall back to any .opf */
	char opf[600] = "";
	int ci = zip_find(z, "META-INF/container.xml");
	if (ci >= 0) {
		size_t len;
		unsigned char *buf = zip_read(z, ci, &len, err, sizeof(err));
		if (buf) {
			fix_encoding(&buf, &len, log, logn);
			XNode *root = xml_parse((char *)buf, len);
			XNode *rf = xml_find(root, "rootfile");
			const char *fp = rf ? xml_attr(rf, "full-path") : NULL;
			if (fp) snprintf(opf, sizeof(opf), "%s", fp);
			xml_free(root);
			free(buf);
		}
	}
	if (!opf[0]) {
		for (int i = 0; i < zip_count(z); i++) {
			const ZipEntry *e = zip_entry(z, i);
			if (strstr(e->name, ".opf")) { snprintf(opf, sizeof(opf), "%s", e->name); break; }
		}
	}
	if (!opf[0]) { logf(log, logn, "REFUSED: no OPF package file found\n"); zip_close(z); return -1; }
	logf(log, logn, "OPF: %s\n", opf);
	char opfbase[600] = "";
	{ char *sl = strrchr(opf, '/'); if (sl) { int n = (int)(sl - opf) + 1; memcpy(opfbase, opf, n); opfbase[n] = 0; } }

	int oi = zip_find(z, opf);
	if (oi < 0) { logf(log, logn, "REFUSED: OPF %s is missing\n", opf); zip_close(z); return -1; }
	size_t olen;
	unsigned char *obuf = zip_read(z, oi, &olen, err, sizeof(err));
	if (!obuf) { logf(log, logn, "REFUSED: %s\n", err); zip_close(z); return -1; }
	fix_encoding(&obuf, &olen, log, logn);
	XNode *pkg = xml_parse((char *)obuf, olen);

	char title[256] = "", author[256] = "", lang[32] = "";
	XNode *m = xml_find(pkg, "metadata");
	if (m) {
		for (int i = 0; i < m->nkids; i++) {
			XNode *k = m->kids[i];
			if (!k->tag) continue;
			if (xml_is(k, "title") && !title[0]) collect_text(k, title, sizeof(title));
			else if (xml_is(k, "creator") && !author[0]) collect_text(k, author, sizeof(author));
			else if (xml_is(k, "language") && !lang[0]) collect_text(k, lang, sizeof(lang));
		}
	}
	logf(log, logn, "title: %s\n", title[0] ? title : "(none)");
	logf(log, logn, "author: %s\n", author[0] ? author : "(none)");

	/* manifest */
	Item items[MAXITEM];
	int ni = 0;
	XNode *man = xml_find(pkg, "manifest");
	if (man) {
		for (int i = 0; i < man->nkids && ni < MAXITEM; i++) {
			XNode *it = man->kids[i];
			if (!xml_is(it, "item")) continue;
			Item *e = &items[ni];
			memset(e, 0, sizeof(*e));
			snprintf(e->id, sizeof(e->id), "%s", xml_attr(it, "id") ? xml_attr(it, "id") : "");
			snprintf(e->media, sizeof(e->media), "%s", xml_attr(it, "media-type") ? xml_attr(it, "media-type") : "");
			snprintf(e->props, sizeof(e->props), "%s", xml_attr(it, "properties") ? xml_attr(it, "properties") : "");
			const char *href = xml_attr(it, "href");
			if (href) resolve(opfbase, href, e->href, sizeof(e->href));
			ni++;
		}
	}
	logf(log, logn, "manifest: %d items\n", ni);

	/* spine */
	int spine[MAXITEM], nspine = 0;
	XNode *sp = xml_find(pkg, "spine");
	if (sp) {
		for (int i = 0; i < sp->nkids && nspine < MAXITEM; i++) {
			XNode *ir = sp->kids[i];
			if (!xml_is(ir, "itemref")) continue;
			const char *idref = xml_attr(ir, "idref");
			for (int k = 0; k < ni; k++)
				if (idref && !strcmp(items[k].id, idref)) { spine[nspine++] = k; break; }
		}
	}
	if (!nspine) {   /* no usable spine: fall back to manifest order of XHTML items */
		for (int k = 0; k < ni; k++)
			if (strstr(items[k].media, "xhtml") || strstr(items[k].media, "html")) spine[nspine++] = k;
		logf(log, logn, "  spine: missing/empty; used manifest order (%d chapters)\n", nspine);
	}
	logf(log, logn, "spine: %d chapters\n", nspine);

	/* TOC: nav, else ncx, else generated later */
	TocList tl = {0};
	int nav_i = -1, ncx_i = -1;
	for (int k = 0; k < ni; k++) {
		if (strstr(items[k].props, "nav")) nav_i = k;
		if (strstr(items[k].media, "dtbncx")) ncx_i = k;
	}
	if (nav_i >= 0) {
		int idx = zip_find(z, items[nav_i].href);
		size_t len;
		unsigned char *buf = idx >= 0 ? zip_read(z, idx, &len, err, sizeof(err)) : NULL;
		if (buf) {
			fix_encoding(&buf, &len, log, logn);
			XNode *root = xml_parse((char *)buf, len);
			XNode *nav = find_toc_nav(root);
			if (nav) {
				char base[600];
				char *sl = strrchr(items[nav_i].href, '/');
				int n = sl ? (int)(sl - items[nav_i].href) + 1 : 0;
				memcpy(base, items[nav_i].href, n);
				base[n] = 0;
				for (int i = 0; i < nav->nkids; i++)
					if (xml_is(nav->kids[i], "ol")) nav_walk(nav->kids[i], 0, base, items, ni, spine, nspine, &tl);
			}
			xml_free(root);
			free(buf);
		}
		logf(log, logn, "TOC: nav.xhtml, %d entries\n", tl.n);
	} else if (ncx_i >= 0) {
		int idx = zip_find(z, items[ncx_i].href);
		size_t len;
		unsigned char *buf = idx >= 0 ? zip_read(z, idx, &len, err, sizeof(err)) : NULL;
		if (buf) {
			fix_encoding(&buf, &len, log, logn);
			XNode *root = xml_parse((char *)buf, len);
			XNode *nav = xml_find(root, "navMap");
			if (nav) {
				char base[600];
				char *sl = strrchr(items[ncx_i].href, '/');
				int n = sl ? (int)(sl - items[ncx_i].href) + 1 : 0;
				memcpy(base, items[ncx_i].href, n);
				base[n] = 0;
				for (int i = 0; i < nav->nkids; i++)
					if (xml_is(nav->kids[i], "navPoint")) ncx_walk(nav->kids[i], 0, base, items, ni, spine, nspine, &tl);
			}
			xml_free(root);
			free(buf);
		}
		logf(log, logn, "TOC: toc.ncx, %d entries\n", tl.n);
	}

	/* write the cache */
	mkdir_p(out_dir);
	char path[1400];
	snprintf(path, sizeof(path), "%s/ch", out_dir);
	mkdir_p(path);
	int words = 0, written = 0, npics = 0;
	/* map each spine position to its written chapter index (a skipped spine file maps to the next written chapter),
	 * keeping TOC entries — which reference spine positions — aligned when any spine file is skipped */
	int *chno = calloc((size_t)nspine + 1, sizeof(int));
	for (int s = 0; s < nspine; s++) {
		Item *it = &items[spine[s]];
		if (chno) chno[s] = written;
		int idx = zip_find(z, it->href);
		if (idx < 0) { logf(log, logn, "  missing spine file: %s (skipped)\n", it->href); continue; }
		size_t len;
		unsigned char *buf = zip_read(z, idx, &len, err, sizeof(err));
		if (!buf) { logf(log, logn, "  %s: %s (skipped)\n", it->href, err); continue; }
		fix_encoding(&buf, &len, log, logn);
		XNode *root = xml_parse((char *)buf, len);
		Chapter *c = chapter_new();
		html_to_blocks(root, c, log, logn);
		pictures(c, z, it->href, out_dir, &npics, log, logn);
		for (int i = 0; i < c->n; i++) if (c->b[i].kind != BK_IMG) words += reader_words(c->b[i].text);
		written++;
		snprintf(path, sizeof(path), "%s/ch/%04d.blk", out_dir, written);
		if (chapter_write(c, path) != 0) logf(log, logn, "  cannot write %s\n", path);
		chapter_free(c);
		xml_free(root);
		free(buf);
	}

	for (int i = 0; chno && i < tl.n; i++)
		if (tl.t[i].chapter >= 0 && tl.t[i].chapter < nspine)
			tl.t[i].chapter = chno[tl.t[i].chapter] < written ? chno[tl.t[i].chapter] : written - 1;
	free(chno);
	if (npics) logf(log, logn, "pictures: %d kept in img/\n", npics);
	finish(epub_path, out_dir, &tl, written, words, title, author, lang, log, logn);
	xml_free(pkg);
	free(obuf);
	zip_close(z);
	return 0;
}

/* ---- EPUB cover extraction (fast, cached, no full ingest needed) ----------------------------- */
static int ci_contains(const char *hay, const char *needle) {
	if (!hay || !needle || !*needle) return 0;
	size_t nl = strlen(needle);
	for (const char *p = hay; *p; p++)
		if (!strncasecmp(p, needle, nl)) return 1;
	return 0;
}
static int is_raster_media(const char *m) {
	return m && (!strcasecmp(m, "image/jpeg") || !strcasecmp(m, "image/jpg") ||
		     !strcasecmp(m, "image/png") || !strcasecmp(m, "image/gif") || !strcasecmp(m, "image/bmp"));
}
static int has_prop_word(const char *props, const char *word) {
	if (!props || !word) return 0;
	size_t wl = strlen(word);
	for (const char *p = props; *p;) {
		while (*p && isspace((unsigned char)*p)) p++;
		const char *s = p;
		while (*p && !isspace((unsigned char)*p)) p++;
		if ((size_t)(p - s) == wl && !strncasecmp(s, word, wl)) return 1;
	}
	return 0;
}
static const char *sniff_img_ext(const unsigned char *b, size_t n) {
	if (n >= 3 && b[0] == 0xff && b[1] == 0xd8 && b[2] == 0xff) return ".jpg";
	if (n >= 4 && !memcmp(b, "\x89PNG", 4)) return ".png";
	if (n >= 4 && !memcmp(b, "GIF8", 4)) return ".gif";
	if (n >= 2 && b[0] == 'B' && b[1] == 'M') return ".bmp";
	return NULL;
}
static void fnv_bytes(unsigned long long *h, const void *p, size_t n) {
	const unsigned char *b = (const unsigned char *)p;
	for (size_t i = 0; i < n; i++) *h = (*h ^ b[i]) * 1099511628211ULL;
}
/* First <img src> or <image href/xlink:href> inside a cover XHTML document */
static const char *first_img_src(XNode *n) {
	if (!n) return NULL;
	if (xml_is(n, "img")) {
		const char *s = xml_attr(n, "src");
		if (s && *s) return s;
	} else if (xml_is(n, "image")) {
		const char *s = xml_attr(n, "xlink:href");
		if (!s || !*s) s = xml_attr(n, "href");
		if (s && *s) return s;
	}
	for (int i = 0; i < n->nkids; i++) {
		const char *r = first_img_src(n->kids[i]);
		if (r) return r;
	}
	return NULL;
}
static void touch_sentinel(const char *path) {
	FILE *f = fopen(path, "wb");
	if (f) fclose(f);
}

int reader_epub_cover(const char *epub_path, const char *cache_dir, char *out, size_t outn) {
	if (out && outn) out[0] = 0;
	if (!epub_path || !cache_dir || !out || !outn) return 0;
	const char *ext = strrchr(epub_path, '.');
	if (!ext || strcasecmp(ext, ".epub")) return 0;
	struct stat st;
	if (stat(epub_path, &st) != 0 || !S_ISREG(st.st_mode)) return 0;

	unsigned long long h = 14695981039346656037ULL;
	unsigned long long sz = (unsigned long long)st.st_size, mt = (unsigned long long)st.st_mtime;
	fnv_bytes(&h, epub_path, strlen(epub_path));
	fnv_bytes(&h, &sz, sizeof(sz));
	fnv_bytes(&h, &mt, sizeof(mt));
	char key[20];
	snprintf(key, sizeof(key), "%016llx", h);

	char p[1400], nonep[1400];
	snprintf(nonep, sizeof(nonep), "%s/%s.none", cache_dir, key);
	if (stat(nonep, &st) == 0) return 0;
	static const char *const EXTS[] = {".jpg", ".png", ".gif", ".bmp"};
	for (size_t i = 0; i < sizeof(EXTS) / sizeof(*EXTS); i++) {
		snprintf(p, sizeof(p), "%s/%s%s", cache_dir, key, EXTS[i]);
		if (stat(p, &st) == 0 && st.st_size > 0) {
			snprintf(out, outn, "%s", p);
			return 1;
		}
	}

	mkdir_p(cache_dir);
	char err[128];
	Zip *z = zip_open(epub_path, err, sizeof(err));
	if (!z) { touch_sentinel(nonep); return 0; }

	char opf[600] = "";
	int ci = zip_find(z, "META-INF/container.xml");
	if (ci >= 0) {
		size_t len;
		unsigned char *buf = zip_read(z, ci, &len, err, sizeof(err));
		if (buf) {
			XNode *root = xml_parse((char *)buf, len);
			XNode *rf = xml_find(root, "rootfile");
			const char *fp = rf ? xml_attr(rf, "full-path") : NULL;
			if (fp) snprintf(opf, sizeof(opf), "%s", fp);
			xml_free(root);
			free(buf);
		}
	}
	if (!opf[0]) {
		for (int i = 0; i < zip_count(z); i++) {
			const ZipEntry *e = zip_entry(z, i);
			if (ci_contains(e->name, ".opf")) { snprintf(opf, sizeof(opf), "%s", e->name); break; }
		}
	}
	int oi = opf[0] ? zip_find(z, opf) : -1;
	if (oi < 0) { zip_close(z); touch_sentinel(nonep); return 0; }
	char opfbase[600] = "";
	{ char *sl = strrchr(opf, '/'); if (sl) { int n = (int)(sl - opf) + 1; memcpy(opfbase, opf, (size_t)n); opfbase[n] = 0; } }

	size_t olen;
	unsigned char *obuf = zip_read(z, oi, &olen, err, sizeof(err));
	if (!obuf) { zip_close(z); touch_sentinel(nonep); return 0; }
	XNode *pkg = xml_parse((char *)obuf, olen);

	/* Collect manifest items */
	Item *items = calloc(MAXITEM, sizeof(Item));
	int ni = 0;
	XNode *man = items ? xml_find(pkg, "manifest") : NULL;
	if (man) {
		for (int i = 0; i < man->nkids && ni < MAXITEM; i++) {
			XNode *it = man->kids[i];
			if (!xml_is(it, "item")) continue;
			Item *e = &items[ni];
			snprintf(e->id, sizeof(e->id), "%s", xml_attr(it, "id") ? xml_attr(it, "id") : "");
			snprintf(e->media, sizeof(e->media), "%s", xml_attr(it, "media-type") ? xml_attr(it, "media-type") : "");
			snprintf(e->props, sizeof(e->props), "%s", xml_attr(it, "properties") ? xml_attr(it, "properties") : "");
			const char *href = xml_attr(it, "href");
			if (href) resolve(opfbase, href, e->href, sizeof(e->href));
			ni++;
		}
	}

	char cover_href[600] = "";
	/* 1. EPUB 3: manifest item with properties="cover-image" */
	for (int i = 0; i < ni && !cover_href[0]; i++)
		if (is_raster_media(items[i].media) && has_prop_word(items[i].props, "cover-image"))
			snprintf(cover_href, sizeof(cover_href), "%s", items[i].href);

	/* 2. EPUB 2: <meta name="cover" content="ID-or-href"/> */
	if (!cover_href[0]) {
		XNode *meta = xml_find(pkg, "metadata");
		char cov_id[256] = "";
		if (meta) {
			for (int i = 0; i < meta->nkids && !cov_id[0]; i++) {
				XNode *k = meta->kids[i];
				if (!xml_is(k, "meta")) continue;
				const char *nm = xml_attr(k, "name"), *ct = xml_attr(k, "content");
				if (nm && ct && !strcasecmp(nm, "cover") && *ct) snprintf(cov_id, sizeof(cov_id), "%s", ct);
			}
		}
		if (cov_id[0]) {
			for (int i = 0; i < ni && !cover_href[0]; i++)
				if (is_raster_media(items[i].media) && !strcmp(items[i].id, cov_id))
					snprintf(cover_href, sizeof(cover_href), "%s", items[i].href);
			if (!cover_href[0]) {
				char alt[600];
				resolve(opfbase, cov_id, alt, sizeof(alt));
				for (int i = 0; i < ni && !cover_href[0]; i++)
					if (is_raster_media(items[i].media) && !strcasecmp(items[i].href, alt))
						snprintf(cover_href, sizeof(cover_href), "%s", items[i].href);
			}
		}
	}

	/* 3. Cover XHTML page (<guide><reference type="cover"> or manifest HTML named *cover*) */
	if (!cover_href[0]) {
		char xhtml_href[600] = "";
		XNode *guide = xml_find(pkg, "guide");
		if (guide) {
			for (int i = 0; i < guide->nkids && !xhtml_href[0]; i++) {
				XNode *k = guide->kids[i];
				if (!xml_is(k, "reference")) continue;
				const char *tp = xml_attr(k, "type"), *hr = xml_attr(k, "href");
				if (tp && hr && !strcasecmp(tp, "cover") && *hr) resolve(opfbase, hr, xhtml_href, sizeof(xhtml_href));
			}
		}
		if (!xhtml_href[0]) {
			for (int i = 0; i < ni && !xhtml_href[0]; i++)
				if ((ci_contains(items[i].media, "xhtml") || ci_contains(items[i].media, "html")) &&
				    (ci_contains(items[i].id, "cover") || ci_contains(items[i].href, "cover")) &&
				    !ci_contains(items[i].id, "back") && !ci_contains(items[i].href, "back"))
					snprintf(xhtml_href, sizeof(xhtml_href), "%s", items[i].href);
		}
		if (xhtml_href[0]) {
			int xi = zip_find(z, xhtml_href);
			if (xi < 0) { url_decode(xhtml_href); xi = zip_find(z, xhtml_href); }
			if (xi >= 0) {
				size_t xlen;
				unsigned char *xbuf = zip_read(z, xi, &xlen, err, sizeof(err));
				if (xbuf) {
					XNode *xr = xml_parse((char *)xbuf, xlen);
					const char *src = first_img_src(xr);
					if (src && *src) {
						char xbase[600] = "";
						char *sl = strrchr(xhtml_href, '/');
						if (sl) { int n = (int)(sl - xhtml_href) + 1; memcpy(xbase, xhtml_href, (size_t)n); xbase[n] = 0; }
						resolve(xbase, src, cover_href, sizeof(cover_href));
					}
					xml_free(xr);
					free(xbuf);
				}
			}
		}
	}

	/* 4. Filename / ID heuristic: raster image containing "cover" (not "back") */
	if (!cover_href[0]) {
		for (int i = 0; i < ni && !cover_href[0]; i++)
			if (is_raster_media(items[i].media) &&
			    (ci_contains(items[i].id, "cover") || ci_contains(items[i].href, "cover")) &&
			    !ci_contains(items[i].id, "back") && !ci_contains(items[i].href, "back"))
				snprintf(cover_href, sizeof(cover_href), "%s", items[i].href);
	}

	int ok = 0;
	if (cover_href[0]) {
		int zi = zip_find(z, cover_href);
		if (zi < 0) { url_decode(cover_href); zi = zip_find(z, cover_href); }
		if (zi >= 0 && zip_entry(z, zi)->usize <= PIC_MAX_BYTES) {
			size_t ilen;
			unsigned char *ibuf = zip_read(z, zi, &ilen, err, sizeof(err));
			const char *iext = ibuf ? sniff_img_ext(ibuf, ilen) : NULL;
			if (ibuf && iext) {
				char dst[1400], tmp[1420];
				snprintf(dst, sizeof(dst), "%s/%s%s", cache_dir, key, iext);
				snprintf(tmp, sizeof(tmp), "%s.tmp", dst);
				FILE *f = fopen(tmp, "wb");
				if (f) {
					int w = fwrite(ibuf, 1, ilen, f) == ilen;
					if (fclose(f) == 0 && w && rename(tmp, dst) == 0) {
						snprintf(out, outn, "%s", dst);
						ok = 1;
					} else unlink(tmp);
				}
			}
			free(ibuf);
		}
	}

	free(items);
	xml_free(pkg);
	free(obuf);
	zip_close(z);
	if (!ok) touch_sentinel(nonep);
	return ok;
}
