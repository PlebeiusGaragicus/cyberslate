/*
 * text.c — IBM Plex (UI) + swappable Reading Font Families (BOOK_R..BOOK_BI:
 * Vollkorn, Bitter, Atkinson Hyperlegible, OpenDyslexic, Plex, or user drop-in
 * TTF/OTF) via stb_truetype, enhanced with:
 *   - Full OpenType GPOS PairPos + ExtensionPos (lookupType 2 & 9) kerning
 *   - 4-phase subpixel horizontal glyph positioning in book mode
 *   - E-ink contrast gamma LUT & 2D isotropic optical weight (text_bold 0..5)
 *   - Standard OpenType ligatures (ff, fi, fl, ffi, ffl) & micro-tracking
 *   - Cached multi-face specimen renderer for live Aa font cards
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stb_truetype.h"
#include "ui.h"

static const char *FONT_FILES[BOOK_R] = {
	"IBMPlexSans-Regular.ttf", "IBMPlexSans-SemiBold.ttf", "IBMPlexSans-Bold.ttf",
	"IBMPlexMono-Regular.ttf", "IBMPlexMono-Bold.ttf", "IBMPlexSans-Italic.ttf",
	"IBMPlexSerif-Regular.ttf", "IBMPlexSerif-Italic.ttf", "IBMPlexSerif-Bold.ttf",
	"PermanentMarker-Regular.ttf", "Audiowide-Regular.ttf", "clock.ttf", "Allura-Regular.ttf",
};
#define NFB 2   /* fallback fonts after NFONTS */
static const char *FALLBACK_FILES[NFB] = {"NotoSansMath-Subset.ttf", "NotoSansSymbols2-Subset.ttf"};
static stbtt_fontinfo font[NFONTS + NFB];
static unsigned char *font_data[NFONTS + NFB];
static size_t font_size[NFONTS + NFB];
static unsigned char font_owned[NFONTS + NFB];
static int asc[NFONTS + NFB], desc_[NFONTS + NFB], gap[NFONTS + NFB], caph[NFONTS + NFB];
static int nfb;

static char book_cur_key[1024];   /* memo of currently loaded BOOK_R..BOOK_BI paths */

/* Precomputed e-ink perceptual gamma LUT (gamma = 0.78: keeps thin serif hairlines dark & crisp on 16-level e-ink). */
static unsigned char book_gamma_lut[256];
static void init_gamma_lut(void) {
	for (int i = 0; i < 256; i++) {
		double v = pow(i / 255.0, 0.78) * 255.0;
		int iv = (int)lround(v);
		book_gamma_lut[i] = (unsigned char)(iv < 0 ? 0 : iv > 255 ? 255 : iv);
	}
}

static unsigned char *slurp_sized(const char *path, size_t *out_sz) {
	return (unsigned char *)slurp_file(path, 32u << 20, out_sz);
}

static void font_borrow(int dst, int src) {
	if (font_owned[dst]) free(font_data[dst]);
	font_data[dst] = font_data[src];
	font_size[dst] = font_size[src];
	font_owned[dst] = 0;
	font[dst] = font[src];
	asc[dst] = asc[src], desc_[dst] = desc_[src], gap[dst] = gap[src], caph[dst] = caph[src];
}

static int font_load_slot(int slot, const char *path) {
	size_t sz = 0;
	unsigned char *d = slurp_sized(path, &sz);
	stbtt_fontinfo fi;
	if (!d || !stbtt_InitFont(&fi, d, stbtt_GetFontOffsetForIndex(d, 0))) {
		free(d);
		return -1;
	}
	if (font_owned[slot]) free(font_data[slot]);
	font_data[slot] = d, font_size[slot] = sz, font_owned[slot] = 1, font[slot] = fi;
	stbtt_GetFontVMetrics(&font[slot], &asc[slot], &desc_[slot], &gap[slot]);
	int x0, y0, x1, y1;
	caph[slot] = stbtt_GetCodepointBox(&font[slot], 'H', &x0, &y0, &x1, &y1) ? y1 : asc[slot] * 7 / 10;
	return 0;
}

int fonts_load(void) {
	init_gamma_lut();
	char p[512];
	for (int i = 0; i < BOOK_R; i++) {
		snprintf(p, sizeof(p), "%s/fonts/%s", cs_dir, FONT_FILES[i]);
		if (font_load_slot(i, p) != 0) {
			if (i == MARKER || i == CYBER || i == CLOCK || i == SCRIPT) {
				int b = i == MARKER ? SEMI : i == SCRIPT ? SERIF_I : MONO_BOLD;
				font_borrow(i, b);
				continue;
			}
			logm("font missing or bad: %s", p);
			return -1;
		}
	}
	font_borrow(BOOK_R, SERIF);
	font_borrow(BOOK_I, SERIF_I);
	font_borrow(BOOK_B, SERIF_B);
	font_borrow(BOOK_BI, SERIF_B);
	snprintf(book_cur_key, sizeof(book_cur_key), "plex-serif");
	nfb = 0;
	for (int i = 0; i < NFB; i++) {
		snprintf(p, sizeof(p), "%s/fonts/%s", cs_dir, FALLBACK_FILES[i]);
		int k = NFONTS + nfb;
		if (font_load_slot(k, p) == 0) nfb++;
	}
	return 0;
}

