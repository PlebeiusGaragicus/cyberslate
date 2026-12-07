/*
 * rossini_tone.c — `rossini-tone`: the apps' instrument (2026-12-03, the user's music app; slate.py's note_on, note,
 * loop). tone_synth.c's notes made as they play, then libaudioClient (audiomgrd → Bluetooth headphones), as
 * rossini-noise plays Pink Noise: a glibc program for the same reason. rossini (pyapp.c) starts it with pipes for the
 * app in front; it dies with rossini (PR_SET_PDEATHSIG, EOF on stdin).
 * Lines in, on stdin:
 *   on V HZ VOL WAVE           held voice V (0–9) sounds; again while it sounds: it glides there (a finger moving)
 *   off V                      V let go
 *   note HZ VOL WAVE MS AT     a note MS long, AT ms after the notes sent before it (0: now)
 *   loop STEP_MS N|NOTES|…     N steps of STEP_MS, round and round, each NOTES = HZ:VOL:WAVE:MS,… ("" a rest); a
 *                              new loop while one plays takes over at the next step, the beat kept
 *   unloop | hush              the loop stops | every note and the loop stop
 *   warm                       the stream opened now (the first note isn't late)
 *   ahead MS                   how far ahead of the headphones the notes are made (a test's)
 *   quit
 * Lines out: ready | out 0 | out 1 NAME (the headphones) | step I (the loop's step I is heard now) | err -1 MESSAGE.
 * The lag: the notes are handed over at most AHEAD (50 ms) before they are due, in 10 ms pieces, and silence goes on
 * being handed over while the stream is open (so the Bluetooth link stays up and the lag stays the same); the stream
 * closes after IDLE_S with nothing sounding. Bluetooth's own lag (A2DP, the headphones' buffer) comes on top.
 * The headphones and Bluetooth's idle disconnect: audio_shared.h, as rossini-play and rossini-noise.
 *
 * Build (tools/build-rossini.sh): zig cc -target arm-linux-gnueabihf.2.20 -mcpu=cortex_a7 -O2 -s -I rossini/src
 *   rossini_tone.c tone_synth.c -ldl -lpthread -lm. No stdout/stderr data symbols (write() only, as rossini-play).
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "tone_synth.h"

static int (*a_init)(int *, int *);
static int (*a_samples)(int, const void *, int, void *);
static int (*a_pause)(int);
static int (*a_resume)(int);
static int (*a_flush)(int);
static int (*a_drain)(int);
static int (*a_destroy)(int *, void *, void *, void *);
static int ahandle, aopen;

static int debug;
#define AUDIO_SHARED_PART 1
#include "audio_shared.h"

/* ---- the state (under mu) ------------------------------------------------------------------------------------ */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int running;          /* the stream is wanted: a note since the last idle close */
static int noout, quitting;
#define HELD (noout)
static float gain = 1.0f;    /* (the clicks' level: part 4) */
static TsSynth syn;
static double tl_end, pause_t;   /* the audio handed over is heard by tl_end */
static double ahead_s = 0.05;
typedef struct { double t; char line[48]; } Pend;
#define MAXPEND 16
static Pend pend[MAXPEND];
static int npend;
#define AUDIO_HOLD_SHIFT(d) (void)(d)
#define AUDIO_STREAM_OPEN aopen
#define AUDIO_GOING (running && !HELD)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"   /* (part 2's wait, the headphones' buttons, the clicks: not this program's) */
#define AUDIO_SHARED_PART 2
#include "audio_shared.h"
#define AUDIO_SHARED_PART 3
#include "audio_shared.h"
#define AUDIO_SHARED_PART 4
#include "audio_shared.h"
#pragma GCC diagnostic pop

/* ---- playing (the play thread) -------------------------------------------------------------------------------- */
#define CHUNK 441         /* 10 ms a hand-over */
#define IDLE_S 20         /* nothing sounding this long: the stream closes (the next note opens it again): the
                           * Bluetooth link isn't kept streaming silence for long (the battery) */
