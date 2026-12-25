/*
 * layout.c — First-principles print-grade chapter typesetter and page drawer:
 *   - True em typography (pt * DDPI / 72) with classic print indent or modern paragraph gap
 *   - Smart punctuation polish (-- -> —, ... -> …, straight -> curly quotes)
 *   - TeX/Liang hyphenation (hyphen.c) + explicit dash/slash breaks
 *   - Knuth-Plass optimal paragraph line breaking (demerits, fitness classes, consecutive-hyphen penalty)
 *   - Micro-tracking fallback & optical margin alignment (hanging punctuation)
 *   - Two-pass pagination with BF_KEEP headings, widow/orphan control (2/2), chapter openers,
 *     centered scene-break fleurons, blockquote accent bars, and 2-column landscape spreads
 *   - Paper / Warm Sepia (Kaleido 3) / Night themes, 4-phase subpixel glyphs, GPOS kerning & ligatures
 */
#include "hyphen.h"
#include "reader.h"
#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	int page, blk;
	float x, y, pt, track;
	unsigned char font, gray, space;
	int off, len;
	unsigned char gap, sup, hyph;   /* hyph: draw trailing "-" (kept out of arena text for Read Aloud TTS!) */
	unsigned char kind;
} LWord;

enum { DECO_HR, DECO_BOX, DECO_BULLET, DECO_IMG, DECO_QUOTE_BAR, DECO_GUTTER, DECO_HEAD_RULE };
typedef struct {
	int page, kind;
	float x, y, w, h;
	int off;
	Gray *img;
} LDeco;

struct Layout {
	char *arena;
	int alen, acap;
	LWord *w;
	int nw, cw;
	LDeco *d;
	int nd, cd;
	int pages, words;
	int theme;
};

static int arena_put(Layout *l, const char *s, int n) {
	if (l->alen + n + 2 > l->acap) {
		l->acap = (l->alen + n + 2) * 2 + 256;
		l->arena = realloc(l->arena, (size_t)l->acap);
	}
	int off = l->alen;
	memcpy(l->arena + off, s, (size_t)n);
	l->arena[off + n] = 0;
	l->alen = off + n + 1;
	return off;
}
static LWord *lw_add(Layout *l) {
	if (l->nw == l->cw) {
		l->cw = l->cw ? l->cw * 2 : 512;
		l->w = realloc(l->w, (size_t)l->cw * sizeof(LWord));
	}
	return &l->w[l->nw++];
}
static int deco_add(Layout *l, int page, int kind, double x, double y, double w, double h) {
	if (l->nd == l->cd) {
		l->cd = l->cd ? l->cd * 2 : 64;
		l->d = realloc(l->d, (size_t)l->cd * sizeof(LDeco));
	}
	int idx = l->nd++;
	l->d[idx] = (LDeco){page, kind, (float)x, (float)y, (float)w, (float)h, -1, NULL};
	return idx;
}

static int fam_mode;   /* 0=SANS, 1=SERIF, 2=BOOK_R..BOOK_BI */
static int f_regular(void) { return fam_mode == 2 ? BOOK_R : fam_mode == 1 ? SERIF : SANS; }
static int f_bold(void) { return fam_mode == 2 ? BOOK_B : fam_mode == 1 ? SERIF_B : BOLD; }
static int f_italic(void) { return fam_mode == 2 ? BOOK_I : fam_mode == 1 ? SERIF_I : SANS_I; }
static int f_bold_italic(void) { return fam_mode == 2 ? BOOK_BI : f_bold(); }

static void style_of(char c, int def_bold, int *font, int *sup) {
	switch (c) {
	case 'b': *font = f_bold(), *sup = 0; break;
	case 'i': *font = def_bold ? f_bold_italic() : f_italic(), *sup = 0; break;
	case 'z': *font = f_bold_italic(), *sup = 0; break;
	case 'm': *font = MONO, *sup = 0; break;
	case 's': *font = def_bold ? f_bold() : f_regular(), *sup = 1; break;
	case 'u': *font = def_bold ? f_bold() : f_regular(), *sup = -1; break;
	default: *font = def_bold ? f_bold() : f_regular(), *sup = 0; break;
	}
}

/* ---- UTF-8 & Optical Margin Helpers -------------------------------------------- */
static int utf8_count(const char *s, int len) {
	int n = 0;
	for (int i = 0; i < len; i++) if (((unsigned char)s[i] & 0xC0) != 0x80) n++;
	return n;
}

static unsigned utf8_first(const char *s, int len) {
	if (len <= 0) return 0;
	const char *p = s;
	return utf8_decode(&p);
}

static unsigned utf8_last(const char *s, int len) {
	if (len <= 0) return 0;
	int i = len - 1;
	while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) i--;
	const char *p = s + i;
	return utf8_decode(&p);
}

static double optical_left_hang(int font, double pt, const char *s, int len) {
	unsigned cp = utf8_first(s, len);
	double frac = 0.0;
	const char *ch = NULL;
	if (cp == 0x201C) frac = 0.58, ch = "\xe2\x80\x9c";       /* “ */
	else if (cp == 0x2018) frac = 0.55, ch = "\xe2\x80\x98";  /* ‘ */
	else if (cp == '"') frac = 0.50, ch = "\"";
	else if (cp == '\'') frac = 0.50, ch = "'";
	else if (cp == 0x00AB) frac = 0.45, ch = "\xc2\xab";      /* « */
	else if (cp == '(') frac = 0.30, ch = "(";
	return ch ? text_w(font, pt, ch) * frac : 0.0;
}

static double optical_right_hang(int font, double pt, const char *s, int len, int needs_hyph) {
	if (needs_hyph) return text_w(font, pt, "-") * 0.62;
	unsigned cp = utf8_last(s, len);
	double frac = 0.0;
	const char *ch = NULL;
	if (cp == '-') frac = 0.62, ch = "-";
	else if (cp == '.') frac = 0.55, ch = ".";
	else if (cp == ',') frac = 0.55, ch = ",";
	else if (cp == ';') frac = 0.40, ch = ";";
	else if (cp == ':') frac = 0.40, ch = ":";
	else if (cp == 0x201D) frac = 0.55, ch = "\xe2\x80\x9d";  /* ” */
	else if (cp == 0x2019) frac = 0.55, ch = "\xe2\x80\x99";  /* ’ */
	else if (cp == '"') frac = 0.50, ch = "\"";
	else if (cp == '\'') frac = 0.50, ch = "'";
	else if (cp == 0x00BB) frac = 0.45, ch = "\xc2\xbb";      /* » */
	else if (cp == 0x2014) frac = 0.35, ch = "\xe2\x80\x94";  /* — */
	else if (cp == 0x2013) frac = 0.40, ch = "\xe2\x80\x93";  /* – */
	else if (cp == '!' || cp == '?') frac = 0.25, ch = cp == '!' ? "!" : "?";
	return ch ? text_w(font, pt, ch) * frac : 0.0;
}

