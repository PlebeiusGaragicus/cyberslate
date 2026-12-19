/*
 * rich.c — see rich.h. Two passes per block: the inline parser turns Markdown
 * into styled pieces (runs of characters without spaces in one font), then
 * flow() breaks them into lines and lines into pages. The result is a list of
 * positioned words, so drawing a page is just drawing its words.
 */
#include "rich.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "json.h"
#include "nostr.h"
#include "ui.h"

typedef struct { int page; float x, y, pt; unsigned char font, gray; int off; int link; } RWord;   /* (link: 1-based in links, 0 none) */
enum { D_BAR, D_DISC, D_RULE };
typedef struct { int page, kind; float x, y, w, h; } RDeco;
typedef struct { int page; float x, y, w, h; char *path; Gray g; } RImg;
typedef struct { int page; float x, y, w, h; char *who, *text; int lines; } RQuote;
struct Rich {
	int ext_ok;   /* cached rich_extent() result (a laid-out Rich is immutable) */
	double ext_r, ext_b;
	RImg *im;
	int nim;
	RQuote *q;
	int nq;
	char *buf;
	int blen, bcap;
	RWord *w;
	int nw, cw;
	RDeco *d;
	int nd, cd;
	int pages, words;
	RichOpts o;
	int page;
	double y;
	int fresh;   /* nothing on this page yet: no gap before the next block */
	char **links;   /* URLs for [words](address) links; a word's `link` is 1-based here (rich_link_rects) */
	int nlinks, clinks;
};

/* ---- pieces (one block at a time) ----------------------------------------------------- */
typedef struct {
	int font, gray, off, len;
	int space;   /* before it: 0 glued to the previous one, 1 a space, 2 a break without a space */
	int brk;     /* a hard line break (no text) */
	double wd;   /* width, design units */
	int lift;    /* 1 a superscript, -1 a subscript (math: the Reader's style marks \x1f s, \x1f u in the text): smaller, raised or lowered */
	int link;    /* in a [words](address): its 1-based number in the Rich's links, 0 none */
} Piece;
#define LIFT_K 0.72   /* a script's size, of the text's */
static int cur_lift, cur_link;
static Rich *build_r;   /* the Rich being laid out (its links are kept as the parser meets them) */
static Piece *pc;
static int npc, cpc;
static char *pb;   /* their text, each NUL-terminated */
static int pbl, pbc;
static int pending_space;

static void pieces_reset(void) { npc = 0, pbl = 0, pending_space = 0, cur_lift = 0, cur_link = 0; }
/* font family mapping for RichOpts.serif: maps sans faces to their serif twins while keeping code monospaced */
static int serif_on, justify_on;
static int fam(int f) {
	if (!serif_on) return f;
	return f == SANS ? SERIF : f == BOLD || f == SEMI ? SERIF_B : f == SANS_I ? SERIF_I : f;
}
static void pb_put(const char *s, int n) {
	if (pbl + n + 1 > pbc) pbc = (pbl + n + 1) * 2 + 256, pb = realloc(pb, pbc);
	memcpy(pb + pbl, s, n);
	pbl += n;
	pb[pbl] = 0;
}
static void new_piece(int font, int gray) {
	if (npc == cpc) cpc = cpc ? cpc * 2 : 256, pc = realloc(pc, cpc * sizeof(Piece));
	if (pbl) pbl++;   /* keep the previous piece's NUL */
	pb_put("", 0);
	pc[npc] = (Piece){font, gray, pbl, 0, npc ? pending_space : 0, 0, 0, 0, 0};
	npc++;
	pending_space = 0;
}
static void put_text(const char *s, int n, int font, int gray) {
	const char *e = s + n;
	font = fam(font);
	while (s < e) {
		const char *c = s;
		unsigned cp = utf8_decode(&s);
		if (cp < 0x20) continue;
		if (cp >= 0x80 && !glyph_exists(font, cp)) continue;   /* emoji and the like */
		Piece *p = npc ? &pc[npc - 1] : NULL;
		if (!p || p->brk || pending_space || p->font != font || p->gray != gray || p->lift != cur_lift || p->link != cur_link)
			new_piece(font, gray), p = &pc[npc - 1], p->lift = cur_lift, p->link = cur_link;
		pb_put(c, (int)(s - c));
		p->len += (int)(s - c);
	}
}
/* one whole UTF-8 character (never a lone byte of one); returns its length */
static int put_char(const char *s, int n, int font, int gray) {
	unsigned char c = (unsigned char)s[0];
	int l = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
	if (l > n) l = n;
	for (int k = 1; k < l; k++)
		if (((unsigned char)s[k] & 0xC0) != 0x80) { l = k; break; }
	put_text(s, l, font, gray);
	return l;
}
static void hard_break(void) {
	if (npc == cpc) cpc = cpc ? cpc * 2 : 256, pc = realloc(pc, cpc * sizeof(Piece));
	pc[npc++] = (Piece){0, 0, 0, 0, 1, 1, 0, 0, 0};
	pending_space = 0;
}
static void space(void) {
	if (npc && !pc[npc - 1].brk) pending_space = 1;
}

