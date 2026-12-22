/*
 * text.c — IBM Plex (Sans for the UI, Mono for numbers and listings, Serif and
 * italics for the Reader; v6.4.0, OFL) via stb_truetype, with a glyph cache.
 * Sizes are points on the design canvas (212 dpi), scaled with the layout, so
 * text keeps its place on every Kindle.
 * Characters missing from Plex fall back to optional fonts in fonts/ (subsets
 * of Noto Sans Math and Noto Sans Symbols 2, OFL, covering math symbols like
 * ∈ ∀ ℝ ∇ ⟨⟩ and ✓ ★ ⚠) on the same baseline, or draw nothing if absent.
 * Optional display faces: MARKER (Permanent Marker, Apache-2.0; falls back to
 * Plex SemiBold) and CYBER (Audiowide, OFL; falls back to Plex Mono Bold).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stb_truetype.h"
#include "ui.h"

static const char *FONT_FILES[NFONTS] = {
	"IBMPlexSans-Regular.ttf", "IBMPlexSans-SemiBold.ttf", "IBMPlexSans-Bold.ttf",
	"IBMPlexMono-Regular.ttf", "IBMPlexMono-Bold.ttf", "IBMPlexSans-Italic.ttf",
	"IBMPlexSerif-Regular.ttf", "IBMPlexSerif-Italic.ttf", "IBMPlexSerif-Bold.ttf",
	"PermanentMarker-Regular.ttf", "Audiowide-Regular.ttf", "clock.ttf", "Allura-Regular.ttf",
};
#define NFB 2   /* the fallback fonts, after the NFONTS faces */
static const char *FALLBACK_FILES[NFB] = {"NotoSansMath-Subset.ttf", "NotoSansSymbols2-Subset.ttf"};
static stbtt_fontinfo font[NFONTS + NFB];
static unsigned char *font_data[NFONTS + NFB];
static int asc[NFONTS + NFB], desc_[NFONTS + NFB], gap[NFONTS + NFB], caph[NFONTS + NFB];
static int nfb;   /* fallback fonts loaded (font[NFONTS …]) */

static unsigned char *slurp(const char *path) { return (unsigned char *)slurp_file(path, 32u << 20, NULL); }

int fonts_load(void) {
	char p[512];
	for (int i = 0; i < NFONTS; i++) {
		snprintf(p, sizeof(p), "%s/fonts/%s", cs_dir, FONT_FILES[i]);
		font_data[i] = slurp(p);
		if (!font_data[i] || !stbtt_InitFont(&font[i], font_data[i], stbtt_GetFontOffsetForIndex(font_data[i], 0))) {
			if (i == MARKER || i == CYBER || i == CLOCK || i == SCRIPT) {   /* (optional: another face under its name) */
				int b = i == MARKER ? SEMI : i == SCRIPT ? SERIF_I : MONO_BOLD;
				free(font_data[i]), font_data[i] = NULL;
				font[i] = font[b], asc[i] = asc[b], desc_[i] = desc_[b], gap[i] = gap[b], caph[i] = caph[b];
				continue;
			}
			logm("font missing or bad: %s", p);
			return -1;
		}
		stbtt_GetFontVMetrics(&font[i], &asc[i], &desc_[i], &gap[i]);
		int x0, y0, x1, y1;
		stbtt_GetCodepointBox(&font[i], 'H', &x0, &y0, &x1, &y1);
		caph[i] = y1;
	}
	nfb = 0;
	for (int i = 0; i < NFB; i++) {   /* (optional: missing ones are just not there) */
		snprintf(p, sizeof(p), "%s/fonts/%s", cs_dir, FALLBACK_FILES[i]);
		unsigned char *d = slurp(p);
		int k = NFONTS + nfb;
		if (!d || !stbtt_InitFont(&font[k], d, stbtt_GetFontOffsetForIndex(d, 0))) { free(d); continue; }
		font_data[k] = d;
		stbtt_GetFontVMetrics(&font[k], &asc[k], &desc_[k], &gap[k]);
		nfb++;
	}
	return 0;
}

static int font_ok(int f) { return f >= 0 && f < NFONTS; }
static int font_any_ok(int f) { return f >= 0 && f < NFONTS + nfb; }
/* em size in device px for a design point size */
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