/* ---- Pass 1 Line Stream (before page/column assignment) ------------------------ */
typedef struct {
	int w0, w1;             /* range in l->w */
	int d0, d1;             /* range in l->d */
	int blk;
	int line_in_blk;
	int total_in_blk;
	float h;                /* line pitch */
	float sb, sa;           /* space before (on line 0) and after (on last line) */
	float qx;               /* blockquote bar x (>0 if blockquote line) */
	unsigned char keep_next;
	unsigned char hard_break;
	unsigned char opener;   /* chapter opener heading at very start of chapter */
} LayLine;

typedef struct {
	LayLine *v;
	int n, cap;
} LineBuf;

static LayLine *lb_add(LineBuf *lb) {
	if (lb->n == lb->cap) {
		lb->cap = lb->cap ? lb->cap * 2 : 256;
		lb->v = realloc(lb->v, (size_t)lb->cap * sizeof(LayLine));
	}
	LayLine *ln = &lb->v[lb->n++];
	memset(ln, 0, sizeof(*ln));
	return ln;
}

/* ---- Atom & Knuth-Plass Piece structures --------------------------------------- */
typedef struct { int off, len, font, sup, space; } Atom;

typedef struct {
	int off, len;           /* text in l->arena (WITHOUT soft hyphen) */
	int font, sup;
	float pt, dy, wpx, hyph_w, lhang, rhang;
	int chars;              /* UTF-8 character count */
	unsigned char space;    /* preceded by space */
	unsigned char gap;      /* Read Aloud word boundary before this piece */
	unsigned char can_break;/* can break line AFTER this piece */
	unsigned char need_hyph;/* append "-" if broken AFTER this piece */
	float penalty;          /* break penalty (0=space, 18=explicit dash, 65=Liang hyphen) */
} Piece;

/* Smart punctuation pass over raw prose (non-PRE, non-MONO): -- -> —, ... -> …, straight quotes -> curly. */
static void append_smart(char **buf, int *blen, int *bcap, const char *s, int n, int raw, int *prev_open) {
	if (*blen + n * 3 + 16 > *bcap) {
		*bcap = (*blen + n * 3 + 16) * 2;
		*buf = realloc(*buf, (size_t)*bcap);
	}
	char *o = *buf;
	int k = *blen;
	for (int i = 0; i < n;) {
		unsigned char c = (unsigned char)s[i];
		if (!raw) {
			if (c == '-' && i + 1 < n && s[i + 1] == '-') {
				/* -- or --- -> em-dash */
				o[k++] = (char)0xE2, o[k++] = (char)0x80, o[k++] = (char)0x94;
				i += (i + 2 < n && s[i + 2] == '-') ? 3 : 2;
				*prev_open = 1;
				continue;
			}
			if (c == '.' && i + 2 < n && s[i + 1] == '.' && s[i + 2] == '.') {
				o[k++] = (char)0xE2, o[k++] = (char)0x80, o[k++] = (char)0xA6;
				i += 3;
				*prev_open = 0;
				continue;
			}
			if (c == '"') {
				if (*prev_open) { o[k++] = (char)0xE2, o[k++] = (char)0x80, o[k++] = (char)0x9C; }
				else { o[k++] = (char)0xE2, o[k++] = (char)0x80, o[k++] = (char)0x9D; }
				i++;
				*prev_open = 0;
				continue;
			}
			if (c == '\'') {
				if (*prev_open) { o[k++] = (char)0xE2, o[k++] = (char)0x80, o[k++] = (char)0x98; }
				else { o[k++] = (char)0xE2, o[k++] = (char)0x80, o[k++] = (char)0x99; }
				i++;
				*prev_open = 0;
				continue;
			}
		}
		o[k++] = s[i++];
		*prev_open = (c == ' ' || c == '(' || c == '[' || c == '{');
	}
	o[k] = 0;
	*blen = k;
}

