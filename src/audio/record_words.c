/*
 * record_words.c — the words a recorder acts on in its live transcript (record_words.h).
 */
#include "record_words.h"

#include <stdlib.h>
#include <string.h>

#include "json.h"

#define RW_MAX 24    /* a word's letters kept (a longer one is cut: no command has one) */
#define RW_SENT 10   /* a sentence longer than this is no command */

/* U+2000–U+203F in UTF-8: the curly quotes, the dashes, the ellipsis */
static int gen_punct(const unsigned char *s) { return s[0] == 0xE2 && s[1] == 0x80 && s[2] >= 0x80; }
static int word_byte(const unsigned char *s)
{
	return (*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= 0x80 && !gen_punct(s));
}
static int apostrophe(const unsigned char *s)   /* its length in bytes: ' or a curly one; 0 when it isn't */
{
	return s[0] == '\'' ? 1 : (s[0] == 0xE2 && s[1] == 0x80 && (s[2] == 0x98 || s[2] == 0x99)) ? 3 : 0;
}

/* The next word at or after *P: its letters lowercased into W, where it begins in AT, and in STOP whether a sentence
 * ended before it. 0 at the text's end. */
static int next_word(const char **p, char *w, const char **at, int *stop)
{
	const unsigned char *s = (const unsigned char *)*p;
	size_t k = 0;
	int a;

	*stop = 0;
	while (*s && !word_byte(s)) {
		if (*s == '.' || *s == '?' || *s == '!' || (s[0] == 0xE2 && s[1] == 0x80 && s[2] == 0xA6))
			*stop = 1;
		s += gen_punct(s) ? 3 : 1;
	}
	*at = (const char *)s;
	while (*s) {
		if (word_byte(s)) {
			if (k < RW_MAX - 1)
				w[k++] = (char)(*s >= 'A' && *s <= 'Z' ? *s + 32 : *s);
			s++;
		} else if ((a = apostrophe(s)) && word_byte(s + a))
			s += a;
		else
			break;
	}
	w[k] = 0;
	*p = (const char *)s;
	return k > 0;
}

int rw_count(const char *text)
{
	char w[RW_MAX];
	const char *at;
	int n = 0, stop;

	while (text && next_word(&text, w, &at, &stop))
		n++;
	return n;
}

size_t rw_offset(const char *text, int word)
{
	char w[RW_MAX];
	const char *p = text, *at;
	int n = 0, stop;

	if (!text)
		return 0;
	while (next_word(&p, w, &at, &stop))
		if (n++ == word)
			return (size_t)(at - text);
	return strlen(text);
}

/* "off the record", a word at a time: M is how much of it the words before W said (0–2); returns the new M, 3 when W
 * ends it. STOP: a sentence ended before W, so what came before doesn't count. */
static int off_step(int m, const char *w, int stop)
{
	if (stop)
		m = 0;
	if (m == 2 && !strcmp(w, "record"))
		return 3;
	if (m == 1 && !strcmp(w, "the"))
		return 2;
	return !strcmp(w, "off") ? 1 : 0;
}

int rw_off_at(const char *text)
{
	char w[RW_MAX];
	const char *at;
	int n = 0, m = 0, stop;

	while (text && next_word(&text, w, &at, &stop)) {
		if ((m = off_step(m, w, stop)) == 3)
			return n - 2;
		n++;
	}
	return -1;
}

static int one_of(const char *w, const char *const *set)
{
	for (; *set; set++)
		if (!strcmp(w, *set))
			return 1;
	return 0;
}

int rw_said_alone(const char *text, int from)
{
	/* what may come before "on the record" in its sentence: "okay, so we're going back …", "let's go back …" */
	static const char *const ON_LEAD[] = {"okay", "ok", "alright", "all", "right", "and", "so", "now", "well", "we", "were",
					      "are", "back", "going", "go", "lets", "let", "us", "im", "i", "am", NULL};
	/* what may come before a question: "hey slate, …" */
	static const char *const ASK_LEAD[] = {"hey", "hello", "hi", "ok", "okay", "so", "and", "um", "uh", "wait", "slate",
					       "cyberslate", "cyber", "kindle", NULL};
	static const char *const ASK[] = {
		"are you still here", "are you still there", "are you there", "are you here",
		"can you hear me", "can you still hear me", "can you hear me now", "do you hear me",
		"are you still recording", "are you recording", "is this recording", "is it recording",
		"is this still recording", "is it still recording", "are you still listening", "are you listening",
		"is this thing on", NULL};
	char sw[RW_SENT][RW_MAX], w[RW_MAX], q[RW_SENT * RW_MAX];
	const char *at;
	int n = 0, start = 0, i = 0, stop, j;

	while (text && next_word(&text, w, &at, &stop)) {
		if (stop && i > 0)
			n = 0, start = i;
		if (n < RW_SENT)
			memcpy(sw[n], w, RW_MAX);
		n++, i++;
	}
	if (!n || n > RW_SENT || start < from)
		return RW_NONE;
	if (n >= 3 && !strcmp(sw[n - 3], "on") && !strcmp(sw[n - 2], "the") && !strcmp(sw[n - 1], "record")) {
		for (j = 0; j < n - 3 && one_of(sw[j], ON_LEAD); j++)
			;
		if (j == n - 3)
			return RW_ON;
	}
	for (j = 0; j < n && one_of(sw[j], ASK_LEAD); j++)
		;
	q[0] = 0;
	for (; j < n; j++) {
		if (q[0])
			strcat(q, " ");
		strcat(q, sw[j]);
	}
	return one_of(q, ASK) ? RW_ASK : RW_NONE;
}

