/*
 * dict.c — the keyboard's dictionary (see dict.h).
 *
 * rossini/dict/en.txt ("word<TAB>frequency", tools/make-dict.py) is read once
 * into memory (~71,000 words, ~3 MB) and sorted by its key: the word's letters
 * in lower case, without apostrophes ("don't" → "dont").
 *
 * Decoding a typed word uses where each finger landed, not just which key was
 * hit (how phone keyboards correct): a word's cost is the best alignment of
 * the touches with its letters, where a touch costs half its squared distance
 * from the letter's key centre in units of 0.42 key (a touch on the next key's
 * centre = 2.8), an
 * extra touch E, a missed letter M (a missed double letter less), a swapped
 * pair T plus the two crossed distances; plus LAMBDA x ln(how much rarer than
 * the most common word). Only words within 2 letters of the touch count whose
 * first letter is near the first touch are scored: the list is sorted by key, so
 * each first letter is one range; a word's alignment stops as soon as it can't
 * beat the candidates already found.
 *
 * Swipes (dict_swipe): the path and each candidate's ideal path (straight lines
 * between its key centres, repeated letters once) are resampled to SW_N points
 * by length; cost = SW_LOC x mean distance between them (in keys) + SW_COVER x
 * sum over letters of (how far the path passes from the key - 0.4 key)^2 +
 * SW_LAMBDA x rarity. Candidates start within SW_END keys of the path's start
 * and end within SW_END of its end. Tuned on 14 real PW2 swipes (13 right).
 */
#include <ctype.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "dict.h"
#include "ui.h"

#define E_EXTRA 4.0     /* a touch that belongs to no letter */
#define E_DOUBLE 1.5    /* … on the same key as the touch before ("iff" → "if": fast typing doubles taps) */
#define FIRST_CHANGE 1.0 /* a word whose first letter isn't the first key touched (people rarely miss the first) */
#define M_MISS 4.5      /* a letter with no touch */
#define M_DOUBLE 1.0    /* … that repeats the letter before it ("leter" → "letter") */
#define T_SWAP 1.5      /* two touches in the wrong order ("teh") */
#define MATCH_MAX 8.0   /* a touch far from the letter: a substitution at most */
#define LAMBDA 0.5      /* weight of rarity */
#define FIRST_MAX 4.5   /* the first letter's key must be within ~1.5 keys of the first touch */
#define USER_FREQ 50000 /* a word the user taught: fairly common */
#define SW_N 32
/* swipe weights: variables so `kapps dict-eval` can try others (env DICT_SW_LOC etc.) */
static double SW_LOC = 4.0, SW_COVER = 0.75, SW_LAMBDA = 0.25, SW_END = 1.2;
static double SW_ENDW = 0.5, SW_ORDER = 1;   /* end precision; letters covered in order */
static double SW_DTW = 3, SW_SHAPE = 1;   /* elastic matching band; shape weight */
#define SW_RESCORE 40   /* candidates the cheap score keeps for the elastic + shape comparison */
#define KB_Y_BENCH 626   /* the keyboard's top on the design canvas (keyboard.h KB_Y) */

typedef struct { const char *w; char *k; unsigned freq; unsigned char klen; } Entry;
static Entry *ents;
static int nents, cap_ents, loaded, ready;   /* ready: loaded and sorted (dict_load_bg's thread sets it last) */
static double lnmax;
static double cx[26], cy[26], sx = 37, sy = 48;   /* key centres; ~half a key, across and down */
static double pitch = 74.6, rowh = 96;             /* a key across, a row down */
static int have_keys;

static void make_key(const char *w, char *k, size_t n) {
	size_t j = 0;
	for (; *w && j + 1 < n; w++)
		if (isalpha((unsigned char)*w)) k[j++] = (char)tolower((unsigned char)*w);
	k[j] = 0;
}
static int cmp_ent(const void *a, const void *b) { return strcmp(((const Entry *)a)->k, ((const Entry *)b)->k); }