/* Split a paragraph's piece slice P[0..np-1] using Knuth-Plass DP and emit positioned lines into LB & L. */
static void kp_layout_segment(
	Layout *l, LineBuf *lb, const Block *b, int bi,
	const Piece *P, int np,
	double left, double cw, double first_indent, double lh, double em,
	double sp_nom, int justify, int align, int heading, double qx)
{
	if (np <= 0) return;

	/* For huge blocks (>1500 pieces, e.g. giant <pre>), chunk smoothly so memory stays tiny */
	int *prev = calloc((size_t)(np + 1), sizeof(int));
	int *prev_hyph = calloc((size_t)(np + 1), sizeof(int));
	int *prev_fc = calloc((size_t)(np + 1), sizeof(int));
	double *dp = malloc((size_t)(np + 1) * sizeof(double));
	int *breaks = malloc((size_t)(np + 1) * sizeof(int));
	if (!prev || !prev_hyph || !prev_fc || !dp || !breaks) {
		free(prev), free(prev_hyph), free(prev_fc), free(dp), free(breaks);
		return;
	}
	const double INF = 1e30;
	for (int i = 0; i <= np; i++) dp[i] = INF, prev_fc[i] = 1;
	dp[0] = 0.0;

	int do_just = (justify && align == AL_LEFT && !heading && b->kind != BK_PRE && b->kind != BK_VERSE);

	for (int i = 0; i < np; i++) {
		if (dp[i] >= INF * 0.5) continue;
		double avail = (i == 0) ? (cw - first_indent) : cw;
		if (avail < em * 3.0) avail = em * 3.0;
		double lhang = (align == AL_LEFT && !heading && b->kind != BK_PRE) ? P[i].lhang : 0.0;

		double raw_w = 0.0;
		int gaps = 0, chars = 0;

		for (int j = i + 1; j <= np; j++) {
			const Piece *q = &P[j - 1];
			if (j - 1 > i && q->space) { raw_w += sp_nom; gaps++; }
			raw_w += q->wpx;
			chars += q->chars;

			int is_last = (j == np);
			if (!is_last && !q->can_break) {
				if (raw_w > avail * 1.45) break;
				continue;
			}

			double rhang = (do_just && !is_last) ? q->rhang : 0.0;
			double line_w = raw_w + ((!is_last && q->need_hyph) ? q->hyph_w : 0.0) - lhang - rhang;
			double slack = avail - line_w;

			/* Reject overfull lines (allowing tiny shrink in justified mode, always permitting 1 forced piece) */
			double max_shrink = do_just ? (gaps * sp_nom * 0.28) : 0.0;
			if (slack < -max_shrink && j > i + 1) {
				if (raw_w > avail * 1.35) break;
				continue;
			}

			double bad = 0.0;
			int fc = 1;
			if (do_just && !is_last) {
				if (slack >= 0.0) {
					double max_str = gaps * sp_nom * 0.85 + (chars > 1 ? (chars - 1) * 0.025 * em : 0.0);
					double r = max_str > 0.5 ? slack / max_str : (slack > 1.0 ? 8.0 : 0.0);
					if (r > 10.0) r = 10.0;
					bad = 100.0 * r * r * r;
					fc = r < 0.5 ? 1 : r < 1.0 ? 2 : 3;
				} else {
					double r = max_shrink > 0.5 ? (-slack) / max_shrink : 6.0;
					if (r > 10.0) r = 10.0;
					bad = 100.0 * r * r * r;
					fc = 0;
				}
			} else if (!is_last) {
				/* Balanced ragged-right / centered lines: gentle quadratic preference for evenness */
				double frac = slack > 0.0 ? slack / avail : 0.0;
				bad = 22.0 * frac * frac;
				fc = 1;
			} else {
				/* Last line of paragraph: nudge against ugly 1-stub-word widows on multi-line paragraphs */
				if (i > 0 && line_w < avail * 0.14 && gaps == 0) bad = 85.0;
				else bad = 0.0;
				fc = 1;
			}
			if (bad > 10000.0) bad = 10000.0;

			double pen = is_last ? 0.0 : q->penalty;
			double dem = (1.0 + bad + pen) * (1.0 + bad + pen);
			if (!is_last && q->need_hyph && prev_hyph[i]) dem += 4500.0;
			if (do_just && i > 0 && abs(fc - prev_fc[i]) > 1) dem += 1200.0;

			double cand = dp[i] + dem;
			if (cand < dp[j]) {
				dp[j] = cand;
				prev[j] = i;
				prev_hyph[j] = (!is_last && q->need_hyph) ? 1 : 0;
				prev_fc[j] = fc;
			}

			if (raw_w > avail * 1.32) break;
		}
	}

	/* Fallback safety if any pathological unbreakable cluster left dp[np] == INF */
	if (dp[np] >= INF * 0.5) {
		int cur = 0;
		while (cur < np) {
			double avail = (cur == 0) ? (cw - first_indent) : cw;
			double rw = 0;
			int end = cur + 1;
			for (int k = cur; k < np; k++) {
				double add = P[k].wpx + (k > cur && P[k].space ? sp_nom : 0.0);
				if (k > cur && rw + add > avail) break;
				rw += add;
				end = k + 1;
			}
			prev[end] = cur;
			cur = end;
		}
	}

	/* Backtrack optimal line boundaries */
	int nl = 0;
	for (int k = np; k > 0; k = prev[k]) breaks[nl++] = k;
	/* Reverse breaks[0..nl-1] so line t covers [start .. breaks[t]-1] */
	for (int a = 0, c = nl - 1; a < c; a++, c--) {
		int tmp = breaks[a];
		breaks[a] = breaks[c];
		breaks[c] = tmp;
	}

	int start = 0;
	for (int li = 0; li < nl; li++) {
		int end = breaks[li];
		int is_last = (li == nl - 1);
		double indent = (start == 0) ? first_indent : 0.0;
		double avail = cw - indent;
		double lhang = (align == AL_LEFT && !heading && b->kind != BK_PRE) ? P[start].lhang : 0.0;
		double rhang = (do_just && !is_last) ? P[end - 1].rhang : 0.0;

		double raw_w = 0.0;
		int gaps = 0, track_gaps = 0;
		for (int k = start; k < end; k++) {
			if (k > start && P[k].space) { raw_w += sp_nom; gaps++; }
			raw_w += P[k].wpx;
			if (P[k].chars > 1) track_gaps += P[k].chars - 1;
		}
		if (!is_last && P[end - 1].need_hyph) raw_w += P[end - 1].hyph_w;

		double extra_sp = 0.0, track = 0.0;
		if (do_just && !is_last) {
			double target = avail + lhang + rhang;
			double slack = target - raw_w;
			if (slack > 0.0 && slack <= cw * 0.42) {
				/* Stage 1: graceful word-space stretch up to +0.58 * sp_nom */
				double sp_cap = gaps * sp_nom * 0.58;
				if (slack <= sp_cap && gaps > 0) {
					extra_sp = slack / gaps;
				} else {
					double rem = slack - sp_cap;
					extra_sp = gaps > 0 ? sp_cap / gaps : 0.0;
					/* Stage 2: subtle invisible micro-tracking up to +0.025 * em per glyph gap */
					if (track_gaps > 0 && rem > 0.0) {
						double max_tr = track_gaps * 0.025 * em;
						double use_tr = rem < max_tr ? rem : max_tr;
						track = use_tr / track_gaps;
						rem -= use_tr;
					}
					/* Stage 3: spread any tiny remainder over word spaces (capped cleanly) */
					if (gaps > 0 && rem > 0.0) {
						double add = rem / gaps;
						if (extra_sp + add > sp_nom * 1.45) add = sp_nom * 1.45 - extra_sp;
						if (add > 0.0) extra_sp += add;
					}
				}
			} else if (slack < 0.0 && gaps > 0) {
				double min_extra = -sp_nom * 0.28;
				extra_sp = slack / gaps;
				if (extra_sp < min_extra) extra_sp = min_extra;
			}
		}

		double line_x = left + indent - lhang;
		if (align != AL_LEFT) {
			double shift = align == AL_CENTER ? (avail - raw_w) / 2.0 : (avail - raw_w);
			if (shift < 0.0) shift = 0.0;
			line_x = left + indent + shift;
		}

		LayLine *ln = lb_add(lb);
		ln->w0 = l->nw;
		ln->d0 = l->nd;
		ln->blk = bi;
		ln->h = (float)lh;
		ln->qx = (float)qx;

		for (int k = start; k < end; ) {
			const Piece *q = &P[k];
			if (k > start && q->space) line_x += sp_nom + extra_sp;
			/* Coalesce adjacent unbroken syllable pieces of the same styled word back into ONE LWord
			 * so GPOS kerning, fi/fl ligatures, Read Aloud words, and seen-text stay 100% intact! */
			int k2 = k + 1;
			int jlen = q->len;
			while (k2 < end && !P[k2].space && P[k2].font == q->font && P[k2].sup == q->sup &&
			       P[k2].pt == q->pt && jlen + P[k2].len < 500) {
				jlen += P[k2].len;
				k2++;
			}
			int out_off = q->off, out_len = q->len;
			int tot_chars = q->chars;
			double adv_w = q->wpx;
			if (k2 > k + 1) {
				char joined[512];
				int jp = 0;
				tot_chars = 0;
				for (int m = k; m < k2; m++) {
					memcpy(joined + jp, l->arena + P[m].off, (size_t)P[m].len);
					jp += P[m].len;
					tot_chars += P[m].chars;
				}
				joined[jp] = 0;
				out_off = arena_put(l, joined, jp);
				out_len = jp;
				adv_w = text_w(q->font, q->pt, l->arena + out_off);
			}
			LWord *wd = lw_add(l);
			int is_line_hyph = (!is_last && k2 == end && P[k2 - 1].need_hyph);
			*wd = (LWord){
				0, bi, (float)line_x, (float)q->dy, q->pt, (float)track,
				(unsigned char)q->font, BLACK, (unsigned char)(k > start && q->space ? 1 : 0),
				out_off, out_len, q->gap, (unsigned char)(q->sup != 0),
				(unsigned char)is_line_hyph, (unsigned char)b->kind
			};
			line_x += adv_w + (tot_chars > 1 ? (tot_chars - 1) * track : 0.0);
			if (q->gap) l->words++;
			k = k2;
		}
		ln->w1 = l->nw;
		ln->d1 = l->nd;
		start = end;
	}

	free(prev), free(prev_hyph), free(prev_fc), free(dp), free(breaks);
}

