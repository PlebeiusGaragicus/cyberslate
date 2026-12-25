/*
 * html.c — turn one XHTML content file into our block model. It is deliberately
 * forgiving: it keeps the meaning (paragraphs, headings, emphasis, quotes, lists,
 * verse, images, rules) and drops presentation. Only inline `style=` attributes
 * are honoured; external CSS is counted as ignored.
 */
#include "reader.h"
#include "xml.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	Chapter *c;
	Block *cur;
	char *buf;
	int n, cap;
	char style;      /* current inline run char */
	int pending;     /* whitespace seen since the last character */
	int after_head;  /* the last emitted block was a heading */
	int quote, list, align;
	int ignored;     /* unsupported constructs we dropped */
	char *log;
	size_t logn;
} Bld;

static void buf_putc(Bld *g, char c) {
	if (g->n + 1 >= g->cap) { g->cap = g->cap ? g->cap * 2 : 256; g->buf = realloc(g->buf, g->cap); }
	g->buf[g->n++] = c;
	g->buf[g->n] = 0;
}
static void buf_puts(Bld *g, const char *s, int n) { for (int i = 0; i < n; i++) buf_putc(g, s[i]); }

/* collapse whitespace; keep the \x1e / \x1f markers */
static void put(Bld *g, const char *s, int n) {
	for (int i = 0; i < n;) {
		unsigned char c = (unsigned char)s[i];
		int l = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
		if (l > n - i) l = n - i;
		unsigned cp = c;
		if (l > 1) {
			cp = c & (0x3F >> (l - 1));
			for (int k = 1; k < l; k++) cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
		}
		if (cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == 0xA0 || cp == 0x2009 || cp == 0x202F) {
			g->pending = 1;
			i += l;
			continue;
		}
		if (cp < 0x20) { i += l; continue; }   /* stray control bytes */
		if (g->pending && g->n) buf_putc(g, ' ');
		g->pending = 0;
		buf_puts(g, s + i, l);
		i += l;
	}
}
static void mark(Bld *g, char f) {
	if (!f || f == g->style) return;
	if (g->pending && g->n) buf_putc(g, ' ');
	g->pending = 0;
	buf_putc(g, '\x1f');
	buf_putc(g, f);
	g->style = f;
}
static void hard_break(Bld *g) {
	g->pending = 0;
	buf_putc(g, '\x1e');
}

static void set_defaults(Block *b) {
	switch (b->kind) {
	case BK_H1: b->align = AL_CENTER; b->space_before = 1600; b->space_after = 800; b->flags |= BF_KEEP; break;
	case BK_H2: b->align = AL_CENTER; b->space_before = 1500; b->space_after = 700; b->flags |= BF_KEEP; break;
	case BK_H3: b->space_before = 1400; b->space_after = 600; b->flags |= BF_KEEP; break;
	case BK_H4: case BK_H5: case BK_H6: b->space_before = 1200; b->space_after = 500; b->flags |= BF_KEEP; break;
	case BK_QUOTE: b->indent = 2000; b->space_before = 500; b->space_after = 500; break;
	case BK_LI: b->indent = 1600; b->space_after = 250; b->flags |= BF_BULLET; break;
	case BK_VERSE: b->indent = 2000; b->space_before = 400; b->space_after = 400; break;
	case BK_PRE: b->space_before = 600; b->space_after = 600; break;
	case BK_HR: b->space_before = 900; b->space_after = 900; break;
	case BK_IMG: b->space_before = 600; b->space_after = 600; break;
	case BK_NOTE: b->indent = 1200; b->space_after = 300; break;
	default: break;
	}
}

static Block *bstart(Bld *g, int kind) {
	/* finish the block in progress */
	if (g->cur) {
		while (g->n && g->buf[g->n - 1] == ' ') g->buf[--g->n] = 0;
		g->cur->text = strdup(g->buf ? g->buf : "");
	}
	g->n = 0;
	if (g->buf) g->buf[0] = 0;
	g->style = 'r';
	g->pending = 0;
	Block *b = chapter_add(g->c, kind);
	set_defaults(b);
	g->cur = b;
	return b;
}
static void bend(Bld *g) {
	if (!g->cur) return;
	while (g->n && g->buf[g->n - 1] == ' ') g->buf[--g->n] = 0;
	g->cur->text = strdup(g->buf ? g->buf : "");
	g->cur = NULL;
	g->n = 0;
	if (g->buf) g->buf[0] = 0;
}

