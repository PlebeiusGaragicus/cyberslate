/*
 * mp4.c — an MP4/M4B/M4A's audio track, tags, cover and chapters (2026-11-08, Audiobooks' phase 3; mp4.h).
 *
 * The moov box is read into memory (64 MB at most) and walked: the first 'soun' track's mdhd (timescale, length),
 * stsd (mp4a: the rate, channels and, from esds, the AudioSpecificConfig the decoder wants), and with samples asked for
 * its stts, stsc, stsz/stz2, stco/co64 (a size per sample, the chunks' first samples and offsets: a 10-hour book is
 * ~1.5 million AAC frames, ~6 MB of sizes). Tags: (udta/)meta/ilst's ©nam, ©ART, aART, ©alb and covr (left in the file:
 * its offset and length). Chapters: Nero's chpl (udta), else a QuickTime chapter track (the audio track's tref/chap:
 * text samples, a 16-bit length then the title).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#include "mp4.h"

typedef const unsigned char *P;
static uint32_t be16(P p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t be32(P p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t be64(P p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
/* the box at P (before END): its type and payload, and where the next one starts; 0 at the end or if it's broken */
static int box(P p, P end, char t[5], P *body, P *next) {
	if (end - p < 8) return 0;
	uint64_t sz = be32(p), h = 8;
	memcpy(t, p + 4, 4), t[4] = 0;
	if (sz == 1) {
		if (end - p < 16) return 0;
		sz = be64(p + 8), h = 16;
	} else if (sz == 0) sz = (uint64_t)(end - p);
	if (sz < h || sz > (uint64_t)(end - p)) return 0;
	*body = p + h, *next = p + sz;
	return 1;
}
static int find(P p, P end, const char *want, P *body, P *bend) {   /* a child box of that type */
	char t[5];
	P b, n;
	for (; box(p, end, t, &b, &n); p = n)
		if (!memcmp(t, want, 4)) { *body = b, *bend = n; return 1; }
	return 0;
}

typedef struct {
	uint32_t id, timescale, chap;
	uint64_t duration;
	char handler[5];
	P stsd, stsd_e, stts, stts_e, stsc, stsc_e, stsz, stsz_e, stco, stco_e;
	int stz2, co64;
} Trak;
static void parse_trak(P p, P end, Trak *t) {
	memset(t, 0, sizeof(*t));
	P b, e, mdia, mdia_e, minf, minf_e, stbl, stbl_e;
	if (find(p, end, "tkhd", &b, &e) && e - b >= 24) t->id = be32(b + (b[0] == 1 ? 20 : 12));
	if (find(p, end, "tref", &b, &e)) {
		P c, ce;
		if (find(b, e, "chap", &c, &ce) && ce - c >= 4) t->chap = be32(c);
	}
	if (!find(p, end, "mdia", &mdia, &mdia_e)) return;
	if (find(mdia, mdia_e, "mdhd", &b, &e) && e - b >= 24) {
		if (b[0] == 1 && e - b >= 36) t->timescale = be32(b + 20), t->duration = be64(b + 24);
		else t->timescale = be32(b + 12), t->duration = be32(b + 16);
	}
	if (find(mdia, mdia_e, "hdlr", &b, &e) && e - b >= 12) memcpy(t->handler, b + 8, 4);
	if (!find(mdia, mdia_e, "minf", &minf, &minf_e) || !find(minf, minf_e, "stbl", &stbl, &stbl_e)) return;
	find(stbl, stbl_e, "stsd", &t->stsd, &t->stsd_e);
	find(stbl, stbl_e, "stts", &t->stts, &t->stts_e);
	find(stbl, stbl_e, "stsc", &t->stsc, &t->stsc_e);
	if (!find(stbl, stbl_e, "stsz", &t->stsz, &t->stsz_e) && find(stbl, stbl_e, "stz2", &t->stsz, &t->stsz_e)) t->stz2 = 1;
	if (!find(stbl, stbl_e, "stco", &t->stco, &t->stco_e) && find(stbl, stbl_e, "co64", &t->stco, &t->stco_e)) t->co64 = 1;
}
/* an MPEG-4 descriptor's tag and length */
static int desc(P *p, P end, int *tag, uint32_t *len) {
	if (*p >= end) return 0;
	*tag = *(*p)++, *len = 0;
	for (int i = 0; i < 4 && *p < end; i++) {
		int b = *(*p)++;
		*len = *len << 7 | (uint32_t)(b & 0x7f);
		if (!(b & 0x80)) break;
	}
	return *len <= (uint32_t)(end - *p);
}
static void parse_stsd(Mp4 *m, P p, P end) {   /* the first entry: mp4a, and its esds */
	char t[5];
	P b, n;
	if (end - p < 8 || !box(p + 8, end, t, &b, &n) || memcmp(t, "mp4a", 4) || n - b < 28) return;
	int ver = (int)be16(b + 8);
	m->channels = (int)be16(b + 16), m->rate = (int)(be32(b + 24) >> 16);
	P kids = b + 28 + (ver == 1 ? 16 : ver == 2 ? 36 : 0), es, ese;
	if (ver == 2 && n - b >= 64) {   /* (QuickTime v2: the rate a double, the channels after it) */
		uint64_t r = be64(b + 32);
		double d;
		memcpy(&d, &r, sizeof(d));
		m->rate = (int)d, m->channels = (int)be32(b + 40);
	}
	if (kids >= n || !find(kids, n, "esds", &es, &ese)) return;
	P q = es + 4;   /* (full box) */
	int tag;
	uint32_t len;
	if (!desc(&q, ese, &tag, &len) || tag != 3 || ese - q < 3) return;
	int fl = q[2];
	q += 3;
	if (fl & 0x80) q += 2;
	if (fl & 0x40) q += 1 + (q < ese ? *q : 0);
	if (fl & 0x20) q += 2;
	if (!desc(&q, ese, &tag, &len) || tag != 4 || ese - q < 13) return;
	q += 13;
	if (!desc(&q, ese, &tag, &len) || tag != 5 || len > sizeof(m->asc)) return;
	memcpy(m->asc, q, len), m->asc_len = (int)len;
}
/* The counts come from the file (a podcast's enclosure, an upload): each is checked against its box, or against
 * MAX_SAMPLES where the box doesn't bound it (stsz with one fixed size: until 2026-11-12 any count was taken, and
 * 4 * (n + 1) wraps on 32-bit: a small table, then n writes), and every table's malloc is checked. MAX_SAMPLES: AAC
 * frames for ~99 hours at 48 kHz. */
