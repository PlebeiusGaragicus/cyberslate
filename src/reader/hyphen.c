/*
 * hyphen.c — Fast pure-C TeX/Liang hyphenation engine.
 *
 * Parses standard UTF-8 Hunspell/TeX hyphenation pattern files (e.g. hyph_en_US.dic)
 * into a flat open-addressed hash table (~240 KB, ~3 ms load once, <1 us per word).
 */
#include "hyphen.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HT_BITS 15
#define HT_SIZE (1u << HT_BITS)   /* 32768 slots (~34% load for 11k patterns) */
#define HT_MASK (HT_SIZE - 1u)

typedef struct {
	unsigned hash;
	int key_off;     /* offset into arena (NUL-terminated lowercase ASCII key); -1 = empty */
	int val_off;     /* offset into arena (key_len + 1 bytes of 0..9 digits) */
	unsigned char klen;
} HSlot;

static HSlot *ht;
static unsigned char *arena;
static int alen, acap;
static int left_min = 2, right_min = 3;
static int hyph_loaded;

static unsigned fnv1a(const char *s, int n) {
	unsigned h = 2166136261u;
	for (int i = 0; i < n; i++) h = (h ^ (unsigned char)s[i]) * 16777619u;
	return h ? h : 1u;
}

static int arena_alloc(int n) {
	if (alen + n > acap) {
		int nc = acap ? acap * 2 : 262144;
		while (nc < alen + n) nc *= 2;
		unsigned char *na = realloc(arena, (size_t)nc);
		if (!na) return -1;
		arena = na, acap = nc;
	}
	int off = alen;
	alen += n;
	return off;
}

static void ht_put(const char *key, int klen, const unsigned char *vals) {
	if (klen <= 0 || klen > 31) return;
	unsigned h = fnv1a(key, klen);
	unsigned idx = h & HT_MASK;
	for (unsigned probe = 0; probe < HT_SIZE; probe++) {
		HSlot *s = &ht[(idx + probe) & HT_MASK];
		if (s->key_off < 0) {
			int ko = arena_alloc(klen + 1);
			int vo = arena_alloc(klen + 1);
			if (ko < 0 || vo < 0) return;
			memcpy(arena + ko, key, (size_t)klen);
			arena[ko + klen] = 0;
			memcpy(arena + vo, vals, (size_t)(klen + 1));
			s->hash = h, s->key_off = ko, s->val_off = vo, s->klen = (unsigned char)klen;
			return;
		}
		if (s->hash == h && s->klen == (unsigned char)klen && !memcmp(arena + s->key_off, key, (size_t)klen)) {
			/* Merge maximum weights if duplicate pattern appears */
			unsigned char *dst = arena + s->val_off;
			for (int i = 0; i <= klen; i++) if (vals[i] > dst[i]) dst[i] = vals[i];
			return;
		}
	}
}

static const unsigned char *ht_get(const char *key, int klen) {
	unsigned h = fnv1a(key, klen);
	unsigned idx = h & HT_MASK;
	for (unsigned probe = 0; probe < HT_SIZE; probe++) {
		const HSlot *s = &ht[(idx + probe) & HT_MASK];
		if (s->key_off < 0) return NULL;
		if (s->hash == h && s->klen == (unsigned char)klen && !memcmp(arena + s->key_off, key, (size_t)klen))
			return arena + s->val_off;
	}
	return NULL;
}