static char inline_style(const XNode *n) {
	static const char *it[] = {"em", "i", "cite", "dfn", "var", "q"};
	static const char *bd[] = {"strong", "b"};
	static const char *mo[] = {"code", "kbd", "samp", "tt"};
	for (size_t i = 0; i < sizeof(it) / sizeof(it[0]); i++) if (xml_is(n, it[i])) return 'i';
	for (size_t i = 0; i < sizeof(bd) / sizeof(bd[0]); i++) if (xml_is(n, bd[i])) return 'b';
	for (size_t i = 0; i < sizeof(mo) / sizeof(mo[0]); i++) if (xml_is(n, mo[i])) return 'm';
	if (xml_is(n, "sup")) return 's';
	if (xml_is(n, "sub")) return 'u';
	return 0;
}
static char style_attr(const char *s) {
	if (!s) return 0;
	if (strstr(s, "font-style:italic") || strstr(s, "font-style: italic") || strstr(s, "font-style:oblique")) return 'i';
	if (strstr(s, "font-weight:bold") || strstr(s, "font-weight: bold") || strstr(s, "font-weight:700") ||
	    strstr(s, "font-weight:600")) return 'b';
	if (strstr(s, "font-family:monospace") || strstr(s, "font-family: monospace")) return 'm';
	return 0;
}

static void walk_inline(Bld *g, XNode *n);
static void emit_img(Bld *g, XNode *n);
static void walk_blocks(Bld *g, XNode *n);

static void walk_inline(Bld *g, XNode *n) {
	for (int i = 0; i < n->nkids; i++) {
		XNode *k = n->kids[i];
		if (!k->tag) { put(g, k->text, (int)strlen(k->text)); continue; }
		if (xml_is(k, "br")) { hard_break(g); continue; }
		if (xml_is(k, "img")) {   /* a picture that starts its block (<p><img/></p>, <div><img/>…) is a picture block */
			int text = 0;
			for (int j = 0; j < g->n && !text; j++) {
				if (g->buf[j] == '\x1f') j++;
				else if (g->buf[j] != ' ') text = 1;
			}
			if (text || !g->cur) { g->ignored++; continue; }
			int kind = g->cur->kind, align = g->cur->align, flags = g->cur->flags;
			g->c->n--, g->cur = NULL, g->n = 0;   /* (the block had nothing yet: it goes) */
			if (g->buf) g->buf[0] = 0;
			emit_img(g, k);
			Block *b = bstart(g, kind);   /* whatever text follows, as its block was */
			b->align = align, b->flags = flags | BF_AFTER_IMG;
			continue;
		}
		const char *st = xml_attr(k, "style");
		const char *et = xml_attr(k, "epub:type");
		char f = inline_style(k);
		char sf = style_attr(st);
		if (sf) f = sf;
		if (et && (strstr(et, "noteref") || strstr(et, "pagebreak"))) f = 's';
		char save = g->style;
		char eff = f;
		if ((f == 'i' && save == 'b') || (f == 'b' && save == 'i')) eff = 'z';
		if (eff) mark(g, eff);
		walk_inline(g, k);
		if (eff) mark(g, save);
	}
}

static int is_block_tag(const XNode *n) {
	static const char *t[] = {"p", "div", "section", "article", "aside", "header", "footer", "nav", "main",
				  "blockquote", "ul", "ol", "li", "dl", "dt", "dd", "h1", "h2", "h3", "h4", "h5", "h6",
				  "hgroup", "pre", "figure", "figcaption", "table", "thead", "tbody", "tfoot", "tr", "td", "th",
				  "hr", "center", "body", "html", "address", "fieldset", "form"};
	for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) if (xml_is(n, t[i])) return 1;
	return 0;
}

/* a picture: "SRC\x1dALT" as the block's text (control characters never reach a block's text otherwise); the ingest
 * resolves SRC, writes the picture into the book's cache and keeps "img/NNNN.ext\x1dALT", or just ALT without one */