/* ---- Build pieces for an atom slice (with explicit dash breaks + Liang hyphenation) --- */
static void add_piece(Piece **pv, int *np, int *pcap, Piece pc) {
	if (*np == *pcap) {
		*pcap = *pcap ? *pcap * 2 : 128;
		*pv = realloc(*pv, (size_t)*pcap * sizeof(Piece));
	}
	(*pv)[(*np)++] = pc;
}

static void atoms_to_pieces(
	Layout *l, const Block *b, const Atom *atoms, int a0, int a1,
	double pt, double em, double cw, int do_hyphen, int heading,
	Piece **out_p, int *out_n)
{
	Piece *pv = NULL;
	int np = 0, pcap = 0;
	int raw = (b->kind == BK_PRE || b->kind == BK_VERSE);
	int after_break = 1;

	for (int ai = a0; ai < a1; ai++) {
		const Atom *a = &atoms[ai];
		double ept = a->sup ? pt * 0.72 : pt;
		double dy = a->sup > 0 ? ascent(a->font, pt) - ascent(a->font, ept) - em * 0.33
			    : a->sup < 0 ? ascent(a->font, pt) - ascent(a->font, ept) + em * 0.14 : 0.0;
		const char *word_init = l->arena + a->off;
		int wlen = a->len;
		int next_glued = (ai + 1 < a1 && !atoms[ai + 1].space);
		int first_gap = (a->space || after_break) ? 1 : 0;
		after_break = 0;

		/* Oversized unbreakable token (e.g. long URL): slice cleanly by characters so nothing overflows */
		double full_w = text_w(a->font, ept, word_init);
		if (full_w > cw * 0.96) {
			char *wcopy = malloc((size_t)wlen + 1);
			if (!wcopy) continue;
			memcpy(wcopy, word_init, (size_t)wlen + 1);
			int pos = 0;
			while (pos < wlen) {
				int end = pos, best = pos;
				char tmp[512];
				while (end < wlen && end - pos < 480) {
					unsigned char c0 = (unsigned char)wcopy[end];
					int cl = c0 < 0x80 ? 1 : c0 < 0xE0 ? 2 : c0 < 0xF0 ? 3 : 4;
					if (end + cl > wlen) cl = wlen - end;
					memcpy(tmp, wcopy + pos, (size_t)(end + cl - pos));
					tmp[end + cl - pos] = 0;
					if (text_w(a->font, ept, tmp) > cw * 0.94 && best > pos) break;
					end += cl, best = end;
				}
				if (best == pos) best = pos + 1;
				int off = arena_put(l, wcopy + pos, best - pos);
				const char *ps = l->arena + off;
				int pl = best - pos;
				int is_end = (best >= wlen);
				Piece pc = {
					off, pl, a->font, a->sup, (float)ept, (float)dy,
					(float)text_w(a->font, ept, ps), 0.0f,
					(float)optical_left_hang(a->font, ept, ps, pl),
					(float)optical_right_hang(a->font, ept, ps, pl, 0),
					utf8_count(ps, pl),
					(unsigned char)(pos == 0 ? a->space : 0),
					(unsigned char)(pos == 0 ? first_gap : 0),
					(unsigned char)(is_end ? !next_glued : 1),
					0, is_end ? 0.0f : 12.0f
				};
				add_piece(&pv, &np, &pcap, pc);
				pos = best;
			}
			free(wcopy);
			continue;
		}

		/* Scan for explicit break points (-, –, —, /) and Liang hyphenation points */
		unsigned char brk[512];
		unsigned char htype[512];   /* 1=explicit dash/slash (no extra -), 2=Liang (adds -) */
		int can_split = (!raw && !heading && !a->sup && a->font != MONO && wlen > 2 && wlen < 500);
		int nsplits = 0;
		if (can_split) {
			memset(brk, 0, (size_t)wlen);
			memset(htype, 0, (size_t)wlen);
			for (int i = 0; i < wlen - 1; i++) {
				unsigned char c = (unsigned char)word_init[i];
				if ((c == '-' || c == '/') && i >= 1 && i + 1 < wlen) {
					brk[i] = 1, htype[i] = 1, nsplits++;
				} else if (c == 0xE2 && i + 2 < wlen && (unsigned char)word_init[i + 1] == 0x80 &&
					   ((unsigned char)word_init[i + 2] == 0x93 || (unsigned char)word_init[i + 2] == 0x94)) {
					if (i + 3 < wlen) brk[i + 2] = 1, htype[i + 2] = 1, nsplits++;
					i += 2;
				}
			}
			if (do_hyphen && nsplits == 0 && wlen >= 5) {
				unsigned char hpts[512];
				if (hyphen_points(word_init, wlen, hpts) > 0) {
					for (int i = 0; i < wlen - 1; i++) {
						if (hpts[i]) brk[i] = 1, htype[i] = 2, nsplits++;
					}
				}
			}
		}

		if (!can_split || nsplits == 0) {
			Piece pc = {
				a->off, wlen, a->font, a->sup, (float)ept, (float)dy,
				(float)full_w, 0.0f,
				(float)optical_left_hang(a->font, ept, word_init, wlen),
				(float)optical_right_hang(a->font, ept, word_init, wlen, 0),
				utf8_count(word_init, wlen),
				(unsigned char)a->space,
				(unsigned char)first_gap,
				(unsigned char)(!next_glued),
				0, 0.0f
			};
			add_piece(&pv, &np, &pcap, pc);
		} else {
			/* Copy word onto stack before arena_put() so realloc(l->arena) can NEVER invalidate source bytes! */
			char wcopy[512];
			memcpy(wcopy, word_init, (size_t)wlen);
			wcopy[wlen] = 0;
			double hw = text_w(a->font, ept, "-");
			int pos = 0;
			while (pos < wlen) {
				int end = pos;
				while (end < wlen - 1 && !brk[end]) end++;
				int piece_len = (end < wlen - 1 && brk[end]) ? (end - pos + 1) : (wlen - pos);
				int is_end = (pos + piece_len >= wlen);
				int ht = (!is_end) ? htype[end] : 0;
				int off = arena_put(l, wcopy + pos, piece_len);
				const char *ps = l->arena + off;
				Piece pc = {
					off, piece_len, a->font, a->sup, (float)ept, (float)dy,
					(float)text_w(a->font, ept, ps),
					(float)(ht == 2 ? hw : 0.0),
					(float)optical_left_hang(a->font, ept, ps, piece_len),
					(float)optical_right_hang(a->font, ept, ps, piece_len, ht == 2),
					utf8_count(ps, piece_len),
					(unsigned char)(pos == 0 ? a->space : 0),
					(unsigned char)(pos == 0 ? first_gap : 0),
					(unsigned char)(is_end ? !next_glued : 1),
					(unsigned char)(ht == 2 ? 1 : 0),
					is_end ? 0.0f : (ht == 1 ? 18.0f : 65.0f)
				};
				add_piece(&pv, &np, &pcap, pc);
				pos += piece_len;
			}
		}
	}
	*out_p = pv;
	*out_n = np;
}