static int font_ok(int f) { return f >= 0 && f < NFONTS; }
static int font_any_ok(int f) { return f >= 0 && f < NFONTS + nfb; }
static double em_px(double pt) { return pt * DDPI / 72.0 * U; }
static float scale_of(int f, double pt) {
	if (!font_any_ok(f) || !(pt > 0) || !isfinite(pt)) return 0.0f;
	return stbtt_ScaleForMappingEmToPixels(&font[f], (float)em_px(pt));
}

double line_h(int f, double pt) { return font_ok(f) ? (asc[f] - desc_[f] + gap[f]) * scale_of(f, pt) / U : 0; }
double ascent(int f, double pt) { return font_ok(f) ? asc[f] * scale_of(f, pt) / U : 0; }
double cap_h(int f, double pt) { return font_ok(f) ? caph[f] * scale_of(f, pt) / U : 0; }

/* ---- UTF-8 ------------------------------------------------------------------- */
static unsigned utf8_next(const char **s) {
	const unsigned char *p = (const unsigned char *)*s;
	unsigned c = *p;
	int n = c < 0x80 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
	if (n) c &= 0x3F >> n;
	p++;
	for (int i = 0; i < n && (*p & 0xC0) == 0x80; i++) c = (c << 6) | (*p++ & 0x3F);
	*s = (const char *)p;
	return c;
}

unsigned utf8_decode(const char **s) { return utf8_next(s); }

static int find_glyph(int f, unsigned cp) {
	if (!font_any_ok(f)) return 0;
	if (cp >= 0x1D400 && cp < 0x1D6A4) cp = (cp - 0x1D400) % 52 < 26 ? 'A' + (cp - 0x1D400) % 52 : 'a' + (cp - 0x1D400) % 52 - 26;
	else if (cp >= 0x1D7CE && cp <= 0x1D7FF) cp = '0' + (cp - 0x1D7CE) % 10;
	else if (cp >= 0xFF01 && cp <= 0xFF5E) cp -= 0xFEE0;
	if (cp > 0xFFFF) return 0;
	return stbtt_FindGlyphIndex(&font[f], cp);
}

