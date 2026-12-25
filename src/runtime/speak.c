/*
 * speak.c — see speak.h. The protocol is cyberslate-tts's (cyberslate/src/cyberslate_tts.c): `say ID TEXT` lines in; `ready`,
 * `start ID`, `end ID`, `out 0|1 NAME`, `err ID MESSAGE` out. Sentences wait here until it's ready, then all go.
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "helper.h"
#include "cyberslate.h"
#include "speak.h"

const char *speak_cmd;            /* cyberslate-tts (prog_setup); NULL: none here */
static Helper vh = HELPER_INIT;   /* the voice program */
static int ready, out = -1, failed;
static int next_id, last_end;      /* ids sent go up from 1; the last one heard to its end */
static int started;                /* the last one heard to start (pyapp.c: an app's sentence underlined as it is said) */
static int word_id, word_at;       /* the last word heard: its sentence's id and its byte offset there (the engine's marks) */
static char *pend;                 /* "say …\n" lines waiting for ready */
static size_t npend;
static double rate = 1;
static char sv_route[16];          /* dual-headset route override: "" (default), "both", "1", or "2" */
/* the voice: the Kindle's own ("kindle:joanna" or "kindle:salli"), or one of the Studio's (its id: Kokoro's or a
 * cloned voice's), said with `sayc` (the Kindle's own voice falls back for any sentence the Studio doesn't return:
 * no Wi-Fi, a timeout); its audio is kept only while the program runs (sv_dir, cleared each time it starts) */
static char sv_id[64] = "kindle:joanna", sv_url[300], sv_key[200], sv_dir[700];
static void rm_done(int st, const char *o, void *c) { (void)st, (void)o, (void)c; }
static int studio(void) { return strncmp(sv_id, "kindle:", 7) && sv_url[0] && sv_key[0] && sv_dir[0]; }

int speak_available(void) { return speak_cmd != NULL; }
int speak_busy(void) { return vh.pid > 0 && last_end < next_id; }
int speak_out(void) { return out; }
int speak_failed(void) { return failed; }
int speak_started(void) { return started; }
int speak_word(int *at) { *at = word_at; return word_id; }
int speak_last_id(void) { return next_id; }

static void send_raw(const char *b, size_t n) { helper_send(&vh, b, n); }
void speak_close(void) {
	helper_stop(&vh);
	ready = 0, out = -1, last_end = next_id;
	free(pend), pend = NULL, npend = 0;
}
/* a voice's files (salli 0: Joanna, 1: Salli): Amazon's own where the Kindle has her (json + lex in /usr/lib/tts/english,
 * the .mpa in /mnt/us/voice/english: Joanna on the Basic, Salli on the Oasis 3), else our copy in CYBERSLATE_DIR/voices/english
 * (the other Kindle's engine loads the copied voice) */