/* ---- inline Markdown -------------------------------------------------------------------- */
static rich_name_fn name_fn;
static int is_punct(int c) { return c && strchr(".,;:!?()[]{}\"'`*_~-/\\<>|", c); }
static int video_url(const char *u, int n) {
	static const char *ext[] = {".mp4", ".mov", ".webm", ".m3u8"};
	int q = 0;
	while (q < n && u[q] != '?' && u[q] != '#') q++;
	for (size_t i = 0; i < sizeof(ext) / sizeof(ext[0]); i++) {
		int l = (int)strlen(ext[i]);
		if (q >= l && !strncasecmp(u + q - l, ext[i], l)) return 1;
	}
	return 0;
}
static int img_url(const char *u, int n) {
	static const char *ext[] = {".jpg", ".jpeg", ".png", ".gif", ".webp", ".avif", ".svg"};
	int q = 0;
	while (q < n && u[q] != '?' && u[q] != '#') q++;
	for (size_t i = 0; i < sizeof(ext) / sizeof(ext[0]); i++) {
		int l = (int)strlen(ext[i]);
		if (q >= l && !strncasecmp(u + q - l, ext[i], l)) return 1;
	}
	return 0;
}
/* "https://www.example.com/a/b" → "example.com/…" */
static void short_url(const char *u, int n, char *out, size_t on) {
	const char *h = strstr(u, "://");
	h = h && h < u + n ? h + 3 : u;
	if (!strncmp(h, "www.", 4)) h += 4;
	int hl = 0;
	while (h + hl < u + n && h[hl] != '/' && h[hl] != '?' && h[hl] != '#') hl++;
	int more = h + hl < u + n - 1;
	snprintf(out, on, "%.*s%s", hl, h, more ? "/…" : "");
}
static int bech_len(const char *s, int n) {
	int i = 0;
	while (i < n && (islower((unsigned char)s[i]) || isdigit((unsigned char)s[i]))) i++;
	return i;
}

