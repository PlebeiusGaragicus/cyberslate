/*
 * abook.c — Audiobooks' books.
 *
 * AUDIOBOOKS_DIR (/mnt/us/audiobooks): a folder of audio files is a book, its files in natural order ("2" before "10";
 * CD1, Disc 2 … folders in it join it), at any depth to 3 (Author/Book/ works; the folder above is the author's name
 * when the tags have none); a loose file is a book of one file. Hidden files (macOS's ._*) are left out.
 *
 * Names (many MP3 files carry only truncated 30-character ID3v1 tags): the title is ID3v2 TALB when every file agrees,
 * else the folder's name without its leading number ("01 The Tao of Philosophy" → "The Tao of Philosophy"); the author
 * TPE2, TPE1, the ID3v1 artist, then a folder above; a chapter is its TIT2 when the files have different ones, else its
 * file name without what all the names share and without its track number ("Alan Watts - 01 05 The Tao of Philosophy -
 * Myth of Myself.mp3" → "Myth of Myself").
 * The cover: ID3v2's picture (the front cover if marked, copied out to the cache), else cover/folder/front.* or the
 * folder's only picture. Durations: minimp3's frame scan (it reads the whole file), kept for files that didn't change.
 * MP4/M4B/M4A (mp4.c): ©alb/©nam, aART/©ART, covr (copied out), the length from mdhd, and its chapters (Nero's chpl, or
 * a QuickTime chapter track): an M4B with chapters is split into chapter parts of one file; a single M4A/MP4 (such as
 * a YouTube download) stays one whole-file timeline with chapter markers (C lines) like a podcast episode.
 *
 * `abook-index` (a child: the screen never waits) writes it all to KAPPS_HOME/cache/audiobooks/index.tsv:
 *   #sig HEX                                the listing it was made from (abook_stale compares)
 *   B ID DIR TITLE AUTHOR COVER
 *   F PATH SIZE MTIME MS NAME [START]       its files, in order; an M4B with chapters: a line a chapter, each
 *                                           the part of the file from START (ms)
 *   C MS NAME                               chapter markers inside a single-file M4A/MP4, by start (ms)
 * A book's place: KAPPS_HOME/audiobooks/<id>.state, "FILE MS WHEN FINISHED".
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

#include "abook.h"
#include "apps.h"
#include "mp4.h"
#define MINIMP3_IMPLEMENTATION
#include "third_party/minimp3_ex.h"

const char *abook_root(void) { return env_or("AUDIOBOOKS_DIR", "/mnt/us/audiobooks"); }
static void index_path(char *p, size_t n) { snprintf(p, n, "%s/cache/audiobooks/index.tsv", kapps_home); }

int abook_ext_ok(const char *path) {
	const char *e = strrchr(path, '.');
	return e && (!strcasecmp(e, ".mp3") || !strcasecmp(e, ".m4b") || !strcasecmp(e, ".m4a") || !strcasecmp(e, ".mp4"));
}
static int is_m4(const char *path) {
	const char *e = strrchr(path, '.');
	return e && strcasecmp(e, ".mp3");
}
static int is_m4b(const char *path) {
	const char *e = strrchr(path, '.');
	return e && !strcasecmp(e, ".m4b");
}
static int pic_ext(const char *path) {
	const char *e = strrchr(path, '.');
	return e && (!strcasecmp(e, ".jpg") || !strcasecmp(e, ".jpeg") || !strcasecmp(e, ".png"));
}
static const char *base_of(const char *p) {
	const char *b = strrchr(p, '/');
	return b ? b + 1 : p;
}
/* "2" before "10", case left out */
static int natcmp(const char *a, const char *b) {
	while (*a && *b) {
		if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
			while (*a == '0' && isdigit((unsigned char)a[1])) a++;
			while (*b == '0' && isdigit((unsigned char)b[1])) b++;
			const char *ea = a, *eb = b;
			while (isdigit((unsigned char)*ea)) ea++;
			while (isdigit((unsigned char)*eb)) eb++;
			if (ea - a != eb - b) return (int)((ea - a) - (eb - b));
			int c = strncmp(a, b, (size_t)(ea - a));
			if (c) return c;
			a = ea, b = eb;
			continue;
		}
		int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
		if (ca != cb) return ca - cb;
		a++, b++;
	}
	return (unsigned char)*a - (unsigned char)*b;
}
static uint64_t fnv(uint64_t h, const void *p, size_t n) {
	const unsigned char *c = p;
	for (size_t i = 0; i < n; i++) h = (h ^ c[i]) * 1099511628211ULL;
	return h;
}
#define FNV0 14695981039346656037ULL

