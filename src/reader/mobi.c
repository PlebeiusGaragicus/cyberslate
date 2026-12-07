/*
 * mobi.c — the text of a DRM-free MOBI / AZW3 (KF8) book as HTML documents, for
 * ingest.c, which turns them into chapters like an EPUB's spine files.
 *
 * A PalmDB: record 0 holds the PalmDOC header (compression, text length, record
 * count, encryption) and the MOBI header (version, encoding, the EXTH metadata);
 * records 1..N hold the text in 4 KB pieces, PalmDOC-compressed, each followed by
 * "trailing entries" that must be cut off first (the extra-data flags say which).
 *
 * KF8 (AZW3, version 8): the text is the book's XHTML files in reading order,
 * each as a "skeleton" (the file with an empty <body>) followed by its
 * "fragments" (the body's content). FDST says where the HTML flow ends (CSS and
 * SVG follow). We split the flow at each file's start and put its fragments back
 * inside its <body>; the exact insert points (the FRAG index) only matter for
 * nesting, not for the text and its order. A combined file (old MOBI + KF8,
 * EXTH 121) is read from its KF8 half. Old MOBI (version ≤ 7): one HTML stream,
 * split into chapters at <mbp:pagebreak/>.
 *
 * Refused: encryption (DRM), HUFF/CDIC compression (not written yet), and
 * anything that isn't a book. See docs/understanding-ereaders.md §2.3.
 */