int voice_files(int salli, char *json, size_t nj, char *mpa, size_t nm) {
	const char *v = salli ? "en_us_salli24_a11y" : "en_us_joanna24_a11y";
	snprintf(json, nj, "/usr/lib/tts/english/%s.json", v), snprintf(mpa, nm, "/mnt/us/voice/english/%s.mpa", v);
	if (exists(json) && exists(mpa)) return 1;
	snprintf(json, nj, "%s/voices/english/%s.json", cs_dir, v), snprintf(mpa, nm, "%s/voices/english/%s.mpa", cs_dir, v);
	return exists(json) && exists(mpa);
}
static int spawn_voice(void) {
	if (helper_running(&vh)) return 1;
	speak_close();
	if (!speak_cmd) return 0;
	char *const av[] = {(char *)speak_cmd, NULL};
	static char j[700], m[700], old[720];
	int salli = !strcmp(sv_id, "kindle:salli");   /* (the one chosen, or Joanna; whichever is here) */
	if (!voice_files(salli, j, sizeof(j), m, sizeof(m))) voice_files(!salli, j, sizeof(j), m, sizeof(m));
	const char *env[12] = {"TTS_VOICE", j, "TTS_ADDON", m, NULL};
	if (studio()) {   /* (the last run's audio cleared: renamed at once, removed in the background) */
		snprintf(old, sizeof(old), "%s.old", sv_dir);
		if (rename(sv_dir, old) == 0 && !strchr(old, '\'')) {
			char cmd[800];
			snprintf(cmd, sizeof(cmd), "rm -rf '%s'", old);
			spawn(cmd, rm_done, NULL);
		}
		env[4] = "TTS_CLOUD_URL", env[5] = sv_url, env[6] = "TTS_CLOUD_KEY", env[7] = sv_key, env[8] = "TTS_CLOUD_DIR", env[9] = sv_dir;
		env[10] = NULL;
	}
	if (!helper_start(&vh, av, env)) { failed = 1; return 0; }
	helper_watch(&vh, speak_poll);
	failed = 0;
	logm("speak: %s started (pid %d)", speak_cmd, (int)vh.pid);
	return 1;
}
void speak_voice(const char *id, const char *url, const char *key, const char *dir) {
	if (!id || !*id || strlen(id) >= sizeof(sv_id) || strchr(id, ' ')) id = "kindle:joanna";
	char u[300], k[200], d[700];
	snprintf(u, sizeof(u), "%s", url ? url : ""), snprintf(k, sizeof(k), "%s", key ? key : ""), snprintf(d, sizeof(d), "%s", dir ? dir : "");
	if (!strcmp(id, sv_id) && !strcmp(u, sv_url) && !strcmp(k, sv_key) && !strcmp(d, sv_dir)) return;
	snprintf(sv_id, sizeof(sv_id), "%s", id), memcpy(sv_url, u, sizeof(u)), memcpy(sv_key, k, sizeof(k)), memcpy(sv_dir, d, sizeof(d));
	memset(u, 0, sizeof(u)), memset(k, 0, sizeof(k));
	if (vh.pid > 0) speak_close();   /* (the next sentence starts it again, in this voice) */
	logm("speak: the voice: %s%s", sv_id, strncmp(sv_id, "kindle:", 7) && !studio() ? " (no Studio key: the Kindle's own)" : "");
}
void speak_say(const char *s, size_t n) {
	if (!n || !spawn_voice()) return;
	char *l = malloc(n + 128);
	if (!l) return;
	int k = (studio() && os_net_online()) ? snprintf(l, 128, "sayc %d 0 1 1 1 150 %s 1.00 ", ++next_id, sv_id)   /* (VOICE 0: the Kindle's
		own says what the Studio doesn't give; skip cloud wait when offline; a pause of 150 ms after, as `say`'s) */
		: snprintf(l, 128, "say %d ", ++next_id);
	for (size_t i = 0; i < n; i++) l[k++] = s[i] == '\n' || s[i] == '\r' ? ' ' : s[i];
	l[k++] = '\n';
	if (ready) send_raw(l, (size_t)k);
	else if ((pend = realloc(pend, npend + (size_t)k))) memcpy(pend + npend, l, (size_t)k), npend += (size_t)k;
	free(l);
}
static void send_rate(void) {
	char b[32];
	int n = snprintf(b, sizeof(b), "rate %.2f\n", rate);
	send_raw(b, (size_t)n);
}
static void send_route(void) {
	char b[32];
	int n = snprintf(b, sizeof(b), "route %s\n", sv_route[0] ? sv_route : "default");
	send_raw(b, (size_t)n);
}
void speak_rate(double r) {
	rate = r;
	if (ready) send_rate();
}
void speak_route(const char *to) {
	char norm[16] = "";
	if (to && (!strcmp(to, "1") || !strcmp(to, "2") || !strcmp(to, "both")))
		snprintf(norm, sizeof(norm), "%s", to);
	if (!strcmp(norm, sv_route)) return;
	snprintf(sv_route, sizeof(sv_route), "%s", norm);
	if (ready) send_route();
}
void speak_stop(void) {
	free(pend), pend = NULL, npend = 0;
	if (ready) send_raw("stop\n", 5);
	last_end = next_id;
}
static void voice_line(char *l) {
	int id;
	if (!strncmp(l, "ready", 5)) {
		ready = 1;
		send_rate();
		if (sv_route[0]) send_route();
		if (npend) send_raw(pend, npend);
		free(pend), pend = NULL, npend = 0;
		return;
	}
	if (!strncmp(l, "out ", 4)) { out = l[4] == '1'; return; }
	if (sscanf(l, "start %d", &id) == 1) { started = id; return; }   /* (talking holds the Kindle awake: awake.c reads speak_busy) */
	int ws, we;
	if (sscanf(l, "word %d %d %d", &id, &ws, &we) == 3) { word_id = id, word_at = ws; return; }
	if (sscanf(l, "end %d", &id) == 1 && id > last_end) last_end = id;
	if (!strncmp(l, "err ", 4)) logm("speak: %s", l);
}
static void (*watch_fn)(void);
void speak_watch(void (*fn)(void)) { watch_fn = fn; }
void speak_poll(void) {
	if (helper_poll(&vh, voice_line) < 0) {
		logm("speak: the voice program ended");
		speak_close();
		failed = 1;
	}
	if (watch_fn) watch_fn();
}