static void add(const char *w, unsigned freq) {
	if (nents == cap_ents) {
		cap_ents = cap_ents ? cap_ents * 2 : 80000;
		ents = realloc(ents, sizeof(Entry) * cap_ents);
	}
	char k[DICT_WORD];
	make_key(w, k, sizeof(k));
	if (!k[0]) return;
	ents[nents].w = strdup(w);
	ents[nents].k = strdup(k);
	ents[nents].freq = freq ? freq : 1;
	ents[nents].klen = (unsigned char)strlen(k);
	nents++;
}
static void load_file(const char *p, unsigned fixed) {
	FILE *f = fopen(p, "r");
	if (!f) return;
	char line[128];
	while (fgets(line, sizeof(line), f)) {
		char *t = strchr(line, '\t');
		line[strcspn(line, "\r\n")] = 0;
		if (t) *t = 0;
		if (!line[0] || strlen(line) >= DICT_WORD) continue;
		add(line, fixed ? fixed : (t ? (unsigned)strtoul(t + 1, NULL, 10) : 1));
	}
	fclose(f);
}
static void user_path(char *p, size_t n) { snprintf(p, n, "%s/dict/user.txt", kapps_home); }

/* ---- the list as loaded, kept on the storage (the user, 2026-10-30: store what's computed, don't redo it on every
 * open). KAPPS_HOME/cache/dict.bin holds the sorted entries and their strings with the size and time of en.txt and
 * user.txt; the next load maps it as it is (no parsing, no sorting: ~1 s of CPU on the Kindle Basic 2024) unless a
 * list changed since (a learned word rebuilds it once). */
#define CACHE_MAGIC "kdict-1"
typedef struct { char magic[8]; uint32_t n, pool; int64_t en_size, en_time, user_size, user_time; double lnmax; } CacheHead;
typedef struct { uint32_t w, k, freq, klen; } CacheRec;   /* offsets into the strings */
static void cache_path(char *p, size_t n) { snprintf(p, n, "%s/cache/dict.bin", kapps_home); }
static void lists_stamp(CacheHead *h) {
	char p[512];
	struct stat st;
	snprintf(p, sizeof(p), "%s/dict/en.txt", kapps_dir);
	h->en_size = stat(p, &st) == 0 ? (int64_t)st.st_size : -1, h->en_time = h->en_size >= 0 ? (int64_t)st.st_mtime : 0;
	user_path(p, sizeof(p));
	h->user_size = stat(p, &st) == 0 ? (int64_t)st.st_size : -1, h->user_time = h->user_size >= 0 ? (int64_t)st.st_mtime : 0;
}
static int cache_load(void) {
	char p[512];
	cache_path(p, sizeof(p));
	int fd = open(p, O_RDONLY);
	if (fd < 0) return 0;
	CacheHead h, want;
	struct stat st;
	memset(&want, 0, sizeof(want));
	lists_stamp(&want);
	int ok = fstat(fd, &st) == 0 && read(fd, &h, sizeof(h)) == (ssize_t)sizeof(h) && !memcmp(h.magic, CACHE_MAGIC, 8) &&
		 h.en_size == want.en_size && h.en_time == want.en_time && h.user_size == want.user_size &&
		 h.user_time == want.user_time && h.n > 0 && (off_t)(sizeof(h) + (size_t)h.n * sizeof(CacheRec) + h.pool) == st.st_size;
	void *m = ok ? mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
	close(fd);
	if (m == MAP_FAILED) return 0;
	const CacheRec *r = (const CacheRec *)((const char *)m + sizeof(h));
	char *pool = (char *)(r + h.n);
	Entry *e = malloc(sizeof(Entry) * (h.n + 64));
	for (uint32_t i = 0; e && i < h.n; i++) {
		if (r[i].w >= h.pool || r[i].k >= h.pool) { free(e), e = NULL; break; }
		e[i] = (Entry){pool + r[i].w, pool + r[i].k, r[i].freq, (unsigned char)r[i].klen};
	}
	if (!e) { munmap(m, (size_t)st.st_size); return 0; }
	ents = e, nents = (int)h.n, cap_ents = (int)h.n + 64, lnmax = h.lnmax;
	return 1;
}
static void cache_save(void) {
	char p[512], tmp[530];
	snprintf(p, sizeof(p), "%s/cache", kapps_home);
	mkdir(p, 0755);
	cache_path(p, sizeof(p));
	snprintf(tmp, sizeof(tmp), "%s.tmp", p);
	CacheHead h;
	memset(&h, 0, sizeof(h));
	memcpy(h.magic, CACHE_MAGIC, 8);
	lists_stamp(&h);
	h.n = (uint32_t)nents, h.lnmax = lnmax;
	CacheRec *r = malloc(sizeof(CacheRec) * (size_t)(nents ? nents : 1));
	FILE *f = r ? fopen(tmp, "wb") : NULL;
	if (!f) { free(r); return; }
	uint32_t at = 0;
	for (int i = 0; i < nents; i++) {   /* (a word that is its own key is stored once) */
		r[i].w = at, at += (uint32_t)strlen(ents[i].w) + 1;
		r[i].k = strcmp(ents[i].w, ents[i].k) ? at : r[i].w;
		if (r[i].k == at) at += (uint32_t)strlen(ents[i].k) + 1;
		r[i].freq = ents[i].freq, r[i].klen = ents[i].klen;
	}
	h.pool = at;
	int ok = fwrite(&h, sizeof(h), 1, f) == 1 && fwrite(r, sizeof(CacheRec), (size_t)nents, f) == (size_t)nents;
	for (int i = 0; ok && i < nents; i++) {
		ok = fwrite(ents[i].w, strlen(ents[i].w) + 1, 1, f) == 1;
		if (ok && r[i].k != r[i].w) ok = fwrite(ents[i].k, strlen(ents[i].k) + 1, 1, f) == 1;
	}
	ok = fclose(f) == 0 && ok;
	free(r);
	if (!ok || rename(tmp, p) != 0) unlink(tmp), logm("dict: can't write %s", p);
}