#include "reader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static unsigned be16(const unsigned char *p) { return p[0] << 8 | p[1]; }
static unsigned be32(const unsigned char *p) { return (unsigned)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

typedef struct {
	unsigned char *d;
	size_t n;
	unsigned nrec, *off;   /* record i: d[off[i] .. off[i+1]) */
} Pdb;
static const unsigned char *rec(const Pdb *p, unsigned i, size_t *len) {
	if (i >= p->nrec) { *len = 0; return NULL; }
	*len = p->off[i + 1] - p->off[i];
	return p->d + p->off[i];
}

/* the trailing entries' size (Calibre's mobi reader: sizeOfTrailingEntry / trailingDataSize) */
static size_t trailing(const unsigned char *d, size_t len, unsigned flags) {
	size_t num = 0;
	for (unsigned f = flags >> 1; f; f >>= 1) {
		if (!(f & 1)) continue;
		size_t size = len - num;
		unsigned bitpos = 0, res = 0;
		while (size) {
			unsigned v = d[size - 1];
			res |= (v & 0x7F) << bitpos;
			bitpos += 7, size--;
			if ((v & 0x80) || bitpos >= 28) break;
		}
		num += res;
		if (num > len) return len;
	}
	if ((flags & 1) && num < len) num += (d[len - num - 1] & 3) + 1;
	return num > len ? len : num;
}

/* PalmDOC LZ77 */
static void palmdoc(const unsigned char *c, size_t n, unsigned char **o, size_t *on, size_t *cap) {
	for (size_t i = 0; i < n;) {
		if (*on + 16 > *cap) *cap = *cap * 2 + 4096, *o = realloc(*o, *cap);
		unsigned b = c[i++];
		if (b >= 1 && b <= 8) {
			for (unsigned k = 0; k < b && i < n; k++) {
				if (*on + 1 > *cap) *cap *= 2, *o = realloc(*o, *cap);
				(*o)[(*on)++] = c[i++];
			}
		} else if (b <= 0x7F) (*o)[(*on)++] = b;
		else if (b <= 0xBF) {
			if (i >= n) break;
			unsigned pair = b << 8 | c[i++], dist = (pair >> 3) & 0x7FF, len = (pair & 7) + 3;
			if (!dist || dist > *on) continue;   /* corrupt: skip */
			for (unsigned k = 0; k < len; k++, (*on)++) (*o)[*on] = (*o)[*on - dist];
		} else (*o)[(*on)++] = ' ', (*o)[(*on)++] = b ^ 0x80;
	}
}

static void logf_(char *log, size_t logn, const char *fmt, const char *a, long b) {
	if (!log) return;
	size_t have = strlen(log);
	if (have + 1 < logn) snprintf(log + have, logn - have, fmt, a, b);
}

/* EXTH record TYPE as text (title 503, author 100), "" if none */
static void exth(const unsigned char *r0, size_t len, unsigned type, char *out, size_t on) {
	out[0] = 0;
	if (len < 24) return;
	unsigned hl = be32(r0 + 20);
	if (!(be32(r0 + 0x80) & 0x40) || 16 + hl + 12 > len) return;
	const unsigned char *e = r0 + 16 + hl;
	if (memcmp(e, "EXTH", 4)) return;
	unsigned cnt = be32(e + 8);
	size_t p = 12;
	for (unsigned i = 0; i < cnt && 16 + hl + p + 8 <= len; i++) {
		unsigned t = be32(e + p), l = be32(e + p + 4);
		if (l < 8 || 16 + hl + p + l > len) return;
		if (t == type) {
			size_t n = l - 8 < on - 1 ? l - 8 : on - 1;
			memcpy(out, e + p + 8, n);
			out[n] = 0;
			return;
		}
		p += l;
	}
}

int mobi_is(const char *path) {
	FILE *f = fopen(path, "rb");
	if (!f) return 0;
	unsigned char h[68];
	int ok = fread(h, 1, 68, f) == 68 && !memcmp(h + 60, "BOOKMOBI", 8);
	fclose(f);
	return ok;
}

/* the book's HTML documents in reading order (*N of them, each malloc'd, NUL-terminated, UTF-8), its title
 * and author; NULL + a REFUSED line in LOG */
char **mobi_documents(const char *path, int *n, char *title, size_t tn, char *author, size_t an, char *log, size_t logn) {
	*n = 0;
	title[0] = author[0] = 0;
	FILE *f = fopen(path, "rb");
	if (!f) { logf_(log, logn, "REFUSED: can't open %s%ld\n", path, 0); return NULL; }
	fseek(f, 0, SEEK_END);
	long fl = ftell(f);
	fseek(f, 0, SEEK_SET);
	Pdb p = {0};
	p.d = malloc(fl > 0 ? fl : 1), p.n = fl > 0 ? fl : 0;
	if (!p.d || fread(p.d, 1, p.n, f) != p.n) { fclose(f); free(p.d); logf_(log, logn, "REFUSED: can't read %s%ld\n", path, 0); return NULL; }
	fclose(f);
	char **docs = NULL;
	if (p.n < 78 + 8 || memcmp(p.d + 60, "BOOKMOBI", 8)) { logf_(log, logn, "REFUSED: not a MOBI book%s%ld\n", "", 0); goto out; }
	p.nrec = be16(p.d + 76);
	p.off = malloc((p.nrec + 1) * sizeof(unsigned));
	for (unsigned i = 0; i < p.nrec; i++) {
		p.off[i] = be32(p.d + 78 + i * 8);
		if (p.off[i] > p.n || (i && p.off[i] < p.off[i - 1])) { logf_(log, logn, "REFUSED: a broken record table%s%ld\n", "", 0); goto out; }
	}
	p.off[p.nrec] = p.n;

	size_t l0;
	const unsigned char *r0 = rec(&p, 0, &l0);
	unsigned base = 0;   /* the first record of the part we read (KF8 half of a combined file) */
	if (l0 >= 0x84 && !memcmp(r0 + 16, "MOBI", 4) && be32(r0 + 0x24) < 8) {
		char b[16];
		exth(r0, l0, 121, b, sizeof(b));   /* KF8 boundary: the KF8 header's record */
		if (b[0] || b[1] || b[2] || b[3]) {
			unsigned k = be32((const unsigned char *)b);
			if (k && k < p.nrec) { base = k, r0 = rec(&p, k, &l0); logf_(log, logn, "  combined MOBI + KF8: reading the KF8 part%s (record %ld)\n", "", k); }
		}
	}
	if (l0 < 0x84 || memcmp(r0 + 16, "MOBI", 4)) { logf_(log, logn, "REFUSED: no MOBI header%s%ld\n", "", 0); goto out; }
	unsigned comp = be16(r0), ntext = be16(r0 + 8), enc = be16(r0 + 12), version = be32(r0 + 0x24), codepage = be32(r0 + 0x1C);
	unsigned hl = be32(r0 + 20), flags = hl >= 0xE4 && l0 >= 0xF4 ? be16(r0 + 0xF2) : 0;
	logf_(log, logn, "MOBI: version %s%ld\n", "", version);
	if (enc) { logf_(log, logn, "REFUSED: DRM-protected (encryption type %s%ld)\n", "", enc); goto out; }
	if (comp == 17480) { logf_(log, logn, "REFUSED: HUFF/CDIC compression isn't supported yet%s%ld\n", "", 0); goto out; }
	if (comp != 1 && comp != 2) { logf_(log, logn, "REFUSED: unknown compression %s%ld\n", "", comp); goto out; }

	exth(r0, l0, 503, title, tn);
	if (!title[0] && be32(r0 + 0x58) && be32(r0 + 0x54) + be32(r0 + 0x58) <= l0) {
		unsigned o = be32(r0 + 0x54), ln = be32(r0 + 0x58);
		snprintf(title, tn, "%.*s", (int)ln, (const char *)r0 + o);
	}
	exth(r0, l0, 100, author, an);

	/* the text */
	unsigned char *t = NULL;
	size_t tl = 0, tc = 0;
	for (unsigned i = 1; i <= ntext; i++) {
		size_t len;
		const unsigned char *d = rec(&p, base + i, &len);
		if (!d) break;
		len -= trailing(d, len, flags);
		if (comp == 2) palmdoc(d, len, &t, &tl, &tc);
		else {
			if (tl + len + 1 > tc) tc = (tl + len + 1) * 2, t = realloc(t, tc);
			memcpy(t + tl, d, len), tl += len;
		}
	}
	if (!t) { logf_(log, logn, "REFUSED: no text%s%ld\n", "", 0); goto out; }
	if (codepage == 1252) {   /* Latin-1-ish → UTF-8 */
		unsigned char *u = malloc(tl * 2 + 1);
		size_t k = 0;
		for (size_t i = 0; i < tl; i++) {
			if (t[i] < 0x80) u[k++] = t[i];
			else u[k++] = 0xC0 | t[i] >> 6, u[k++] = 0x80 | (t[i] & 0x3F);
		}
		free(t), t = u, tl = k;
	}
	logf_(log, logn, "text: %s%ld bytes\n", "", (long)tl);

	size_t flow = tl;
	if (version >= 8 && hl >= 0xC4) {   /* FDST: where the HTML flow ends */
		size_t fdl;
		const unsigned char *fd = rec(&p, base + be32(r0 + 0xC0), &fdl);
		if (fd && fdl >= 20 && !memcmp(fd, "FDST", 4) && be32(fd + 8) >= 1) {
			size_t e = be32(fd + 16);
			if (e && e <= tl) flow = e;
		}
	}

	/* split into documents */
	int cap = 64;
	docs = malloc(cap * sizeof(char *));
	const char *split = version >= 8 ? "<html" : "<mbp:pagebreak";
	size_t sl = strlen(split), start = 0;
	for (size_t i = 0;; i++) {
		int at = i >= flow || (i > start + 16 && i + sl <= flow && !strncasecmp((const char *)t + i, split, sl));
		if (!at) continue;
		size_t s = start, e = i < flow ? i : flow;
		if (version >= 8 && e > s) {   /* back up over the next file's "<?xml …?>" */
			const char *x = NULL;
			for (size_t k = e > 120 ? e - 120 : s; k + 5 < e; k++)
				if (!memcmp(t + k, "<?xml", 5)) x = (const char *)t + k;
			if (x) e = x - (const char *)t;
		}
		if (e > s) {
			char *doc = malloc(e - s + 1);
			size_t dn = e - s;
			memcpy(doc, t + s, dn);
			doc[dn] = 0;
			if (version >= 8) {   /* the fragments after </html> go back inside <body> */
				char *endhtml = strstr(doc, "</html>"), *endbody = strstr(doc, "</body>");
				if (endhtml && endbody && endbody < endhtml) {
					char *frag = endhtml + 7;
					size_t fragn = doc + dn - frag, head = endbody - doc, tailn = endhtml + 7 - endbody;
					char *o = malloc(dn + 1);
					memcpy(o, doc, head);
					memcpy(o + head, frag, fragn);
					memcpy(o + head + fragn, endbody, tailn);
					o[head + fragn + tailn] = 0;
					free(doc), doc = o;
				}
			}
			if (*n == cap) cap *= 2, docs = realloc(docs, cap * sizeof(char *));
			docs[(*n)++] = doc;
		}
		if (i >= flow) break;
		start = e < i ? e : i;
	}
	free(t);
	logf_(log, logn, "documents: %s%ld\n", "", *n);
out:
	free(p.off);
	free(p.d);
	if (docs && !*n) free(docs), docs = NULL;
	return docs;
}