/* ---- Full OpenType GPOS PairPos + ExtensionPos (lookupType 2 & 9 -> 2) kerning ---- */
static inline unsigned rd_u16(const unsigned char *p) { return ((unsigned)p[0] << 8) | p[1]; }
static inline int rd_s16(const unsigned char *p) { return (int)(int16_t)rd_u16(p); }
static inline unsigned rd_u32(const unsigned char *p) {
	return ((unsigned)p[0] << 24) | ((unsigned)p[1] << 16) | ((unsigned)p[2] << 8) | p[3];
}
static int popcnt8(unsigned v) {
	int c = 0;
	for (v &= 0xFFu; v; v &= v - 1) c++;
	return c;
}
static int gpos_coverage(const unsigned char *base, size_t sz, size_t off, int gid) {
	if (off + 4 > sz) return -1;
	unsigned fmt = rd_u16(base + off);
	unsigned cnt = rd_u16(base + off + 2);
	if (fmt == 1) {
		if (off + 4 + (size_t)cnt * 2 > sz) return -1;
		int lo = 0, hi = (int)cnt - 1;
		while (lo <= hi) {
			int m = (lo + hi) >> 1;
			int v = (int)rd_u16(base + off + 4 + (size_t)m * 2);
			if (gid < v) hi = m - 1;
			else if (gid > v) lo = m + 1;
			else return m;
		}
		return -1;
	}
	if (fmt == 2) {
		if (off + 4 + (size_t)cnt * 6 > sz) return -1;
		int lo = 0, hi = (int)cnt - 1;
		while (lo <= hi) {
			int m = (lo + hi) >> 1;
			const unsigned char *r = base + off + 4 + (size_t)m * 6;
			int s = (int)rd_u16(r), e = (int)rd_u16(r + 2);
			if (gid < s) hi = m - 1;
			else if (gid > e) lo = m + 1;
			else return (int)rd_u16(r + 4) + (gid - s);
		}
	}
	return -1;
}
static int gpos_class(const unsigned char *base, size_t sz, size_t off, int gid) {
	if (off + 6 > sz) return 0;
	unsigned fmt = rd_u16(base + off);
	if (fmt == 1) {
		int start = (int)rd_u16(base + off + 2);
		int cnt = (int)rd_u16(base + off + 4);
		if (gid >= start && gid < start + cnt && off + 6 + (size_t)(gid - start + 1) * 2 <= sz)
			return (int)rd_u16(base + off + 6 + (size_t)(gid - start) * 2);
		return 0;
	}
	if (fmt == 2) {
		unsigned cnt = rd_u16(base + off + 2);
		if (off + 4 + (size_t)cnt * 6 > sz) return 0;
		int lo = 0, hi = (int)cnt - 1;
		while (lo <= hi) {
			int m = (lo + hi) >> 1;
			const unsigned char *r = base + off + 4 + (size_t)m * 6;
			int s = (int)rd_u16(r), e = (int)rd_u16(r + 2);
			if (gid < s) hi = m - 1;
			else if (gid > e) lo = m + 1;
			else return (int)rd_u16(r + 4);
		}
	}
	return 0;
}
static int gpos_kern_fi(const stbtt_fontinfo *fi, size_t fsz, int g1, int g2) {
	if (!fi->gpos || !fi->data || (size_t)fi->gpos + 10 > fsz) return 0;
	const unsigned char *d = fi->data;
	size_t gpos = (size_t)fi->gpos;
	if (rd_u16(d + gpos) != 1) return 0;
	size_t ll = gpos + rd_u16(d + gpos + 8);
	if (ll + 2 > fsz) return 0;
	unsigned lc = rd_u16(d + ll);
	if (ll + 2 + (size_t)lc * 2 > fsz) return 0;

	for (unsigned i = 0; i < lc; i++) {
		size_t lt = ll + rd_u16(d + ll + 2 + (size_t)i * 2);
		if (lt + 6 > fsz) continue;
		unsigned ltype = rd_u16(d + lt);
		unsigned sc = rd_u16(d + lt + 4);
		if (ltype != 2 && ltype != 9) continue;
		if (lt + 6 + (size_t)sc * 2 > fsz) continue;

		for (unsigned si = 0; si < sc; si++) {
			size_t st = lt + rd_u16(d + lt + 6 + (size_t)si * 2);
			if (ltype == 9) {
				if (st + 8 > fsz || rd_u16(d + st) != 1) continue;
				if (rd_u16(d + st + 2) != 2) continue;
				st += rd_u32(d + st + 4);
			}
			if (st + 10 > fsz) continue;
			unsigned pfmt = rd_u16(d + st);
			size_t cov_off = st + rd_u16(d + st + 2);
			unsigned vf1 = rd_u16(d + st + 4), vf2 = rd_u16(d + st + 6);
			if (!(vf1 & 0x0004u)) continue;   /* XAdvance adjustment on first glyph */
			int cov = gpos_coverage(d, fsz, cov_off, g1);
			if (cov < 0) continue;
			size_t vr1 = (size_t)popcnt8(vf1) * 2, vr2 = (size_t)popcnt8(vf2) * 2;
			size_t xadv_off = (size_t)popcnt8(vf1 & 0x0003u) * 2;

			if (pfmt == 1) {
				unsigned psc = rd_u16(d + st + 8);
				if ((unsigned)cov >= psc || st + 10 + (size_t)(cov + 1) * 2 > fsz) continue;
				size_t ps = st + rd_u16(d + st + 10 + (size_t)cov * 2);
				if (ps + 2 > fsz) continue;
				unsigned pvc = rd_u16(d + ps);
				size_t rsz = 2 + vr1 + vr2;
				if (ps + 2 + (size_t)pvc * rsz > fsz) continue;
				int lo = 0, hi = (int)pvc - 1;
				while (lo <= hi) {
					int m = (lo + hi) >> 1;
					const unsigned char *rec = d + ps + 2 + (size_t)m * rsz;
					int sg = (int)rd_u16(rec);
					if (g2 < sg) hi = m - 1;
					else if (g2 > sg) lo = m + 1;
					else return rd_s16(rec + 2 + xadv_off);
				}
			} else if (pfmt == 2) {
				if (st + 16 > fsz) continue;
				size_t cd1 = st + rd_u16(d + st + 8);
				size_t cd2 = st + rd_u16(d + st + 10);
				unsigned c1n = rd_u16(d + st + 12), c2n = rd_u16(d + st + 14);
				unsigned c1 = (unsigned)gpos_class(d, fsz, cd1, g1);
				unsigned c2 = (unsigned)gpos_class(d, fsz, cd2, g2);
				if (c1 < c1n && c2 < c2n) {
					size_t rsz = vr1 + vr2;
					size_t ro = st + 16 + ((size_t)c1 * c2n + c2) * rsz + xadv_off;
					if (ro + 2 <= fsz) return rd_s16(d + ro);
				}
			}
		}
	}
	return 0;
}