/* ---- the folder ------------------------------------------------------------------------------------------------ */
typedef struct { char *path; long size, mtime; int dir; } Ent;
static int ent_cmp(const void *a, const void *b) { return natcmp(base_of(((const Ent *)a)->path), base_of(((const Ent *)b)->path)); }
static int list_dir(const char *dir, Ent **out) {
	*out = NULL;
	DIR *d = opendir(dir);
	if (!d) return 0;
	int n = 0, cap = 0;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (de->d_name[0] == '.') continue;   /* (., .., macOS's ._ files, .part uploads) */
		char p[1200];
		struct stat st;
		snprintf(p, sizeof(p), "%s/%s", dir, de->d_name);
		if (stat(p, &st) != 0) continue;
		if (n == cap) cap = cap ? cap * 2 : 32, *out = realloc(*out, sizeof(Ent) * (size_t)cap);
		(*out)[n++] = (Ent){strdup(p), (long)st.st_size, (long)st.st_mtime, S_ISDIR(st.st_mode)};
	}
	closedir(d);
	if (n) qsort(*out, (size_t)n, sizeof(Ent), ent_cmp);
	return n;
}
static void free_ents(Ent *e, int n) {
	for (int i = 0; i < n; i++) free(e[i].path);
	free(e);
}
static int is_disc(const char *name) {   /* CD1, cd 2, Disc 03, Disk_4 */
	const char *p = name;
	if (!strncasecmp(p, "cd", 2)) p += 2;
	else if (!strncasecmp(p, "disc", 4) || !strncasecmp(p, "disk", 4)) p += 4;
	else return 0;
	while (*p == ' ' || *p == '_' || *p == '-') p++;
	return isdigit((unsigned char)*p);
}

typedef struct { char *dir, *hint; Ent *f; int nf, cap; } Found;   /* hint: the folder above (an author?) */
static Found *found;
static int nfound, capfound;
static uint64_t sig;
static Found *new_found(const char *dir, const char *hint) {
	if (nfound == capfound) capfound = capfound ? capfound * 2 : 16, found = realloc(found, sizeof(Found) * (size_t)capfound);
	Found *b = &found[nfound++];
	memset(b, 0, sizeof(*b));
	b->dir = strdup(dir), b->hint = strdup(hint ? hint : "");
	return b;
}
static void found_add(Found *b, const Ent *e) {
	if (b->nf == b->cap) b->cap = b->cap ? b->cap * 2 : 16, b->f = realloc(b->f, sizeof(Ent) * (size_t)b->cap);
	b->f[b->nf++] = (Ent){strdup(e->path), e->size, e->mtime, 0};
}
static void sig_add(const Ent *e) {
	sig = fnv(sig, e->path, strlen(e->path));
	sig = fnv(sig, &e->size, sizeof(e->size));
	sig = fnv(sig, &e->mtime, sizeof(e->mtime));
}
static int has_audio(const char *dir) {
	Ent *e;
	int n = list_dir(dir, &e), k = 0;
	for (int i = 0; i < n; i++) k += !e[i].dir && abook_ext_ok(e[i].path);
	free_ents(e, n);
	return k;
}
static void walk(const char *dir, int depth, const char *hint) {
	Ent *e;
	int n = list_dir(dir, &e);
	for (int i = 0; i < n; i++)
		if (!e[i].dir && (abook_ext_ok(e[i].path) || pic_ext(e[i].path))) sig_add(&e[i]);
	Found *b = NULL;
	for (int i = 0; i < n; i++) {
		if (e[i].dir || !abook_ext_ok(e[i].path)) continue;
		if (depth == 0) found_add(new_found(e[i].path, ""), &e[i]);   /* (loose in the root: a book of one file) */
		else {
			if (!b) b = new_found(dir, hint);
			found_add(b, &e[i]);
		}
	}
	for (int i = 0; i < n; i++) {
		if (!e[i].dir) continue;
		if (depth > 0 && is_disc(base_of(e[i].path)) && has_audio(e[i].path)) {   /* (a disc of this book) */
			Ent *d;
			int m = list_dir(e[i].path, &d);
			if (!b) b = new_found(dir, hint);
			for (int k = 0; k < m; k++) {
				if (d[k].dir || !abook_ext_ok(d[k].path)) continue;
				sig_add(&d[k]);
				found_add(b, &d[k]);
			}
			free_ents(d, m);
		} else if (depth < 3) walk(e[i].path, depth + 1, depth ? base_of(dir) : "");
	}
	free_ents(e, n);
}
static void walk_root(void) {
	for (int i = 0; i < nfound; i++) {
		free(found[i].dir), free(found[i].hint);
		free_ents(found[i].f, found[i].nf);
	}
	free(found), found = NULL, nfound = capfound = 0;
	static const char IDX_VER[] = "v2";
	sig = fnv(FNV0, IDX_VER, sizeof(IDX_VER) - 1);
	walk(abook_root(), 0, "");
}
static void read_sig(char *out, size_t n) {
	char p[1200], b[64] = "";
	index_path(p, sizeof(p));
	FILE *f = fopen(p, "r");
	out[0] = 0;
	if (!f) return;
	if (fgets(b, sizeof(b), f) && !strncmp(b, "#sig ", 5)) snprintf(out, n, "%.*s", (int)strcspn(b + 5, "\n"), b + 5);
	fclose(f);
}
int abook_stale(void) {
	walk_root();
	char have[40], now[40];
	read_sig(have, sizeof(have));
	snprintf(now, sizeof(now), "%016llx", (unsigned long long)sig);
	return strcmp(have, now) != 0;
}