#define BT_DELAY_S 0.15   /* Bluetooth's own lag, guessed (rossini-play's PLAY_DELAY_MS): when a step is heard */
static int open_stream(void) {
	int cfg[4] = {2, 16, TS_RATE, 0};
	ahandle = 0;
	if (a_init(&ahandle, cfg) != 0 || !ahandle) { say_line("err -1 audio_initializeStream failed"); aopen = 0; return -1; }
	aopen = 1;
	volume_nudge();
	return 0;
}
static void close_stream(void) {   /* (mu not held) */
	int h = ahandle;
	aopen = 0, ahandle = 0;
	if (h) a_destroy(&h, NULL, NULL, NULL);
}
static void *play_main(void *arg) {
	(void)arg;
	static float buf[CHUNK];
	static int16_t out[2 * CHUNK];
	double quiet_since = 0;
	pthread_mutex_lock(&mu);
	for (;;) {
		if (quitting) break;
		if (HELD || !running) {
			if (aopen) {   /* (closed: went idle, or the headphones went) */
				pthread_mutex_unlock(&mu);
				close_stream();
				bt_stopped();
				pthread_mutex_lock(&mu);
				continue;
			}
			pthread_cond_wait(&cv, &mu);
			continue;
		}
		double now = now_s(), ahead = tl_end - now;
		if (ahead > ahead_s) {   /* (the mixer has enough: as it takes them, the next) */
			pthread_mutex_unlock(&mu);
			usleep((useconds_t)((ahead - ahead_s) * 1e6) + 500);
			pthread_mutex_lock(&mu);
			pend_flush();
			continue;
		}
		if (!aopen) {
			if (!out_looked) {   /* (liblipc's set-up first: audio_shared.h's out_looked) */
				pthread_cond_wait(&cv, &mu);
				continue;
			}
			pthread_mutex_unlock(&mu);
			int bad = open_stream();
			if (!bad) {   /* (a little silence first: the mixer's first pull doesn't find it empty) */
				static int16_t z[2 * CHUNK * 4];
				a_samples(ahandle, z, 2 * CHUNK * 4, NULL);
			}
			pthread_mutex_lock(&mu);
			if (bad) { running = 0; continue; }
			tl_end = now_s() + 4.0 * CHUNK / TS_RATE;
			quiet_since = 0;
			continue;
		}
		int stepped = ts_render(&syn, buf, CHUNK);
		if (now > tl_end) {   /* (the mixer ran dry: the lag starts again from here) */
			if (debug) say_line("dbg dry %.0f ms", (now - tl_end) * 1000);
			tl_end = now;
		}
		if (stepped >= 0) pend_add(tl_end + BT_DELAY_S, "step %d", stepped);
		tl_end += (double)CHUNK / TS_RATE;
		int sounding = ts_sounding(&syn);
		if (sounding) quiet_since = 0;
		else if (!quiet_since) quiet_since = now;
		else if (now - quiet_since > IDLE_S) { running = 0; continue; }
		pend_flush();
		pthread_mutex_unlock(&mu);
		for (int i = 0; i < CHUNK; i++) {
			int v = (int)(buf[i] * 32766.0f + (buf[i] >= 0 ? 0.5f : -0.5f));   /* (no lrintf: a call on ARMv7) */
			out[2 * i] = out[2 * i + 1] = (int16_t)v;
		}
		if (!bt_on && sounding) bt_playing();
		double h0 = now_s();
		int rc = a_samples(ahandle, out, 2 * CHUNK, NULL);   /* (its count: 16-bit samples, both channels) */
		if (debug && (rc || now_s() - h0 > 0.02)) say_line("dbg rc %d %.0f ms, ahead %.0f ms", rc, (now_s() - h0) * 1000, (tl_end - now_s()) * 1000);
		pthread_mutex_lock(&mu);
	}
	pthread_mutex_unlock(&mu);
	return NULL;
}

/* ---- set-up and the commands ---------------------------------------------------------------------------------- */
#define SYM(h, v, name) \
	if (!(*(void **)&v = dlsym(h, name))) { say_line("err -1 missing %s", name); return 1; }