/* Direct-mapped memo tables */
#define MEMO 4096
static struct { unsigned key; int ff, gi; } memo_pick[MEMO];
static struct { unsigned key; int adv; } memo_adv[MEMO];
static struct { unsigned k1, k2; int kern; } memo_kern[MEMO];
static void memo_clear(void) {
	memset(memo_pick, 0, sizeof(memo_pick)), memset(memo_adv, 0, sizeof(memo_adv)), memset(memo_kern, 0, sizeof(memo_kern));
}
static int pick_(int f, unsigned cp, int *gi);
static int pick(int f, unsigned cp, int *gi) {
	if (cp >= 0xFFFFFF) return pick_(f, cp, gi);
	unsigned key = ((unsigned)f << 24 | cp) + 1, h = (key * 2654435761u) >> 20;
	if (memo_pick[h].key != key) memo_pick[h].key = key, memo_pick[h].ff = pick_(f, cp, &memo_pick[h].gi);
	*gi = memo_pick[h].gi;
	return memo_pick[h].ff;
}
static int glyph_adv(int ff, int gi) {
	unsigned key = ((unsigned)ff << 24 | (unsigned)gi) + 1, h = (key * 2654435761u) >> 20;
	if (memo_adv[h].key != key) {
		int a, l;
		stbtt_GetGlyphHMetrics(&font[ff], gi, &a, &l);
		memo_adv[h].key = key, memo_adv[h].adv = a;
	}
	return memo_adv[h].adv;
}
static int glyph_kern(int f, int g1, int g2) {
	unsigned k1 = ((unsigned)f << 24 | (unsigned)g1) + 1, h = ((k1 * 2654435761u) ^ ((unsigned)g2 * 40503u)) >> 20;
	if (memo_kern[h].k1 != k1 || memo_kern[h].k2 != (unsigned)g2) {
		int k = gpos_kern_fi(&font[f], font_size[f], g1, g2);
		if (!k && font[f].kern) k = stbtt_GetGlyphKernAdvance(&font[f], g1, g2);
		memo_kern[h].k1 = k1, memo_kern[h].k2 = (unsigned)g2, memo_kern[h].kern = k;
	}
	return memo_kern[h].kern;
}
static int pick_(int f, unsigned cp, int *gi) {
	*gi = find_glyph(f, cp);
	if (!*gi && f == MARKER && font_data[MARKER] && (*gi = find_glyph(SEMI, cp))) return SEMI;
	if (!*gi && f == CYBER && font_data[CYBER] && (*gi = find_glyph(MONO_BOLD, cp))) return MONO_BOLD;
	if (!*gi && f >= BOOK_R && f <= BOOK_BI) {
		int fb_f = f == BOOK_I ? SERIF_I : (f == BOOK_B || f == BOOK_BI) ? SERIF_B : SERIF;
		if ((*gi = find_glyph(fb_f, cp))) return fb_f;
	}
	if (*gi || cp < 0x80) return f;
	for (int i = 0; i < nfb; i++)
		if ((*gi = find_glyph(NFONTS + i, cp))) return NFONTS + i;
	return f;
}
int glyph_exists(int f, unsigned cp) {
	if (!font_ok(f)) return 0;
	int gi;
	pick(f, cp, &gi);
	return gi != 0;
}

/* ---- glyph cache (with 4-phase subpixel x-shift for book mode) ----------------- */
typedef struct {
	int font, size, sub;   /* size: em px * 16; sub: 0..3 (quarter-pixel x-shift) */
	unsigned cp;
	int glyph, w, h, xoff, yoff, used;
	int from;
	unsigned seq;
	unsigned char *bm;
} Glyph;
#define NCACHE 3072
static Glyph cache[NCACHE];
static int cache_n;
static unsigned cache_seq;

static void cache_flush(void) {
	for (int k = 0; k < NCACHE; k++) { free(cache[k].bm); cache[k].bm = NULL; cache[k].used = 0; }
	cache_n = 0;
	memo_clear();
}

static Glyph *glyph_sub(int f, double em, unsigned cp, int sub) {
	int size = (int)lround(em * 16);
	sub &= 3;
	unsigned hsh = (cp * 2654435761u) ^ (unsigned)(size * 40503) ^ (unsigned)(f * 97) ^ (unsigned)(sub * 1315423911u);
	Glyph *empty = NULL, *victim = NULL;
	for (int i = 0; i < 16; i++) {
		Glyph *g = &cache[(hsh + (unsigned)i) % NCACHE];
		if (g->used) {
			if (g->font == f && g->size == size && g->sub == sub && g->cp == cp) { g->seq = ++cache_seq; return g; }
			if (!victim || (int)(g->seq - victim->seq) < 0) victim = g;
		} else if (!empty) {
			empty = g;
		}
	}
	Glyph *g = (empty && cache_n < NCACHE * 7 / 8) ? empty : (victim ? victim : empty);
	if (g->used) free(g->bm), g->bm = NULL;
	else cache_n++;
	int gi, ff = pick(f, cp, &gi);
	float sc = stbtt_ScaleForMappingEmToPixels(&font[ff], size / 16.0f);
	g->font = f, g->size = size, g->sub = sub, g->cp = cp, g->used = 1, g->seq = ++cache_seq;
	g->glyph = gi, g->from = ff;
	if (sub)
		g->bm = stbtt_GetGlyphBitmapSubpixel(&font[ff], sc, sc, sub * 0.25f, 0.0f, g->glyph, &g->w, &g->h, &g->xoff, &g->yoff);
	else
		g->bm = stbtt_GetGlyphBitmap(&font[ff], sc, sc, g->glyph, &g->w, &g->h, &g->xoff, &g->yoff);
	return g;
}

int font_swap(int f, const char *path) {
	if (f != CYBER) return -1;
	if (font_load_slot(f, path) != 0) return -1;
	cache_flush();
	return 0;
}