/* ---- the text --------------------------------------------------------------------------------------------------- */
static int ends_with_stop(const char *o, size_t k) {   /* the text so far ends a sentence already */
	while (k && (o[k - 1] == ' ' || o[k - 1] == '"' || o[k - 1] == ')')) k--;
	return !k || strchr(".!?:;\n", o[k - 1]);
}
char *speak_plain(const char *md) {
	size_t n = strlen(md);
	char *o = malloc(2 * n + 16);   /* (a table's | becomes ", ") */
	if (!o) return NULL;
	size_t k = 0;
	int fence = 0;
	for (const char *l = md; *l;) {
		const char *le = strchr(l, '\n');
		size_t ln = le ? (size_t)(le - l) : strlen(l);
		int last = !le;   /* (the last line may still be coming: it gets no line end, so it isn't said yet) */
		const char *p = l, *end = l + ln;
		while (p < end && (*p == ' ' || *p == '\t')) p++;
		int code = !strncmp(p, "```", 3) || !strncmp(p, "~~~", 3);
		if (code) fence = !fence;
		int rule = 1;   /* --- *** ___ and a table's |---|---| */
		for (const char *q = p; q < end; q++) if (!strchr("-*_=|: ", *q)) rule = 0;
		if (!code && !fence && !(rule && p < end)) {
			int item = 0;
			while (p < end && (*p == '#' || *p == '>')) p++, item = 1;   /* a heading, a quote */
			if (p + 1 < end && strchr("-*+", *p) && p[1] == ' ') p += 2, item = 1;   /* a list item */
			const char *d = p;
			while (d < end && isdigit((unsigned char)*d)) d++;
			if (d > p && d + 1 < end && (*d == '.' || *d == ')') && d[1] == ' ') p = d + 2, item = 1;
			if (p < end && *p == '|') item = 1;   /* a table's row: its cells with commas */
			while (p < end && *p == ' ') p++;
			if (item && k && !ends_with_stop(o, k)) o[k++] = '\n';
			for (const char *q = p; q < end; q++) {
				char c = *q;
				if (c == '*' || c == '`' || c == '#') continue;
				if (c == '_' && (q == p || !isalnum((unsigned char)q[-1]) || q + 1 >= end || !isalnum((unsigned char)q[1]))) continue;
				if (c == '!' && q + 1 < end && q[1] == '[') continue;   /* ![alt](url): alt */
				if (c == '[' || c == ']') continue;
				if (c == '(' && q > p && q[-1] == ']') {   /* [text](url): the url goes */
					const char *cl = memchr(q, ')', (size_t)(end - q));
					if (cl) { q = cl; continue; }
				}
				if (!strncmp(q, "http://", 7) || !strncmp(q, "https://", 8)) {   /* a bare link: "a link" */
					while (q + 1 < end && q[1] != ' ' && q[1] != ')') q++;
					memcpy(o + k, "a link", 6), k += 6;
					continue;
				}
				if (c == '|') {
					while (k && o[k - 1] == ' ') k--;
					if (k && o[k - 1] != '\n' && o[k - 1] != ',') o[k++] = ',', o[k++] = ' ';
					continue;
				}
				if (c == '\t') c = ' ';
				if (c == ' ' && k && (o[k - 1] == ' ' || o[k - 1] == '\n')) continue;
				o[k++] = c;
			}
			while (!last && k && (o[k - 1] == ' ' || o[k - 1] == ',') && k > 0 && o[k - 1] != '\n') k--;   /* (a row's last ", ") */
			if (!last && k && o[k - 1] != '\n') o[k++] = item ? '\n' : ' ';
		}
		if (ln == 0 && !last && k && o[k - 1] != '\n') {   /* a paragraph ends a sentence */
			if (o[k - 1] == ' ') o[k - 1] = '\n';
			else o[k++] = '\n';
		}
		l = le ? le + 1 : end;
	}
	o[k] = 0;
	return o;
}
#define MAX_SENT 280   /* longer: cut at a comma or a space (one `say` line each) */
int speak_next(const char *t, size_t *at, size_t *s, size_t *e, int final) {
	size_t n = strlen(t), i = *at;
	while (i < n && (t[i] == ' ' || t[i] == '\n')) i++;
	if (i >= n) { *at = i; return 0; }
	size_t cut = 0;
	for (size_t j = i; j < n; j++) {
		char c = t[j];
		if (c == '\n') { *s = i, *e = j, *at = j + 1; return 1; }
		if (j - i >= MAX_SENT && cut) { *s = i, *e = cut, *at = cut; return 1; }
		if (c == ',' || c == ';' || (c == ' ' && !cut)) cut = j + 1;
		if (!strchr(".!?", c)) continue;
		size_t k = j + 1;
		while (k < n && strchr(".!?\"')", t[k])) k++;   /* ... ?! closing quotes */
		if (k >= n) {
			if (final) { *s = i, *e = n, *at = n; return 1; }
			return 0;   /* (more may follow: "3." of "3.5") */
		}
		if (t[k] != ' ' && t[k] != '\n') continue;   /* 3.5, e.g. */
		size_t m = k;
		while (m < n && t[m] == ' ') m++;
		if (m >= n && !final) return 0;
		if (m < n && islower((unsigned char)t[m])) continue;   /* (e.g. so) */
		*s = i, *e = k, *at = k;
		return 1;
	}
	if (final) { *s = i, *e = n, *at = n; return 1; }
	return 0;
}