static void load_now(void) {
	double t0 = now_ms();
	if (cache_load()) {
		logm("dict: %d words from cache/dict.bin, %.0f ms", nents, now_ms() - t0);
		__atomic_store_n(&ready, 1, __ATOMIC_RELEASE);
		return;
	}
	char p[512];
	snprintf(p, sizeof(p), "%s/dict/en.txt", kapps_dir);
	load_file(p, 0);
	user_path(p, sizeof(p));
	load_file(p, USER_FREQ);
	if (!nents) { logm("dict: no word list at %s/dict/en.txt", kapps_dir); return; }
	qsort(ents, nents, sizeof(Entry), cmp_ent);
	unsigned mx = 1;
	for (int i = 0; i < nents; i++)
		if (ents[i].freq > mx) mx = ents[i].freq;
	lnmax = log((double)mx);
	logm("dict: %d words, %.0f ms", nents, now_ms() - t0);
	t0 = now_ms();
	cache_save();   /* (before it's ready: nothing else touches the list until then) */
	logm("dict: cache/dict.bin written, %.0f ms", now_ms() - t0);
	__atomic_store_n(&ready, 1, __ATOMIC_RELEASE);
}
int dict_load(void) {
	if (!loaded) loaded = 1, load_now();
	return dict_ready() ? nents : 0;
}
/* the same on a thread of its own (the PW2 takes ~0.6 s): a screen opens without waiting for it, and until it's
 * there the keyboard just doesn't suggest or correct (the user, 2026-10-30: apps open faster) */
static void *loader(void *arg) {
	(void)arg;
	load_now();
	return NULL;
}
void dict_load_bg(void) {
	if (loaded) return;
	loaded = 1;
	pthread_t t;
	if (pthread_create(&t, NULL, loader, NULL) != 0) load_now();
	else pthread_detach(t);
}
int dict_ready(void) { return __atomic_load_n(&ready, __ATOMIC_ACQUIRE); }

static int lower_bound(const char *k) {
	int lo = 0, hi = nents;
	while (lo < hi) {
		int m = (lo + hi) / 2;
		if (strcmp(ents[m].k, k) < 0) lo = m + 1;
		else hi = m;
	}
	return lo;
}

const char *dict_lookup(const char *w) {
	char k[DICT_WORD];
	make_key(w, k, sizeof(k));
	if (!k[0] || !dict_ready()) return NULL;
	for (int i = lower_bound(k); i < nents && !strcmp(ents[i].k, k); i++)
		if (!strcasecmp(ents[i].w, w)) return ents[i].w;
	return NULL;
}