int book_font_load(const char *reg, const char *ital, const char *bold, const char *bold_ital) {
	char key[1024];
	snprintf(key, sizeof(key), "%s|%s|%s|%s",
		 reg ? reg : "", ital ? ital : "", bold ? bold : "", bold_ital ? bold_ital : "");
	if (!strcmp(key, book_cur_key)) return 0;

	if (!reg || !reg[0] || !strcmp(reg, "plex-serif")) {
		font_borrow(BOOK_R, SERIF);
		font_borrow(BOOK_I, SERIF_I);
		font_borrow(BOOK_B, SERIF_B);
		font_borrow(BOOK_BI, SERIF_B);
	} else if (!strcmp(reg, "plex-sans")) {
		font_borrow(BOOK_R, SANS);
		font_borrow(BOOK_I, SANS_I);
		font_borrow(BOOK_B, BOLD);
		font_borrow(BOOK_BI, BOLD);
	} else {
		if (font_load_slot(BOOK_R, reg) != 0) {
			font_borrow(BOOK_R, SERIF);
			font_borrow(BOOK_I, SERIF_I);
			font_borrow(BOOK_B, SERIF_B);
			font_borrow(BOOK_BI, SERIF_B);
			snprintf(book_cur_key, sizeof(book_cur_key), "plex-serif");
			cache_flush();
			return -1;
		}
		if (!ital || !ital[0] || font_load_slot(BOOK_I, ital) != 0) font_borrow(BOOK_I, BOOK_R);
		if (!bold || !bold[0] || font_load_slot(BOOK_B, bold) != 0) font_borrow(BOOK_B, BOOK_R);
		if (!bold_ital || !bold_ital[0] || font_load_slot(BOOK_BI, bold_ital) != 0)
			font_borrow(BOOK_BI, (bold && bold[0]) ? BOOK_B : BOOK_I);
	}
	snprintf(book_cur_key, sizeof(book_cur_key), "%s", key);
	cache_flush();
	return 0;
}

/* ---- Book typography state & OpenType standard ligatures ----------------------- */
int text_bold;
int text_book_mode;
double text_track;
void (*text_seen)(double x, double y, double w, double h, const char *s);

/* Decode next codepoint, folding fi/fl/ff/ffi/ffl into real ligature glyphs in book mode when the face has them. */
static unsigned next_cp_shaped(int f, const char **sp) {
	const char *p = *sp;
	if (text_book_mode && f != MONO && f != MONO_BOLD && *p == 'f') {
		if (p[1] == 'f' && p[2] == 'i' && find_glyph(f, 0xFB03)) { *sp = p + 3; return 0xFB03; }
		if (p[1] == 'f' && p[2] == 'l' && find_glyph(f, 0xFB04)) { *sp = p + 3; return 0xFB04; }
		if (p[1] == 'f' && find_glyph(f, 0xFB00)) { *sp = p + 2; return 0xFB00; }
		if (p[1] == 'i' && find_glyph(f, 0xFB01)) { *sp = p + 2; return 0xFB01; }
		if (p[1] == 'l' && find_glyph(f, 0xFB02)) { *sp = p + 2; return 0xFB02; }
	}
	return utf8_next(sp);
}

/* Incremental string-advance state (device px, with GPOS kerning & optional micro-tracking) */
typedef struct { int f; double pt, x; float sc; int prev, count; } Adv;
static void adv_start(Adv *m, int f, double pt) { m->f = f, m->pt = pt, m->x = 0, m->sc = scale_of(f, pt), m->prev = 0, m->count = 0; }
static void adv_cp(Adv *m, unsigned cp) {
	int f = m->f, gi, ff = pick(f, cp, &gi);
	if (!gi) return;
	if (m->count > 0 && text_track != 0.0) m->x += text_track * U;
	if (ff != f) {
		m->x += glyph_adv(ff, gi) * scale_of(ff, m->pt);
		m->prev = 0;
		m->count++;
		return;
	}
	if (m->prev) m->x += glyph_kern(f, m->prev, gi) * m->sc;
	m->x += glyph_adv(f, gi) * m->sc;
	m->prev = gi;
	m->count++;
}
static double adv_px(int f, double pt, const char *s, const char *end) {
	Adv m;
	adv_start(&m, f, pt);
	while (*s && (!end || s < end)) {
		const char *p = s;
		unsigned cp = (!end || end - s >= 3) ? next_cp_shaped(f, &p) : utf8_next(&p);
		if (end && p > end) { p = s; cp = utf8_next(&p); }
		s = p;
		adv_cp(&m, cp);
	}
	return m.x;
}
double text_w(int f, double pt, const char *s) {
	if (!font_ok(f) || !(pt > 0) || !isfinite(pt) || !s) return 0;
	return adv_px(f, pt, s, NULL) / U;
}

static inline void blend_px_at(unsigned char *row, int xx, int yy, int gcol, int al) {
	if (fb_rgb_on || draw_tint_active()) {
		draw_blend_px(xx, yy, gcol, al);
	} else {
		int d = inv_gray ? 255 - row[xx] : row[xx];
		int v = al >= 255 ? gcol : d + ((gcol - d) * al + 127) / 255;
		row[xx] = (unsigned char)(inv_gray ? 255 - v : v);
	}
}