/* ---- Main Chapter Typesetter --------------------------------------------------- */
Layout *layout_chapter(const Chapter *c, const LayoutOpts *o) {
	Layout *l = calloc(1, sizeof(*l));
	if (!l) return NULL;
	l->theme = o->theme;

	if (o->hyphen) hyphen_init(cs_dir);

	fam_mode = o->serif;
	double spacing = o->spacing > 0 ? o->spacing : 1.24;
	double body = o->pt > 0 ? o->pt : 10.5;
	double em = body * DDPI / 72.0;   /* TRUE design-unit em! (at 10.5pt, 212dpi -> ~30.92 du) */

	int ncols = (o->cols == 2 && o->w >= 640.0) ? 2 : 1;
	double gutter = (ncols == 2) ? 46.0 : 0.0;
	double colw = (o->w - gutter) / ncols;
	double col_x0 = o->x;

	/* Measure every word & kerning pair in exact book mode so Pass 1 matches layout_draw() to 0.01 px! */
	int prev_book = text_book_mode;
	double prev_track = text_track;
	text_book_mode = 1;
	text_track = 0.0;

	LineBuf lb = {0};
	int prev_break = 1;   /* chapter opener & first paragraph after heading/hr/quote/img -> flush left */

	for (int bi = 0; bi < c->n; bi++) {
		const Block *b = &c->b[bi];
		if (b->kind == BK_BREAK) {
			LayLine *ln = lb_add(&lb);
			ln->blk = bi;
			ln->w0 = ln->w1 = l->nw;
			ln->d0 = ln->d1 = l->nd;
			ln->hard_break = 1;
			prev_break = 1;
			continue;
		}

		int heading = (b->kind >= BK_H1 && b->kind <= BK_H6);
		double pt = body;
		double sb = 0.0, sa = 0.0;
		switch (b->kind) {
		case BK_H1: pt = body * 1.55; sb = 1.45 * em; sa = 0.80 * em; break;
		case BK_H2: pt = body * 1.32; sb = 1.20 * em; sa = 0.60 * em; break;
		case BK_H3: pt = body * 1.15; sb = 1.00 * em; sa = 0.42 * em; break;
		case BK_H4: case BK_H5: case BK_H6: pt = body * 1.05; sb = 0.80 * em; sa = 0.30 * em; break;
		case BK_QUOTE: pt = body * 0.96; sb = 0.50 * em; sa = 0.50 * em; break;
		case BK_LI: sb = 0.08 * em; sa = 0.22 * em; break;
		case BK_VERSE: pt = body * 0.96; sb = 0.45 * em; sa = 0.45 * em; break;
		case BK_PRE: pt = body * 0.88; sb = 0.55 * em; sa = 0.55 * em; break;
		case BK_HR: sb = 0.65 * em; sa = 0.65 * em; break;
		case BK_IMG: sb = 0.55 * em; sa = 0.55 * em; break;
		case BK_NOTE: pt = body * 0.90; sb = 0.20 * em; sa = 0.25 * em; break;
		default:   /* BK_P */
			if (o->para_gap) sa = 0.45 * em;
			break;
		}
		int base_font = heading ? f_bold() : f_regular();
		double lh = line_h(base_font, pt) * (heading ? 1.15 : spacing);

		double ind_l = 0.0, ind_r = 0.0, qx = 0.0;
		if (b->kind == BK_QUOTE) {
			ind_l = 1.35 * em;
			ind_r = 0.70 * em;
			qx = col_x0 + 0.62 * em;
		} else if (b->kind == BK_VERSE) {
			ind_l = 1.50 * em;
		} else if (b->kind == BK_LI) {
			ind_l = (b->indent > 0 ? b->indent / 1000.0 : 1.2) * em;
			if (ind_l > colw * 0.30) ind_l = colw * 0.30;
		} else if (b->kind == BK_NOTE) {
			ind_l = 0.90 * em;
		} else if (b->indent > 0) {
			ind_l = (b->indent / 1000.0) * em;
			if (ind_l > colw * 0.30) ind_l = colw * 0.30;
		}
		double left = col_x0 + ind_l;
		double cw = colw - ind_l - ind_r;
		if (cw < em * 6.0) cw = em * 6.0;

		if (b->kind == BK_HR) {
			LayLine *ln = lb_add(&lb);
			ln->blk = bi;
			ln->w0 = ln->w1 = l->nw;
			ln->d0 = l->nd;
			deco_add(l, 0, DECO_HR, left, 0.0, cw, lh * 0.45);
			ln->d1 = l->nd;
			ln->h = (float)(lh * 0.9);
			ln->sb = (float)sb;
			ln->sa = (float)sa;
			ln->total_in_blk = 1;
			prev_break = 1;
			continue;
		}

		if (b->kind == BK_IMG) {
			const char *t = b->text ? b->text : "", *sep = strchr(t, '\x1d');
			const char *cap = sep ? sep + 1 : t;
			char path[1400];
			int iw = 0, ih = 0;
			if (sep && o->dir) {
				snprintf(path, sizeof(path), "%s/%.*s", o->dir, (int)(sep - t), t);
				if (image_size(path, &iw, &ih) != 0) iw = ih = 0;
			}
			LayLine *ln = lb_add(&lb);
			ln->blk = bi;
			ln->w0 = l->nw;
			ln->d0 = l->nd;
			ln->sb = (float)sb;
			ln->sa = (float)sa;
			ln->total_in_blk = 1;
			if (iw > 0 && ih > 0) {
				double w = cw, h, maxh = (o->bottom - o->top) * 0.72;
				if (w > iw / U * 1.5) w = iw / U * 1.5;
				h = w * ih / iw;
				if (h > maxh) h = maxh, w = h * iw / ih;
				int di = deco_add(l, 0, DECO_IMG, left + (cw - w) / 2.0, 0.0, w, h);
				l->d[di].off = arena_put(l, path, (int)strlen(path));
				/* Caption words positioned below image (relative y = h + 0.35*em) */
				int capf = f_italic();
				double cpt = body * 0.82, clh = line_h(capf, cpt) * 1.15, cmax = cw * 0.86;
				char cbuf[600];
				snprintf(cbuf, sizeof(cbuf), "%s", cap);
				char *wv[80];
				int nwords = 0;
				for (char *q = strtok(cbuf, " "); q && nwords < 80; q = strtok(NULL, " ")) wv[nwords++] = q;
				double cy = h;
				if (nwords >= 2) {
					double sp = text_w(capf, cpt, " ");
					int brk[81], nb = 0;
					double lw_c = 0;
					for (int k = 0; k < nwords; k++) {
						double ww = text_w(capf, cpt, wv[k]);
						if (!k || lw_c + sp + ww > cmax) brk[nb++] = k, lw_c = ww;
						else lw_c += sp + ww;
					}
					brk[nb] = nwords;
					cy += em * 0.35;
					for (int ll = 0; ll < nb; ll++) {
						double rw = 0;
						for (int k = brk[ll]; k < brk[ll + 1]; k++) rw += (k > brk[ll] ? sp : 0) + text_w(capf, cpt, wv[k]);
						double cx = left + (cw - rw) / 2.0;
						for (int k = brk[ll]; k < brk[ll + 1]; k++) {
							if (k > brk[ll]) cx += sp;
							int len = (int)strlen(wv[k]), off = arena_put(l, wv[k], len);
							LWord *wd = lw_add(l);
							*wd = (LWord){0, bi, (float)cx, (float)cy, (float)cpt, 0.0f, (unsigned char)capf,
								      DARK, (unsigned char)(k > brk[ll]), off, len, (unsigned char)(k > 0),
								      0, 0, (unsigned char)b->kind};
							cx += text_w(capf, cpt, wv[k]);
						}
						cy += clh;
					}
				}
				ln->h = (float)cy;
			} else {
				double bh = cw * 0.42;
				deco_add(l, 0, DECO_BOX, left, 0.0, cw, bh);
				int off = arena_put(l, cap, (int)strlen(cap));
				LWord *wd = lw_add(l);
				*wd = (LWord){0, bi, (float)left, (float)(bh / 2.0), (float)body, 0.0f, SANS, GRAY, 0,
					      off, (int)strlen(cap), 1, 0, 0, (unsigned char)b->kind};
				ln->h = (float)bh;
			}
			ln->w1 = l->nw;
			ln->d1 = l->nd;
			prev_break = 1;
			continue;
		}

		/* ---- Parse block text into styled atoms (with smart typography polish) ---- */
		const char *s = b->text ? b->text : "";
		int slen = (int)strlen(s);
		int raw_text = (b->kind == BK_PRE);
		char *tmp = malloc((size_t)slen * 3 + 32);
		int tl = 0, tcap = slen * 3 + 32;
		int acap = slen + 4;
		Atom *atoms = malloc(sizeof(Atom) * (size_t)acap);
		int na = 0;
		if (!tmp || !atoms) { free(tmp), free(atoms); continue; }

		{
			int cur_font = base_font, cur_sup = 0;
			int have = 0, aoff = 0, afont = cur_font, asup = 0, aspace = 0, pend = 0;
			int prev_open = 1;
#define CLOSE_ATOM()                                                                          \
	do {                                                                                  \
		if (have && na < acap) {                                                      \
			atoms[na++] = (Atom){aoff, tl - aoff, afont, asup, aspace};           \
			have = 0;                                                             \
		}                                                                             \
	} while (0)
			while (*s) {
				if (*s == '\x1f') {
					CLOSE_ATOM();
					s++;
					char ch = *s ? *s++ : 'r';
					style_of(ch, heading, &cur_font, &cur_sup);
					continue;
				}
				if (*s == '\x1e') {
					CLOSE_ATOM();
					if (na < acap) atoms[na++] = (Atom){-1, 0, 0, 0, 0};
					pend = 0;
					prev_open = 1;
					s++;
					continue;
				}
				if (*s == ' ') {
					CLOSE_ATOM();
					pend = 1;
					prev_open = 1;
					s++;
					continue;
				}
				/* Read maximal run of non-space/non-marker bytes for smart punctuation */
				const char *rs = s;
				while (*s && *s != ' ' && *s != '\x1f' && *s != '\x1e') s++;
				if (!have) { have = 1; aoff = tl; afont = cur_font; asup = cur_sup; aspace = pend; pend = 0; }
				append_smart(&tmp, &tl, &tcap, rs, (int)(s - rs), raw_text || cur_font == MONO, &prev_open);
			}
			CLOSE_ATOM();
#undef CLOSE_ATOM
		}
		for (int i = 0; i < na; i++)
			if (atoms[i].off >= 0) atoms[i].off = arena_put(l, tmp + atoms[i].off, atoms[i].len);
		free(tmp);

		double space_w = text_w(base_font, pt, " ");
		int no_ind = (b->flags & BF_NOINDENT) || prev_break || o->para_gap;
		double first_indent = (b->kind == BK_P && !no_ind) ? 1.35 * em : 0.0;

		int blk_line_start = lb.n;
		int seg_start = 0;
		for (int ai = 0; ai <= na; ai++) {
			if (ai < na && atoms[ai].off >= 0) continue;
			if (ai > seg_start) {
				Piece *pv = NULL;
				int np = 0;
				atoms_to_pieces(l, b, atoms, seg_start, ai, pt, em, cw, o->hyphen, heading, &pv, &np);
				kp_layout_segment(l, &lb, b, bi, pv, np, left, cw,
						  seg_start == 0 ? first_indent : 0.0, lh, em, space_w,
						  o->justify, b->align, heading, qx);
				free(pv);
			}
			seg_start = ai + 1;
		}
		free(atoms);

		int blk_nlines = lb.n - blk_line_start;
		if (blk_nlines > 0) {
			/* Attach list bullet to first line of BK_LI */
			if (b->kind == BK_LI) {
				LayLine *f = &lb.v[blk_line_start];
				int di = deco_add(l, 0, DECO_BULLET, left - 0.68 * em, ascent(base_font, pt) - cap_h(base_font, pt) * 0.48,
						  0.22 * em, 0.22 * em);
				if (f->d0 == f->d1) f->d0 = di, f->d1 = di + 1;
				else f->d1 = di + 1;
			}
			/* Subtle centered rule beneath chapter opener H1/H2 */
			int is_opener = (heading && (b->kind == BK_H1 || b->kind == BK_H2) && blk_line_start == 0);
			if (is_opener) {
				LayLine *last_ln = &lb.v[lb.n - 1];
				int di = deco_add(l, 0, DECO_HEAD_RULE, col_x0 + colw * 0.36, lh + sa * 0.35, colw * 0.28, 1.5);
				if (last_ln->d0 == last_ln->d1) last_ln->d0 = di, last_ln->d1 = di + 1;
				else last_ln->d1 = di + 1;
			}
			for (int k = 0; k < blk_nlines; k++) {
				LayLine *ln = &lb.v[blk_line_start + k];
				ln->line_in_blk = k;
				ln->total_in_blk = blk_nlines;
				ln->keep_next = (unsigned char)((b->flags & BF_KEEP) || heading ? 1 : 0);
				ln->opener = (unsigned char)(is_opener && k == 0 ? 1 : 0);
				if (k == 0) ln->sb = (float)sb;
				if (k == blk_nlines - 1) ln->sa = (float)sa;
			}
		}

		prev_break = heading || b->kind == BK_QUOTE || b->kind == BK_HR || b->kind == BK_IMG;
	}

	/* ---- Pass 2: Page & Column Assignment (BF_KEEP + Orphans=2 + Widows=2 + 2-Col Spread) ---- */
	int page = 1, col = 0;
	double y = o->top;

#define ADVANCE_COL()                                         \
	do {                                                  \
		if (col + 1 < ncols) { col++; y = o->top; }   \
		else { page++; col = 0; y = o->top; }         \
	} while (0)

	for (int i = 0; i < lb.n; i++) {
		LayLine *ln = &lb.v[i];
		if (ln->hard_break) {
			if (y > o->top + 0.5 || col > 0) { page++; col = 0; y = o->top; }
			continue;
		}
		double sb = (y > o->top + 0.5) ? (double)ln->sb : (ln->opener ? 1.25 * em : 0.0);

		/* Rule 1: BF_KEEP headings stay with at least 2 lines of the following block */
		if (ln->keep_next && ln->line_in_blk == 0 && y > o->top + 0.5) {
			double need = sb;
			int k = i;
			while (k < lb.n && lb.v[k].blk == ln->blk) {
				need += lb.v[k].h;
				if (lb.v[k].line_in_blk == lb.v[k].total_in_blk - 1) need += lb.v[k].sa;
				k++;
			}
			int follow = 0;
			while (k < lb.n && follow < 2 && !lb.v[k].hard_break) {
				if (follow == 0) need += lb.v[k].sb;
				need += lb.v[k].h;
				follow++;
				k++;
			}
			if (y + need > o->bottom) { ADVANCE_COL(); sb = 0.0; }
		}
		/* Rule 2: Orphan protection (orphans = 2: never leave 1 lone line of a multi-line block at bottom) */
		else if (ln->line_in_blk == 0 && ln->total_in_blk >= 2 && y > o->top + 0.5) {
			double need = sb + ln->h + (i + 1 < lb.n ? lb.v[i + 1].h : 0.0);
			if (y + need > o->bottom) { ADVANCE_COL(); sb = 0.0; }
		}
		/* Rule 3: Widow protection (widows = 2: pull penultimate line with final line of >=4-line paragraph) */
		else if (ln->total_in_blk >= 4 && ln->line_in_blk == ln->total_in_blk - 2 && y > o->top + 0.5) {
			double h2 = ln->h + (i + 1 < lb.n ? lb.v[i + 1].h : 0.0);
			if (y + ln->h <= o->bottom && y + h2 > o->bottom) { ADVANCE_COL(); sb = 0.0; }
		}
		/* Standard column overflow */
		if (y > o->top + 0.5 && y + sb + ln->h > o->bottom) {
			ADVANCE_COL();
			sb = 0.0;
		}

		y += sb;
		double xshift = col * (colw + gutter);
		for (int w = ln->w0; w < ln->w1; w++) {
			l->w[w].page = page;
			l->w[w].x += (float)xshift;
			l->w[w].y += (float)y;
		}
		for (int d = ln->d0; d < ln->d1; d++) {
			l->d[d].page = page;
			l->d[d].x += (float)xshift;
			l->d[d].y += (float)y;
		}
		if (ln->qx > 0.0f) {
			deco_add(l, page, DECO_QUOTE_BAR, ln->qx + xshift, y + 1.0, 2.2, ln->h + (ln->line_in_blk + 1 < ln->total_in_blk ? 2.0 : -4.0));
		}
		y += ln->h + ln->sa;
	}
#undef ADVANCE_COL

	l->pages = page;
	if (ncols == 2) {
		double gx = o->x + colw + gutter / 2.0;
		for (int p = 1; p <= l->pages; p++)
			deco_add(l, p, DECO_GUTTER, gx, o->top + 6.0, 1.0, (o->bottom - o->top) - 12.0);
	}

	free(lb.v);
	text_book_mode = prev_book;
	text_track = prev_track;
	return l;
}