static int load(void) {
	void *a = dlopen("/usr/lib/libaudioClient.so.1", RTLD_LAZY);
	if (!a) { say_line("err -1 dlopen audio: %s", dlerror()); return 1; }
	SYM(a, a_init, "audio_initializeStream") SYM(a, a_samples, "audio_playWaveSamples") SYM(a, a_pause, "audio_pauseStream")
	SYM(a, a_resume, "audio_resumeStream") SYM(a, a_flush, "audio_flushStream") SYM(a, a_drain, "audio_drainStream")
	SYM(a, a_destroy, "audio_destroyStream")
	return 0;
}
static int parse_note(char *s, TsNote *n) {   /* "HZ:VOL:WAVE:MS" */
	char *f[4] = {0};
	int k = 0;
	for (char *t = s; k < 4 && t; k++) {
		f[k] = t;
		t = strchr(t, ':');
		if (t) *t++ = 0;
	}
	if (k < 4) return 0;
	n->hz = (float)atof(f[0]), n->vol = (float)atof(f[1]), n->wave = ts_wave(f[2]), n->ms = atoi(f[3]);
	return 1;
}
static void set_loop(char *c) {   /* (under mu) "STEP_MS N|NOTES|NOTES…" */
	static TsNote st[TS_LOOP_MAX][TS_STEP_NOTES];
	int nn[TS_LOOP_MAX] = {0};
	char *bar = strchr(c, '|');
	int step_ms = atoi(c), n = 0;
	if (bar) {
		char *p = bar + 1;
		while (n < TS_LOOP_MAX) {
			char *e = strchr(p, '|');
			if (e) *e = 0;
			for (char *t = strtok(p, ","); t && nn[n] < TS_STEP_NOTES; t = strtok(NULL, ","))
				if (parse_note(t, &st[n][nn[n]])) nn[n]++;
			n++;
			if (!e) break;
			p = e + 1;
		}
	}
	ts_loop(&syn, step_ms, n, st, nn);
}
static void wake(void) {   /* (under mu) a note: the stream is wanted */
	running = 1;
	pthread_cond_broadcast(&cv);
}
int main(void) {
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	signal(SIGPIPE, SIG_IGN);
	term_init();   /* (SIGTERM, SIGINT: the command loop ends, the stream closed: audio_shared.h) */
	debug = getenv("TONE_DEBUG") != NULL;
	if (getenv("TONE_AHEAD_MS")) ahead_s = atoi(getenv("TONE_AHEAD_MS")) / 1000.0;
	if (nice(-8) == -1) {}   /* (made in time while rossini draws: the notes come first) */
	ts_init(&syn, (uint32_t)time(NULL) ^ (uint32_t)getpid() << 16);
	if (load()) return 1;
	pthread_t tp, to;
	pthread_create(&tp, NULL, play_main, NULL);
	pthread_create(&to, NULL, out_main, NULL);
	say_line("ready");
	static char line[16384];
	size_t have = 0;
	for (;;) {
		ssize_t r = cmd_read(line + have, sizeof(line) - 1 - have);
		if (r <= 0) break;
		have += (size_t)r;
		line[have] = 0;
		char *nl;
		while ((nl = memchr(line, '\n', have))) {
			*nl = 0;
			char *c = line, w[16];
			int v = 0, ms = 0, at = 0;
			float hz = 0, vol = 0;
			pthread_mutex_lock(&mu);
			if (sscanf(c, "on %d %f %f %15s", &v, &hz, &vol, w) == 4) ts_on(&syn, v, hz, vol, ts_wave(w)), wake();
			else if (sscanf(c, "off %d", &v) == 1) ts_off(&syn, v);
			else if (sscanf(c, "note %f %f %15s %d %d", &hz, &vol, w, &ms, &at) >= 4) ts_note(&syn, (TsNote){hz, vol, ts_wave(w), ms}, at), wake();
			else if (!strncmp(c, "loop ", 5)) set_loop(c + 5), wake();
			else if (!strcmp(c, "unloop")) ts_loop(&syn, 0, 0, NULL, NULL);
			else if (!strcmp(c, "hush")) ts_hush(&syn);
			else if (!strcmp(c, "warm")) wake();
			else if (sscanf(c, "ahead %d", &ms) == 1 && ms >= 10 && ms <= 800) ahead_s = ms / 1000.0;
			else if (!strcmp(c, "quit")) {
				pthread_mutex_unlock(&mu);
				goto out;
			}
			pthread_mutex_unlock(&mu);
			size_t used = (size_t)(nl + 1 - line);
			memmove(line, nl + 1, have - used);
			have -= used;
		}
		if (have >= sizeof(line) - 1) have = 0;
	}
out:
	pthread_mutex_lock(&mu);
	quitting = 1;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
	streams_end();   /* (audiomgrd keeps the stream of a program that just exits: audio_shared.h) */
	bt_stopped();
	_exit(0);
}