double text(int f, double pt, double x, double y, int gcol, const char *s) {
	if (!font_ok(f) || !(pt > 0) || !isfinite(pt) || !isfinite(x) || !isfinite(y) || !s) return x;
	double em = em_px(pt);
	if (!(em > 0) || em > 2048.0) return x;
	if (text_seen && *s) text_seen(x, y, adv_px(f, pt, s, NULL) / U, em / U, s);

	int book = text_book_mode;
	int tb = text_bold < 0 ? 0 : text_bold > 5 ? 5 : text_bold;
	/* UI mode: legacy horizontal smear; Book mode: 2D isotropic circular optical weight */
	double rad = book ? tb * 0.23 * U : 0.0;
	int irad = book && tb ? (int)ceil(rad) : 0;
	if (irad > 3) irad = 3;
	int iso_w[7][7];
	if (irad > 0) {
		for (int dy = -irad; dy <= irad; dy++)
			for (int dx = -irad; dx <= irad; dx++) {
				double dist = hypot((double)dx, (double)dy);
				double w = rad + 1.0 - dist;
				if (w < 0.0) w = 0.0;
				else if (w > 1.0) w = 1.0;
				iso_w[dy + 3][dx + 3] = (int)lround(w * 256.0);
			}
	}
	double sm = !book ? tb * 0.3 * U : 0.0;
	int boost = 256 + tb * (book ? 38 : 64);
	int smear = !book ? (int)ceil(sm - 0.05) : 0;
	if (smear > 3) smear = 3;
	int frac = (!book && smear > 0) ? (int)lround((sm - (smear - 1)) * 256) : 0;
	if (frac > 256) frac = 256;

	float sc = scale_of(f, pt);
	double pen = X(x);
	int base = (int)lround(Y(y) + asc[f] * sc);
	int prev = 0, count = 0;
	Rect c = current_clip();

	while (*s) {
		unsigned cp = next_cp_shaped(f, &s);
		if (cp == '\n') break;
		int gi, ff = pick(f, cp, &gi);
		if (!gi) continue;
		if (count > 0 && text_track != 0.0) pen += text_track * U;
		if (prev && ff == f) pen += glyph_kern(f, prev, gi) * sc;

		int sub = 0, gx0 = 0;
		if (book) {
			double fl = floor(pen);
			double fr = pen - fl;
			sub = (int)floor(fr * 4.0 + 0.5);
			if (sub >= 4) { sub = 0; fl += 1.0; }
			gx0 = (int)fl;
		} else {
			gx0 = (int)lround(pen);
		}
		Glyph *g = glyph_sub(f, em, cp, sub);
		int a = glyph_adv(ff, gi);
		if (g->bm) {
			int gx = gx0 + g->xoff, gy = base + g->yoff;
			if (book && irad > 0) {
				/* 2D isotropic circular optical weight + e-ink gamma curve */
				for (int j = -irad; j < g->h + irad; j++) {
					int yy = gy + j;
					if (yy < c.y || yy >= c.y + c.h) continue;
					unsigned char *row = fb + (size_t)yy * stride;
					for (int i = -irad; i < g->w + irad; i++) {
						int xx = gx + i;
						if (xx < c.x || xx >= c.x + c.w) continue;
						int al = 0;
						for (int ky = -irad; ky <= irad; ky++) {
							int sy = j - ky;
							if (sy < 0 || sy >= g->h) continue;
							const unsigned char *srow = g->bm + (size_t)sy * g->w;
							for (int kx = -irad; kx <= irad; kx++) {
								int sx = i - kx;
								if (sx < 0 || sx >= g->w) continue;
								int kw = iso_w[ky + 3][kx + 3];
								if (!kw) continue;
								int v = kw >= 256 ? srow[sx] : (srow[sx] * kw) >> 8;
								if (v > al) al = v;
							}
						}
						if (!al) continue;
						al = book_gamma_lut[al];
						al = (al * boost) >> 8;
						if (al > 255) al = 255;
						blend_px_at(row, xx, yy, gcol, al);
					}
				}
			} else if (book) {
				/* Book mode weight 0: crisp subpixel bitmap + e-ink gamma curve */
				for (int j = 0; j < g->h; j++) {
					int yy = gy + j;
					if (yy < c.y || yy >= c.y + c.h) continue;
					unsigned char *row = fb + (size_t)yy * stride;
					const unsigned char *src = g->bm + (size_t)j * g->w;
					for (int i = 0; i < g->w; i++) {
						int xx = gx + i;
						if (xx < c.x || xx >= c.x + c.w || !src[i]) continue;
						int al = book_gamma_lut[src[i]];
						blend_px_at(row, xx, yy, gcol, al);
					}
				}
			} else {
				/* Standard UI mode (exact backwards-compatible rasterization) */
				for (int j = 0; j < g->h; j++) {
					int yy = gy + j;
					if (yy < c.y || yy >= c.y + c.h) continue;
					unsigned char *row = fb + (size_t)yy * stride;
					const unsigned char *src = g->bm + (size_t)j * g->w;
					for (int i = 0; i < g->w + smear; i++) {
						int xx = gx + i, al = i < g->w ? src[i] : 0;
						for (int k = 1; k <= smear; k++) {
							if (i - k < 0 || i - k >= g->w) continue;
							int v = k == smear ? src[i - k] * frac >> 8 : src[i - k];
							if (v > al) al = v;
						}
						if (tb && al) al = al * boost >> 8 > 255 ? 255 : al * boost >> 8;
						if (!al || xx < c.x || xx >= c.x + c.w) continue;
						blend_px_at(row, xx, yy, gcol, al);
					}
				}
			}
		}
		pen += a * (ff == f ? sc : scale_of(ff, pt));
		prev = ff == f ? gi : 0;
		count++;
	}
	return (pen - OX) / U;
}