/* The glyph for a code point, 0 = none (drawn as nothing). Styled letters people use in
 * names (𝓙𝓸𝓱𝓷, 𝐁𝐨𝐥𝐝: Unicode's mathematical alphanumerics) and fullwidth ASCII become
 * plain letters; the fonts have nothing above U+FFFF (emoji), and stb_truetype's BMP
 * table lookup would truncate those to the wrong letter. */
static int find_glyph(int f, unsigned cp) {
	if (!font_any_ok(f)) return 0;
	if (cp >= 0x1D400 && cp < 0x1D6A4) cp = (cp - 0x1D400) % 52 < 26 ? 'A' + (cp - 0x1D400) % 52 : 'a' + (cp - 0x1D400) % 52 - 26;
	else if (cp >= 0x1D7CE && cp <= 0x1D7FF) cp = '0' + (cp - 0x1D7CE) % 10;
	else if (cp >= 0xFF01 && cp <= 0xFF5E) cp -= 0xFEE0;
	if (cp > 0xFFFF) return 0;
	return stbtt_FindGlyphIndex(&font[f], cp);
}
/* Direct-mapped memo tables for repeated font lookups: codepoint->glyph (pick), glyph advance, and pair kerning
 * (avoiding repeated table/GPOS searches while measuring and drawing). Cleared on font_swap(). */