int dict_complete(const char *prefix, DictCand *out, int max) {
	char k[DICT_WORD];
	make_key(prefix, k, sizeof(k));
	size_t pl = strlen(k);
	int n = 0;
	if (!pl || !dict_ready()) return 0;
	for (int i = lower_bound(k); i < nents && !strncmp(ents[i].k, k, pl); i++) {
		if (ents[i].klen == pl) continue;
		if (n == max && out[max - 1].freq >= ents[i].freq) continue;   /* keep the max most frequent */
		int at = n < max ? n++ : max - 1;
		while (at > 0 && out[at - 1].freq < ents[i].freq) out[at] = out[at - 1], at--;
		snprintf(out[at].word, DICT_WORD, "%s", ents[i].w);
		out[at].freq = ents[i].freq, out[at].cost = 0;
	}
	return n;
}

/* ---- decoding touches ---------------------------------------------------------------------------- */
static void keys_once(void) {
	if (have_keys) return;
	for (int c = 0; c < 26; c++) kb_letter_xy((char)('a' + c), &cx[c], &cy[c]);
	pitch = fabs(cx['w' - 'a'] - cx['q' - 'a']);
	rowh = fabs(cy['a' - 'a'] - cy['q' - 'a']);
	if (pitch < 1) pitch = 74.6;
	if (rowh < 1) rowh = 96;
	sx = pitch * 0.42, sy = rowh * 0.42;   /* ~ half a key across, half a row down */
	have_keys = 1;
}
static double match(double x, double y, char c) {
	int i = c - 'a';
	if (i < 0 || i >= 26) return MATCH_MAX;
	double dx = (x - cx[i]) / sx, dy = (y - cy[i]) / sy, m = 0.5 * (dx * dx + dy * dy);
	return m < MATCH_MAX ? m : MATCH_MAX;
}
/* MT[i][c]: touch i on letter c, computed once per word typed */
static double MT[DICT_WORD][26];
static double EX[DICT_WORD];   /* the cost of touch i being extra */
#define MC(i, ch) ((ch) >= 'a' && (ch) <= 'z' ? MT[i][(ch) - 'a'] : MATCH_MAX)
/* LIMIT: give up (return it) once every alignment so far costs more */
static double align(int n, const char *k, int m, double limit) {
	double D[DICT_WORD + 1][DICT_WORD + 1];
	D[0][0] = 0;
	for (int i = 1; i <= n; i++) D[i][0] = D[i - 1][0] + EX[i - 1];
	for (int j = 1; j <= m; j++) D[0][j] = D[0][j - 1] + (j > 1 && k[j - 1] == k[j - 2] ? M_DOUBLE : M_MISS);
	for (int i = 1; i <= n; i++) {
		for (int j = 1; j <= m; j++) {
			double best = D[i - 1][j - 1] + MC(i - 1, k[j - 1]);
			double v = D[i - 1][j] + EX[i - 1];
			if (v < best) best = v;
			v = D[i][j - 1] + (j > 1 && k[j - 1] == k[j - 2] ? M_DOUBLE : M_MISS);
			if (v < best) best = v;
			if (i >= 2 && j >= 2) {
				v = D[i - 2][j - 2] + MC(i - 1, k[j - 2]) + MC(i - 2, k[j - 1]) + T_SWAP;
				if (v < best) best = v;
			}
			D[i][j] = best;
		}
		double row = D[i][0];
		for (int j = 1; j <= m; j++)
			if (D[i][j] < row) row = D[i][j];
		if (row > limit) return limit;
	}
	return D[n][m];
}