/* ---- Cached live font specimen drawer (for Aa Font cards!) ---------------------- */
#define NSPEC 12
typedef struct {
	char path[512];
	unsigned char *data;
	size_t sz;
	stbtt_fontinfo fi;
	int asc, desc, gap, caph;
	unsigned seq;
} SpecSlot;
static SpecSlot specs[NSPEC];
static unsigned spec_seq;

static SpecSlot *spec_get(const char *path) {
	if (!path || !path[0]) return NULL;
	SpecSlot *free_s = NULL, *old_s = &specs[0];
	for (int i = 0; i < NSPEC; i++) {
		if (specs[i].data && !strcmp(specs[i].path, path)) {
			specs[i].seq = ++spec_seq;
			return &specs[i];
		}
		if (!specs[i].data && !free_s) free_s = &specs[i];
		if (specs[i].seq < old_s->seq) old_s = &specs[i];
	}
	SpecSlot *s = free_s ? free_s : old_s;
	size_t sz = 0;
	unsigned char *d = slurp_sized(path, &sz);
	stbtt_fontinfo fi;
	if (!d || !stbtt_InitFont(&fi, d, stbtt_GetFontOffsetForIndex(d, 0))) { free(d); return NULL; }
	free(s->data);
	snprintf(s->path, sizeof(s->path), "%s", path);
	s->data = d, s->sz = sz, s->fi = fi, s->seq = ++spec_seq;
	stbtt_GetFontVMetrics(&s->fi, &s->asc, &s->desc, &s->gap);
	int x0, y0, x1, y1;
	s->caph = stbtt_GetCodepointBox(&s->fi, 'H', &x0, &y0, &x1, &y1) ? y1 : s->asc * 7 / 10;
	return s;
}

void font_specimen_box(const char *path, double pt, double x, double y, double w, double h, int align, int gcol, const char *str) {
	if (!str || !*str || !(pt > 0) || !isfinite(pt)) return;
	if (!path || !path[0] || !strcmp(path, "plex-serif") || !strcmp(path, "plex-sans")) {
		int f = (!path || !path[0] || !strcmp(path, "plex-serif")) ? SERIF : SANS;
		double tw = text_w(f, pt, str);
		double tx = align == CENTRE ? x + (w - tw) / 2 : align == RIGHT ? x + w - tw : x;
		float sc = scale_of(f, pt);
		double top = y + h / 2 + cap_h(f, pt) / 2 - asc[f] * sc / U;
		int prev_b = text_book_mode;
		text_book_mode = 1;
		text(f, pt, tx, top, gcol, str);
		text_book_mode = prev_b;
		return;
	}
	SpecSlot *sp = spec_get(path);
	if (!sp) { text_box(SERIF, pt, x, y, w, h, align, gcol, str); return; }
	float sc = stbtt_ScaleForMappingEmToPixels(&sp->fi, (float)em_px(pt));
	/* Measure width */
	double tw_px = 0;
	int prev = 0;
	for (const char *p = str; *p;) {
		unsigned cp = utf8_next(&p);
		int gi = cp <= 0xFFFF ? stbtt_FindGlyphIndex(&sp->fi, cp) : 0;
		if (!gi) continue;
		if (prev) tw_px += gpos_kern_fi(&sp->fi, sp->sz, prev, gi) * sc;
		int a, l;
		stbtt_GetGlyphHMetrics(&sp->fi, gi, &a, &l);
		tw_px += a * sc;
		prev = gi;
	}
	double tw = tw_px / U;
	double tx = align == CENTRE ? x + (w - tw) / 2 : align == RIGHT ? x + w - tw : x;
	double top = y + h / 2 + (sp->caph * sc / U) / 2 - (sp->asc * sc / U);
	double pen = X(tx);
	int base = (int)lround(Y(top) + sp->asc * sc);
	Rect c = current_clip();
	prev = 0;
	for (const char *p = str; *p;) {
		unsigned cp = utf8_next(&p);
		int gi = cp <= 0xFFFF ? stbtt_FindGlyphIndex(&sp->fi, cp) : 0;
		if (!gi) continue;
		if (prev) pen += gpos_kern_fi(&sp->fi, sp->sz, prev, gi) * sc;
		int gw, gh, xoff, yoff;
		unsigned char *bm = stbtt_GetGlyphBitmap(&sp->fi, sc, sc, gi, &gw, &gh, &xoff, &yoff);
		if (bm) {
			int gx = (int)lround(pen) + xoff, gy = base + yoff;
			for (int j = 0; j < gh; j++) {
				int yy = gy + j;
				if (yy < c.y || yy >= c.y + c.h) continue;
				unsigned char *row = fb + (size_t)yy * stride;
				const unsigned char *src = bm + (size_t)j * gw;
				for (int i = 0; i < gw; i++) {
					int xx = gx + i;
					if (xx < c.x || xx >= c.x + c.w || !src[i]) continue;
					blend_px_at(row, xx, yy, gcol, book_gamma_lut[src[i]]);
				}
			}
			free(bm);
		}
		int a, l;
		stbtt_GetGlyphHMetrics(&sp->fi, gi, &a, &l);
		pen += a * sc;
		prev = gi;
	}
}

