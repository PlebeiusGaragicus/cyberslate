/* json.c — see json.h */
#include "json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int json_parse(const char *s, size_t len, jtok *t, int max) {
	int n = 0, stack[64], sp = 0;
	size_t i = 0;
	while (i < len) {
		char c = s[i];
		if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ',' || c == ':') { i++; continue; }
		if (c == '{' || c == '[') {
			if (n >= max) return -2;
			if (sp >= 64) return -1;
			if (sp) t[stack[sp - 1]].size++;
			t[n] = (jtok){c == '{' ? J_OBJ : J_ARR, (int)i, -1, 0};
			stack[sp++] = n++;
			i++;
			continue;
		}
		if (c == '}' || c == ']') {
			if (!sp) return -1;
			t[stack[--sp]].end = (int)i + 1;
			i++;
			if (!sp) return n;   /* one top-level value */
			continue;
		}
		if (n >= max) return -2;
		if (sp) t[stack[sp - 1]].size++;
		if (c == '"') {
			size_t a = ++i;
			while (i < len && s[i] != '"') i += s[i] == '\\' ? 2 : 1;
			if (i >= len) return -1;
			t[n++] = (jtok){J_STR, (int)a, (int)i, 0};
			i++;
		} else {
			size_t a = i;
			while (i < len && !strchr(" \t\n\r,:]}", s[i])) i++;
			t[n++] = (jtok){J_PRIM, (int)a, (int)i, 0};
			if (!sp) return n;
		}
	}
	return sp ? -1 : n;
}

int json_skip(const jtok *t, int i) {
	int left = 1;
	while (left > 0) left += t[i++].size - 1;
	return i;
}

int json_get(const char *s, const jtok *t, int obj, const char *key) {
	if (obj < 0 || t[obj].type != J_OBJ) return -1;
	int i = obj + 1;
	for (int k = 0; k < t[obj].size / 2; k++) {
		if (json_eq(s, t, i, key)) return i + 1;
		i = json_skip(t, i + 1);
	}
	return -1;
}

int json_at(const jtok *t, int arr, int n) {
	if (arr < 0 || n < 0 || t[arr].type != J_ARR || n >= t[arr].size) return -1;
	int i = arr + 1;
	while (n--) i = json_skip(t, i);
	return i;
}

int json_eq(const char *s, const jtok *t, int i, const char *lit) {
	if (i < 0) return 0;
	size_t l = strlen(lit);
	return t[i].type == J_STR && (size_t)(t[i].end - t[i].start) == l && !memcmp(s + t[i].start, lit, l);
}

static int hex4(const char *p) {
	int v = 0;
	for (int k = 0; k < 4; k++) {
		char c = p[k];
		v <<= 4;
		if (c >= '0' && c <= '9') v |= c - '0';
		else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
		else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
		else return -1;
	}
	return v;
}
static size_t put_utf8(char *o, unsigned c) {
	if (c < 0x80) { o[0] = c; return 1; }
	if (c < 0x800) { o[0] = 0xC0 | c >> 6; o[1] = 0x80 | (c & 0x3F); return 2; }
	if (c < 0x10000) { o[0] = 0xE0 | c >> 12; o[1] = 0x80 | (c >> 6 & 0x3F); o[2] = 0x80 | (c & 0x3F); return 3; }
	o[0] = 0xF0 | c >> 18, o[1] = 0x80 | (c >> 12 & 0x3F), o[2] = 0x80 | (c >> 6 & 0x3F), o[3] = 0x80 | (c & 0x3F);
	return 4;
}