#define MAX_SAMPLES (1u << 24)
static int tables(Mp4 *m, const Trak *t) {   /* sizes, chunks, stts: the samples' places and times */
	if (t->stts && t->stts_e - t->stts >= 8) {
		uint32_t n = be32(t->stts + 4);
		if (n > (uint32_t)((t->stts_e - t->stts - 8) / 8)) return -1;
		m->stts_count = malloc(4 * (size_t)(n + 1)), m->stts_delta = malloc(4 * (size_t)(n + 1));
		if (!m->stts_count || !m->stts_delta) return -1;
		m->nstts = n;
		for (uint32_t i = 0; i < n; i++) m->stts_count[i] = be32(t->stts + 8 + 8 * i), m->stts_delta[i] = be32(t->stts + 12 + 8 * i);
	}
	if (!t->stsz || !t->stco || !t->stsc) return -1;
	if (!t->stz2) {
		if (t->stsz_e - t->stsz < 12) return -1;
		uint32_t fixed = be32(t->stsz + 4), n = be32(t->stsz + 8);
		if (n > MAX_SAMPLES || (!fixed && n > (uint32_t)((t->stsz_e - t->stsz - 12) / 4))) return -1;
		if (!(m->size = malloc(4 * (size_t)(n + 1)))) return -1;
		m->nsamples = n;
		for (uint32_t i = 0; i < n; i++) m->size[i] = fixed ? fixed : be32(t->stsz + 12 + 4 * i);
	} else {
		if (t->stsz_e - t->stsz < 12) return -1;
		int bits = t->stsz[7];
		uint32_t n = be32(t->stsz + 8);
		if ((bits != 4 && bits != 8 && bits != 16) || n > MAX_SAMPLES ||
		    ((uint64_t)n * bits + 7) / 8 > (uint64_t)(t->stsz_e - t->stsz - 12)) return -1;
		if (!(m->size = malloc(4 * (size_t)(n + 1)))) return -1;
		m->nsamples = n;
		P s = t->stsz + 12;
		for (uint32_t i = 0; i < n; i++)
			m->size[i] = bits == 16 ? be16(s + 2 * i) : bits == 8 ? s[i] : (i & 1 ? s[i / 2] & 15 : s[i / 2] >> 4);
	}
	uint32_t nc = t->stco_e - t->stco >= 8 ? be32(t->stco + 4) : 0, w = t->co64 ? 8 : 4;
	if (nc > (uint32_t)((t->stco_e - t->stco - 8) / w)) return -1;
	m->chunk_off = malloc(8 * (size_t)(nc + 1)), m->chunk_first = calloc((size_t)nc + 1, 4);   /* (zeroed: stsc may skip some) */
	if (!m->chunk_off || !m->chunk_first) return -1;
	m->nchunks = nc;
	for (uint32_t i = 0; i < nc; i++) m->chunk_off[i] = t->co64 ? be64(t->stco + 8 + 8 * i) : be32(t->stco + 8 + 4 * i);
	uint32_t ns = t->stsc_e - t->stsc >= 8 ? be32(t->stsc + 4) : 0, s = 0;
	if (ns > (uint32_t)((t->stsc_e - t->stsc - 8) / 12)) return -1;
	for (uint32_t i = 0; i < ns; i++) {
		uint32_t first = be32(t->stsc + 8 + 12 * i), spc = be32(t->stsc + 12 + 12 * i);
		uint32_t last = i + 1 < ns ? be32(t->stsc + 8 + 12 * (i + 1)) : nc + 1;
		for (uint32_t c = first; c < last && c >= 1 && c <= nc; c++) m->chunk_first[c - 1] = s, s += spc;
	}
	return 0;
}
static void put_tag(char *dst, size_t n, P data, P end) {   /* an ilst item's data box: UTF-8 text */
	char t[5];
	P b, e;
	if (!box(data, end, t, &b, &e) || memcmp(t, "data", 4) || e - b < 8) return;
	size_t k = (size_t)(e - b - 8) < n - 1 ? (size_t)(e - b - 8) : n - 1;
	memcpy(dst, b + 8, k), dst[k] = 0;
	for (char *c = dst; *c; c++) if (*c == '\t' || *c == '\n' || *c == '\r') *c = ' ';
}
static void parse_meta(Mp4 *m, P p, P end, P moov, int64_t moov_off) {
	P b, e, il, ile;
	if (!(end - p >= 8 && !memcmp(p + 4, "hdlr", 4))) p += 4;   /* (ISO's is a full box; QuickTime's has hdlr at once) */
	if (!find(p, end, "ilst", &il, &ile)) return;
	char t[5];
	for (P q = il; box(q, ile, t, &b, &e); q = e) {
		if (!memcmp(t, "\xa9nam", 4)) put_tag(m->title, sizeof(m->title), b, e);
		else if (!memcmp(t, "\xa9" "ART", 4)) put_tag(m->artist, sizeof(m->artist), b, e);
		else if (!memcmp(t, "aART", 4)) put_tag(m->album_artist, sizeof(m->album_artist), b, e);
		else if (!memcmp(t, "\xa9" "alb", 4)) put_tag(m->album, sizeof(m->album), b, e);
		else if (!memcmp(t, "covr", 4) && !m->covr_len) {
			char dt[5];
			P db, de;
			if (box(b, e, dt, &db, &de) && !memcmp(dt, "data", 4) && de - db > 16) {
				m->covr_off = moov_off + (db + 8 - moov), m->covr_len = de - db - 8;
				m->covr_png = db[8] == 0x89;
			}
		}
	}
}
static void parse_chpl(Mp4 *m, P p, P end) {   /* Nero's: start times in 100 ns */
	if (end - p < 5) return;
	int ver = p[0];
	P q = p + 4 + (ver ? 4 : 0);
	if (q >= end) return;
	int n = *q++;
	if (!(m->chap = calloc((size_t)(n ? n : 1), sizeof(Mp4Chap)))) return;
	for (int i = 0; i < n && end - q >= 9; i++) {
		uint64_t st = be64(q);
		int l = q[8];
		q += 9;
		if (end - q < l) break;
		Mp4Chap *c = &m->chap[m->nchap++];
		c->ms = st / 10000.0;
		int k = l < (int)sizeof(c->title) - 1 ? l : (int)sizeof(c->title) - 1;
		memcpy(c->title, q, (size_t)k), c->title[k] = 0;
		q += l;
	}
}
static void chapter_track(Mp4 *m, const Trak *t, FILE *f) {   /* QuickTime's: a text sample per chapter */
	Mp4 c;
	memset(&c, 0, sizeof(c));
	if (!t->timescale || tables(&c, t) || !c.nsamples) { mp4_close(&c); return; }
	c.timescale = t->timescale;
	uint32_t nch = c.nsamples < 2000 ? c.nsamples : 2000;
	if (!(m->chap = calloc(nch, sizeof(Mp4Chap)))) { mp4_close(&c); return; }
	for (uint32_t s = 0; s < nch; s++) {
		Mp4Chap *ch = &m->chap[m->nchap];
		ch->ms = mp4_sample_ms(&c, s);
		unsigned char h[2];
		if (fseeko(f, (off_t)mp4_sample_off(&c, s), SEEK_SET) || fread(h, 1, 2, f) != 2) break;
		uint32_t l = be16(h);
		if (l >= sizeof(ch->title)) l = sizeof(ch->title) - 1;
		if (fread(ch->title, 1, l, f) != l) break;
		ch->title[l] = 0;
		m->nchap++;
	}
	mp4_close(&c);
}