void fit_text(char *s, size_t n, int f, double pt, double w) {
	if (!font_ok(f) || !(pt > 0) || !isfinite(pt) || !s || !n) return;
	size_t len = strlen(s);
	Adv *at = malloc(sizeof(Adv) * (len + 1));
	if (!at) return;
	Adv m;
	adv_start(&m, f, pt);
	at[0] = m;
	for (const char *c = s; *c;) {
		adv_cp(&m, utf8_next(&c));
		at[c - s] = m;
	}
	if (m.x / U <= w) { free(at); return; }
	while (len > 0) {
		do len--; while (len > 0 && ((unsigned char)s[len] & 0xC0) == 0x80);
		while (len > 0 && s[len - 1] == ' ') len--;
		if (len + 4 > n) continue;
		Adv e = at[len];
		adv_cp(&e, 0x2026);
		if (e.x / U <= w) { memcpy(s + len, "…", 4); free(at); return; }
	}
	free(at);
	if (n >= 4) memcpy(s, "…", 4);
}

void text_box(int f, double pt, double x, double y, double w, double h, int align, int g, const char *s) {
	if (!font_ok(f) || !(pt > 0) || !isfinite(pt) || !s) return;
	char buf[512];
	snprintf(buf, sizeof(buf), "%s", s);
	fit_text(buf, sizeof(buf), f, pt, w);
	double tw = text_w(f, pt, buf);
	double tx = align == CENTRE ? x + (w - tw) / 2 : align == RIGHT ? x + w - tw : x;
	float sc = scale_of(f, pt);
	double top = y + h / 2 + cap_h(f, pt) / 2 - asc[f] * sc / U;
	text(f, pt, tx, top, g, buf);
}

/* ---- wrapping ------------------------------------------------------------------- */
static const char *wrap_line(int f, double pt, double w, const char *p, const char **next) {
	const char *best = NULL, *q = p;
	double wpx = w * U;
	Adv m;
	adv_start(&m, f, pt);
	while (*q && *q != '\n') {
		const char *e = q;
		while (*e == ' ') e++;
		while (*e && *e != ' ' && *e != '\n') e++;
		for (const char *c = q; c < e;) adv_cp(&m, utf8_next(&c));
		if (m.x > wpx) break;
		best = e;
		q = e;
	}
	if (!best) {
		const char *e = p, *t = p;
		adv_start(&m, f, pt);
		while (*t && *t != '\n') {
			const char *u = t;
			adv_cp(&m, utf8_next(&u));
			if (m.x > wpx && e > p) break;
			e = t = u;
		}
		best = e > p ? e : p + 1;
		*next = best;
		return best;
	}
	const char *n = best;
	while (*n == ' ') n++;
	if (*n == '\n') n++;
	*next = n;
	return best;
}

double text_wrap(int f, double pt, double x, double y, double w, int maxlines, double lh, int align, int g,
		 const char *s) {
	if (!font_ok(f) || !(pt > 0) || !isfinite(pt) || !s) return y;
	if (lh <= 0) lh = line_h(f, pt);
	const char *p = s;
	int n = 0;
	char buf[1024];
	while (*p) {
		const char *next, *e = wrap_line(f, pt, w, p, &next);
		size_t len = (size_t)(e - p);
		if (len >= sizeof(buf)) len = sizeof(buf) - 1;
		memcpy(buf, p, len);
		buf[len] = 0;
		if (maxlines && n == maxlines - 1 && *next) {
			snprintf(buf, sizeof(buf), "%s", p);
			for (char *c = buf; *c; c++) if (*c == '\n') *c = ' ';
			fit_text(buf, sizeof(buf), f, pt, w);
			next = p + strlen(p);
		}
		double tw = text_w(f, pt, buf);
		double tx = align == CENTRE ? x + (w - tw) / 2 : align == RIGHT ? x + w - tw : x;
		text(f, pt, tx, y, g, buf);
		y += lh;
		n++;
		p = next;
		if (maxlines && n >= maxlines) break;
	}
	return y;
}

int text_lines(int f, double pt, double w, const char *s) {
	if (!font_ok(f) || !(pt > 0) || !isfinite(pt) || !s) return 0;
	int n = 0;
	const char *p = s;
	while (*p) {
		const char *next;
		wrap_line(f, pt, w, p, &next);
		n++;
		p = next;
	}
	return n;
}