/* unescape into out (at least end-start+1 bytes: never longer than the source) */
static size_t unescape(const char *p, const char *e, char *out) {
	char *o = out;
	while (p < e) {
		if (*p != '\\') { *o++ = *p++; continue; }
		p++;
		if (p >= e) break;
		char c = *p++;
		switch (c) {
		case 'n': *o++ = '\n'; break;
		case 't': *o++ = '\t'; break;
		case 'r': *o++ = '\r'; break;
		case 'b': *o++ = '\b'; break;
		case 'f': *o++ = '\f'; break;
		case 'u': {
			if (e - p < 4) { p = e; break; }
			int v = hex4(p);
			p += 4;
			if (v < 0) break;
			unsigned cp = v;
			if (cp >= 0xD800 && cp < 0xDC00 && e - p >= 6 && p[0] == '\\' && p[1] == 'u') {
				int lo = hex4(p + 2);
				if (lo >= 0xDC00 && lo < 0xE000) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00), p += 6;
			}
			if (cp >= 0xD800 && cp < 0xE000) cp = 0xFFFD;
			o += put_utf8(o, cp);   /* ≤ 4 bytes from ≥ 6 source bytes */
			break;
		}
		default: *o++ = c;
		}
	}
	*o = 0;
	return o - out;
}

size_t json_str(const char *s, const jtok *t, int i, char *out, size_t n) {
	if (!n) return 0;
	if (i < 0 || (t[i].type != J_STR && t[i].type != J_PRIM)) { out[0] = 0; return 0; }
	size_t l = (size_t)(t[i].end - t[i].start);
	char buf[1025], *tmp = NULL;
	if (l + 1 > sizeof(buf)) {
		tmp = malloc(l + 1);
		if (!tmp) { out[0] = 0; return 0; }
	}
	char *u = tmp ? tmp : buf;
	size_t m = unescape(s + t[i].start, s + t[i].end, u);
	if (m >= n) {
		m = n - 1;
		while (m > 0 && ((unsigned char)u[m] & 0xC0) == 0x80) m--;   /* don't split a character */
	}
	memcpy(out, u, m);
	out[m] = 0;
	free(tmp);
	return m;
}

char *json_strdup(const char *s, const jtok *t, int i) {
	if (i < 0 || (t[i].type != J_STR && t[i].type != J_PRIM)) return strdup("");
	char *o = malloc(t[i].end - t[i].start + 1);
	if (o) unescape(s + t[i].start, s + t[i].end, o);
	return o;
}

long long json_int(const char *s, const jtok *t, int i) {
	if (i < 0) return 0;
	return strtoll(s + t[i].start, NULL, 10);
}

void json_put(char **b, size_t *len, size_t *cap, const char *s, size_t n) {
	if (n > (size_t)-1 - *len - 1) return;
	if (*len + n + 1 > *cap) {
		size_t c = *cap ? *cap : 256;
		while (*len + n + 1 > c) {
			if (c > ((size_t)-1) / 2) { c = *len + n + 1; break; }
			c *= 2;
		}
		char *nb = realloc(*b, c);
		if (!nb) return;
		*b = nb, *cap = c;
	}
	if (!*b) return;
	memcpy(*b + *len, s, n);
	*len += n;
	(*b)[*len] = 0;
}

void json_quote(char **b, size_t *len, size_t *cap, const char *s, size_t n) {
	json_put(b, len, cap, "\"", 1);
	size_t run = 0;
	for (size_t i = 0; i < n; i++) {
		const char *esc = NULL;
		switch (s[i]) {
		case '\n': esc = "\\n"; break;
		case '"': esc = "\\\""; break;
		case '\\': esc = "\\\\"; break;
		case '\r': esc = "\\r"; break;
		case '\t': esc = "\\t"; break;
		case '\b': esc = "\\b"; break;
		case '\f': esc = "\\f"; break;
		}
		char u[8];   /* RFC 8259 requires all control characters < 0x20 (e.g. \x1d image separators) to be \u00XX-escaped */
		if (!esc && (unsigned char)s[i] < 0x20) snprintf(u, sizeof(u), "\\u%04x", (unsigned char)s[i]), esc = u;
		if (!esc) continue;
		json_put(b, len, cap, s + run, i - run);
		json_put(b, len, cap, esc, strlen(esc));
		run = i + 1;
	}
	json_put(b, len, cap, s + run, n - run);
	json_put(b, len, cap, "\"", 1);
}