int dict_decode(const double *tx, const double *ty, int n, DictCand *out, int max) {
	if (n < 1 || n >= DICT_WORD - 2 || !dict_ready() || max < 1) return 0;
	keys_once();
	int key[DICT_WORD];
	for (int i = 0; i < n; i++) {
		key[i] = 0;
		for (int c = 0; c < 26; c++) {
			MT[i][c] = match(tx[i], ty[i], (char)('a' + c));
			if (MT[i][c] < MT[i][key[i]]) key[i] = c;
		}
		EX[i] = i > 0 && key[i] == key[i - 1] ? E_DOUBLE : E_EXTRA;
	}
	int got = 0;
	for (int e = 0; e < nents; e++) {
		const Entry *en = &ents[e];
		if (MC(0, en->k[0]) > FIRST_MAX) {   /* skip the whole first letter */
			char nx[2] = {(char)(en->k[0] + 1), 0};
			e = lower_bound(nx) - 1;
			continue;
		}
		int m = en->klen;
		if (m < n - 2 || m > n + 2 || m >= DICT_WORD) continue;
		double rare = LAMBDA * (lnmax - log((double)en->freq)) + (en->k[0] - 'a' != key[0] ? FIRST_CHANGE : 0);
		double limit = got == max ? out[max - 1].cost - rare : 1e9;
		if (limit <= 0) continue;
		double c = align(n, en->k, m, limit) + rare;
		if (got == max && c >= out[max - 1].cost) continue;
		/* one candidate per spelling: keep the cheaper of "its" / "it's" etc. only if they differ */
		int at = got < max ? got++ : max - 1;
		while (at > 0 && out[at - 1].cost > c) out[at] = out[at - 1], at--;
		snprintf(out[at].word, DICT_WORD, "%s", en->w);
		out[at].cost = c, out[at].freq = en->freq;
	}
	return got;
}

/* ---- swipes ---------------------------------------------------------------------------------------------- */
static void resample(const double *x, const double *y, int n, double *ox, double *oy) {   /* to SW_N points */
	double d[1024];
	if (n > 1024) n = 1024;
	d[0] = 0;
	for (int i = 1; i < n; i++) d[i] = d[i - 1] + hypot(x[i] - x[i - 1], y[i] - y[i - 1]);
	int j = 0;
	for (int i = 0; i < SW_N; i++) {
		double t = d[n - 1] * i / (SW_N - 1);
		while (j < n - 2 && d[j + 1] < t) j++;
		double seg = n > 1 ? d[j + 1] - d[j] : 0, u = seg > 0 ? (t - d[j]) / seg : 0;
		ox[i] = n > 1 ? x[j] + u * (x[j + 1] - x[j]) : x[0];
		oy[i] = n > 1 ? y[j] + u * (y[j + 1] - y[j]) : y[0];
	}
}
static double keys_apart(double x0, double y0, double x1, double y1) {
	double dx = (x1 - x0) / pitch, dy = (y1 - y0) / rowh;
	return sqrt(dx * dx + dy * dy);
}
#define SW_NEAR_MAX 1.5   /* a letter the path never came within this many keys of: not this word */

/* one swipe's precomputed view: resampled path, ends, how near it came to every key */
static double rx[SW_N], ry[SW_N], near_key[26], dk[26][SW_N], sx0, sy0, sx1, sy1;

/* a word's cost for the current swipe; FULL: elastic + shape (pass 2), else straight distance.
 * Returns 1e18 when the word can't be it (a letter far from the path) or can't beat LIMIT. */