/* One spoken word of a final (G: its text, perhaps with punctuation; AT_MS: when it begins): the phrase's state M
 * moved on by each word in it; returns 1 when the phrase is complete, its beginning in *T0. */
static int off_group(const char *g, long long at_ms, int *m, long long *t0)
{
	char w[RW_MAX];
	const char *at;
	int stop;

	while (next_word(&g, w, &at, &stop)) {
		*m = off_step(*m, w, stop);
		if (*m == 1)
			*t0 = at_ms;
		if (*m == 3)
			return 1;
	}
	if (stop)   /* (it ends a sentence: the next word begins another) */
		*m = 0;
	return 0;
}

static long long secs_ms(const char *json, const jtok *t, int i)   /* a number of seconds as ms */
{
	return i >= 0 && t[i].type == J_PRIM ? (long long)(strtod(json + t[i].start, NULL) * 1000 + 0.5) : 0;
}

long long rw_off_ms(const char *json)
{
	size_t len = json ? strlen(json) : 0;
	jtok st[256], *t = st, *heap = NULL;
	int cap = 256, nt, m = 0;
	long long t0 = 0, out = -1;

	if (!len)
		return -1;
	nt = json_parse(json, len, t, cap);
	while (nt == -2 && cap < 1048576) {
		jtok *nb = realloc(heap, (size_t)(cap *= 4) * sizeof(jtok));

		if (!nb)
			break;
		heap = t = nb;
		nt = json_parse(json, len, t, cap);
	}
	int ss = nt > 0 && t[0].type == J_OBJ ? json_get(json, t, 0, "sentences") : -1;
	if (ss < 0 || t[ss].type != J_ARR)
		goto done;
	for (int si = 0, se; (se = json_at(t, ss, si)) >= 0; si++) {
		char g[160] = "", x[64];
		long long g_ms = 0;
		int tk, k, e;

		if (t[se].type != J_OBJ)
			continue;
		m = 0;   /* (a sentence of the transcriber's is a sentence) */
		if ((tk = json_get(json, t, se, "tokens")) >= 0 && t[tk].type == J_ARR) {
			for (k = 0; (e = json_at(t, tk, k)) >= 0; k++) {
				int tx = t[e].type == J_OBJ ? json_get(json, t, e, "text") : -1, begins = 0;

				if (tx < 0)
					continue;
				json_str(json, t, tx, x, sizeof x);
				if (x[0] == ' ')   /* (" quick" begins a word; " ," is the word before's) */
					for (const unsigned char *c = (const unsigned char *)x; *c; c++)
						begins |= word_byte(c);
				if (begins || !g[0]) {
					if (g[0] && off_group(g, g_ms, &m, &t0))
						goto found;
					g[0] = 0, g_ms = secs_ms(json, t, json_get(json, t, e, "start"));
				}
				if (strlen(g) + strlen(x) < sizeof g)
					strcat(g, x);
			}
			if (g[0] && off_group(g, g_ms, &m, &t0))
				goto found;
		} else if ((tk = json_get(json, t, se, "words")) >= 0 && t[tk].type == J_ARR) {
			for (k = 0; (e = json_at(t, tk, k)) >= 0; k++) {
				if (t[e].type == J_ARR && t[e].size >= 2 && t[e + 1].type == J_STR) {
					json_str(json, t, e + 1, x, sizeof x);
					g_ms = json_int(json, t, json_at(t, e, 1));
				} else if (t[e].type == J_OBJ) {
					int tx = json_get(json, t, e, "word");

					if (tx < 0)
						tx = json_get(json, t, e, "text");
					if (tx < 0)
						continue;
					json_str(json, t, tx, x, sizeof x);
					g_ms = secs_ms(json, t, json_get(json, t, e, "start"));
				} else
					continue;
				if (off_group(x, g_ms, &m, &t0))
					goto found;
			}
		}
	}
	goto done;
found:
	out = t0;
done:
	free(heap);
	return out;
}