/* ---- tags --------------------------------------------------------------------------------------------------------- */
typedef struct { char talb[256], tit2[256], tpe1[256], tpe2[256], v1artist[64], v1album[64]; } Tags;
static void put_utf8(char *out, size_t on, size_t *k, unsigned cp) {
	if (cp == 0 || *k + 5 >= on) return;
	if (cp < 0x80) out[(*k)++] = (char)cp;
	else if (cp < 0x800) out[(*k)++] = (char)(0xC0 | cp >> 6), out[(*k)++] = (char)(0x80 | (cp & 63));
	else if (cp < 0x10000) out[(*k)++] = (char)(0xE0 | cp >> 12), out[(*k)++] = (char)(0x80 | (cp >> 6 & 63)), out[(*k)++] = (char)(0x80 | (cp & 63));
	else out[(*k)++] = (char)(0xF0 | cp >> 18), out[(*k)++] = (char)(0x80 | (cp >> 12 & 63)), out[(*k)++] = (char)(0x80 | (cp >> 6 & 63)),
	     out[(*k)++] = (char)(0x80 | (cp & 63));
}
/* a text in ID3's encoding ENC (0 Latin-1, 1 UTF-16 with a BOM, 2 UTF-16BE, 3 UTF-8) → UTF-8, its first value only */
static void id3_text(int enc, const unsigned char *p, size_t n, char *out, size_t on) {
	size_t k = 0;
	if (enc == 1 || enc == 2) {
		int be = enc == 2;
		size_t i = 0;
		if (n >= 2 && p[0] == 0xFF && p[1] == 0xFE) be = 0, i = 2;
		else if (n >= 2 && p[0] == 0xFE && p[1] == 0xFF) be = 1, i = 2;
		for (; i + 1 < n; i += 2) {
			unsigned u = be ? (unsigned)(p[i] << 8 | p[i + 1]) : (unsigned)(p[i + 1] << 8 | p[i]);
			if (!u) break;
			if (u >= 0xD800 && u < 0xDC00 && i + 3 < n) {
				unsigned l = be ? (unsigned)(p[i + 2] << 8 | p[i + 3]) : (unsigned)(p[i + 3] << 8 | p[i + 2]);
				u = 0x10000 + ((u - 0xD800) << 10) + (l - 0xDC00), i += 2;
			}
			put_utf8(out, on, &k, u);
		}
	} else
		for (size_t i = 0; i < n && p[i]; i++) {
			if (enc == 3) { if (k + 1 < on) out[k++] = (char)p[i]; }
			else put_utf8(out, on, &k, p[i]);
		}
	out[k] = 0;
	for (char *c = out; *c; c++) if (*c == '\t' || *c == '\n' || *c == '\r') *c = ' ';
	while (k && out[k - 1] == ' ') out[--k] = 0;
	char *s = out;
	while (*s == ' ') s++;
	if (s != out) memmove(out, s, strlen(s) + 1);
}
static size_t unsync(unsigned char *p, size_t n) {   /* 0xFF 0x00 → 0xFF */
	size_t k = 0;
	for (size_t i = 0; i < n; i++) {
		p[k++] = p[i];
		if (p[i] == 0xFF && i + 1 < n && p[i + 1] == 0) i++;
	}
	return k;
}
static uint32_t syncsafe(const unsigned char *p) { return (uint32_t)(p[0] & 127) << 21 | (uint32_t)(p[1] & 127) << 14 | (uint32_t)(p[2] & 127) << 7 | (p[3] & 127); }
static uint32_t be32(const unsigned char *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
/* a picture frame's data, written to PIC_OUT + its extension → OUT (its path); 1 if it was a front cover */
static int id3_pic(const unsigned char *p, size_t n, int v22, const char *pic_out, char *out, size_t on) {
	if (n < 4) return -1;
	int enc = p[0];
	size_t i = 1;
	if (v22) i += 3;
	else { while (i < n && p[i]) i++; i++; }
	if (i >= n) return -1;
	int type = p[i++];
	if (enc == 1 || enc == 2) { while (i + 1 < n && (p[i] || p[i + 1])) i += 2; i += 2; }
	else { while (i < n && p[i]) i++; i++; }
	if (i + 8 >= n) return -1;
	const char *ext = p[i] == 0xFF && p[i + 1] == 0xD8 ? ".jpg" : p[i] == 0x89 && p[i + 1] == 'P' ? ".png" : NULL;
	if (!ext) return -1;
	snprintf(out, on, "%s%s", pic_out, ext);
	FILE *f = fopen(out, "wb");
	if (!f) return -1;
	fwrite(p + i, 1, n - i, f);
	fclose(f);
	return type == 3;
}
/* ID3v2 (2.2–2.4) and ID3v1. With PIC_OUT, its picture written there (COVER: the path; front covers preferred) */
static void read_tags(const char *path, Tags *t, const char *pic_out, char *cover, size_t cn) {
	memset(t, 0, sizeof(*t));
	FILE *f = fopen(path, "rb");
	if (!f) return;
	unsigned char h[10];
	if (fread(h, 1, 10, f) == 10 && !memcmp(h, "ID3", 3) && h[3] >= 2 && h[3] <= 4) {
		int ver = h[3], flags = h[5];
		uint32_t size = syncsafe(h + 6);
		if (size > 16u << 20) size = 16u << 20;
		unsigned char *b = malloc(size ? size : 1);
		size_t n = b ? fread(b, 1, size, f) : 0;
		if (ver < 4 && (flags & 0x80)) n = unsync(b, n);
		size_t i = 0;
		if (flags & 0x40 && n >= 4) i = ver == 4 ? syncsafe(b) : be32(b) + 4;
		int front = 0;
		while (b && i + (ver == 2 ? 6 : 10) <= n) {
			char id[5] = "";
			uint32_t fs;
			int ff = 0;
			if (ver == 2) memcpy(id, b + i, 3), fs = (uint32_t)b[i + 3] << 16 | (uint32_t)b[i + 4] << 8 | b[i + 5], i += 6;
			else memcpy(id, b + i, 4), fs = ver == 4 ? syncsafe(b + i + 4) : be32(b + i + 4), ff = b[i + 8] << 8 | b[i + 9], i += 10;
			if (!id[0] || fs == 0 || fs > n - i) break;
			unsigned char *d = b + i;
			size_t dn = fs;
			if (ver == 4 && (ff & 0x0001) && dn >= 4) d += 4, dn -= 4;   /* (a data length first) */
			if (ver == 4 && (ff & 0x0002)) dn = unsync(d, dn);
			char *dst = NULL;
			if (!strcmp(id, "TALB") || !strcmp(id, "TAL")) dst = t->talb;
			else if (!strcmp(id, "TIT2") || !strcmp(id, "TT2")) dst = t->tit2;
			else if (!strcmp(id, "TPE1") || !strcmp(id, "TP1")) dst = t->tpe1;
			else if (!strcmp(id, "TPE2") || !strcmp(id, "TP2")) dst = t->tpe2;
			if (dst && dn > 1 && !(ver == 3 && (ff & 0x00C0))) id3_text(d[0], d + 1, dn - 1, dst, 256);
			if (pic_out && !front && (!strcmp(id, "APIC") || !strcmp(id, "PIC"))) {
				char p2[1200];
				int r = id3_pic(d, dn, ver == 2, pic_out, p2, sizeof(p2));
				if (r >= 0 && (r == 1 || !cover[0])) snprintf(cover, cn, "%s", p2), front = r == 1;
			}
			i += fs;
		}
		free(b);
	}
	unsigned char v1[128];
	if (fseek(f, -128, SEEK_END) == 0 && fread(v1, 1, 128, f) == 128 && !memcmp(v1, "TAG", 3)) {
		id3_text(0, v1 + 33, 30, t->v1artist, sizeof(t->v1artist));
		id3_text(0, v1 + 63, 30, t->v1album, sizeof(t->v1album));
	}
	fclose(f);
}
/* chapters (ID3v2.3/2.4 CHAP, the "ID3v2 Chapter Frame Addendum": element id, start ms, end ms, offsets, then frames of
 * its own, TIT2 its title). Read frame by frame with seeks so large embedded pictures (multi-MB APIC frames) aren't
 * pulled into memory; a whole-tag unsynchronised v2.3 tag is skipped (no seeking through it). A chapter without a title
 * is "Chapter N" */
static int chap_cmp(const void *a, const void *b) {
	double x = ((const AbChap *)a)->ms, y = ((const AbChap *)b)->ms;
	return x < y ? -1 : x > y;
}
int id3_chapters(const char *path, AbChap **out) {
	*out = NULL;
	FILE *f = fopen(path, "rb");
	if (!f) return 0;
	unsigned char h[10];
	int n = 0, cap = 0;
	AbChap *c = NULL;
	if (fread(h, 1, 10, f) != 10 || memcmp(h, "ID3", 3) || h[3] < 3 || h[3] > 4 || (h[3] == 3 && (h[5] & 0x80))) { fclose(f); return 0; }
	int ver = h[3];
	long end = 10 + (long)syncsafe(h + 6), at = 10;
	if (h[5] & 0x40) {   /* (an extended header: its size) */
		unsigned char x[4];
		if (fread(x, 1, 4, f) != 4) { fclose(f); return 0; }
		at += ver == 4 ? (long)syncsafe(x) : (long)be32(x) + 4;
	}
	while (at + 10 <= end && n < 500) {
		unsigned char fh[10];
		if (fseek(f, at, SEEK_SET) || fread(fh, 1, 10, f) != 10 || !fh[0]) break;
		uint32_t fs = ver == 4 ? syncsafe(fh + 4) : be32(fh + 4);
		if (!fs || at + 10 + (long)fs > end) break;
		if (!memcmp(fh, "CHAP", 4) && fs < (4u << 20)) {
			unsigned char *d = malloc(fs);
			if (d && fread(d, 1, fs, f) == fs) {
				size_t i = 0;
				while (i < fs && d[i]) i++;   /* (the element id) */
				i++;
				if (i + 16 <= fs) {
					double ms = be32(d + i);
					char t[256] = "";
					size_t k = i + 16;
					while (k + 10 <= fs) {   /* (its own frames: TIT2) */
						uint32_t ss = ver == 4 ? syncsafe(d + k + 4) : be32(d + k + 4);
						if (!d[k] || !ss || k + 10 + ss > fs) break;
						if (!memcmp(d + k, "TIT2", 4) && ss > 1) id3_text(d[k + 10], d + k + 11, ss - 1, t, sizeof(t));
						k += 10 + ss;
					}
					if (n == cap) cap = cap ? cap * 2 : 16, c = realloc(c, sizeof(AbChap) * (size_t)cap);
					if (!t[0]) snprintf(t, sizeof(t), "Chapter %d", n + 1);
					c[n].name = strdup(t), c[n].ms = ms, n++;
				}
			}
			free(d);
		}
		at += 10 + (long)fs;
	}
	fclose(f);
	if (n) qsort(c, (size_t)n, sizeof(AbChap), chap_cmp);
	*out = c;
	return n;
}
void abook_chaps_free(AbChap *c, int n) {
	for (int i = 0; i < n; i++) free(c[i].name);
	free(c);
}
static double mp3_ms(const char *path) {   /* (minimp3 walks every frame: it reads the whole file) */
	mp3dec_ex_t d;
	if (mp3dec_ex_open(&d, path, MP3D_SEEK_TO_BYTE)) return 0;
	double ms = d.info.hz && d.info.channels ? (double)d.samples / d.info.channels * 1000.0 / d.info.hz : 0;
	mp3dec_ex_close(&d);
	return ms;
}

/* ---- names ---------------------------------------------------------------------------------------------------------- */
static void trim(char *s) {
	size_t n = strlen(s);
	while (n && (s[n - 1] == ' ' || s[n - 1] == '-' || s[n - 1] == '_' || s[n - 1] == '.')) s[--n] = 0;
	char *p = s;
	while (*p == ' ' || *p == '-' || *p == '_') p++;
	if (p != s) memmove(s, p, strlen(p) + 1);
}
static void strip_number(char *s) {   /* "01 - Chapter One", "01. Intro", "Track 03 …": the number goes if words are left */
	char *p = s;
	if (!strncasecmp(p, "track", 5) && (p[5] == ' ' || isdigit((unsigned char)p[5]))) p += 5;
	while (*p == ' ') p++;
	if (!isdigit((unsigned char)*p)) return;
	while (isdigit((unsigned char)*p) || *p == ' ' || *p == '.' || *p == '-' || *p == '_' || *p == ')') p++;
	int letters = 0;
	for (const char *c = p; *c; c++) letters |= isalpha((unsigned char)*c) || (unsigned char)*c >= 0x80;
	if (letters) memmove(s, p, strlen(p) + 1);
}
static void underscores(char *s) {
	for (char *c = s; *c; c++) if (*c == '_') *c = ' ';
}
static void stem(const char *path, char *out, size_t n) {   /* the file's name without its extension */
	snprintf(out, n, "%s", base_of(path));
	char *dot = strrchr(out, '.');
	if (dot && dot != out) *dot = 0;
	underscores(out);
}
#define MAXSEGS 8
static int split_segs(char *s, char **seg) {   /* on " - " (in place) */
	int k = 0;
	char *p = s;
	seg[k++] = p;
	while (k < MAXSEGS && (p = strstr(p, " - "))) *p = 0, p += 3, seg[k++] = p;
	for (int i = 0; i < k; i++) trim(seg[i]);
	return k;
}
static void seg_norm(const char *s, char *o, size_t n) {   /* a segment less its numbers and spaces at the front, lowercase */
	while (*s && (isdigit((unsigned char)*s) || *s == ' ' || *s == '.')) s++;
	size_t k = 0;
	for (; *s && k + 1 < n; s++) o[k++] = (char)tolower((unsigned char)*s);
	o[k] = 0;
}
/* the chapters' names from the file names: what every name shares (the author, the book) left out */
static void names_from_files(Found *b, char **names) {
	int n = b->nf, same = 1;
	char (*st)[1024] = malloc(sizeof(*st) * (size_t)n), *(*segs)[MAXSEGS] = malloc(sizeof(*segs) * (size_t)n);
	int *ns = malloc(sizeof(int) * (size_t)n);
	for (int i = 0; i < n; i++) {
		stem(b->f[i].path, st[i], sizeof(st[i]));
		ns[i] = split_segs(st[i], segs[i]);
		same &= ns[i] == ns[0];
	}
	for (int i = 0; i < n; i++) {
		char out[1024] = "";
		if (same && ns[0] > 1 && n > 1) {
			for (int j = 0; j < ns[i]; j++) {
				char a[512], c[512];
				int common = 1;
				seg_norm(segs[i][j], a, sizeof(a));
				for (int k = 0; k < n && common; k++) seg_norm(segs[k][j], c, sizeof(c)), common = !strcmp(a, c);
				if (common) continue;
				size_t l = strlen(out);
				snprintf(out + l, sizeof(out) - l, "%s%s", l ? " - " : "", segs[i][j]);
			}
		}
		if (!out[0]) stem(b->f[i].path, out, sizeof(out));
		strip_number(out);
		trim(out);
		names[i] = strdup(out[0] ? out : base_of(b->f[i].path));
	}
	free(st), free(segs), free(ns);
}
static void clean_tab(char *s) {
	for (char *c = s; *c; c++) if (*c == '\t' || *c == '\n' || *c == '\r') *c = ' ';
}

/* ---- abook-index ------------------------------------------------------------------------------------------------- */
typedef struct { char *path; long size, mtime; double ms; } Old;
static Old *old;
static int nold;
static void read_old(void) {
	char p[1200], line[4096];
	index_path(p, sizeof(p));
	FILE *f = fopen(p, "r");
	int cap = 0;
	while (f && fgets(line, sizeof(line), f)) {
		if (line[0] != 'F') continue;
		char *fl[6], *c = line + 2;
		int k = 0;
		for (; k < 6 && c; k++) fl[k] = c, c = strchr(c, '\t'), c = c ? (*c = 0, c + 1) : NULL;
		if (k < 5) continue;
		if (nold == cap) cap = cap ? cap * 2 : 64, old = realloc(old, sizeof(Old) * (size_t)cap);
		old[nold++] = (Old){strdup(fl[0]), atol(fl[1]), atol(fl[2]), atof(fl[3])};
	}
	if (f) fclose(f);
}
static double cached_ms(const Ent *e) {
	for (int i = 0; i < nold; i++)
		if (old[i].size == e->size && old[i].mtime == e->mtime && !strcmp(old[i].path, e->path)) return old[i].ms;
	return -1;
}
static void folder_cover(const char *dir, char *out, size_t n) {   /* cover/folder/front.*, else the only picture */
	Ent *e;
	int m = list_dir(dir, &e), pics = 0, pick = -1;
	for (int i = 0; i < m; i++) {
		if (e[i].dir || !pic_ext(e[i].path)) continue;
		pics++;
		char s[256];
		stem(e[i].path, s, sizeof(s));
		if (!strcasecmp(s, "cover") || !strcasecmp(s, "folder") || !strcasecmp(s, "front")) pick = i;
		else if (pick < 0 && pics == 1) pick = -2 - i;
	}
	if (pick >= 0) snprintf(out, n, "%s", e[pick].path);
	else if (pick <= -2 && pics == 1) snprintf(out, n, "%s", e[-2 - pick].path);
	free_ents(e, m);
}
int abook_index_main(int argc, char **argv) {
	(void)argc, (void)argv;
	char p[1200], tmp[1300], covers[1200];
	snprintf(p, sizeof(p), "%s/cache", kapps_home);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/cache/audiobooks", kapps_home);
	mkdir(p, 0755);
	snprintf(covers, sizeof(covers), "%s/cache/audiobooks/covers", kapps_home);
	mkdir(covers, 0755);
	read_old();
	walk_root();
	index_path(p, sizeof(p));
	snprintf(tmp, sizeof(tmp), "%s.tmp", p);
	FILE *o = fopen(tmp, "w");
	if (!o) { printf("can't write %s\n", tmp); return 1; }
	fprintf(o, "#sig %016llx\n", (unsigned long long)sig);
	double scanned = 0, t0 = now_ms();
	for (int bi = 0; bi < nfound; bi++) {
		Found *b = &found[bi];
		uint64_t h = FNV0;
		for (int i = 0; i < b->nf; i++) {
			const char *nm = base_of(b->f[i].path);
			int64_t sz = b->f[i].size;   /* (64 bits on every Kindle and the Mac: the same id everywhere) */
			h = fnv(h, nm, strlen(nm)), h = fnv(h, &sz, sizeof(sz));
		}
		char id[17], pic_out[1300], cover[1300] = "";
		snprintf(id, sizeof(id), "%016llx", (unsigned long long)h);
		snprintf(pic_out, sizeof(pic_out), "%s/%s", covers, id);
		Tags *t = calloc((size_t)b->nf, sizeof(Tags));
		double *ms = calloc((size_t)b->nf, sizeof(double));
		Mp4Chap **chap = calloc((size_t)b->nf, sizeof(Mp4Chap *));
		int *nchap = calloc((size_t)b->nf, sizeof(int)), talb_same = 1, tit2_n = 0, tit2_differ = 0, any_chap = 0;
		for (int i = 0; i < b->nf; i++) {
			if (is_m4(b->f[i].path)) {   /* (MP4: tags, length, chapters, cover from its moov) */
				Mp4 m;
				if (!mp4_open(&m, b->f[i].path, 0)) {
					snprintf(t[i].talb, sizeof(t[i].talb), "%s", m.album);
					snprintf(t[i].tit2, sizeof(t[i].tit2), "%s", m.title);
					snprintf(t[i].tpe1, sizeof(t[i].tpe1), "%s", m.artist);
					snprintf(t[i].tpe2, sizeof(t[i].tpe2), "%s", m.album_artist);
					ms[i] = mp4_ms(&m);
					if (m.nchap >= 2) chap[i] = m.chap, nchap[i] = m.nchap, m.chap = NULL, any_chap = 1;
					if (!cover[0] && m.covr_len > 0) {   /* (its picture, copied out) */
						FILE *in = fopen(b->f[i].path, "rb");
						unsigned char *px = malloc((size_t)m.covr_len);
						snprintf(cover, sizeof(cover), "%s%s", pic_out, m.covr_png ? ".png" : ".jpg");
						FILE *out = in && px && !fseeko(in, (off_t)m.covr_off, SEEK_SET) && fread(px, 1, (size_t)m.covr_len, in) == (size_t)m.covr_len
								    ? fopen(cover, "wb") : NULL;
						if (out) fwrite(px, 1, (size_t)m.covr_len, out), fclose(out);
						else cover[0] = 0;
						free(px);
						if (in) fclose(in);
					}
					mp4_close(&m);
				}
			} else {
				read_tags(b->f[i].path, &t[i], cover[0] ? NULL : pic_out, cover, sizeof(cover));
				ms[i] = cached_ms(&b->f[i]);
				if (ms[i] < 0) ms[i] = mp3_ms(b->f[i].path), scanned += b->f[i].size;
			}
			if (strcmp(t[i].talb, t[0].talb)) talb_same = 0;
			if (t[i].tit2[0]) tit2_n++;
			if (i && strcmp(t[i].tit2, t[0].tit2)) tit2_differ = 1;
		}
		/* the title, the author */
		char title[512] = "", author[256] = "", dirname[512];
		int one = b->nf == 1 && !strcmp(b->dir, b->f[0].path);   /* (a loose file) */
		if (one) stem(b->dir, dirname, sizeof(dirname));
		else snprintf(dirname, sizeof(dirname), "%s", base_of(b->dir)), underscores(dirname);
		if (talb_same && t[0].talb[0]) snprintf(title, sizeof(title), "%s", t[0].talb);
		else if (one && t[0].tit2[0]) snprintf(title, sizeof(title), "%s", t[0].tit2);
		if (t[0].tpe2[0]) snprintf(author, sizeof(author), "%s", t[0].tpe2);
		else if (t[0].tpe1[0]) snprintf(author, sizeof(author), "%s", t[0].tpe1);
		else if (t[0].v1artist[0]) snprintf(author, sizeof(author), "%s", t[0].v1artist);
		if (!title[0]) {
			char d[512];
			snprintf(d, sizeof(d), "%s", dirname);
			char *dash = strstr(d, " - ");
			if (dash && !author[0]) *dash = 0, snprintf(author, sizeof(author), "%s", d), memmove(d, dash + 3, strlen(dash + 3) + 1);
			strip_number(d);
			trim(d);
			snprintf(title, sizeof(title), "%s", d[0] ? d : dirname);
		}
		if (!author[0] && b->hint[0]) snprintf(author, sizeof(author), "%s", b->hint), underscores(author);
		if (!cover[0]) folder_cover(one ? "" : b->dir, cover, sizeof(cover));
		if (!cover[0] && one) {   /* (a loose file: a picture beside it with the same name) */
			char s[1200];
			snprintf(s, sizeof(s), "%s", b->dir);
			char *dot = strrchr(s, '.');
			if (dot) for (int k = 0; k < 3 && !cover[0]; k++) {
				static const char *E[] = {".jpg", ".jpeg", ".png"};
				snprintf(dot, sizeof(s) - (size_t)(dot - s), "%s", E[k]);
				if (exists(s)) snprintf(cover, sizeof(cover), "%s", s);
			}
		}
		/* the chapters' names */
		char **names = calloc((size_t)b->nf, sizeof(char *));
		if (tit2_n == b->nf && (tit2_differ || b->nf == 1))
			for (int i = 0; i < b->nf; i++) names[i] = strdup(t[i].tit2);
		else names_from_files(b, names);
		if (one && !any_chap) free(names[0]), names[0] = strdup(title);
		clean_tab(title), clean_tab(author), clean_tab(cover);
		fprintf(o, "B\t%s\t%s\t%s\t%s\t%s\n", id, b->dir, title, author, cover);
		for (int i = 0; i < b->nf; i++) {
			clean_tab(names[i]);
			if (b->nf == 1 && nchap[i] >= 2 && !is_m4b(b->f[i].path)) {   /* (single M4A/MP4: one timeline with chapter markers) */
				fprintf(o, "F\t%s\t%ld\t%ld\t%.0f\t%s\n", b->f[i].path, b->f[i].size, b->f[i].mtime, ms[i], names[i]);
				for (int c = 0; c < nchap[i]; c++) {
					double st = chap[i][c].ms, en = c + 1 < nchap[i] ? chap[i][c + 1].ms : ms[i];
					char nm[220];
					snprintf(nm, sizeof(nm), "%s", chap[i][c].title);
					clean_tab(nm), trim(nm);
					if (!nm[0]) snprintf(nm, sizeof(nm), "Chapter %d", c + 1);
					if (en > st) fprintf(o, "C\t%.0f\t%s\n", st, nm);
				}
			} else if (!nchap[i]) {
				fprintf(o, "F\t%s\t%ld\t%ld\t%.0f\t%s\n", b->f[i].path, b->f[i].size, b->f[i].mtime, ms[i], names[i]);
			} else {
				for (int c = 0; c < nchap[i]; c++) {   /* (an M4B's chapters: parts of it) */
					double st = chap[i][c].ms, en = c + 1 < nchap[i] ? chap[i][c + 1].ms : ms[i];
					char nm[220];
					snprintf(nm, sizeof(nm), "%s", chap[i][c].title);
					clean_tab(nm), trim(nm);
					if (!nm[0]) snprintf(nm, sizeof(nm), "Chapter %d", c + 1);
					if (en > st) fprintf(o, "F\t%s\t%ld\t%ld\t%.0f\t%s\t%.0f\n", b->f[i].path, b->f[i].size, b->f[i].mtime, en - st, nm, st);
				}
			}
			free(names[i]), free(chap[i]);
		}
		free(names), free(t), free(ms), free(chap), free(nchap);
	}
	fclose(o);
	rename(tmp, p);
	printf("books %d, %.1f MB scanned in %.1f s\n", nfound, scanned / 1e6, (now_ms() - t0) / 1000);
	return 0;
}

/* ---- the books, as the screen wants them ------------------------------------------------------------------------- */
static void state_path(const AbBook *b, char *p, size_t n) { snprintf(p, n, "%s/audiobooks/%s.state", kapps_home, b->id); }
void abook_save_place(const AbBook *b) {
	char p[1200], s[96];
	snprintf(p, sizeof(p), "%s/audiobooks", kapps_home);
	mkdir(p, 0755);
	state_path(b, p, sizeof(p));
	snprintf(s, sizeof(s), "%d %.0f %ld %d\n", b->file, b->at, b->when, b->finished);
	write_file(p, s);
}
double abook_elapsed(const AbBook *b) {
	double ms = b->at;
	for (int i = 0; i < b->file && i < b->nf; i++) ms += b->f[i].ms;
	return ms;
}
static int by_recent(const void *a, const void *b) {
	const AbBook *x = a, *y = b;
	if (x->when != y->when) return x->when < y->when ? 1 : -1;
	return natcmp(x->title, y->title);
}
static char *field(char **c) {   /* the next tab-separated field (in place) */
	char *s = *c;
	if (!s) return strdup("");
	char *t = strchr(s, '\t');
	if (t) *t = 0, *c = t + 1;
	else *c = NULL, s[strcspn(s, "\n")] = 0;
	return strdup(s);
}
int abook_load(AbBook **out) {
	*out = NULL;
	char p[1200];
	index_path(p, sizeof(p));
	FILE *f = fopen(p, "r");
	if (!f) return -1;
	AbBook *v = NULL;
	int n = 0, cap = 0;
	static char line[8192];
	while (fgets(line, sizeof(line), f)) {
		char *c = line + 2;
		if (line[0] == 'B' && line[1] == '\t') {
			if (n == cap) cap = cap ? cap * 2 : 16, v = realloc(v, sizeof(AbBook) * (size_t)cap);
			AbBook *b = &v[n++];
			memset(b, 0, sizeof(*b));
			char *id = field(&c);
			snprintf(b->id, sizeof(b->id), "%s", id);
			free(id);
			b->dir = field(&c), b->title = field(&c), b->author = field(&c), b->cover = field(&c);
		} else if (line[0] == 'F' && line[1] == '\t' && n) {
			AbBook *b = &v[n - 1];
			b->f = realloc(b->f, sizeof(AbFile) * (size_t)(b->nf + 1));
			AbFile *a = &b->f[b->nf++];
			a->path = field(&c);
			char *x = field(&c);
			free(x), x = field(&c), free(x);   /* (size, mtime: abook-index's) */
			x = field(&c), a->ms = atof(x), free(x);
			a->name = field(&c);
			x = field(&c), a->start = atof(x), free(x);   /* (a part of the file: an M4B's chapter; absent on whole-file lines: 0) */
			b->ms += a->ms;
		} else if (line[0] == 'C' && line[1] == '\t' && n) {
			AbBook *b = &v[n - 1];
			b->ch = realloc(b->ch, sizeof(AbChap) * (size_t)(b->nch + 1));
			char *x = field(&c);
			b->ch[b->nch].ms = atof(x), free(x);
			b->ch[b->nch].name = field(&c);
			b->nch++;
		}
	}
	fclose(f);
	for (int i = 0; i < n; i++) {
		AbBook *b = &v[i];
		char sp[1200], s[96];
		state_path(b, sp, sizeof(sp));
		if (read_file(sp, s, sizeof(s)) > 0) sscanf(s, "%d %lf %ld %d", &b->file, &b->at, &b->when, &b->finished);
		if (b->nf == 1 && b->file > 0 && b->file < b->nch) {   /* (saved when chapters were split into parts: map into the one timeline) */
			b->at += b->ch[b->file].ms, b->file = 0;
			if (b->ms > 0 && b->at > b->ms) b->at = b->ms;
		}
		if (b->file < 0 || b->file >= b->nf) b->file = 0, b->at = 0;
	}
	if (n > 1) qsort(v, (size_t)n, sizeof(AbBook), by_recent);
	*out = v;
	return n;
}
void abook_free(AbBook *b, int n) {
	for (int i = 0; i < n; i++) {
		abook_chaps_free(b[i].ch, b[i].nch);
		for (int k = 0; k < b[i].nf; k++) free(b[i].f[k].path), free(b[i].f[k].name);
		free(b[i].f), free(b[i].dir), free(b[i].title), free(b[i].author), free(b[i].cover);
	}
	free(b);
}