static double swipe_cost(const Entry *en, int full, double limit) {
	double ix[DICT_WORD], iy[DICT_WORD], qx[SW_N], qy[SW_N];
	int m = en->klen, last = en->k[m - 1] - 'a', ni = 0;
	double rare = SW_LAMBDA * (lnmax - log((double)en->freq)), cover = 0;
	if (rare >= limit) return 1e18;
	for (int i = 0; i < m; i++) {   /* the ideal path: key centres, a repeated letter once */
		int c = en->k[i] - 'a';
		if (c < 0 || c >= 26 || near_key[c] > SW_NEAR_MAX) return 1e18;
		if (ni && ix[ni - 1] == cx[c] && iy[ni - 1] == cy[c]) continue;
		if (near_key[c] > 0.4) cover += (near_key[c] - 0.4) * (near_key[c] - 0.4);
		ix[ni] = cx[c], iy[ni] = cy[c], ni++;
	}
	if (SW_COVER * cover + rare >= limit) return 1e18;
	if (SW_ORDER > 0) {   /* the letters in order along the path: each at or after the one before */
		double prev[SW_N], cur[SW_N];
		int li = 0;
		for (int i = 0; i < m; i++) {
			int c = en->k[i] - 'a';
			if (i && en->k[i] == en->k[i - 1]) continue;
			double run = 1e9;
			for (int j = 0; j < SW_N; j++) {
				double d = dk[c][j], ex = d > 0.4 ? (d - 0.4) * (d - 0.4) : 0;
				if (li == 0) cur[j] = ex;
				else {
					if (prev[j] < run) run = prev[j];
					cur[j] = run + ex;
				}
			}
			memcpy(prev, cur, sizeof(prev));
			li++;
		}
		cover = 1e9;
		for (int j = 0; j < SW_N; j++)
			if (prev[j] < cover) cover = prev[j];
	}
	int f = en->k[0] - 'a';
	double ds = keys_apart(sx0, sy0, cx[f], cy[f]), de = keys_apart(sx1, sy1, cx[last], cy[last]);
	double base = SW_COVER * cover + rare + SW_ENDW * (ds * ds + de * de);
	if (base >= limit) return 1e18;
	resample(ix, iy, ni, qx, qy);
	double loc = 0;
	if (full && SW_DTW > 0) {   /* elastic: each point may match a neighbour of its index (a band) */
		int band = (int)SW_DTW;
		double D[SW_N + 1][SW_N + 1];
		for (int i = 0; i <= SW_N; i++)
			for (int j = 0; j <= SW_N; j++) D[i][j] = 1e9;
		D[0][0] = 0;
		for (int i = 1; i <= SW_N; i++)
			for (int j = i - band < 1 ? 1 : i - band; j <= SW_N && j <= i + band; j++) {
				double d = keys_apart(rx[i - 1], ry[i - 1], qx[j - 1], qy[j - 1]), b = D[i - 1][j - 1];
				if (D[i - 1][j] < b) b = D[i - 1][j];
				if (D[i][j - 1] < b) b = D[i][j - 1];
				D[i][j] = b + d;
			}
		loc = D[SW_N][SW_N] / SW_N;
	} else {
		for (int i = 0; i < SW_N; i++) loc += keys_apart(rx[i], ry[i], qx[i], qy[i]);
		loc /= SW_N;
	}
	if (full && SW_SHAPE > 0) {   /* the shape alone: both centred and scaled to the same size */
		double ax = 0, ay = 0, bx = 0, by = 0, as = 0, bs = 0, sh = 0;
		for (int i = 0; i < SW_N; i++) ax += rx[i], ay += ry[i], bx += qx[i], by += qy[i];
		ax /= SW_N, ay /= SW_N, bx /= SW_N, by /= SW_N;
		for (int i = 0; i < SW_N; i++) {
			as = fmax(as, fmax(fabs(rx[i] - ax) / pitch, fabs(ry[i] - ay) / rowh));
			bs = fmax(bs, fmax(fabs(qx[i] - bx) / pitch, fabs(qy[i] - by) / rowh));
		}
		if (as < 0.3) as = 0.3;
		if (bs < 0.3) bs = 0.3;
		for (int i = 0; i < SW_N; i++)
			sh += hypot(((rx[i] - ax) / pitch) / as - ((qx[i] - bx) / pitch) / bs, ((ry[i] - ay) / rowh) / as - ((qy[i] - by) / rowh) / bs);
		loc += SW_SHAPE * sh / SW_N;
	}
	return base + SW_LOC * loc;
}

int dict_swipe(const double *x, const double *y, const double *t, int n, DictCand *out, int max) {
	(void)t;   /* (time-weighted resampling was tried on FUTO's data: worse) */
	if (n < 2 || !dict_ready() || max < 1) return 0;
	keys_once();
	resample(x, y, n, rx, ry);
	sx0 = x[0], sy0 = y[0], sx1 = x[n - 1], sy1 = y[n - 1];
	for (int c = 0; c < 26; c++) {   /* how close the path came to each key */
		near_key[c] = 1e9;
		for (int i = 0; i < n; i++) {
			double d = keys_apart(x[i], y[i], cx[c], cy[c]);
			if (d < near_key[c]) near_key[c] = d;
		}
		for (int i = 0; i < SW_N; i++) dk[c][i] = keys_apart(rx[i], ry[i], cx[c], cy[c]);
	}
	/* pass 1: every word that starts and ends near the path's ends, cheaply; keep the best SW_RESCORE */
	int ki[SW_RESCORE], nk = 0;
	double kc[SW_RESCORE];
	for (int c0 = 0; c0 < 26; c0++) {
		if (keys_apart(sx0, sy0, cx[c0], cy[c0]) > SW_END) continue;
		char a[2] = {(char)('a' + c0), 0}, b[2] = {(char)('a' + c0 + 1), 0};
		for (int e = lower_bound(a), end = lower_bound(b); e < end; e++) {
			const Entry *en = &ents[e];
			int m = en->klen, last = en->k[m - 1] - 'a';
			if (m < 2 || last < 0 || last >= 26 || keys_apart(sx1, sy1, cx[last], cy[last]) > SW_END) continue;
			double c = swipe_cost(en, 0, nk == SW_RESCORE ? kc[nk - 1] : 1e17);
			if (c >= 1e17 || (nk == SW_RESCORE && c >= kc[nk - 1])) continue;
			int at = nk < SW_RESCORE ? nk++ : nk - 1;
			while (at > 0 && kc[at - 1] > c) kc[at] = kc[at - 1], ki[at] = ki[at - 1], at--;
			kc[at] = c, ki[at] = e;
		}
	}
	/* pass 2: the survivors, compared elastically and by shape */
	int got = 0;
	for (int i = 0; i < nk; i++) {
		const Entry *en = &ents[ki[i]];
		double c = swipe_cost(en, 1, got == max ? out[max - 1].cost : 1e17);
		if (c >= 1e17 || (got == max && c >= out[max - 1].cost)) continue;
		int at = got < max ? got++ : max - 1;
		while (at > 0 && out[at - 1].cost > c) out[at] = out[at - 1], at--;
		snprintf(out[at].word, DICT_WORD, "%s", en->w);
		out[at].cost = c, out[at].freq = en->freq;
	}
	return got;
}