void hyphen_init(const char *dir) {
	if (hyph_loaded || !dir || !dir[0]) return;
	hyph_loaded = 1;
	char path[700];
	snprintf(path, sizeof(path), "%s/dict/hyph_en_US.dic", dir);
	FILE *f = fopen(path, "r");
	if (!f) return;

	ht = malloc(sizeof(HSlot) * HT_SIZE);
	if (!ht) { fclose(f); return; }
	for (unsigned i = 0; i < HT_SIZE; i++) ht[i].key_off = -1;

	char line[256];
	int first = 1;
	while (fgets(line, sizeof(line), f)) {
		size_t n = strlen(line);
		while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
		if (!n) continue;
		if (first) {
			first = 0;
			/* Skip charset header line (e.g. "UTF-8" or "ISO8859-1") */
			if (!strncmp(line, "UTF", 3) || !strncmp(line, "ISO", 3)) continue;
		}
		if (line[0] == '%' || line[0] == '#') continue;
		if (!strncmp(line, "LEFTHYPHENMIN", 13)) {
			int v = atoi(line + 13);
			if (v >= 2 && v <= 5) left_min = v;
			continue;
		}
		if (!strncmp(line, "RIGHTHYPHENMIN", 14)) {
			int v = atoi(line + 14);
			if (v >= 2 && v <= 5) right_min = v;
			continue;
		}
		if (!strncmp(line, "COMPOUND", 8) || !strncmp(line, "NEXTLEVEL", 9)) continue;
		/* Non-standard slash rule (e.g. German ck -> k-k): strip after '/' */
		char *slash = strchr(line, '/');
		if (slash) *slash = 0;

		char key[64];
		unsigned char vals[65];
		memset(vals, 0, sizeof(vals));
		int kl = 0, bad = 0;
		for (const char *p = line; *p && kl < 31; p++) {
			unsigned char ch = (unsigned char)*p;
			if (ch >= '0' && ch <= '9') {
				vals[kl] = (unsigned char)(ch - '0');
			} else if (ch == '.' || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) {
				key[kl++] = (char)tolower(ch);
			} else {
				bad = 1;
				break;
			}
		}
		if (!bad && kl > 0) ht_put(key, kl, vals);
	}
	fclose(f);
}

static int is_ascii_letter(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

int hyphen_points(const char *word, int len, unsigned char *breaks) {
	if (!ht || !word || len < 5 || !breaks) return 0;
	memset(breaks, 0, (size_t)len);

	/* Find inner ASCII alphabetic core (skip leading/trailing quotes, parens, punctuation). */
	int a = 0, b = len;
	while (a < b && !is_ascii_letter((unsigned char)word[a])) a++;
	while (b > a && !is_ascii_letter((unsigned char)word[b - 1])) b--;
	int wlen = b - a;
	if (wlen < left_min + right_min || wlen > 48) return 0;

	/* Reject words containing non-letters inside the core (URLs, contractions, numbers) or ALL-CAPS acronyms. */
	int upper = 0;
	char buf[56];
	buf[0] = '.';
	for (int i = 0; i < wlen; i++) {
		unsigned char ch = (unsigned char)word[a + i];
		if (!is_ascii_letter(ch)) return 0;
		if (ch >= 'A' && ch <= 'Z') upper++;
		buf[1 + i] = (char)tolower(ch);
	}
	if (upper == wlen) return 0;   /* never hyphenate ALL-CAPS */
	buf[1 + wlen] = '.';
	int blen = wlen + 2;

	unsigned char pts[58];
	memset(pts, 0, (size_t)(blen + 1));

	/* Match every substring of ".word." against the Liang pattern table. */
	for (int i = 0; i < blen; i++) {
		int maxl = blen - i;
		if (maxl > 16) maxl = 16;
		for (int l = 1; l <= maxl; l++) {
			const unsigned char *v = ht_get(buf + i, l);
			if (!v) continue;
			for (int k = 0; k <= l; k++) {
				if (v[k] > pts[i + k]) pts[i + k] = v[k];
			}
		}
	}

	/* pts[1 + j] corresponds to a break between core letters j-1 and j (i.e. after byte a + j - 1). */
	int count = 0;
	for (int j = left_min; j <= wlen - right_min; j++) {
		if (pts[1 + j] & 1) {
			breaks[a + j - 1] = 1;
			count++;
		}
	}
	return count;
}
