/*
 * layout.c — the first, greedy typesetting pass: turn a chapter's blocks into
 * positioned words per page. One face per run (regular/bold/mono; italic and
 * Knuth–Plass are phase 4). Left/centre/right and simple justification are done
 * here; drawing is render.c. See docs/proposal-reader.md §3 and
 * docs/understanding-ereaders.md §4.2.
 */
#include "reader.h"
#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	int page, blk;
	float x, y, pt;
	unsigned char font, gray, space;
	int off, len;
	unsigned char gap, sup;   /* gap: a space (or a hard break) before it in the text, wherever the line broke
				   * (space: only one drawn on its line); sup: a super/subscript. For listening (layout_word) */
	unsigned char kind;       /* its block's kind (BK_*): Listen's Expressive reads headings slower */
} LWord;

enum { DECO_HR, DECO_BOX, DECO_BULLET, DECO_IMG };
typedef struct { int page, kind; float x, y, w, h; int off; Gray *img; } LDeco;   /* off: DECO_IMG's file (arena); img: loaded on first draw */

struct Layout {
	char *arena;
	int alen, acap;
	LWord *w;
	int nw, cw;
	LDeco *d;
	int nd, cd;
	int pages, words;
};

static int arena_put(Layout *l, const char *s, int n) {
	if (l->alen + n + 2 > l->acap) { l->acap = (l->alen + n + 2) * 2 + 256; l->arena = realloc(l->arena, l->acap); }
	int off = l->alen;
	memcpy(l->arena + off, s, n);
	l->arena[off + n] = 0;
	l->alen = off + n + 1;   /* keep the NUL: the next atom must not overwrite it */
	return off;
}
static LWord *lw_add(Layout *l) {
	if (l->nw == l->cw) { l->cw = l->cw ? l->cw * 2 : 256; l->w = realloc(l->w, l->cw * sizeof(LWord)); }
	return &l->w[l->nw++];
}
static void deco_add(Layout *l, int page, int kind, double x, double y, double w, double h) {
	if (l->nd == l->cd) { l->cd = l->cd ? l->cd * 2 : 64; l->d = realloc(l->d, l->cd * sizeof(LDeco)); }
	l->d[l->nd++] = (LDeco){page, kind, (float)x, (float)y, (float)w, (float)h, -1, NULL};
}

static int fam_serif;   /* the family of the chapter being laid out */
static int f_regular(void) { return fam_serif ? SERIF : SANS; }
static void style_of(char c, int *font, int *sup) {
	switch (c) {
	case 'b': *font = fam_serif ? SERIF_B : BOLD, *sup = 0; break;
	case 'i': *font = fam_serif ? SERIF_I : SANS_I, *sup = 0; break;
	case 'm': *font = MONO, *sup = 0; break;
	case 's': *font = f_regular(), *sup = 1; break;
	case 'u': *font = f_regular(), *sup = -1; break;
	default: *font = f_regular(), *sup = 0; break;
	}
}

typedef struct { int off, len, font, sup, space; } Atom;

/* distribute the leftover space of a full justified line over its gaps */
static void justify_line(Layout *l, int start, double left, double cw, double line_x) {
	int gaps = 0;
	for (int i = start + 1; i < l->nw; i++) if (l->w[i].space) gaps++;
	if (gaps < 1) return;
	double leftover = (left + cw) - line_x;
	if (leftover <= 0 || leftover > cw * 0.35) return;
	double extra = leftover / gaps, shift = 0;
	for (int i = start + 1; i < l->nw; i++) {
		if (l->w[i].space) shift += extra;
		l->w[i].x += (float)shift;
	}
}

static void align_line(Layout *l, int start, double left, double cw, double line_x, int align) {
	if (align == AL_LEFT) return;
	double used = line_x - left;
	double shift = align == AL_CENTER ? (cw - used) / 2 : cw - used;
	if (shift < 0) shift = 0;
	for (int i = start; i < l->nw; i++) l->w[i].x += (float)shift;
}

