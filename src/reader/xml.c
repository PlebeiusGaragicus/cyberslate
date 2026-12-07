/*
 * xml.c — see xml.h. A hand-written, forgiving parser: it skips comments,
 * processing instructions, CDATA and doctypes, decodes the XML entities and the
 * common HTML named entities, repairs mismatched end tags by popping the stack,
 * and treats the usual HTML void elements as self-closing.
 */
#include "xml.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct { char *s; int n, c; } Str;
static void str_putc(Str *b, char c) {
	if (b->n + 1 >= b->c) { b->c = b->c ? b->c * 2 : 64; b->s = realloc(b->s, b->c); }
	b->s[b->n++] = c;
	b->s[b->n] = 0;
}
static void str_puts(Str *b, const char *s, int n) {
	for (int i = 0; i < n; i++) str_putc(b, s[i]);
}
static void utf8_put(Str *b, unsigned cp) {
	if (cp < 0x80) str_putc(b, (char)cp);
	else if (cp < 0x800) {
		str_putc(b, (char)(0xC0 | (cp >> 6)));
		str_putc(b, (char)(0x80 | (cp & 0x3F)));
	} else if (cp < 0x10000) {
		str_putc(b, (char)(0xE0 | (cp >> 12)));
		str_putc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
		str_putc(b, (char)(0x80 | (cp & 0x3F)));
	} else {
		str_putc(b, (char)(0xF0 | (cp >> 18)));
		str_putc(b, (char)(0x80 | ((cp >> 12) & 0x3F)));
		str_putc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
		str_putc(b, (char)(0x80 | (cp & 0x3F)));
	}
}