int mp4_open(Mp4 *m, const char *path, int samples) {
	memset(m, 0, sizeof(*m));
	FILE *f = fopen(path, "rb");
	if (!f) return -1;
	unsigned char h[16];
	int64_t at = 0, moov_off = -1;
	uint64_t moov_len = 0;
	while (fseeko(f, (off_t)at, SEEK_SET) == 0 && fread(h, 1, 8, f) == 8) {   /* the top level: where moov is */
		uint64_t sz = be32(h), hl = 8;
		if (sz == 1) {
			if (fread(h + 8, 1, 8, f) != 8) break;
			sz = be64(h + 8), hl = 16;
		}
		if (sz == 0 || sz < hl) break;
		if (!memcmp(h + 4, "moov", 4)) { moov_off = at + (int64_t)hl, moov_len = sz - hl; break; }
		at += (int64_t)sz;
	}
	if (moov_off < 0 || moov_len > (64u << 20)) { fclose(f); return -1; }
	unsigned char *mv = malloc(moov_len ? moov_len : 1);
	if (!mv || fseeko(f, (off_t)moov_off, SEEK_SET) || fread(mv, 1, moov_len, f) != moov_len) { free(mv); fclose(f); return -1; }
	P end = mv + moov_len, b, e;
	char t[5];
	Trak tr[16];
	int nt = 0, audio = -1;
	for (P q = mv; box(q, end, t, &b, &e); q = e) {
		if (!memcmp(t, "trak", 4) && nt < 16) parse_trak(b, e, &tr[nt]), nt++;
		else if (!memcmp(t, "udta", 4)) {
			P c, ce;
			if (find(b, e, "chpl", &c, &ce)) parse_chpl(m, c, ce);
			if (find(b, e, "meta", &c, &ce)) parse_meta(m, c, ce, mv, moov_off);
		} else if (!memcmp(t, "meta", 4)) parse_meta(m, b, e, mv, moov_off);
	}
	for (int i = 0; i < nt && audio < 0; i++) if (!memcmp(tr[i].handler, "soun", 4)) audio = i;
	int ok = audio >= 0 && tr[audio].timescale;
	if (ok) {
		Trak *a = &tr[audio];
		m->timescale = a->timescale, m->duration = a->duration;
		if (a->stsd) parse_stsd(m, a->stsd, a->stsd_e);
		if (samples && tables(m, a)) ok = 0;
		if (!m->nchap && a->chap)   /* (no Nero chapters: the track the audio's tref names) */
			for (int i = 0; i < nt; i++) if (tr[i].id == a->chap && i != audio) chapter_track(m, &tr[i], f);
	}
	free(mv);
	fclose(f);
	if (!ok) { mp4_close(m); return -1; }
	return 0;
}
void mp4_close(Mp4 *m) {
	free(m->size), free(m->chunk_first), free(m->chunk_off), free(m->stts_count), free(m->stts_delta), free(m->chap);
	m->size = m->chunk_first = m->stts_count = m->stts_delta = NULL, m->chunk_off = NULL, m->chap = NULL;
	m->nsamples = m->nchunks = m->nstts = 0, m->nchap = 0;
}
double mp4_ms(const Mp4 *m) { return m->timescale ? m->duration * 1000.0 / m->timescale : 0; }
double mp4_sample_ms(const Mp4 *m, uint32_t s) {
	uint64_t t = 0;
	for (uint32_t i = 0; i < m->nstts; i++) {
		if (s < m->stts_count[i]) return (t + (uint64_t)s * m->stts_delta[i]) * 1000.0 / m->timescale;
		t += (uint64_t)m->stts_count[i] * m->stts_delta[i], s -= m->stts_count[i];
	}
	return t * 1000.0 / (m->timescale ? m->timescale : 1);
}
uint32_t mp4_sample_at(const Mp4 *m, double ms) {
	uint64_t want = ms > 0 ? (uint64_t)(ms * m->timescale / 1000.0) : 0, t = 0;
	uint32_t s = 0;
	for (uint32_t i = 0; i < m->nstts; i++) {
		uint64_t run = (uint64_t)m->stts_count[i] * m->stts_delta[i];
		if (want < t + run && m->stts_delta[i]) return s + (uint32_t)((want - t) / m->stts_delta[i]);
		t += run, s += m->stts_count[i];
	}
	return m->nsamples ? m->nsamples - 1 : 0;
}
uint64_t mp4_sample_off(const Mp4 *m, uint32_t s) {   /* its chunk's offset, then the sizes before it in that chunk */
	if (!m->nchunks || s >= m->nsamples) return 0;
	uint32_t lo = 0, hi = m->nchunks - 1;
	while (lo < hi) {
		uint32_t mid = (lo + hi + 1) / 2;
		if (m->chunk_first[mid] <= s) lo = mid;
		else hi = mid - 1;
	}
	uint64_t off = m->chunk_off[lo];
	for (uint32_t i = m->chunk_first[lo]; i < s; i++) off += m->size[i];
	return off;
}