void dict_learn(const char *word) {
	if (!dict_ready()) return;   /* (still loading on its thread) */
	char w[DICT_WORD];
	snprintf(w, sizeof(w), "%s", word);
	int rest_lower = 1;   /* "Teh" at a sentence start is "teh": only keep capitals that mean something */
	for (const char *c = w + 1; *c; c++) rest_lower &= !isupper((unsigned char)*c);
	if (rest_lower) w[0] = (char)tolower((unsigned char)w[0]);
	if (!w[0] || strlen(word) >= DICT_WORD || dict_lookup(w)) return;
	char p[512];
	snprintf(p, sizeof(p), "%s/dict", kapps_home);
	mkdir(p, 0755);
	user_path(p, sizeof(p));
	FILE *f = fopen(p, "a");
	if (f) fprintf(f, "%s\n", w), fclose(f);
	add(w, USER_FREQ);
	qsort(ents, nents, sizeof(Entry), cmp_ent);
	logm("dict: learned \"%s\"", w);
}

/* ---- kapps dict-bench [RING]: timings without a screen (over SSH) ------------------------------------------ */
int dict_bench_main(int argc, char **argv) {
	kapps_dir = env_or("KAPPS_DIR", "/mnt/us/kapps");
	kapps_home = env_or("KAPPS_HOME", "/mnt/us/kapps");
	double t0 = now_ms();
	if (!dict_load()) return 1;
	printf("load: %d words in %.0f ms\n", nents, now_ms() - t0);
	static const char *const typed[] = {"teh", "wrold", "helo", "quixk", "keybaord", "beautifull", "im", "dont"};
	for (size_t w = 0; w < sizeof(typed) / sizeof(typed[0]); w++) {   /* taps at the key centres */
		double tx[DICT_WORD], ty[DICT_WORD];
		int n = 0;
		for (const char *c = typed[w]; *c; c++)
			if (kb_letter_xy(*c, &tx[n], &ty[n])) n++;
		DictCand c[3];
		t0 = now_ms();
		int got = 0;
		for (int r = 0; r < 10; r++) got = dict_decode(tx, ty, n, c, 3);
		printf("tap   %-12s → %-12s %s %s   %.1f ms\n", typed[w], got ? c[0].word : "-", got > 1 ? c[1].word : "", got > 2 ? c[2].word : "",
		       (now_ms() - t0) / 10);
	}
	if (argc < 3) return 0;
	FILE *f = fopen(argv[2], "r");   /* a kinput ring log: decode its keyboard swipes */
	if (!f) return 1;
	char line[128];
	static double x[1024], y[1024];
	int n = -1;
	while (fgets(line, sizeof(line), f)) {
		char what[8];
		int px, py;
		if (line[0] != '>' || sscanf(line, "> %7s %d %d", what, &px, &py) != 3) continue;
		if (py < KB_Y_BENCH) py = KB_Y_BENCH;
		if (!strcmp(what, "down")) n = 0;
		if (n < 0 || n >= 1024) continue;
		x[n] = px, y[n] = py, n++;
		if (strcmp(what, "up")) continue;
		double L = 0;
		for (int i = 1; i < n; i++) L += hypot(x[i] - x[i - 1], y[i] - y[i - 1]);
		if (L > 200 && y[0] >= KB_Y_BENCH) {
			DictCand c[3];
			t0 = now_ms();
			int got = dict_swipe(x, y, NULL, n, c, 3);
			printf("swipe %4d points → %-12s %s %s   %.1f ms\n", n, got ? c[0].word : "-", got > 1 ? c[1].word : "", got > 2 ? c[2].word : "",
			       now_ms() - t0);
		}
		n = -1;
	}
	fclose(f);
	return 0;
}