#define MEMO 4096
static struct { unsigned key; int ff, gi; } memo_pick[MEMO];        /* key: f << 24 | cp + 1 (0: empty) */
static struct { unsigned key; int adv; } memo_adv[MEMO];            /* key: ff << 24 | gi + 1 */
static struct { unsigned k1, k2; int kern; } memo_kern[MEMO];       /* k1: f << 24 | g1 + 1, k2: g2 */
static void memo_clear(void) {
	memset(memo_pick, 0, sizeof(memo_pick)), memset(memo_adv, 0, sizeof(memo_adv)), memset(memo_kern, 0, sizeof(memo_kern));
}
static int pick_(int f, unsigned cp, int *gi);
/* the font to draw CP with: F if it has it, else the first fallback that does (*GI its glyph; 0 = none) */
static int pick(int f, unsigned cp, int *gi) {
	if (cp >= 0xFFFFFF) return pick_(f, cp, gi);
	unsigned key = ((unsigned)f << 24 | cp) + 1, h = (key * 2654435761u) >> 20;
	if (memo_pick[h].key != key) memo_pick[h].key = key, memo_pick[h].ff = pick_(f, cp, &memo_pick[h].gi);
	*gi = memo_pick[h].gi;
	return memo_pick[h].ff;
}
static int glyph_adv(int ff, int gi) {   /* the glyph's advance, in the font's units */
	unsigned key = ((unsigned)ff << 24 | (unsigned)gi) + 1, h = (key * 2654435761u) >> 20;
	if (memo_adv[h].key != key) {
		int a, l;
		stbtt_GetGlyphHMetrics(&font[ff], gi, &a, &l);
		memo_adv[h].key = key, memo_adv[h].adv = a;
	}
	return memo_adv[h].adv;
}
static int glyph_kern(int f, int g1, int g2) {   /* the pair's kerning, in the font's units */
	unsigned k1 = ((unsigned)f << 24 | (unsigned)g1) + 1, h = ((k1 * 2654435761u) ^ ((unsigned)g2 * 40503u)) >> 20;
	if (memo_kern[h].k1 != k1 || memo_kern[h].k2 != (unsigned)g2)
		memo_kern[h].k1 = k1, memo_kern[h].k2 = (unsigned)g2, memo_kern[h].kern = stbtt_GetGlyphKernAdvance(&font[f], g1, g2);
	return memo_kern[h].kern;
}
static int pick_(int f, unsigned cp, int *gi) {
	*gi = find_glyph(f, cp);
	if (!*gi && f == MARKER && font_data[MARKER] && (*gi = find_glyph(SEMI, cp))) return SEMI;
	if (!*gi && f == CYBER && font_data[CYBER] && (*gi = find_glyph(MONO_BOLD, cp))) return MONO_BOLD;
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

/* ---- glyph cache (per-slot LRU eviction within probe window; never flushes all 2,048 slots at once) ------------ */
typedef struct {
	int font, size;   /* size: em px * 16 */
	unsigned cp;
	int glyph, w, h, xoff, yoff, used;
	int from;   /* the font it came from (F, or a fallback) */
	unsigned seq;
	unsigned char *bm;
} Glyph;
#define NCACHE 2048
static Glyph cache[NCACHE];
static int cache_n;
static unsigned cache_seq;

static Glyph *glyph(int f, double em, unsigned cp) {
	int size = (int)lround(em * 16);
	unsigned hsh = (cp * 2654435761u) ^ (unsigned)(size * 40503) ^ (unsigned)(f * 97);
	Glyph *empty = NULL, *victim = NULL;
	for (int i = 0; i < 16; i++) {
		Glyph *g = &cache[(hsh + (unsigned)i) % NCACHE];
		if (g->used) {
			if (g->font == f && g->size == size && g->cp == cp) { g->seq = ++cache_seq; return g; }
			if (!victim || (int)(g->seq - victim->seq) < 0) victim = g;
		} else if (!empty) {
			empty = g;
		}
	}
	Glyph *g = (empty && cache_n < NCACHE * 7 / 8) ? empty : (victim ? victim : empty);
	if (g->used) free(g->bm), g->bm = NULL;
	else cache_n++;
	int gi, ff = pick(f, cp, &gi);   /* (cached under F: the face asked for) */
	float sc = stbtt_ScaleForMappingEmToPixels(&font[ff], size / 16.0f);
	g->font = f, g->size = size, g->cp = cp, g->used = 1, g->seq = ++cache_seq;
	g->glyph = gi, g->from = ff;
	g->bm = stbtt_GetGlyphBitmap(&font[ff], sc, sc, g->glyph, &g->w, &g->h, &g->xoff, &g->yoff);
	return g;
}

/* Swap CYBER's face to another font file (e.g. cycling cyberslate/fonts/cyber/): returns 0, or -1 if unreadable (keeping
 * the current face). Clears the glyph and metric caches so no stale CYBER entries remain. */
int font_swap(int f, const char *path) {
	if (f != CYBER) return -1;
	unsigned char *d = slurp(path);
	stbtt_fontinfo fi;
	if (!d || !stbtt_InitFont(&fi, d, stbtt_GetFontOffsetForIndex(d, 0))) { free(d); return -1; }
	for (int k = 0; k < NCACHE; k++) { free(cache[k].bm); cache[k].bm = NULL; cache[k].used = 0; }
	cache_n = 0;
	memo_clear();   /* (this face's glyphs, advances and kerning are another font's now) */
	free(font_data[f]);   /* (NULL when it was Mono Bold's face, borrowed) */
	font_data[f] = d, font[f] = fi;
	stbtt_GetFontVMetrics(&font[f], &asc[f], &desc_[f], &gap[f]);
	int x0, y0, x1, y1;
	caph[f] = stbtt_GetCodepointBox(&font[f], 'H', &x0, &y0, &x1, &y1) ? y1 : asc[f] * 7 / 10;
	return 0;
}

/* Incremental string-advance state (device px, with kerning): adv_px runs it to the end, while fit_text and wrap_line
 * advance it step-by-step so truncation and wrapping stay linear rather than re-measuring from the start. */
typedef struct { int f; double pt, x; float sc; int prev; } Adv;
static void adv_start(Adv *m, int f, double pt) { m->f = f, m->pt = pt, m->x = 0, m->sc = scale_of(f, pt), m->prev = 0; }
static void adv_cp(Adv *m, unsigned cp) {
	int f = m->f, gi, ff = pick(f, cp, &gi);
	if (!gi) return;   /* nothing drawn, no space taken */
	if (ff != f) {   /* a fallback's glyph: its own scale, no kerning */
		m->x += glyph_adv(ff, gi) * scale_of(ff, m->pt);
		m->prev = 0;
		return;
	}
	if (m->prev) m->x += glyph_kern(f, m->prev, gi) * m->sc;
	m->x += glyph_adv(f, gi) * m->sc;
	m->prev = gi;
}
static double adv_px(int f, double pt, const char *s, const char *end) {
	Adv m;
	adv_start(&m, f, pt);
	while (*s && (!end || s < end)) adv_cp(&m, utf8_next(&s));
	return m.x;
}
double text_w(int f, double pt, const char *s) {
	if (!font_ok(f) || !(pt > 0) || !isfinite(pt) || !s) return 0;
	return adv_px(f, pt, s, NULL) / U;
}

/* Bold 1–4: the antialiased edges darker (×1.25 … ×2), and each glyph smeared to the right by
 * 0.3 design units a step, in device px with the last one fractional (the same look at 212 and 300 dpi),
 * which thickens the stems */
int text_bold;
void (*text_seen)(double x, double y, double w, double h, const char *s);   /* (ui.h) told each text as it is drawn */
double text(int f, double pt, double x, double y, int gcol, const char *s) {
	if (!font_ok(f) || !(pt > 0) || !isfinite(pt) || !isfinite(x) || !isfinite(y) || !s) return x;
	double em = em_px(pt);
	if (!(em > 0) || em > 2048.0) return x;
	if (text_seen && *s) text_seen(x, y, adv_px(f, pt, s, NULL) / U, em / U, s);
	double sm = text_bold * 0.3 * U;
	int boost = 256 + text_bold * 64, smear = (int)ceil(sm - 0.05);
	if (smear > 3) smear = 3;
	int frac = (int)lround((sm - (smear - 1)) * 256);   /* the last smear px's weight /256 */
	if (frac > 256) frac = 256;
	float sc = scale_of(f, pt);
	double pen = X(x);
	int base = (int)lround(Y(y) + asc[f] * sc);
	int prev = 0;
	Rect c = current_clip();
	while (*s) {
		unsigned cp = utf8_next(&s);
		if (cp == '\n') break;
		Glyph *g = glyph(f, em, cp);
		if (!g->glyph) continue;   /* the fonts don't have it (emoji): nothing, like adv_px */
		int ff = g->from;
		if (prev && ff == f) pen += glyph_kern(f, prev, g->glyph) * sc;
		int a = glyph_adv(ff, g->glyph);
		if (g->bm) {
			int gx = (int)lround(pen) + g->xoff, gy = base + g->yoff;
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
					if (text_bold && al) al = al * boost >> 8 > 255 ? 255 : al * boost >> 8;
					if (!al || xx < c.x || xx >= c.x + c.w) continue;
					if (fb_rgb_on || draw_tint_active()) {
						draw_blend_px(xx, yy, gcol, al);
					} else {
						int d = inv_gray ? 255 - row[xx] : row[xx];
						int v = al >= 255 ? gcol : d + ((gcol - d) * al + 127) / 255;
						row[xx] = (unsigned char)(inv_gray ? 255 - v : v);
					}
				}
			}
		}
		pen += a * (ff == f ? sc : scale_of(ff, pt));
		prev = ff == f ? g->glyph : 0;
	}
	return (pen - OX) / U;
}