Layout *layout_chapter(const Chapter *c, const LayoutOpts *o) {
	Layout *l = calloc(1, sizeof(*l));
	fam_serif = o->serif;
	double spacing = o->spacing > 0 ? o->spacing : 1.18;
	double body = o->pt;
	double colw = o->w;
	int page = 1;
	double y = o->top;

	for (int bi = 0; bi < c->n; bi++) {
		const Block *b = &c->b[bi];
		if (b->kind == BK_BREAK) { page++; y = o->top; continue; }

		double pt = body;
		switch (b->kind) {
		case BK_H1: pt = body * 1.9; break;
		case BK_H2: pt = body * 1.55; break;
		case BK_H3: pt = body * 1.3; break;
		case BK_H4: pt = body * 1.15; break;
		case BK_H5: case BK_H6: pt = body * 1.05; break;
		case BK_PRE: pt = body * 0.92; break;
		case BK_NOTE: pt = body * 0.92; break;
		default: break;
		}
		double lh = line_h(f_regular(), pt) * spacing;
		double left = o->x + b->indent / 1000.0 * body;
		double cw = colw - (left - o->x);
		if (cw < body * 4) cw = body * 4;
		double sb = b->space_before / 1000.0 * body;
		double sa = b->space_after / 1000.0 * body;
		if (y > o->top + 0.5) y += sb;

		if (b->kind == BK_HR) {
			deco_add(l, page, DECO_HR, left, y + lh * 0.4, cw, 1.5);
			y += lh + sa;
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
			if (iw > 0 && ih > 0) {   /* the picture, fitted to the column (at most 3/4 of the page), its caption under it */
				double w = cw, h, maxh = (o->bottom - o->top) * 0.75;
				if (w > iw / U * 1.5) w = iw / U * 1.5;   /* (a small ornament stays small) */
				h = w * ih / iw;
				if (h > maxh) h = maxh, w = h * iw / ih;
				/* the caption, when it says something (two words or more: not "Cover", "image"), in lines */
				int capf = fam_serif ? SERIF_I : SANS_I;
				double cpt = body * 0.82, clh = line_h(capf, cpt) * 1.15, cmax = cw * 0.86;
				int lines = 0, nwords = 0;
				char cbuf[600];
				snprintf(cbuf, sizeof(cbuf), "%s", cap);
				char *wv[80];
				for (char *q = strtok(cbuf, " "); q && nwords < 80; q = strtok(NULL, " ")) wv[nwords++] = q;
				int brk[81], nb = 0;   /* each line's first word */
				if (nwords >= 2) {
					double lw = 0, sp = text_w(capf, cpt, " ");
					for (int k = 0; k < nwords; k++) {
						double ww = text_w(capf, cpt, wv[k]);
						if (!k || lw + sp + ww > cmax) brk[nb++] = k, lw = ww;
						else lw += sp + ww;
					}
					lines = nb;
				}
				brk[nb] = nwords;
				double caph = lines ? body * 0.5 + lines * clh : 0;
				if (y > o->top + 0.5 && y + h + caph > o->bottom) { page++; y = o->top; }
				deco_add(l, page, DECO_IMG, left + (cw - w) / 2, y, w, h);
				l->d[l->nd - 1].off = arena_put(l, path, (int)strlen(path));
				y += h + (lines ? body * 0.5 : 0);
				double sp = text_w(capf, cpt, " ");
				for (int ln = 0; ln < lines; ln++) {
					double lw = 0;
					for (int k = brk[ln]; k < brk[ln + 1]; k++) lw += (k > brk[ln] ? sp : 0) + text_w(capf, cpt, wv[k]);
					double x = left + (cw - lw) / 2;
					for (int k = brk[ln]; k < brk[ln + 1]; k++) {
						if (k > brk[ln]) x += sp;
						int len = (int)strlen(wv[k]), off = arena_put(l, wv[k], len);
						LWord *wd = lw_add(l);
						*wd = (LWord){page, bi, (float)x, (float)y, (float)cpt, (unsigned char)capf, DARK, k > brk[ln], off, len,
							      k > 0, 0, (unsigned char)b->kind};
						x += text_w(capf, cpt, wv[k]);
					}
					y += clh;
				}
				y += sa;
				continue;
			}
			double bh = cw * 0.5;
			if (y + bh > o->bottom) { page++; y = o->top; }
			deco_add(l, page, DECO_BOX, left, y, cw, bh);
			int off = arena_put(l, cap, (int)strlen(cap));
			LWord *wd = lw_add(l);
			*wd = (LWord){page, bi, (float)left, (float)(y + bh / 2), (float)body, SANS, GRAY, 0, off,
				      (int)strlen(cap), 1, 0, (unsigned char)b->kind};
			y += bh + sa;
			continue;
		}

		/* ---- block text → atoms (word-sized runs, one style each) ---- */
		const char *s = b->text ? b->text : "";
		int slen = (int)strlen(s);
		char *tmp = malloc(slen + 1);
		int tl = 0;
		/* (an atom is at least a byte of the text: slen + 2 hold them all. A fixed 4096 until 2026-11-15: a longer block,
		 * a long <pre>, lost its rest) */
		int acap = slen + 2;
		Atom *atoms = malloc(sizeof(Atom) * (size_t)acap);
		int na = 0;
		if (!atoms) acap = 0;
		{
			int cur_font = f_regular(), cur_sup = 0;
			int have = 0, aoff = 0, afont = cur_font, asup = 0, aspace = 0, pend = 0;
#define CLOSE_ATOM()                                                                                       \
	do {                                                                                                \
		if (have && na < acap) {                                                                     \
			atoms[na++] = (Atom){aoff, tl - aoff, afont, asup, aspace};                          \
			have = 0;                                                                            \
		}                                                                                            \
	} while (0)
			while (*s) {
				if (*s == '\x1f') {
					CLOSE_ATOM();
					s++;
					char ch = *s ? *s++ : 'r';
					style_of(ch, &cur_font, &cur_sup);
					continue;
				}
				if (*s == '\x1e') {
					CLOSE_ATOM();
					if (na < acap) atoms[na++] = (Atom){-1, 0, 0, 0, 0};
					pend = 0;
					s++;
					continue;
				}
				if (*s == ' ') {
					CLOSE_ATOM();
					pend = 1;
					s++;
					continue;
				}
				const char *cs = s;
				unsigned char ch = (unsigned char)*s;
				int cl = ch < 0x80 ? 1 : ch < 0xE0 ? 2 : ch < 0xF0 ? 3 : 4;
				for (int k = 1; k < cl; k++) if (((unsigned char)s[k] & 0xC0) != 0x80) { cl = k; break; }
				if (!have) { have = 1; aoff = tl; afont = cur_font; asup = cur_sup; aspace = pend; pend = 0; }
				memcpy(tmp + tl, cs, cl);
				tl += cl;
				s += cl;
			}
			CLOSE_ATOM();
#undef CLOSE_ATOM
		}
		for (int i = 0; i < na; i++)
			if (atoms[i].off >= 0) atoms[i].off = arena_put(l, tmp + atoms[i].off, atoms[i].len);
		free(tmp);
		(void)tl;

		double space_w = text_w(f_regular(), pt, " ");
		int line_start = l->nw;
		int line_has = 0;
		double first_indent = (b->kind == BK_P && !(b->flags & BF_NOINDENT)) ? body * 1.2 : 0;
		double line_x = left + first_indent;
		if (b->kind == BK_LI) deco_add(l, page, DECO_BULLET, left - body * 0.75, y, body * 0.5, body * 0.5);

		int after_break = 1;   /* (a block's first word, and a word after a hard break, are separate words) */
		for (int ai = 0; ai < na; ai++) {
			Atom *a = &atoms[ai];
			if (a->off < 0) {   /* hard line break (the line before it isn't stretched) */
				after_break = 1;
				if (line_has) {
					if (b->align != AL_LEFT) align_line(l, line_start, left, cw, line_x, b->align);
					y += lh;
					if (y + lh > o->bottom) { page++; y = o->top; }
				}
				line_has = 0;
				line_x = left;
				line_start = l->nw;
				continue;
			}
			double ept = a->sup ? pt * 0.72 : pt;
			double wpx = text_w(a->font, ept, l->arena + a->off);
			double need = wpx + (a->space && line_has ? space_w : 0);
			if (a->space && line_has) {   /* a word moves to the next line whole: a letter and its subscript, a word and its note's mark */
				double ww = 0;
				for (int k = ai + 1; k < na && atoms[k].off >= 0 && !atoms[k].space; k++)
					ww += text_w(atoms[k].font, atoms[k].sup ? pt * 0.72 : pt, l->arena + atoms[k].off);
				if (wpx + ww <= cw) need += ww;
			}
			int heading = b->kind >= BK_H1 && b->kind <= BK_H6;   /* (never stretched) */
			/* a script's top: its baseline 0.33 em above the line's (superscript) or 0.14 em below (subscript) */
			double em = pt * DDPI / 72.0;
			double dy = a->sup > 0 ? ascent(a->font, pt) - ascent(a->font, ept) - em * 0.33
				    : a->sup < 0 ? ascent(a->font, pt) - ascent(a->font, ept) + em * 0.14 : 0;
#define NEW_LINE()                                                    \
	do {                                                          \
		y += lh;                                              \
		if (y + lh > o->bottom) { page++; y = o->top; }       \
		line_has = 0;                                         \
		line_x = left;                                        \
		line_start = l->nw;                                   \
	} while (0)
			if (wpx > cw) {   /* wider than the column (a URL): in pieces that fit, each line full */
				char *w = strdup(l->arena + a->off);
				int n = (int)strlen(w), pos = 0, lead = a->space && line_has;
				while (pos < n) {
					double room = left + cw - line_x - (lead ? space_w : 0);
					int end = pos, best = pos;
					while (end < n) {
						unsigned char c0 = (unsigned char)w[end];
						int cl = c0 < 0x80 ? 1 : c0 < 0xE0 ? 2 : c0 < 0xF0 ? 3 : 4;
						if (end + cl > n) cl = n - end;
						char keep = w[end + cl];
						w[end + cl] = 0;
						double pw = text_w(a->font, ept, w + pos);
						w[end + cl] = keep;
						if (pw > room) break;
						end += cl, best = end;
					}
					if (best == pos) {
						if (line_has) { NEW_LINE(); lead = 0; continue; }
						unsigned char c0 = (unsigned char)w[pos];
						best = pos + (c0 < 0x80 ? 1 : c0 < 0xE0 ? 2 : c0 < 0xF0 ? 3 : 4);
						if (best > n) best = n;
					}
					if (lead) line_x += space_w;
					char keep = w[best];
					w[best] = 0;
					double pw = text_w(a->font, ept, w + pos);
					int off = arena_put(l, w + pos, best - pos);
					w[best] = keep;
					LWord *wd = lw_add(l);
					*wd = (LWord){page, bi, (float)line_x, (float)(y + dy), (float)ept, (unsigned char)a->font, BLACK,
						      (unsigned char)lead, off, best - pos, (unsigned char)(pos == 0 && (a->space || after_break)),
						      (unsigned char)(a->sup != 0), (unsigned char)b->kind};
					line_x += pw, line_has = 1, lead = 0, pos = best;
					if (pos < n) NEW_LINE();
				}
				free(w);
				l->words++;
				after_break = 0;
				continue;
			}
			if (line_has && line_x + need > left + cw) {
				if (b->align == AL_LEFT && o->justify && !heading) justify_line(l, line_start, left, cw, line_x);
				else if (b->align != AL_LEFT) align_line(l, line_start, left, cw, line_x, b->align);   /* (a centred heading's every line) */
				NEW_LINE();
			}
			if (a->space && line_has) line_x += space_w;
			LWord *wd = lw_add(l);
			*wd = (LWord){page, bi, (float)line_x, (float)(y + dy), (float)ept, (unsigned char)a->font, BLACK,
				      (unsigned char)(a->space && line_has ? 1 : 0), a->off, a->len, (unsigned char)(a->space || after_break),
				      (unsigned char)(a->sup != 0), (unsigned char)b->kind};
			after_break = 0;
			line_x += wpx;
			line_has = 1;
			l->words++;
		}
#undef NEW_LINE
		if (line_has) {   /* a paragraph's last line: ragged, not stretched */
			align_line(l, line_start, left, cw, line_x, b->align);
			y += lh;
			if (y + lh > o->bottom) { page++; y = o->top; }
		}
		free(atoms);
	}
	l->pages = page;
	return l;
}