static struct { const char *name; unsigned cp; } ENT[] = {
	{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''},
	{"nbsp", 0xA0}, {"iexcl", 0xA1}, {"cent", 0xA2}, {"pound", 0xA3}, {"curren", 0xA4},
	{"yen", 0xA5}, {"brvbar", 0xA6}, {"sect", 0xA7}, {"uml", 0xA8}, {"copy", 0xA9},
	{"ordf", 0xAA}, {"laquo", 0xAB}, {"not", 0xAC}, {"shy", 0xAD}, {"reg", 0xAE},
	{"macr", 0xAF}, {"deg", 0xB0}, {"plusmn", 0xB1}, {"sup2", 0xB2}, {"sup3", 0xB3},
	{"acute", 0xB4}, {"micro", 0xB5}, {"para", 0xB6}, {"middot", 0xB7}, {"cedil", 0xB8},
	{"sup1", 0xB9}, {"ordm", 0xBA}, {"raquo", 0xBB}, {"frac14", 0xBC}, {"frac12", 0xBD},
	{"frac34", 0xBE}, {"iquest", 0xBF}, {"Agrave", 0xC0}, {"Aacute", 0xC1}, {"Acirc", 0xC2},
	{"Atilde", 0xC3}, {"Auml", 0xC4}, {"Aring", 0xC5}, {"AElig", 0xC6}, {"Ccedil", 0xC7},
	{"Egrave", 0xC8}, {"Eacute", 0xC9}, {"Ecirc", 0xCA}, {"Euml", 0xCB}, {"Igrave", 0xCC},
	{"Iacute", 0xCD}, {"Icirc", 0xCE}, {"Iuml", 0xCF}, {"ETH", 0xD0}, {"Ntilde", 0xD1},
	{"Ograve", 0xD2}, {"Oacute", 0xD3}, {"Ocirc", 0xD4}, {"Otilde", 0xD5}, {"Ouml", 0xD6},
	{"times", 0xD7}, {"Oslash", 0xD8}, {"Ugrave", 0xD9}, {"Uacute", 0xDA}, {"Ucirc", 0xDB},
	{"Uuml", 0xDC}, {"Yacute", 0xDD}, {"THORN", 0xDE}, {"szlig", 0xDF}, {"agrave", 0xE0},
	{"aacute", 0xE1}, {"acirc", 0xE2}, {"atilde", 0xE3}, {"auml", 0xE4}, {"aring", 0xE5},
	{"aelig", 0xE6}, {"ccedil", 0xE7}, {"egrave", 0xE8}, {"eacute", 0xE9}, {"ecirc", 0xEA},
	{"euml", 0xEB}, {"igrave", 0xEC}, {"iacute", 0xED}, {"icirc", 0xEE}, {"iuml", 0xEF},
	{"eth", 0xF0}, {"ntilde", 0xF1}, {"ograve", 0xF2}, {"oacute", 0xF3}, {"ocirc", 0xF4},
	{"otilde", 0xF5}, {"ouml", 0xF6}, {"divide", 0xF7}, {"oslash", 0xF8}, {"ugrave", 0xF9},
	{"uacute", 0xFA}, {"ucirc", 0xFB}, {"uuml", 0xFC}, {"yacute", 0xFD}, {"thorn", 0xFE},
	{"yuml", 0xFF}, {"OElig", 0x152}, {"oelig", 0x153}, {"Scaron", 0x160}, {"scaron", 0x161},
	{"Yuml", 0x178}, {"fnof", 0x192}, {"circ", 0x2C6}, {"tilde", 0x2DC}, {"ensp", 0x2002},
	{"emsp", 0x2003}, {"thinsp", 0x2009}, {"zwnj", 0x200C}, {"zwj", 0x200D}, {"lrm", 0x200E},
	{"rlm", 0x200F}, {"ndash", 0x2013}, {"mdash", 0x2014}, {"lsquo", 0x2018}, {"rsquo", 0x2019},
	{"sbquo", 0x201A}, {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"bdquo", 0x201E}, {"dagger", 0x2020},
	{"Dagger", 0x2021}, {"bull", 0x2022}, {"hellip", 0x2026}, {"permil", 0x2030}, {"prime", 0x2032},
	{"Prime", 0x2033}, {"lsaquo", 0x2039}, {"rsaquo", 0x203A}, {"oline", 0x203E}, {"frasl", 0x2044},
	{"euro", 0x20AC}, {"trade", 0x2122}, {"larr", 0x2190}, {"uarr", 0x2191}, {"rarr", 0x2192},
	{"darr", 0x2193}, {"harr", 0x2194}, {"minus", 0x2212}, {"lowast", 0x2217}, {"radic", 0x221A},
	{"infin", 0x221E}, {"ne", 0x2260}, {"le", 0x2264}, {"ge", 0x2265}, {"sim", 0x223C},
	{"prop", 0x221D}, {"asymp", 0x2248}, {"equiv", 0x2261}, {"oplus", 0x2295}, {"otimes", 0x2297},
	{"perp", 0x22A5}, {"sdot", 0x22C5}, {"alpha", 0x3B1}, {"beta", 0x3B2}, {"gamma", 0x3B3},
	{"delta", 0x3B4}, {"epsilon", 0x3B5}, {"theta", 0x3B8}, {"lambda", 0x3BB}, {"mu", 0x3BC},
	{"pi", 0x3C0}, {"sigma", 0x3C3}, {"phi", 0x3C6}, {"omega", 0x3C9}, {"Omega", 0x3A9},
	{"Delta", 0x394}, {"Sigma", 0x3A3}, {"Pi", 0x3A0}, {"Lambda", 0x39B},
};

static unsigned entity(const char *s, int n, int *used) {
	*used = 0;
	if (n < 2 || s[0] != '&') return 0;
	if (s[1] == '#') {
		unsigned v = 0;
		int i = 2;
		if (i < n && (s[i] == 'x' || s[i] == 'X')) {
			for (i = 3; i < n && isxdigit((unsigned char)s[i]); i++) v = v * 16 + (isdigit((unsigned char)s[i]) ? s[i] - '0' : tolower(s[i]) - 'a' + 10);
		} else {
			for (; i < n && isdigit((unsigned char)s[i]); i++) v = v * 10 + (s[i] - '0');
		}
		if (i < n && s[i] == ';' && i > 2) { *used = i + 1; return v; }
		return 0;
	}
	for (size_t k = 0; k < sizeof(ENT) / sizeof(ENT[0]); k++) {
		int l = (int)strlen(ENT[k].name);
		if (1 + l < n && !strncmp(s + 1, ENT[k].name, l) && s[1 + l] == ';') {   /* (1 + l: the ";" may end the text) */
			*used = 2 + l;
			return ENT[k].cp;
		}
	}
	return 0;
}