/* ---- kapps dict-eval FILE: swipe accuracy on recorded swipes (tools: FUTO's dataset, our logs) ---------- */
static double env_d(const char *n, double d) {
	const char *v = getenv(n);
	return v && *v ? atof(v) : d;
}
int dict_eval_main(int argc, char **argv) {
	kapps_dir = env_or("KAPPS_DIR", "/mnt/us/kapps");
	kapps_home = env_or("KAPPS_HOME", "/mnt/us/kapps");
	if (argc < 3 || !dict_load()) { fprintf(stderr, "usage: kapps dict-eval FILE\n"); return 2; }
	SW_LOC = env_d("DICT_SW_LOC", SW_LOC), SW_COVER = env_d("DICT_SW_COVER", SW_COVER);
	SW_LAMBDA = env_d("DICT_SW_LAMBDA", SW_LAMBDA), SW_END = env_d("DICT_SW_END", SW_END);
	SW_ENDW = env_d("DICT_SW_ENDW", SW_ENDW), SW_ORDER = env_d("DICT_SW_ORDER", SW_ORDER);
	SW_DTW = env_d("DICT_SW_DTW", SW_DTW), SW_SHAPE = env_d("DICT_SW_SHAPE", SW_SHAPE);
	FILE *f = fopen(argv[2], "r");
	if (!f) return 1;
	static char line[200000];
	static double x[4096], y[4096], t[4096];
	int total = 0, top1 = 0, top3 = 0, oov = 0, shortw = 0, verbose = getenv("DICT_EVAL_VERBOSE") != NULL;
	double ms = 0;
	while (fgets(line, sizeof(line), f)) {
		char *tab = strchr(line, '\t');
		if (!tab) continue;
		*tab = 0;
		char want[DICT_WORD];
		make_key(line, want, sizeof(want));
		char *p = tab + 1;
		int n = (int)strtol(p, &p, 10);
		if (n < 2 || n > 4096) continue;
		for (int i = 0; i < n; i++) x[i] = strtod(p, &p), y[i] = strtod(p, &p), t[i] = strtod(p, &p);
		if (strlen(want) < 2) { shortw++; continue; }   /* one-letter words: taps, not swipes */
		total++;
		int known = 0;   /* is the word in the dictionary at all? */
		for (int i = lower_bound(want); i < nents && !strcmp(ents[i].k, want); i++) known = 1;
		if (!known) { oov++; continue; }
		DictCand c[3];
		double t0 = now_ms();
		int got = dict_swipe(x, y, t, n, c, 3);
		ms += now_ms() - t0;
		char k[DICT_WORD];
		int hit = 0;
		for (int i = 0; i < got; i++) {
			make_key(c[i].word, k, sizeof(k));
			if (!strcmp(k, want)) { hit = i + 1; break; }
		}
		top1 += hit == 1, top3 += hit >= 1;
		if (verbose && hit != 1) printf("miss %-14s → %s %s %s\n", want, got ? c[0].word : "-", got > 1 ? c[1].word : "", got > 2 ? c[2].word : "");
	}
	fclose(f);
	int known = total - oov;
	printf("swipes %d (+%d one-letter), not in dictionary %d; of the rest: top-1 %.1f%%, top-3 %.1f%%, %.2f ms each\n", total,
	       shortw, oov, 100.0 * top1 / (known ? known : 1), 100.0 * top3 / (known ? known : 1), ms / (known ? known : 1));
	return 0;
}