/* the longest start of S (whole characters, no spaces at its end) that fits W with "…" after it. One pass measures
 * every start (the measurer's state after each character kept); the cuts are then tried longest first, each costing
 * only the "…" after it */
void fit_text(char *s, size_t n, int f, double pt, double w) {
	if (!font_ok(f) || !(pt > 0) || !isfinite(pt) || !s || !n) return;
	size_t len = strlen(s);
	Adv *at = malloc(sizeof(Adv) * (len + 1));   /* at[i]: measured up to byte i (a character's start, or the end) */
	if (!at) return;
	Adv m;
	adv_start(&m, f, pt);
	at[0] = m;
	for (const char *c = s; *c;) {
		adv_cp(&m, utf8_next(&c));
		at[c - s] = m;
	}
	if (m.x / U <= w) { free(at); return; }   /* (it fits: text_w(s) <= w) */
	while (len > 0) {
		/* drop one UTF-8 character */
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
	/* centre the cap height in the box: top = centre + cap/2 - ascent */
	double top = y + h / 2 + cap_h(f, pt) / 2 - asc[f] * sc / U;
	text(f, pt, tx, top, g, buf);
}

/* ---- wrapping ------------------------------------------------------------------- */
/* next line of s (from *p) that fits w; returns its end; *next = start of the next line */
static const char *wrap_line(int f, double pt, double w, const char *p, const char **next) {
	const char *best = NULL, *q = p;
	double wpx = w * U;
	Adv m;   /* (measured as far as q: each word adds to it) */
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
		/* the first word doesn't fit: cut it by characters */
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
			/* last allowed line: the rest goes on it, ellipsized */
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