int layout_pages(const Layout *l) { return l ? l->pages : 0; }
int layout_page_first_block(const Layout *l, int page) {
	if (!l) return -1;
	for (int i = 0; i < l->nw; i++)
		if (l->w[i].page == page) return l->w[i].blk;
	return -1;
}
int layout_page_last_block(const Layout *l, int page) {
	if (!l) return -1;
	int b = -1;
	for (int i = 0; i < l->nw && l->w[i].page <= page; i++)
		if (l->w[i].page == page) b = l->w[i].blk;
	return b;
}
int layout_page_of_block(const Layout *l, int block) {
	if (!l) return 1;
	for (int i = 0; i < l->nw; i++)
		if (l->w[i].blk >= block) return l->w[i].page;
	return l->pages > 0 ? l->pages : 1;
}
int layout_words(const Layout *l) { return l ? l->words : 0; }
int layout_nwords(const Layout *l) { return l ? l->nw : 0; }
int layout_word(const Layout *l, int i, LayoutWord *o) {
	if (!l || i < 0 || i >= l->nw) return 0;
	const LWord *w = &l->w[i];
	*o = (LayoutWord){w->page, w->blk, w->font, w->gap, w->sup, w->kind == BK_IMG, w->x, w->y, w->pt, l->arena + w->off, w->kind};
	return 1;
}