#define INL_DEPTH_MAX 8
#define INL_MISS_MAX 64
static void inl_r(const char *s, int n, int font, int gray, int markdown, int bold0, int depth, int *misses) {
	int bold = bold0, ital = 0, code = 0;
	for (int i = 0; i < n;) {
		char c = s[i];
		int f = code ? MONO : bold && font == SANS ? BOLD : ital && font == SANS ? SANS_I : font;
		int at_word = i == 0 || s[i - 1] == ' ' || s[i - 1] == '(' || s[i - 1] == '\n' || s[i - 1] == '>';
		if (c == '\x1f' && i + 1 < n) {   /* math's marks (tex_md_rich): a superscript, a subscript, back to the line */
			cur_lift = s[i + 1] == 's' ? 1 : s[i + 1] == 'u' ? -1 : 0;
			i += 2;
			continue;
		}
		if (c == '\x1e') { hard_break(); i++; continue; }
		if (c == ' ' || c == '\t' || c == '\r' || (c == '\n' && markdown)) { space(); i++; continue; }
		if (c == '\n') { hard_break(); i++; continue; }
		if (code) {
			if (c == '`') { code = 0, i++; continue; }
			i += put_char(s + i, n - i, f, gray);
			continue;
		}
		/* web addresses and Nostr references (both modes) */
		if (at_word && (!strncmp(s + i, "https://", 8) || !strncmp(s + i, "http://", 7))) {
			int e = i;
			while (e < n && !strchr(" \t\n<>\"", s[e]) && !(markdown && s[e] == ')')) e++;
			while (e > i && strchr(".,;:!?)'", s[e - 1])) e--;
			char sh[160];
			if (img_url(s + i, e - i)) snprintf(sh, sizeof(sh), "[image]");
			else if (video_url(s + i, e - i)) snprintf(sh, sizeof(sh), "[video]");
			else short_url(s + i, e - i, sh, sizeof(sh));
			put_text(sh, (int)strlen(sh), SANS, DARK);
			i = e;
			continue;
		}
		if (at_word || !strncmp(s + i, "nostr:", 6)) {
			int p = !strncmp(s + i, "nostr:", 6) ? i + 6 : i;
			static const char *hrp[] = {"npub1", "nprofile1", "note1", "nevent1", "naddr1"};
			for (int k = 0; k < 5; k++) {
				int hl = (int)strlen(hrp[k]);
				if (strncmp(s + p, hrp[k], hl) != 0) continue;
				int bl = bech_len(s + p, n - p);
				if (bl < 40) break;
				char ref[400], hex[65], out[100];
				snprintf(ref, sizeof(ref), "%.*s", bl < 399 ? bl : 399, s + p);
				if (k < 2) {
					if (nostr_decode_hex(ref, hex) == 0) {
						const char *nm = name_fn ? name_fn(hex) : "";
						if (nm && nm[0]) snprintf(out, sizeof(out), "@%s", nm);
						else {
							char np[80];
							nostr_npub(hex, np, sizeof(np));
							snprintf(out, sizeof(out), "@%.12s…", np);
						}
					} else snprintf(out, sizeof(out), "@someone");
					put_text(out, (int)strlen(out), SEMI, gray);
				} else {
					snprintf(out, sizeof(out), "%s", k == 4 ? "[article]" : "[note]");
					put_text(out, (int)strlen(out), SANS, DARK);
				}
				i = p + bl;
				goto next;
			}
		}
		if (!markdown) {
			if (c == '&') goto entity;
			i += put_char(s + i, n - i, f, gray);
			continue;
		}
		if (c == '\\' && i + 1 < n && is_punct(s[i + 1])) { put_text(s + i + 1, 1, f, gray), i += 2; continue; }
		if (c == '`') { code = 1, i++; continue; }
		if ((c == '*' || c == '_') && i + 1 < n && s[i + 1] == c) {
			bold = !bold, i += 2;
			if (i < n && s[i] == c) i++;   /* *** */
			continue;
		}
		if (c == '*' || c == '_') {   /* emphasis: switch to italic (SANS_I / SERIF_I) */
			int prev = i ? (unsigned char)s[i - 1] : ' ', nx = i + 1 < n ? (unsigned char)s[i + 1] : ' ';
			int open = !isspace(nx) && (isspace(prev) || is_punct(prev));
			int close = !isspace(prev) && (isspace(nx) || is_punct(nx));
			if (c == '*' ? (open || close) : (open || close) && !(isalnum(prev) && isalnum(nx))) { ital = !ital, i++; continue; }
		}
		if (c == '!' && i + 1 < n && s[i + 1] == '[' && *misses < INL_MISS_MAX) {   /* ![alt](url) */
			const char *rb = memchr(s + i, ']', n - i);
			if (rb && rb + 1 < s + n && rb[1] == '(') {
				const char *rp = memchr(rb, ')', s + n - rb);
				if (rp) {
					put_text("[image]", 7, SANS, DARK);
					i = (int)(rp - s) + 1;
					continue;
				}
			}
			(*misses)++;
		}
		if (c == '[' && depth < INL_DEPTH_MAX && *misses < INL_MISS_MAX) {   /* [text](url) */
			int d = 0, e = i;
			for (; e < n; e++) {
				if (s[e] == '[') d++;
				else if (s[e] == ']' && --d == 0) break;
			}
			if (e < n && e + 1 < n && s[e + 1] == '(') {
				const char *rp = memchr(s + e, ')', n - e);
				if (rp) {
					int was = cur_link;
					if (build_r && !cur_link) {   /* (its address kept: a tap on its words can be told) */
						Rich *R = build_r;
						if (R->nlinks == R->clinks) {
							int nc = R->clinks ? R->clinks * 2 : 16;
							char **nl = realloc(R->links, (size_t)nc * sizeof(char *));
							if (nl) R->links = nl, R->clinks = nc;
						}
						if (R->nlinks < R->clinks) {
							int ul = (int)(rp - s - e - 2);
							char *u = malloc((size_t)ul + 1);
							if (u) {
								memcpy(u, s + e + 2, (size_t)ul), u[ul] = 0;
								R->links[R->nlinks++] = u;
								cur_link = R->nlinks;
							}
						}
					}
					inl_r(s + i + 1, e - i - 1, font, gray, 1, bold, depth + 1, misses);
					cur_link = was;
					i = (int)(rp - s) + 1;
					continue;
				}
			}
			(*misses)++;
		}
		if (c == '<' && i + 1 < n && (isalpha((unsigned char)s[i + 1]) || s[i + 1] == '/' || s[i + 1] == '!')) {
			const char *gt = memchr(s + i, '>', n - i < 300 ? n - i : 300);
			if (gt) {
				if (!strncasecmp(s + i, "<br", 3)) hard_break();
				else if (!strncasecmp(s + i + 1, "http", 4)) {   /* <https://…> */
					char sh[160];
					short_url(s + i + 1, (int)(gt - s - i - 1), sh, sizeof(sh));
					put_text(sh, (int)strlen(sh), SANS, DARK);
				}
				i = (int)(gt - s) + 1;
				continue;
			}
		}
	entity:
		if (c == '&') {
			static const struct { const char *e, *r; } ents[] = {
				{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&#39;", "'"},
				{"&apos;", "'"}, {"&nbsp;", " "}, {"&mdash;", "—"}, {"&ndash;", "–"}, {"&hellip;", "…"},
			};
			size_t k;
			for (k = 0; k < sizeof(ents) / sizeof(ents[0]); k++) {
				int l = (int)strlen(ents[k].e);
				if (i + l <= n && !strncmp(s + i, ents[k].e, l)) {
					if (ents[k].r[0] == ' ') space();
					else put_text(ents[k].r, (int)strlen(ents[k].r), f, gray);
					i += l;
					break;
				}
			}
			if (k < sizeof(ents) / sizeof(ents[0])) continue;
		}
		i += put_char(s + i, n - i, f, gray);
	next:;
	}
}
static void inl(const char *s, int n, int font, int gray, int markdown, int bold0) {
	int misses = 0;
	inl_r(s, n, font, gray, markdown, bold0, 0, &misses);
}

/* ---- flow: pieces → lines → pages ------------------------------------------------------- */
static void add_word(Rich *r, int page, double x, double y, double pt, int font, int gray, const char *s, int len, int link) {
	if (r->nw == r->cw) r->cw = r->cw ? r->cw * 2 : 512, r->w = realloc(r->w, r->cw * sizeof(RWord));
	if (r->blen + len + 1 > r->bcap) r->bcap = (r->blen + len + 1) * 2 + 1024, r->buf = realloc(r->buf, r->bcap);
	r->w[r->nw++] = (RWord){page, (float)x, (float)y, (float)pt, (unsigned char)font, (unsigned char)gray, r->blen, link};
	memcpy(r->buf + r->blen, s, len);
	r->blen += len;
	r->buf[r->blen++] = 0;
}
static void add_deco(Rich *r, int kind, double x, double y, double w, double h) {
	if (r->nd == r->cd) r->cd = r->cd ? r->cd * 2 : 64, r->d = realloc(r->d, r->cd * sizeof(RDeco));
	r->d[r->nd++] = (RDeco){r->page, kind, (float)x, (float)y, (float)w, (float)h};
}
static void new_page(Rich *r) {
	r->page++;
	r->y = r->o.top;
	r->fresh = 1;
}
static void gap(Rich *r, double g) {
	if (r->fresh) return;
	r->y += g;
}
/* room for h more on this page, else a new page */
static void need(Rich *r, double h) {
	if (r->y + h > r->o.bottom && !(r->fresh && r->y == r->o.top)) new_page(r);
}

static int first_page;
static double first_y;
/* lay out the pieces at x0, width w; bar >= 0: a quote bar there on every line */
static void flow(Rich *r, double pt, double x0, double w, double lh, double bar) {
	/* split pieces wider than the line (long words, URLs) into chunks with break chances */
	for (int i = 0; i < npc; i++) {
		Piece *p = &pc[i];
		if (p->brk) continue;
		p->wd = text_w(p->font, p->lift ? pt * LIFT_K : pt, pb + p->off);
		if (p->lift && i + 1 < npc && !pc[i + 1].brk && !pc[i + 1].lift && pc[i + 1].space == 0 && isalnum((unsigned char)pb[pc[i + 1].off]))
			p->wd += text_w(SANS, pt, " ") * 0.45;   /* (a script, then a letter: a thin space, as math sets it) */
		if (p->wd <= w || p->lift) continue;
		char *s = pb + p->off, *cut = s, *q = s;
		double acc = 0;
		while (*q) {
			const char *nx = q;
			utf8_decode(&nx);
			char save = *nx;
			*(char *)nx = 0;
			acc = text_w(p->font, pt, s);
			*(char *)nx = save;
			if (acc > w && q > s) break;
			cut = (char *)nx;
			q = (char *)nx;
		}
		if (cut <= s || !*cut) continue;
		/* the rest becomes a new piece right after this one */
		int rest = (int)strlen(cut);
		char *tmp = strdup(cut);
		*cut = 0;
		p->len = (int)(cut - s);
		p->wd = text_w(p->font, pt, s);
		if (npc == cpc) cpc = cpc * 2, pc = realloc(pc, cpc * sizeof(Piece));
		p = &pc[i];
		memmove(&pc[i + 2], &pc[i + 1], (npc - i - 1) * sizeof(Piece));
		npc++;
		pbl++;
		int off = pbl;
		pb_put(tmp, rest);
		free(tmp);
		pc[i + 1] = (Piece){p->font, p->gray, off, rest, 2, 0, 0, 0, p->link};
	}
	double sp = text_w(fam(SANS), pt, " ");
	int ls = 0;
	double x = 0;
	first_page = -1;
	for (int i = 0; i <= npc; i++) {
		int end = i == npc;
		int j = i;
		double ww = 0;
		if (!end && !pc[i].brk) {
			j = i + 1;
			ww = pc[i].wd;
			while (j < npc && !pc[j].brk && pc[j].space == 0) ww += pc[j].wd, j++;
		}
		double s1 = !end && i > ls && pc[i].space == 1 ? sp : 0;
		int over = !end && !pc[i].brk && i > ls && x + s1 + ww > w;
		int place = end || pc[i].brk || over;
		if (place && (i > ls || (!end && pc[i].brk))) {
			double gap_add = 0;   /* justified (RichOpts.justify): a line the next word didn't fit in gets its room shared
					       * between its spaces; not a paragraph's last line, not code, not when the gaps would gape */
			if (justify_on && over) {
				int gaps = 0, code = 0;
				for (int k = ls + 1; k < i; k++) gaps += !pc[k].brk && pc[k].space == 1, code |= pc[k].font == MONO;
				if (gaps && !code && w - x < w * 0.3) gap_add = (w - x) / gaps;
			}
			need(r, lh);
			if (first_page < 0) first_page = r->page, first_y = r->y;
			double asc = 0;
			for (int k = ls; k < i; k++)
				if (!pc[k].brk && ascent(pc[k].font, pt) > asc) asc = ascent(pc[k].font, pt);
			double xx = x0, base = r->y + (lh - line_h(fam(SANS), pt)) / 2 + asc;
			for (int k = ls; k < i; k++) {
				if (pc[k].brk) continue;
				if (k > ls && pc[k].space == 1) xx += sp + gap_add;
				if (pc[k].lift) {   /* (a superscript's top a little above the line's; a subscript's foot a little below it) */
					double sp_ = pt * LIFT_K, a = ascent(pc[k].font, pt), as = ascent(pc[k].font, sp_);
					add_word(r, r->page, xx, pc[k].lift > 0 ? base - a - a * 0.12 : base - as + a * 0.28, sp_, pc[k].font, pc[k].gray,
						 pb + pc[k].off, pc[k].len, pc[k].link);
				} else
				add_word(r, r->page, xx, base - ascent(pc[k].font, pt), pt, pc[k].font, pc[k].gray, pb + pc[k].off,
					 pc[k].len, pc[k].link);
				xx += pc[k].wd;
				r->words += pc[k].space == 1 || k == ls;
			}
			if (bar >= 0) add_deco(r, D_BAR, bar, r->y, 3, lh);
			r->y += lh;
			r->fresh = 0;
			x = 0;
			ls = !end && pc[i].brk ? i + 1 : i;
			if (!end && pc[i].brk) continue;
			s1 = 0;
		}
		if (end) break;
		if (pc[i].brk) { ls = i + 1; continue; }
		x += s1 + ww;
		i = j - 1;
	}
}

/* ---- blocks ------------------------------------------------------------------------------- */
static int blank(const char *l) {
	while (*l == ' ' || *l == '\t' || *l == '\r') l++;
	return !*l;
}
static int heading_level(const char *l) {
	int n = 0;
	while (l[n] == '#') n++;
	return n >= 1 && n <= 6 && (l[n] == ' ' || !l[n]) ? n : 0;
}
static int is_rule(const char *l) {
	char c = 0;
	int n = 0;
	for (; *l; l++) {
		if (*l == ' ' || *l == '\r') continue;
		if (!c && strchr("-*_", *l)) c = *l;
		if (*l != c) return 0;
		n++;
	}
	return n >= 3;
}
/* list item: returns the text start, sets the marker ("•" or "3.") and the nesting */
static const char *list_item(const char *l, char *marker, int *level) {
	int ind = 0;
	while (l[ind] == ' ') ind++;
	const char *p = l + ind;
	if ((*p == '-' || *p == '*' || *p == '+') && p[1] == ' ') {
		strcpy(marker, "•");
		*level = ind / 2;
		return p + 2;
	}
	int d = 0;
	while (isdigit((unsigned char)p[d]) && d < 4) d++;
	if (d && (p[d] == '.' || p[d] == ')') && p[d + 1] == ' ') {
		snprintf(marker, 8, "%.*s.", d, p);
		*level = ind / 2;
		return p + d + 2;
	}
	return NULL;
}
static int is_fence(const char *l) {
	while (*l == ' ') l++;
	return !strncmp(l, "```", 3) || !strncmp(l, "~~~", 3);
}
static int starts_block(const char *l) {
	char m[8];
	int lv;
	const char *t = l;
	while (*t == ' ') t++;
	return heading_level(t) || is_fence(l) || *t == '>' || *t == '|' || list_item(l, m, &lv) || is_rule(l);
}

static void text_run(Rich *r, const char *s, int n, int font, double pt, int gray, double x, double w, double lh,
		     double bar, int markdown) {
	pieces_reset();
	inl(s, n, font, gray, markdown, 0);
	if (npc) flow(r, pt, x, w, lh, bar);
}

/* a picture as a block: as wide as the column (never more than 1.5× its own size), at most
 * 80% of a page tall, centred */
static void image_block(Rich *r, const char *path, int iw, int ih) {
	double maxh = (r->o.bottom - r->o.top) * 0.8, w = r->o.w, h;
	if (w > iw * 1.5) w = iw * 1.5;
	h = w * ih / iw;
	if (h > maxh) h = maxh, w = h * iw / ih;
	double gp = line_h(SANS, r->o.pt) * 0.4;
	gap(r, gp);
	need(r, h);
	r->im = realloc(r->im, (r->nim + 1) * sizeof(RImg));
	r->im[r->nim++] = (RImg){r->page, (float)(r->o.x + (r->o.w - w) / 2), (float)r->y, (float)w, (float)h, strdup(path), {0, 0, NULL, NULL}};
	r->y += h + gp;
	r->fresh = 0;
}

/* a quoted note: a framed box with its author and up to 8 lines */
#define Q_PT 9.5
static void quote_block(Rich *r, const char *who, const char *text) {
	char snip[1600];
	rich_snippet(text, snip, sizeof(snip), name_fn);
	double w = r->o.w - 4, tw = w - 40, lh = line_h(SANS, Q_PT);
	int lines = snip[0] ? text_lines(SANS, Q_PT, tw, snip) : 0;
	if (lines > 8) lines = 8;
	double h = 20 + 34 + lines * lh + 18, gp = line_h(SANS, r->o.pt) * 0.4;
	gap(r, gp);
	need(r, h);
	r->q = realloc(r->q, (r->nq + 1) * sizeof(RQuote));
	r->q[r->nq++] = (RQuote){r->page, (float)(r->o.x + 2), (float)r->y, (float)w, (float)h, strdup(who), strdup(snip), lines};
	r->y += h + gp;
	r->fresh = 0;
}

/* text with pictures and quoted notes taken out as blocks of their own */
static void paragraph(Rich *r, const char *s, int n, int font, double pt, int gray, double x, double w, double lh,
		      double bar, int markdown) {
	first_page = -1;
	int start = 0, fp = -1;
	double fy = 0;
	for (int i = 0; i < n; i++) {
		int at_word = i == 0 || strchr(" \n\t(", s[i - 1]);
		int a = -1, e = -1;
		char url[400] = "", id[65] = "";
		if (s[i] == '!' && i + 1 < n && s[i + 1] == '[' && markdown) {   /* ![alt](url) */
			const char *rb = memchr(s + i, ']', n - i);
			if (rb && rb + 1 < s + n && rb[1] == '(') {
				const char *rp = memchr(rb, ')', s + n - rb);
				if (rp && rp - rb - 2 < 399) a = i, e = (int)(rp - s) + 1, snprintf(url, sizeof(url), "%.*s", (int)(rp - rb - 2), rb + 2);
			}
		} else if (at_word && (!strncmp(s + i, "https://", 8) || !strncmp(s + i, "http://", 7))) {
			int k = i;
			while (k < n && !strchr(" \t\n<>\"", s[k])) k++;
			while (k > i && strchr(".,;:!?)", s[k - 1])) k--;
			if (k - i < 399 && img_url(s + i, k - i)) a = i, e = k, snprintf(url, sizeof(url), "%.*s", k - i, s + i);
		} else if (!strncmp(s + i, "nostr:note1", 11) || !strncmp(s + i, "nostr:nevent1", 13)) {
			int k = i + 6;
			while (k < n && (islower((unsigned char)s[k]) || isdigit((unsigned char)s[k]))) k++;
			char ref[400];
			snprintf(ref, sizeof(ref), "%.*s", k - i - 6 < 399 ? k - i - 6 : 399, s + i + 6);
			if (nostr_decode_hex(ref, id) == 0) a = i, e = k;
		}
		if (a < 0) continue;
		int iw = 0, ih = 0;
		const char *path = url[0] && r->o.image ? r->o.image(url, &iw, &ih) : NULL;
		const char *who = NULL, *qt = NULL;
		int quoted = id[0] && r->o.quote && r->o.quote(id, &who, &qt) == 0;
		if (!path && !quoted) { i = e - 1; continue; }   /* stays inline: a stand-in */
		text_run(r, s + start, a - start, font, pt, gray, x, w, lh, bar, markdown);
		if (fp < 0 && first_page >= 0) fp = first_page, fy = first_y;
		if (path) image_block(r, path, iw, ih);
		else quote_block(r, who, qt);
		start = e, i = e - 1;
	}
	int before = first_page;
	text_run(r, s + start, n - start, font, pt, gray, x, w, lh, bar, markdown);
	if (fp >= 0) first_page = fp, first_y = fy;   /* list markers go by the first line */
	else if (before >= 0 && first_page < 0) first_page = before;
}

Rich *rich_layout(const char *text, const RichOpts *o) {
	Rich *r = calloc(1, sizeof(Rich));
	r->o = *o;
	build_r = r;
	r->y = o->first_top;
	r->fresh = 1;
	name_fn = o->name;
	serif_on = o->serif, justify_on = o->justify;
	double pt = o->pt, lh = line_h(fam(SANS), pt) * (o->spacing > 0.5 ? o->spacing : 1.18), pg = lh * 0.55;
	/* lines */
	char *t = strdup(text ? text : "");
	int nl = 1;
	for (char *p = t; *p; p++) nl += *p == '\n';
	char **L = malloc(nl * sizeof(char *));
	nl = 0;
	for (char *p = t, *e;; p = e + 1) {
		e = strchr(p, '\n');
		L[nl++] = p;
		if (!e) break;
		*e = 0;
	}
	for (int i = 0; i < nl; i++) {   /* drop \r */
		size_t l = strlen(L[i]);
		if (l && L[i][l - 1] == '\r') L[i][l - 1] = 0;
	}
	char *acc = NULL;
	size_t al = 0, ac = 0;
#define ACC_RESET() (al = 0, acc ? acc[0] = 0 : 0)
#define ACC_ADD(s, sep) (al ? json_put(&acc, &al, &ac, sep, 1) : (void)0, json_put(&acc, &al, &ac, (s), strlen(s)))
	for (int i = 0; i < nl;) {
		const char *l = L[i];
		if (blank(l)) { i++; continue; }
		if (!o->markdown) {
			ACC_RESET();
			while (i < nl && !blank(L[i])) ACC_ADD(L[i], "\n"), i++;
			gap(r, pg);
			paragraph(r, acc, (int)al, SANS, pt, BLACK, o->x, o->w, lh, -1, 0);
			continue;
		}
		const char *tl = l;
		while (*tl == ' ') tl++;
		int hl = heading_level(tl);
		char marker[8];
		int level;
		const char *item;
		if (is_fence(l)) {   /* code block: as is, small mono, wrapped */
			i++;
			double cpt = pt * 0.8, clh = line_h(MONO, cpt) * 1.1;
			gap(r, pg);
			while (i < nl && !is_fence(L[i])) {
				pieces_reset();
				put_text(L[i], (int)strlen(L[i]), MONO, BLACK);
				if (!npc) { need(r, clh); r->y += clh; r->fresh = 0; }
				else flow(r, cpt, o->x + 20, o->w - 20, clh, o->x + 4);
				i++;
			}
			i++;
		} else if (hl) {
			static const double size[] = {0, 1.45, 1.3, 1.15, 1.05, 1, 1};
			double hpt = pt * size[hl], hlh = line_h(BOLD, hpt) * 1.08;
			gap(r, lh * (hl <= 2 ? 1.0 : 0.8));
			need(r, hlh + 2 * lh);   /* keep it with what follows */
			paragraph(r, tl + hl + (tl[hl] == ' '), (int)strlen(tl + hl + (tl[hl] == ' ')), hl <= 3 ? BOLD : SEMI, hpt,
				  BLACK, o->x, o->w, hlh, -1, 1);
			r->y += lh * 0.15;
			i++;
		} else if (is_rule(l)) {
			gap(r, pg);
			need(r, lh);
			add_deco(r, D_RULE, o->x + o->w * 0.3, r->y + lh / 2, o->w * 0.4, 2);
			r->y += lh;
			r->fresh = 0;
			i++;
		} else if (*tl == '|') {   /* table: one line per row, cells separated */
			gap(r, pg);
			while (i < nl && *L[i] == '|') {
				const char *p = L[i];
				int sep = 1;
				for (const char *q = p; *q; q++)
					if (!strchr("|-: ", *q)) sep = 0;
				if (!sep) {
					ACC_RESET();
					char cell[2048];
					for (const char *q = p + 1; *q;) {
						const char *e = strchr(q, '|');
						int cl = e ? (int)(e - q) : (int)strlen(q);
						snprintf(cell, sizeof(cell), "%.*s", cl, q);
						char *cs = cell;
						while (*cs == ' ') cs++;
						for (int z = (int)strlen(cs) - 1; z >= 0 && cs[z] == ' '; z--) cs[z] = 0;
						if (*cs) {
							if (al) json_put(&acc, &al, &ac, "  ·  ", strlen("  ·  "));
							json_put(&acc, &al, &ac, cs, strlen(cs));
						}
						if (!e) break;
						q = e + 1;
					}
					if (al) paragraph(r, acc, (int)al, SANS, pt * 0.92, BLACK, o->x, o->w, lh * 0.95, -1, 1);
				}
				i++;
			}
		} else if (*tl == '>') {
			ACC_RESET();
			while (i < nl && !blank(L[i])) {
				const char *q = L[i];
				while (*q == ' ') q++;
				if (*q != '>' && starts_block(L[i])) break;
				while (*q == '>' || *q == ' ') q++;
				ACC_ADD(q, " ");
				i++;
			}
			gap(r, pg);
			paragraph(r, acc, (int)al, SANS, pt, DARK, o->x + 26, o->w - 26, lh, o->x + 6, 1);
		} else if ((item = list_item(l, marker, &level))) {
			ACC_RESET();
			ACC_ADD(item, " ");
			i++;
			while (i < nl && !blank(L[i]) && !starts_block(L[i])) ACC_ADD(L[i], " "), i++;
			if (level > 3) level = 3;
			double ind = 34 + level * 30, x = o->x + ind;
			gap(r, r->fresh ? 0 : lh * 0.18);
			paragraph(r, acc, (int)al, SANS, pt, BLACK, x, o->w - ind, lh, -1, 1);
			if (first_page >= 0) {
				int p = r->page;
				double y = r->y;
				r->page = first_page;
				if (!strcmp(marker, "•")) add_deco(r, D_DISC, x - 16, first_y + lh / 2, 4.5, 0);
				else {
					double mw = text_w(SANS, pt, marker);
					add_word(r, first_page, x - 10 - mw, first_y + (lh - line_h(SANS, pt)) / 2, pt, SANS, BLACK, marker,
						 (int)strlen(marker), 0);
				}
				r->page = p, r->y = y;
			}
			/* a blank line followed by another item: still one list */
			if (i < nl && blank(L[i]) && i + 1 < nl && list_item(L[i + 1], marker, &level)) i++;
		} else {
			ACC_RESET();
			while (i < nl && !blank(L[i]) && (!al || !starts_block(L[i]))) ACC_ADD(L[i], " "), i++;
			gap(r, pg);
			paragraph(r, acc, (int)al, SANS, pt, BLACK, o->x, o->w, lh, -1, 1);
		}
	}
	free(acc);
	free(L);
	free(t);
	r->pages = r->page + 1;
	return r;
}

int rich_pages(const Rich *r) { return r ? r->pages : 1; }
int rich_words(const Rich *r) { return r ? r->words : 0; }

void rich_draw(const Rich *r, int page) { rich_draw_at(r, page, 0, 0, -1e9, 1e9); }

void rich_draw_at(const Rich *r, int page, double dx, double dy, double ymin, double ymax) {
	if (!r) return;
	for (int i = 0; i < r->nim; i++) {
		RImg *m = &r->im[i];
		if (m->page != page || m->y + dy > ymax || m->y + m->h + dy < ymin) continue;
		if (!m->g.px) m->g = image_load(m->path, px(m->w), px(m->h));   /* kept until rich_free */
		if (m->g.px) image_draw(&m->g, (int)lround(X(m->x + dx)), (int)lround(Y(m->y + dy)));
		else round_frame(m->x + dx, m->y + dy, m->w, m->h, 8, 2, LIGHT);
	}
	for (int i = 0; i < r->nq; i++) {
		const RQuote *q = &r->q[i];
		if (q->page != page || q->y + dy > ymax || q->y + q->h + dy < ymin) continue;
		round_frame(q->x + dx, q->y + dy, q->w, q->h, 16, 2, GRAY);
		text_box(SEMI, Q_PT, q->x + dx + 20, q->y + dy + 14, q->w - 40, 34, LEFT, BLACK, q->who);
		if (q->lines) text_wrap(SANS, Q_PT, q->x + dx + 20, q->y + dy + 50, q->w - 40, q->lines, 0, LEFT, DARK, q->text);
	}
	for (int i = 0; i < r->nd; i++) {
		const RDeco *d = &r->d[i];
		if (d->page != page || d->y + dy > ymax || d->y + d->h + dy + 20 < ymin) continue;
		if (d->kind == D_BAR) fill_rect(d->x + dx, d->y + dy, d->w, d->h, GRAY);
		else if (d->kind == D_DISC) disc(d->x + dx, d->y + dy, d->w, BLACK);
		else hline(d->x + dx, d->x + dx + d->w, d->y + dy, d->h, GRAY);
	}
	for (int i = 0; i < r->nw; i++) {
		const RWord *w = &r->w[i];
		if (w->page != page || w->y + dy > ymax || w->y + dy + 2 * w->pt * 2.95 < ymin) continue;
		text(w->font, w->pt, w->x + dx, w->y + dy, w->gray, r->buf + w->off);
	}
}

int rich_pieces(const Rich *r) { return r ? r->nw : 0; }

int rich_link_rects(const Rich *r, RLinkRect *out, int n) {
	int k = 0;
	for (int i = 0; r && i < r->nw && k < n; i++) {
		const RWord *w = &r->w[i];
		if (!w->link || w->page) continue;
		double x = w->x, wd = text_w(w->font, w->pt, r->buf + w->off), h = line_h(w->font, w->pt);
		RLinkRect *p = k ? &out[k - 1] : NULL;
		if (p && p->link == w->link && fabs(p->y - w->y) < 0.5 && x - (p->x + p->w) < w->pt * 0.9) { p->w = x + wd - p->x; continue; }
		out[k++] = (RLinkRect){(float)x, w->y, (float)wd, (float)h, w->link};
	}
	return k;
}
char *rich_text_between(const Rich *r, double y0, double y1) {
	size_t n = 0, cap = 256;
	char *o = malloc(cap);
	if (!o) return NULL;
	double ly = -1e9, lx = 0;
	for (int i = 0; r && i < r->nw; i++) {
		const RWord *w = &r->w[i];
		if (w->page || w->y < y0 - 0.5 || w->y >= y1 - 0.5) continue;
		const char *s = r->buf + w->off;
		size_t l = strlen(s);
		const char *sep = n == 0 ? "" : fabs(w->y - ly) > w->pt * 0.6 ? "\n" : w->x - lx > w->pt * 0.12 ? " " : "";
		if (n + l + 3 > cap) { cap = (n + l + 3) * 2; char *q = realloc(o, cap); if (!q) break; o = q; }
		memcpy(o + n, sep, strlen(sep)), n += strlen(sep);
		memcpy(o + n, s, l), n += l;
		ly = w->y, lx = w->x + text_w(w->font, w->pt, s);
	}
	o[n] = 0;
	return o;
}
int rich_words_between(const Rich *r, double y0, double y1, RWordBox *out, int n) {
	int k = 0;
	double ly = -1e9, lx = 0;
	for (int i = 0; r && i < r->nw && k < n; i++) {
		const RWord *w = &r->w[i];
		if (w->page || w->y < y0 - 0.5 || w->y >= y1 - 0.5) continue;
		const char *s = r->buf + w->off;
		double ww = text_w(w->font, w->pt, s);
		out[k] = (RWordBox){w->x, w->y, ww, line_h(w->font, w->pt), k == 0 ? ' ' : fabs(w->y - ly) > w->pt * 0.6 ? '\n' : w->x - lx > w->pt * 0.12 ? ' ' : 0, i};
		k++;
		ly = w->y, lx = w->x + ww;
	}
	return k;
}
const char *rich_word_text(const Rich *r, int i) { return r && i >= 0 && i < r->nw ? r->buf + r->w[i].off : ""; }
const char *rich_link_url(const Rich *r, int link) { return r && link >= 1 && link <= r->nlinks ? r->links[link - 1] : ""; }

int rich_breaks(const Rich *r, double step, double *ys, int n) {
	int k = 0;
	double low = 0, last = 0;   /* (the lowest edge of the words so far; the last top given) */
	for (int i = 0; r && i < r->nw && k < n; i++) {
		const RWord *w = &r->w[i];
		if (w->page) break;
		if (i && w->y >= low - 0.5 && w->y - last >= step) ys[k++] = w->y, last = w->y;   /* (a line that starts under all before it) */
		double b = w->y + line_h(w->font, w->pt);
		if (b > low) low = b;
	}
	return k;
}

void rich_draw_slice(const Rich *r, double dx, double dy, double y0, double y1) {
	if (!r) return;
	for (int i = 0; i < r->nd; i++) {
		const RDeco *d = &r->d[i];
		if (d->page) continue;
		if (d->kind == D_BAR) {   /* (a quote's bar runs down its lines: the part of it in this slice) */
			double a = d->y > y0 ? d->y : y0, b = d->y + d->h < y1 ? d->y + d->h : y1;
			if (b > a) fill_rect(d->x + dx, a + dy, d->w, b - a, GRAY);
		} else if (d->y < y0 - 0.5 || d->y >= y1 - 0.5) continue;
		else if (d->kind == D_DISC) disc(d->x + dx, d->y + dy, d->w, BLACK);
		else hline(d->x + dx, d->x + dx + d->w, d->y + dy, d->h, GRAY);
	}
	for (int i = 0; i < r->nw; i++) {
		const RWord *w = &r->w[i];
		if (w->page || w->y < y0 - 0.5 || w->y >= y1 - 0.5) continue;
		text(w->font, w->pt, w->x + dx, w->y + dy, w->gray, r->buf + w->off);
	}
}

void rich_extent(const Rich *r, double *right, double *bottom) {
	double rx = 0, by = 0;
	if (r && r->ext_ok) {
		if (right) *right = r->ext_r;
		if (bottom) *bottom = r->ext_b;
		return;
	}
	for (int i = 0; r && i < r->nw; i++) {
		const RWord *w = &r->w[i];
		double x = w->x + text_w(w->font, w->pt, r->buf + w->off), y = w->y + line_h(w->font, w->pt);
		if (x > rx) rx = x;
		if (y > by) by = y;
	}
	for (int i = 0; r && i < r->nd; i++)
		if (r->d[i].y + r->d[i].h > by) by = r->d[i].y + r->d[i].h;
	for (int i = 0; r && i < r->nq; i++)
		if (r->q[i].y + r->q[i].h > by) by = r->q[i].y + r->q[i].h;
	for (int i = 0; r && i < r->nim; i++)
		if (r->im[i].y + r->im[i].h > by) by = r->im[i].y + r->im[i].h;
	if (r) ((Rich *)r)->ext_ok = 1, ((Rich *)r)->ext_r = rx, ((Rich *)r)->ext_b = by;
	if (right) *right = rx;
	if (bottom) *bottom = by;
}

void rich_free(Rich *r) {
	if (!r) return;
	for (int i = 0; i < r->nim; i++) free(r->im[i].path), gray_free(&r->im[i].g);
	for (int i = 0; i < r->nq; i++) free(r->q[i].who), free(r->q[i].text);
	free(r->im), free(r->q);
	for (int i = 0; i < r->nlinks; i++) free(r->links[i]);
	free(r->links);
	if (build_r == r) build_r = NULL;
	free(r->buf), free(r->w), free(r->d), free(r);
}

void rich_snippet(const char *text, char *out, int n, rich_name_fn name) {
	/* the first ~600 bytes, line markers dropped, as one paragraph */
	char tmp[700];
	int tl = 0;
	for (const char *p = text; *p && tl < (int)sizeof(tmp) - 2;) {
		const char *e = strchr(p, '\n');
		int l = e ? (int)(e - p) : (int)strlen(p);
		const char *q = p;
		while (q < p + l && strchr(" #>-*+|", *q)) q++;
		if (q < p + l && !is_fence(p) && !is_rule(p)) {
			int c = (int)(p + l - q);
			if (c > (int)sizeof(tmp) - 2 - tl) c = (int)sizeof(tmp) - 2 - tl;
			if (tl) tmp[tl++] = ' ';
			memcpy(tmp + tl, q, c);
			tl += c;
		}
		if (!e) break;
		p = e + 1;
	}
	tmp[tl] = 0;
	name_fn = name;
	pieces_reset();
	inl(tmp, tl, SANS, BLACK, 1, 0);
	int o = 0;
	out[0] = 0;
	for (int i = 0; i < npc && o < n - 1; i++) {
		if (pc[i].brk) continue;
		if (o && pc[i].space) out[o++] = ' ';
		int l = pc[i].len < n - 1 - o ? pc[i].len : n - 1 - o;
		while (l > 0 && l < pc[i].len && ((unsigned char)pb[pc[i].off + l] & 0xC0) == 0x80) l--;   /* whole characters */
		memcpy(out + o, pb + pc[i].off, l);
		o += l;
	}
	out[o] = 0;
}