int layout_pages(const Layout *l) { return l->pages; }
int layout_page_first_block(const Layout *l, int page) {
	for (int i = 0; i < l->nw; i++)
		if (l->w[i].page == page) return l->w[i].blk;
	return -1;
}
int layout_page_last_block(const Layout *l, int page) {
	int b = -1;
	for (int i = 0; i < l->nw && l->w[i].page <= page; i++)
		if (l->w[i].page == page) b = l->w[i].blk;
	return b;
}
int layout_page_of_block(const Layout *l, int block) {
	for (int i = 0; i < l->nw; i++)
		if (l->w[i].blk >= block) return l->w[i].page;
	return l->pages;
}
int layout_words(const Layout *l) { return l->words; }
int layout_nwords(const Layout *l) { return l ? l->nw : 0; }
int layout_word(const Layout *l, int i, LayoutWord *o) {
	if (!l || i < 0 || i >= l->nw) return 0;
	const LWord *w = &l->w[i];
	*o = (LayoutWord){w->page, w->blk, w->font, w->gap, w->sup, w->kind == BK_IMG, w->x, w->y, w->pt, l->arena + w->off, w->kind};
	return 1;
}

void layout_draw(const Layout *l, int page) {
	clear_screen(WHITE);
	for (int i = 0; i < l->nd; i++) {
		const LDeco *d = &l->d[i];
		if (d->page != page) continue;
		if (d->kind == DECO_HR) line(d->x, d->y, d->x + d->w, d->y, d->h, DARK);
		else if (d->kind == DECO_BULLET) disc(d->x + d->w / 2, d->y + d->h / 2, d->h * 0.28, BLACK);
		else if (d->kind == DECO_IMG) {
			LDeco *m = (LDeco *)d;   /* (loaded once, on its first draw, at the size it is shown) */
			if (!m->img && (m->img = calloc(1, sizeof(Gray)))) *m->img = image_load(l->arena + d->off, px(d->w), px(d->h));
			if (m->img && m->img->px)
				image_draw(m->img, (int)lround(OX + d->x * U) + (px(d->w) - m->img->w) / 2,
					   (int)lround(OY + d->y * U) + (px(d->h) - m->img->h) / 2);
			else round_frame(d->x, d->y, d->w, d->h, 6, 1, LIGHT);
		}
		else if (d->kind == DECO_BOX) {
			round_frame(d->x, d->y, d->w, d->h, 6, 1, LIGHT);
			for (int j = 0; j < l->nw; j++)
				if (l->w[j].page == page && l->w[j].gray == GRAY && l->w[j].x >= d->x &&
				    l->w[j].x < d->x + d->w && l->w[j].y > d->y && l->w[j].y < d->y + d->h) {
					double tw = text_w(SANS, l->w[j].pt, l->arena + l->w[j].off);
					text(SANS, l->w[j].pt, d->x + (d->w - tw) / 2, d->y + d->h / 2 - l->w[j].pt * 0.5,
					     GRAY, l->arena + l->w[j].off);
					break;
				}
		}
	}
	for (int i = 0; i < l->nw; i++) {
		const LWord *w = &l->w[i];
		if (w->page != page || w->gray == GRAY || w->len <= 0) continue;
		text(w->font, w->pt, w->x, w->y, w->gray, l->arena + w->off);
	}
}

void layout_free(Layout *l) {
	if (!l) return;
	for (int i = 0; i < l->nd; i++)
		if (l->d[i].img) free(l->d[i].img->px), free(l->d[i].img);
	free(l->arena);
	free(l->w);
	free(l->d);
	free(l);
}
