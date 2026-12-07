/*
 * transcript.c — a recording made text by ABVStudio (2026-12-05, the user: "send the entire transcript into our agent
 * as context … we might skip an entire podcast and not have to listen to it but still get the knowledge"; "I might
 * have an audiobook that I sideloaded that doesn't have a web URL"). The players' AI button and the Agent's Listening.
 *
 * A recording's transcript lives in the cache as the Agent's other texts do: KAPPS_HOME/cache/books/listen-HASH/
 *   meta            title=, author=, kind=transcript, app= (podcasts | audiobooks), key=, url= (an episode's address:
 *                   the Studio fetches it), seconds= (the whole), words= (once made)
 *   files           "BOOK_SECONDS TAB PATH" a line: the files and where each starts in the whole
 *   status          transcribe.sh's line: uploading PCT, fetching PCT, waiting, transcribing PCT, done, failed WHY
 *   sentences.tsv   "START TAB END TAB TEXT" a line, seconds from the whole's start (transcribe.sh's, when done)
 *   paper.md        what the Agent reads: "# Title", then paragraphs each led by its time, "[1:02:03] …" (made here
 *                   from sentences.tsv: a paragraph about every PARA_S)
 * transcribe.sh (rossini/, a child: one at a time) sends the files and fetches the sentences; the key goes in its
 * environment, never on a command line. Wi-Fi is needed meanwhile (wifi_need). Its end: transcript_changed.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "rossini.h"

#define PARA_S 45.0   /* a paragraph of the transcript: about this long */
void (*transcript_changed)(const char *dir);
static char running[700];   /* the one being made ("" none) */
static pid_t run_pid;