static void emit_img(Bld *g, XNode *n) {
	Block *b = bstart(g, BK_IMG);
	bend(g);   /* (bend sets the text from the buffer: ours goes in after it) */
	free(b->text);
	const char *alt = xml_attr(n, "alt"), *src = xml_attr(n, "src");
	size_t na = alt ? strlen(alt) : 0, ns = src ? strlen(src) : 0;
	b->text = malloc(ns + na + 2);
	snprintf(b->text, ns + na + 2, "%s\x1d%s", src ? src : "", alt ? alt : "");
	for (char *p = b->text; *p; p++)   /* (.blk: one line, and no stray control characters) */
		if ((unsigned char)*p < 0x20 && *p != '\x1d') *p = ' ';
}

static void handle_block(Bld *g, XNode *n);

/* collect the raw text of <pre>, keeping newlines */
static void collect_raw(Bld *g, XNode *n) {
	for (int i = 0; i < n->nkids; i++) {
		XNode *k = n->kids[i];
		if (!k->tag) {
			for (const char *s = k->text; *s; s++) {
				if (*s == '\r') continue;
				if (*s == '\n') hard_break(g);
				else if (*s == '\t') { for (int j = 0; j < 4; j++) buf_putc(g, ' '); }
				else buf_putc(g, *s);
			}
		} else if (xml_is(k, "br")) hard_break(g);
		else collect_raw(g, k);
	}
}

static void handle_block(Bld *g, XNode *n) {
	const char *st = xml_attr(n, "style");
	if (st && strstr(st, "display:none")) { g->ignored++; return; }
	if (st && strstr(st, "display: none")) { g->ignored++; return; }

	if (xml_is(n, "p") || xml_is(n, "dt") || xml_is(n, "dd") || xml_is(n, "figcaption") || xml_is(n, "td") ||
	    xml_is(n, "th")) {
		int kind = BK_P;
		if (g->quote) kind = BK_QUOTE;
		else if (xml_is(n, "dt")) kind = BK_H4;
		Block *b = bstart(g, kind);
		const char *et = xml_attr(n, "epub:type");
		if (et && strstr(et, "title")) b->kind = BK_H2, set_defaults(b);
		else if (et && strstr(et, "subtitle")) b->kind = BK_H3, set_defaults(b);
		if (g->align) b->align = g->align;
		if (st && strstr(st, "text-align:center")) b->align = AL_CENTER;
		if (st && strstr(st, "text-align:right")) b->align = AL_RIGHT;
		if (st && (strstr(st, "text-indent:0") || strstr(st, "text-indent: 0"))) b->flags |= BF_NOINDENT;
		mark(g, style_attr(st));
		walk_inline(g, n);
		bend(g);
		return;
	}
	if (xml_is(n, "h1") || xml_is(n, "h2") || xml_is(n, "h3") || xml_is(n, "h4") || xml_is(n, "h5") || xml_is(n, "h6")) {
		int kind = BK_H1 + (n->tag[strlen(n->tag) - 1] - '1');
		Block *b = bstart(g, kind);
		if (g->align) b->align = g->align;
		walk_inline(g, n);
		bend(g);
		g->after_head = 1;
		return;
	}
	if (xml_is(n, "hgroup")) {
		for (int i = 0; i < n->nkids; i++) {
			XNode *k = n->kids[i];
			if (!k->tag) continue;
			if (xml_is(k, "p")) {
				Block *b = bstart(g, BK_H2);
				b->align = AL_CENTER;
				walk_inline(g, k);
				bend(g);
			} else if (is_block_tag(k)) handle_block(g, k);
			else { Block *b = bstart(g, BK_H2); b->align = AL_CENTER; walk_inline(g, k); bend(g); }
		}
		g->after_head = 1;
		return;
	}
	if (xml_is(n, "li")) {
		Block *b = bstart(g, BK_LI);
		b->indent = 1200 * (g->list + 1);
		walk_inline(g, n);
		bend(g);
		return;
	}
	if (xml_is(n, "pre")) {
		bstart(g, BK_PRE);
		collect_raw(g, n);
		bend(g);
		return;
	}
	if (xml_is(n, "hr")) { bstart(g, BK_HR); bend(g); return; }
	if (xml_is(n, "img")) { emit_img(g, n); return; }
	if (xml_is(n, "figure")) {
		XNode *im = xml_find(n, "img");
		if (im) emit_img(g, im);
		else walk_blocks(g, n);
		return;
	}
	if (xml_is(n, "blockquote")) { g->quote++; walk_blocks(g, n); g->quote--; return; }
	if (xml_is(n, "ul") || xml_is(n, "ol")) { g->list++; walk_blocks(g, n); g->list--; return; }
	if (xml_is(n, "center")) {
		int save = g->align;
		g->align = AL_CENTER;
		walk_blocks(g, n);
		g->align = save;
		return;
	}
	if (xml_is(n, "tr")) {
		bstart(g, BK_P);
		int first = 1;
		for (int i = 0; i < n->nkids; i++) {
			XNode *k = n->kids[i];
			if (!k->tag || !(xml_is(k, "td") || xml_is(k, "th"))) continue;
			if (!first) { g->pending = 1; put(g, "  ", 2); }
			first = 0;
			walk_inline(g, k);
		}
		bend(g);
		return;
	}
	/* containers and anything unknown: descend */
	walk_blocks(g, n);
}

