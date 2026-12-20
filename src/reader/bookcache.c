/* bookcache.c — see bookcache.h */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "bookcache.h"

int book_meta_get(const char *buf, const char *key, char *out, size_t n) {
	if (n) out[0] = 0;
	if (!buf || !key) return 0;
	size_t kl = strlen(key);
	for (const char *p = buf; *p;) {
		size_t len = strcspn(p, "\n");
		if (len > kl && !strncmp(p, key, kl) && p[kl] == '=') {
			size_t v = len - kl - 1;
			if (n) {
				if (v >= n) v = n - 1;
				memcpy(out, p + kl + 1, v);
				out[v] = 0;
			}
			return 1;
		}
		p += len + (p[len] == '\n');
	}
	return 0;
}

void book_plain_buf(const char *s, char *out, size_t n) {
	if (!n) return;
	size_t k = 0;
	for (; s && *s && k + 1 < n; s++) {
		if (*s == '\x1f') { if (s[1]) s++; continue; }
		out[k++] = *s == '\x1e' ? ' ' : *s;
	}
	out[k] = 0;
}

char *book_plain_dup(const char *s) {
	if (!s) return strdup("");
	char *o = malloc(strlen(s) + 1);
	if (!o) return NULL;
	char *p = o;
	for (; *s; s++) {
		if (*s == '\x1f') { if (s[1]) s++; continue; }
		*p++ = *s == '\x1e' ? ' ' : *s;
	}
	*p = 0;
	char *t = o;
	while (*t == ' ') t++;
	size_t n = strlen(t);
	while (n && t[n - 1] == ' ') t[--n] = 0;
	if (t != o) memmove(o, t, n + 1);
	return o;
}

const char *book_ingest_ext_ok(const char *path) {
	if (!path) return NULL;
	const char *e = strrchr(path, '.');
	if (!e) return NULL;
	return (!strcasecmp(e, ".epub") || !strcasecmp(e, ".azw3") || !strcasecmp(e, ".azw") ||
		!strcasecmp(e, ".mobi") || !strcasecmp(e, ".kfx")) ? e : NULL;
}

int book_bare_heading(const char *s) {
	if (!s || !*s || strlen(s) > 12) return 0;
	return !strncasecmp(s, "chapter", 7) || !strncasecmp(s, "part", 4) ||
	       !strncasecmp(s, "book", 4) || isdigit((unsigned char)s[0]);
}

int book_read_state(const char *home, const char *sha, BookState *st) {
	memset(st, 0, sizeof(*st));
	st->ch = st->blk0 = st->blk1 = st->pct = -1;
	st->lp_ch = st->lp_blk = st->lp_wi = -1;
	st->back_ch = st->back_pg = st->back_blk = st->back_pct = -1;
	if (!home || !sha || !*sha) return 0;
	char p[1400], b[220];
	snprintf(p, sizeof(p), "%s/books/%s.state", home, sha);
	FILE *f = fopen(p, "r");
	if (!f) return 0;
	int ok = 0;
	if (fgets(b, sizeof(b), f)) {
		st->nfields = sscanf(b, "%d\t%d\t%f\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d",
				     &st->ch, &st->pg, &st->pt, &st->blk0, &st->blk1, &st->pct,
				     &st->lp_ch, &st->lp_blk, &st->lp_wi,
				     &st->back_ch, &st->back_pg, &st->back_blk, &st->back_pct);
		ok = st->nfields > 0;
	}
	fclose(f);
	return ok;
}