static void decode(const char *s, int n, Str *out) {
	for (int i = 0; i < n;) {
		if (s[i] == '&') {
			int used = 0;
			unsigned cp = entity(s + i, n - i, &used);
			if (used) { utf8_put(out, cp); i += used; continue; }
		}
		str_putc(out, s[i++]);
	}
}

/* ---- DOM --------------------------------------------------------------------- */
static XNode *node_new(const char *tag) {
	XNode *n = calloc(1, sizeof(*n));
	n->tag = tag ? strdup(tag) : NULL;
	return n;
}
static void node_kid(XNode *p, XNode *k) {
	if (p->nkids == p->ckids) { p->ckids = p->ckids ? p->ckids * 2 : 8; p->kids = realloc(p->kids, p->ckids * sizeof(*p->kids)); }
	p->kids[p->nkids++] = k;
}
static void node_attr(XNode *n, const char *name, const char *val) {
	if (n->nattrs == n->cattrs) {
		n->cattrs = n->cattrs ? n->cattrs * 2 : 8;
		n->anames = realloc(n->anames, n->cattrs * sizeof(*n->anames));
		n->avals = realloc(n->avals, n->cattrs * sizeof(*n->avals));
	}
	n->anames[n->nattrs] = strdup(name);
	n->avals[n->nattrs] = strdup(val ? val : "");
	n->nattrs++;
}
static void node_text(XNode *p, const char *s, int n) {
	Str b = {0};
	decode(s, n, &b);
	if (!b.n) { free(b.s); return; }
	XNode *t = node_new(NULL);
	t->text = b.s;
	node_kid(p, t);
}

static int is_void(const char *tag) {
	static const char *v[] = {"br", "img", "hr", "meta", "link", "input", "area", "base", "col",
				  "embed", "source", "track", "wbr", "param"};
	for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++)
		if (!strcasecmp(tag, v[i])) return 1;
	return 0;
}

static int name_char(int c) { return isalnum(c) || c == ':' || c == '_' || c == '-' || c == '.'; }