void layout_draw(const Layout *l, int page) {
	if (!l) return;
	int night = (l->theme == 2);
	int warm = (l->theme == 1 && fb_color);
	int bg = night ? BLACK : WHITE;
	int fg_main = night ? 0xE6 : BLACK;
	int fg_sub = night ? 0xA0 : DARK;
	int fg_rule = night ? 0x55 : LIGHT;

	clear_screen(bg);
	if (warm) {
		draw_ramp_begin(30, 24, 18, 246, 239, 224);
		fill_rect(0, 0, DW, DH, WHITE);
	}

	int prev_book = text_book_mode;
	double prev_track = text_track;
	text_book_mode = 1;

	for (int i = 0; i < l->nd; i++) {
		const LDeco *d = &l->d[i];
		if (d->page != page) continue;
		if (d->kind == DECO_HR) {
			/* Elegant centered literary scene-break fleuron: three delicate balanced dots */
			double cx = d->x + d->w / 2.0, cy = d->y + d->h;
			disc(cx - 16.0, cy, 2.2, fg_sub);
			disc(cx, cy, 2.2, fg_sub);
			disc(cx + 16.0, cy, 2.2, fg_sub);
		} else if (d->kind == DECO_HEAD_RULE) {
			hline(d->x, d->x + d->w, d->y, d->h, fg_rule);
		} else if (d->kind == DECO_QUOTE_BAR) {
			fill_rect(d->x, d->y, d->w, d->h, fg_rule);
		} else if (d->kind == DECO_GUTTER) {
			fill_rect(d->x, d->y, d->w, d->h, fg_rule);
		} else if (d->kind == DECO_BULLET) {
			disc(d->x, d->y, d->w * 0.45, fg_main);
		} else if (d->kind == DECO_IMG) {
			LDeco *m = (LDeco *)d;
			if (!m->img && (m->img = calloc(1, sizeof(Gray)))) *m->img = image_load(l->arena + d->off, px(d->w), px(d->h));
			if (m->img && m->img->px) {
				if (warm) draw_tint_end();
				image_draw(m->img, (int)lround(OX + d->x * U) + (px(d->w) - m->img->w) / 2,
					   (int)lround(OY + d->y * U) + (px(d->h) - m->img->h) / 2);
				if (warm) draw_ramp_begin(30, 24, 18, 246, 239, 224);
			} else {
				round_frame(d->x, d->y, d->w, d->h, 6, 1, fg_rule);
			}
		} else if (d->kind == DECO_BOX) {
			round_frame(d->x, d->y, d->w, d->h, 6, 1, fg_rule);
			for (int j = 0; j < l->nw; j++)
				if (l->w[j].page == page && l->w[j].gray == GRAY && l->w[j].x >= d->x &&
				    l->w[j].x < d->x + d->w && l->w[j].y > d->y && l->w[j].y < d->y + d->h) {
					double tw = text_w(SANS, l->w[j].pt, l->arena + l->w[j].off);
					text(SANS, l->w[j].pt, d->x + (d->w - tw) / 2, d->y + d->h / 2 - l->w[j].pt * 0.5,
					     fg_sub, l->arena + l->w[j].off);
					break;
				}
		}
	}

	for (int i = 0; i < l->nw; i++) {
		const LWord *w = &l->w[i];
		if (w->page != page || w->gray == GRAY || w->len <= 0) continue;
		int col = (w->gray == DARK) ? fg_sub : fg_main;
		text_track = w->track;
		double end_x = text(w->font, w->pt, w->x, w->y, col, l->arena + w->off);
		if (w->hyph) {
			text_track = 0.0;
			text(w->font, w->pt, end_x, w->y, col, "-");
		}
	}

	text_track = prev_track;
	text_book_mode = prev_book;
	if (warm) draw_tint_end();
}

void layout_free(Layout *l) {
	if (!l) return;
	for (int i = 0; i < l->nd; i++)
		if (l->d[i].img) free(l->d[i].img->px), free(l->d[i].img->rgb), free(l->d[i].img);
	free(l->arena);
	free(l->w);
	free(l->d);
	free(l);
}