static void walk_blocks(Bld *g, XNode *n) {
	for (int i = 0; i < n->nkids; i++) {
		XNode *k = n->kids[i];
		if (!k->tag) {
			/* text directly in a container: a paragraph if it has content */
			const char *s = k->text;
			int has = 0;
			for (; *s; s++) if (!isspace((unsigned char)*s) && (unsigned char)*s != 0xA0) { has = 1; break; }
			if (!has) continue;
			Block *b = bstart(g, g->quote ? BK_QUOTE : BK_P);
			if (b->kind == BK_P && !g->after_head) { /* default first-line indent */ }
			if (g->align) b->align = g->align;
			put(g, k->text, (int)strlen(k->text));
			bend(g);
			continue;
		}
		if (xml_is(k, "img")) { emit_img(g, k); continue; }   /* (a picture straight in a <div>, <section>, <body>) */
		if (is_block_tag(k)) {
			int was_head = g->after_head;
			handle_block(g, k);
			if (g->after_head && !was_head) continue;
			g->after_head = 0;
		} else {
			Block *b = bstart(g, g->quote ? BK_QUOTE : BK_P);
			if (g->align) b->align = g->align;
			walk_inline(g, k);
			bend(g);
		}
	}
}

void html_to_blocks(XNode *root, Chapter *out, char *log, size_t logn) {
	Bld g;
	memset(&g, 0, sizeof(g));
	g.c = out;
	g.log = log;
	g.logn = logn;
	XNode *body = xml_find(root, "body");
	walk_blocks(&g, body ? body : root);
	bend(&g);
	free(g.buf);
	/* first paragraph after a heading gets no first-line indent */
	int keep = 0;   /* the blocks opened after a picture that got no text go */
	for (int i = 0; i < out->n; i++) {
		Block *b = &out->b[i];
		int empty = 1;
		for (const char *q = b->text ? b->text : ""; *q && empty; q++) {
			if (*q == '\x1f') { if (q[1]) q++; }
			else if (*q != ' ') empty = 0;
		}
		if (b->flags & BF_AFTER_IMG && empty) { free(b->text); continue; }
		b->flags &= ~BF_AFTER_IMG;
		out->b[keep++] = *b;
	}
	out->n = keep;
	int prev_break = 1;   /* chapter opener, headings, scene breaks, quotes & images -> flush-left next paragraph */
	for (int i = 0; i < out->n; i++) {
		Block *b = &out->b[i];
		if (b->kind == BK_P) {
			if (prev_break || (b->flags & BF_NOINDENT)) b->flags |= BF_NOINDENT;
		}
		prev_break = (b->kind >= BK_H1 && b->kind <= BK_H6) || b->kind == BK_HR ||
			     b->kind == BK_QUOTE || b->kind == BK_IMG || b->kind == BK_BREAK;
	}
	if (g.ignored && log && logn)
		snprintf(log + strlen(log), logn - strlen(log), "  html: %d inline image(s)/hidden nodes dropped\n", g.ignored);
}