void transcript_dir_of(const char *key, char *dir, size_t n) {
	uint64_t h = 1469598103934665603ULL;
	for (const char *c = key; *c; c++) h = (h ^ (unsigned char)*c) * 1099511628211ULL;
	snprintf(dir, n, "%s/cache", kapps_home), mkdir(dir, 0755);
	snprintf(dir, n, "%s/cache/books", kapps_home), mkdir(dir, 0755);
	snprintf(dir, n, "%s/cache/books/listen-%016llx", kapps_home, (unsigned long long)h);
}
static void clean(char *o, size_t n, const char *s) {   /* one line, no tabs */
	snprintf(o, n, "%s", s ? s : "");
	for (char *c = o; *c; c++) if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
}
int transcript_prepare(const char *key, const char *title, const char *author, const char *app, const char *url,
		       const TrFile *f, int nf, double seconds, char *dir, size_t dn) {
	char t[300], a[200], u[700], k[200], p[800];
	transcript_dir_of(key, dir, dn);
	mkdir(dir, 0755);
	clean(t, sizeof(t), title && *title ? title : "Recording"), clean(a, sizeof(a), author), clean(u, sizeof(u), url), clean(k, sizeof(k), key);
	char *b = malloc((size_t)nf * 720 + 2400);
	if (!b) return -1;
	int words = 0;   /* (kept if it was made before) */
	snprintf(p, sizeof(p), "%s/meta", dir);
	if (read_file(p, b, 2400) > 0 && strstr(b, "\nwords=")) words = atoi(strstr(b, "\nwords=") + 7);
	snprintf(b, 2400, "title=%s\nauthor=%s\nlang=en\ningest=1\nchapters=0\nwords=%d\nsource=%s\nkind=transcript\napp=%s\nkey=%s\nurl=%s\nseconds=%.0f\n",
		 t, a, words, u, app ? app : "", k, u, seconds);
	int bad = write_file(p, b);
	size_t l = 0;
	b[0] = 0;
	for (int i = 0; i < nf; i++) l += (size_t)snprintf(b + l, 720, "%.3f\t%s\n", f[i].start_s, f[i].path);
	snprintf(p, sizeof(p), "%s/files", dir);
	bad |= write_file(p, b);
	free(b);
	return bad ? -1 : 0;
}
int transcript_state(const char *dir, int *pct, char *why, size_t wn) {
	char p[800], b[400] = "";
	if (pct) *pct = 0;
	if (why && wn) why[0] = 0;
	snprintf(p, sizeof(p), "%s/paper.md", dir);
	if (exists(p)) return TR_DONE;
	snprintf(p, sizeof(p), "%s/status", dir);
	read_file(p, b, sizeof(b));
	b[strcspn(b, "\n")] = 0;
	int on = running[0] && !strcmp(running, dir);
	if (!strncmp(b, "failed", 6) && !on) {
		if (why) snprintf(why, wn, "%s", b[6] ? b + 7 : "it failed");
		return TR_FAILED;
	}
	if (!on) return TR_NONE;
	const char *sp = strchr(b, ' ');
	if (pct && sp) *pct = atoi(sp + 1);
	if (why) snprintf(why, wn, "%s", !strncmp(b, "uploading", 9) ? "Sending" : !strncmp(b, "fetching", 8) ? "Fetching" :
				    !strncmp(b, "transcribing", 12) ? "Transcribing" : "Waiting");
	return TR_RUNNING;
}
int transcript_busy(void) { return running[0] != 0; }
/* fmt: 1:02:03 or 2:03 */
void transcript_clock(double s, char *o, size_t n) {
	long t = (long)(s < 0 ? 0 : s);
	if (t >= 3600) snprintf(o, n, "%ld:%02ld:%02ld", t / 3600, t / 60 % 60, t % 60);
	else snprintf(o, n, "%ld:%02ld", t / 60, t % 60);
}
/* sentences.tsv → paper.md, and the words in meta */
static void make_paper(const char *dir) {
	char p[800], m[2400], title[300] = "Recording";
	snprintf(p, sizeof(p), "%s/meta", dir);
	if (read_file(p, m, sizeof(m)) > 0 && !strncmp(m, "title=", 6)) {
		size_t k = strcspn(m + 6, "\n");
		snprintf(title, sizeof(title), "%.*s", (int)(k < sizeof(title) - 1 ? k : sizeof(title) - 1), m + 6);
	} else m[0] = 0;
	snprintf(p, sizeof(p), "%s/sentences.tsv", dir);
	FILE *f = fopen(p, "r");
	if (!f) return;
	size_t cap = 1 << 16, len = 0;
	char *md = malloc(cap), line[4096];
	if (!md) { fclose(f); return; }
	len = (size_t)snprintf(md, cap, "# %s\n\nA transcript of the recording: each paragraph starts with its time [h:mm:ss].\n", title);
	double para = -1e9;
	int words = 0;
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\n")] = 0;
		char *t1 = strchr(line, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
		if (!t2 || !t2[1]) continue;
		double st = atof(line);
		char head[32] = "";
		if (st - para >= PARA_S) {   /* a new paragraph, led by its time */
			char c[24];
			transcript_clock(st, c, sizeof(c));
			snprintf(head, sizeof(head), "\n[%s] ", c);
			para = st;
		} else snprintf(head, sizeof(head), " ");
		size_t need = strlen(head) + strlen(t2 + 1) + 4;
		if (len + need >= cap) {
			char *g = realloc(md, cap * 2 + need);
			if (!g) break;
			md = g, cap = cap * 2 + need;
		}
		len += (size_t)sprintf(md + len, "%s%s", head, t2 + 1);
		for (const char *c = t2 + 1; *c; c++) words += (c == t2 + 1 || c[-1] == ' ') && *c != ' ';
	}
	fclose(f);
	md[len++] = '\n', md[len] = 0;
	snprintf(p, sizeof(p), "%s/paper.md", dir);
	write_file(p, md);
	free(md);
	char *w = strstr(m, "\nwords=");
	if (w) {   /* (meta's words: the transcript's) */
		char out[2600];
		size_t a = (size_t)(w - m) + 7;
		snprintf(out, sizeof(out), "%.*s%d%s", (int)a, m, words, w + 7 + strspn(w + 7, "0123456789"));
		snprintf(p, sizeof(p), "%s/meta", dir);
		write_file(p, out);
	}
	logm("transcript: %s: %d words", dir, words);
}
static void done(int status, const char *out, void *ctx) {
	char *dir = ctx;
	char st[400] = "", p[800];
	snprintf(p, sizeof(p), "%s/status", dir);
	read_file(p, st, sizeof(st));
	if (status == 0 && !strncmp(st, "done", 4)) make_paper(dir);
	else {
		if (strncmp(st, "failed", 6)) snprintf(st, sizeof(st), "failed %s", out && *out ? out : "it stopped"), st[strcspn(st, "\n")] = 0, write_file(p, st);
		logm("transcript: %s: %s", dir, st);
	}
	running[0] = 0, run_pid = 0;
	wifi_need_off("transcript");
	if (transcript_changed) transcript_changed(dir);
	free(dir);
}
int transcript_start(const char *dir) {
	if (running[0]) return strcmp(running, dir) ? TR_START_BUSY : 0;
	char url[300], key[300], base[320], p[800];
	if (!transcribe_endpoint(url, sizeof(url), key, sizeof(key))) return TR_START_NOKEY;
	snprintf(base, sizeof(base), "%s", url);   /* …/v1/audio/transcriptions → …/transcripts */
	char *v = strstr(base, "/v1/audio/transcriptions");
	if (v) snprintf(v, sizeof(base) - (size_t)(v - base), "/transcripts");
	snprintf(p, sizeof(p), "%s/paper.md", dir);
	unlink(p);
	snprintf(p, sizeof(p), "%s/status", dir);
	write_file(p, "waiting\n");
	char cmd[1800], qs[900], qd[900];
	snprintf(p, sizeof(p), "%s/transcribe.sh", kapps_dir);
	sh_quote(qs, sizeof(qs), p), sh_quote(qd, sizeof(qd), dir);
	snprintf(cmd, sizeof(cmd), "exec sh %s %s 2>&1", qs, qd);
	setenv("ROSSINI_TR_KEY", key, 1), setenv("ROSSINI_TR_BASE", base, 1);   /* (the child's environment: not a command line) */
	char *ctx = strdup(dir);
	pid_t pid = spawn(cmd, done, ctx);
	unsetenv("ROSSINI_TR_KEY"), unsetenv("ROSSINI_TR_BASE");
	memset(key, 0, sizeof(key));
	if (pid <= 0) { free(ctx); write_file(p, "failed it didn't start\n"); return TR_START_FAILED; }
	snprintf(running, sizeof(running), "%s", dir), run_pid = pid;
	wifi_need_on("transcript", 1, 30000);
	logm("transcript: %s: started", dir);
	if (transcript_changed) transcript_changed(dir);
	return 0;
}
void transcript_stop(void) {   /* (the program is closing: an upload picks up where it was next time) */
	if (run_pid > 0) kill_tree(run_pid, 15);
}
/* "1:02:03" or "2:03" at the start of S (after a "["), in seconds; -1: not a time */
double transcript_time_of(const char *s) {
	int a = 0, b = 0, c = 0, n = 0;
	if (sscanf(s, "%d:%d:%d%n", &a, &b, &c, &n) == 3 && b < 60 && c < 60) return a * 3600.0 + b * 60 + c;
	if (sscanf(s, "%d:%d%n", &a, &b, &n) == 2 && b < 60) return a * 60.0 + b;
	return -1;
}