XNode *xml_parse(const char *buf, size_t len) {
	const char *p = buf, *end = buf + len;
	if (len >= 3 && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
	XNode *root = node_new("#document");
	XNode *stack[256];
	int sp = 0;
	stack[sp++] = root;
	while (p < end) {
		if (*p != '<') {
			const char *t = p;
			while (p < end && *p != '<') p++;
			node_text(stack[sp - 1], t, (int)(p - t));
			continue;
		}
		if (p + 1 < end && p[1] == '!') {
			if (p + 3 < end && !strncmp(p, "<!--", 4)) {
				const char *e = strstr(p + 4, "-->");
				p = e ? e + 3 : end;
			} else if (p + 8 < end && !strncmp(p, "<![CDATA[", 9)) {
				const char *e = strstr(p + 9, "]]>");
				const char *ce = e ? e : end;
				XNode *t = node_new(NULL);
				Str b = {0};
				str_puts(&b, p + 9, (int)(ce - (p + 9)));
				t->text = b.s ? b.s : strdup("");
				node_kid(stack[sp - 1], t);
				p = e ? e + 3 : end;
			} else {
				const char *e = memchr(p, '>', end - p);
				p = e ? e + 1 : end;
			}
			continue;
		}
		if (p + 1 < end && p[1] == '?') {
			const char *e = strstr(p + 2, "?>");
			p = e ? e + 2 : end;
			continue;
		}
		if (p + 1 < end && p[1] == '/') {
			const char *q = p + 2;
			const char *s = q;
			while (q < end && name_char((unsigned char)*q)) q++;
			int l = (int)(q - s);
			/* pop to the matching tag; if it is not on the stack, ignore */
			int found = -1;
			for (int i = sp - 1; i >= 1; i--) {
				if ((int)strlen(stack[i]->tag) == l && !strncasecmp(stack[i]->tag, s, l)) { found = i; break; }
			}
			if (found > 0) sp = found;
			while (q < end && *q != '>') q++;
			p = q < end ? q + 1 : end;
			continue;
		}
		/* start tag */
		const char *q = p + 1;
		const char *s = q;
		while (q < end && name_char((unsigned char)*q)) q++;
		int l = (int)(q - s);
		if (!l) { p++; continue; }
		char tag[128];
		if (l >= (int)sizeof(tag)) l = sizeof(tag) - 1;
		memcpy(tag, s, l);
		tag[l] = 0;
		XNode *n = node_new(tag);
		int self = 0;
		while (q < end && *q != '>') {
			while (q < end && isspace((unsigned char)*q)) q++;
			if (q < end && *q == '/') { self = 1; q++; continue; }
			if (q >= end || *q == '>') break;
			const char *as = q;
			while (q < end && name_char((unsigned char)*q)) q++;
			if (q == as && *q != '=') { q++; continue; }   /* (a stray character, " or “: skipped, else the loop never ends) */
			char an[128];
			int al = (int)(q - as);
			if (al >= (int)sizeof(an)) al = sizeof(an) - 1;
			memcpy(an, as, al);
			an[al] = 0;
			while (q < end && isspace((unsigned char)*q)) q++;
			Str av = {0};
			if (q < end && *q == '=') {
				q++;
				while (q < end && isspace((unsigned char)*q)) q++;
				if (q < end && (*q == '"' || *q == '\'')) {
					char quote = *q++;
					const char *vs = q;
					while (q < end && *q != quote) q++;
					decode(vs, (int)(q - vs), &av);
					if (q < end) q++;
				} else {
					const char *vs = q;
					while (q < end && !isspace((unsigned char)*q) && *q != '>') q++;
					decode(vs, (int)(q - vs), &av);
				}
			}
			if (al) node_attr(n, an, av.s);
			free(av.s);
		}
		if (q < end && *q == '>') q++;
		p = q;
		node_kid(stack[sp - 1], n);
		if (!self && !is_void(tag) && sp < (int)(sizeof(stack) / sizeof(stack[0]))) stack[sp++] = n;
	}
	return root;
}

void xml_free(XNode *n) {
	if (!n) return;
	for (int i = 0; i < n->nkids; i++) xml_free(n->kids[i]);
	free(n->kids);
	free(n->tag);
	free(n->text);
	for (int i = 0; i < n->nattrs; i++) { free(n->anames[i]); free(n->avals[i]); }
	free(n->anames);
	free(n->avals);
	free(n);
}

const char *xml_attr(const XNode *n, const char *name) {
	if (!n) return NULL;
	for (int i = 0; i < n->nattrs; i++) {
		if (!strcasecmp(n->anames[i], name)) return n->avals[i];
		const char *c = strchr(n->anames[i], ':');
		if (c && !strcasecmp(c + 1, name)) return n->avals[i];
	}
	return NULL;
}

int xml_is(const XNode *n, const char *tag) {
	if (!n || !n->tag) return 0;
	const char *t = strchr(n->tag, ':');
	t = t ? t + 1 : n->tag;
	const char *u = strchr(tag, ':');
	u = u ? u + 1 : tag;
	return !strcasecmp(t, u);
}

XNode *xml_find(XNode *n, const char *tag) {
	if (!n) return NULL;
	for (int i = 0; i < n->nkids; i++) {
		if (xml_is(n->kids[i], tag)) return n->kids[i];
		XNode *r = xml_find(n->kids[i], tag);
		if (r) return r;
	}
	return NULL;
}
