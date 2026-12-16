/*
 * app_audiobooks.c — Audiobooks library (cassette grid) and shared audio player (cyberslate-play).
 *
 * Indexes AUDIOBOOKS_DIR (/mnt/us/audiobooks) via `abook-index`, supports bookmarks, sleep timer,
 * upload/YouTube entry points (+), and hosts Podcasts playback via AbHost (abook.h) with Smart Speed,
 * Voice Boost, and the playback sleep screen (ab_doze_screen).
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "cfg.h"
#include "abook.h"
#include "apps.h"
#include "helper.h"
#include "icons.h"
#include "player_ui.h"
#include "pod.h"
#include "transcript.h"

const char *audiobooks_play_cmd;   /* cyberslate-play (set by rossini); NULL: the screens draw, nothing plays */
void (*audiobooks_wifi_on)(void);    /* Wi-Fi on, if it's off (rossini's wifi_auto_on); NULL: no Add audiobooks */
void (*audiobooks_qr)(const char *text, double cx, double y, double box);   /* a QR code (rossini's qrcodegen) */
void (*audiobooks_powerkey)(int on);   /* the power button taken from powerd, or given back (rossini's); NULL: never */
void (*audiobooks_localsend)(void);          /* Audiobooks › + › From the LocalSend app (rossini's: localsend.c's card, audio only) */
void (*audiobooks_youtube)(void);            /* Audiobooks › + › Search YouTube (rossini's: the Python app `youtube`) */
void (*audiobooks_ownnet)(int on);           /* … › Over the Kindle's own network (rossini's ownnet.c) */
const AbNet *(*audiobooks_ownnet_state)(void);
Screen audiobooks_screen, audiobook_screen, audiobook_contents_screen, ab_transcript_screen;
Screen ab_light_screen, ab_sleep_screen, ab_out_screen, ab_actions_screen, ab_add_screen, ab_fx_screen, ab_doze_screen, ab_src_screen;
static const AbHost *host;   /* another app's player (Podcasts), NULL: Audiobooks' own */

/* ---- settings (CYBERSLATE_HOME/config/audiobooks.conf, or the host's) -------------------------------------------------- */
/* skip_back/skip_fwd: skip intervals in seconds for the player's ⏪ ⏩ buttons, the sleep screen, and headphone
 * Prev/Next (configured in Apps › Podcasts or Audiobooks from PLAYER_SKIPS; 30 s by default) */
static struct { int rate, vol, dark, smart, boost, back, fwd; } as = {2, 100, 0, 1, 1, 30, 30};
static int skip_ok(long s) {
	for (int k = 0; k < PLAYER_SKIPS_N; k++)
		if (PLAYER_SKIPS[k] == s) return 1;
	return 0;
}
static void conf_path(char *p, size_t n) { snprintf(p, n, "%s/config/%s.conf", cs_home, host ? host->conf : "audiobooks"); }
static void load_conf(void) {
	char p[1200];
	conf_path(p, sizeof(p));
	long r = cfg_int(p, "rate", 2), v = cfg_int(p, "volume", 100);
	as.rate = r >= 0 && r < PLAYER_NRATES ? (int)r : 2, as.vol = v >= 0 && v <= 100 ? (int)v : 100;
	as.dark = !!cfg_int(p, "light_off", 0), as.smart = !!cfg_int(p, "smart_speed", 1), as.boost = !!cfg_int(p, "voice_boost", 1);
	long b = cfg_int(p, "skip_back", 30), f = cfg_int(p, "skip_fwd", 30);
	as.back = skip_ok(b) ? (int)b : 30, as.fwd = skip_ok(f) ? (int)f : 30;
}
static void save_conf(void) {
	char p[1200], b[200];
	snprintf(p, sizeof(p), "%s/config", cs_home);
	mkdir(p, 0755);
	conf_path(p, sizeof(p));
	int n = snprintf(b, sizeof(b), "rate=%d\nvolume=%d\nlight_off=%d\nskip_back=%d\nskip_fwd=%d\n", as.rate, as.vol, as.dark, as.back, as.fwd);
	if (host) snprintf(b + n, sizeof(b) - (size_t)n, "smart_speed=%d\nvoice_boost=%d\n", as.smart, as.boost);
	write_file(p, b);
}
/* the skips' seconds of app CONF's player ("podcasts", "audiobooks"), for Apps' page; and setting one (FWD: ⏩) */
void player_skips(const char *conf, int *back, int *fwd) {
	char p[1200];
	snprintf(p, sizeof(p), "%s/config/%s.conf", cs_home, conf);
	long b = cfg_int(p, "skip_back", 30), f = cfg_int(p, "skip_fwd", 30);
	*back = skip_ok(b) ? (int)b : 30, *fwd = skip_ok(f) ? (int)f : 30;
}
void player_set_skip(const char *conf, int fwd, int secs) {
	char p[1200];
	if (!skip_ok(secs)) return;
	snprintf(p, sizeof(p), "%s/config", cs_home);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/config/%s.conf", cs_home, conf);
	cfg_seti(p, fwd ? "skip_fwd" : "skip_back", secs);
	if (!strcmp(conf, host ? host->conf : "audiobooks")) *(fwd ? &as.fwd : &as.back) = secs;   /* (its player open: now) */
	logm("%s: skip %s %d s", conf, fwd ? "forward" : "back", secs);
}
static float vol_gain(void) { return player_vol_gain(as.vol); }   /* (the level squared, as Read Along's; full when the pill sets the headset's own) */

/* ---- the books ---------------------------------------------------------------------------------------------------- */
static AbBook *bk;
static int nbk = -1, indexing, index_again;
static AbBook pb;     /* the book in the player: its own copy (the list can be read again under it) */
static int pb_open;
static void copy_book(AbBook *d, const AbBook *s) {
	*d = *s;
	d->dir = strdup(s->dir), d->title = strdup(s->title), d->author = strdup(s->author), d->cover = strdup(s->cover);
	d->f = malloc(sizeof(AbFile) * (size_t)(s->nf ? s->nf : 1));
	for (int i = 0; i < s->nf; i++) d->f[i].path = strdup(s->f[i].path), d->f[i].name = strdup(s->f[i].name), d->f[i].ms = s->f[i].ms, d->f[i].start = s->f[i].start;
	d->ch = NULL, d->nch = 0;
	if (s->nch > 0 && s->nf == 1 && (d->ch = malloc(sizeof(AbChap) * (size_t)s->nch)))
		for (int i = 0; i < s->nch; i++) d->ch[i].name = strdup(s->ch[i].name), d->ch[i].ms = s->ch[i].ms, d->nch++;
}
/* Embedded chapters: a one-file book with chapter markers (pb.ch, from a podcast's ID3 CHAP frames or a single M4A's
 * chapters) keeps its single file and timeline; chapters add a "Chapters" tab, ⏮ ⏭ chapter stepping, the current
 * chapter under the title, and ticks on the progress bar without splitting playback into separate tapes */
static int ch_at(double ms) {   /* the chapter at MS (-1: none) */
	if (!pb_open || pb.nch <= 0) return -1;
	int c = 0;
	while (c + 1 < pb.nch && pb.ch[c + 1].ms <= ms + 500) c++;
	return c;
}
static int ch_now(void) { return ch_at(pb.at); }
/* return-to-previous-position marker after scrubbing or tapping the progress bar (for accidental taps and searching
 * around): remembers where playback was before the first jump, stays put across further scrubs, and draws as an open
 * circle on that chapter's bar; tapping it jumps back and clears it. Also clears after 5 min of listening past the
 * last jump (RET_KEEP_MS), or on switching books/episodes. */
#define RET_KEEP_MS 300000.0
static int ret_file = -1;          /* -1: none */
static double ret_ms, ret_landed;  /* where to go back to; the book's elapsed ms where the last jump landed */
/* RET_KEPT: persistent return target from a bookmark/transcript jump (ab_play_at), saved in CYBERSLATE_HOME/<dir>/ID.back
 * ("FILE MS") across closes and sleeps. Unlike a scrub return, it doesn't expire after 5 min and also shows a "Back to"
 * pill under the bar (since it may be in another chapter); clears when tapped, when listening reaches it, or on a new jump */
static int ret_kept;
static void ret_tick(void);
static void back_path(char *p, size_t n, const char *id) { snprintf(p, n, "%s/%s/%s.back", cs_home, host ? host->dir : "audiobooks", id); }
static void back_clear(void) {
	if (ret_kept && pb_open) {
		char p[1200];
		back_path(p, sizeof(p), pb.id);
		unlink(p);
	}
	ret_file = -1, ret_kept = 0;
}
static void back_load(void) {   /* (a book into the player) its kept way back, if any */
	char p[1200], b[64];
	back_path(p, sizeof(p), pb.id);
	int f;
	double ms;
	ret_file = -1, ret_kept = 0;
	if (read_file(p, b, sizeof(b)) <= 0 || sscanf(b, "%d %lf", &f, &ms) != 2) return;
	if (pb.nf == 1 && f > 0 && f < pb.nch) ms += pb.ch[f].ms, f = 0;
	if (f < 0 || f >= pb.nf) return;
	ret_file = f, ret_ms = ms, ret_kept = 1, ret_landed = abook_elapsed(&pb);
}
static void free_pb(void) {
	ret_file = -1, ret_kept = 0;
	if (!pb_open) return;
	abook_chaps_free(pb.ch, pb.nch);
	for (int i = 0; i < pb.nf; i++) free(pb.f[i].path), free(pb.f[i].name);
	free(pb.f), free(pb.dir), free(pb.title), free(pb.author), free(pb.cover);
	memset(&pb, 0, sizeof(pb));
	pb_open = 0;
}
static void reload(void) {   /* the index, read again; the playing book's place kept in the list */
	if (bk) abook_free(bk, nbk > 0 ? nbk : 0), bk = NULL;
	nbk = abook_load(&bk);
	for (int i = 0; pb_open && i < nbk; i++)
		if (!strcmp(bk[i].id, pb.id)) bk[i].file = pb.file, bk[i].at = pb.at, bk[i].when = pb.when, bk[i].finished = pb.finished;
}
/* the book last played that isn't finished, in the player as the app opens (stopped): the header's pill, ▶ to go on
 * (as Podcasts' last episode) */
static void cue_last(void) {
	if (pb_open || nbk <= 0) return;
	AbBook *c = NULL;
	for (int i = 0; i < nbk; i++)
		if (bk[i].when > 0 && !bk[i].finished && (!c || bk[i].when > c->when)) c = &bk[i];
	if (!c) return;
	logm("audiobooks: in the player: %s at %.0f s of chapter %d", c->title, c->at / 1000, c->file + 1);
	ab_cue(c);
}
static void index_start(void);
/* pending open/resume waiting for the index (audiobooks_open_at / audiobooks_resume before the index exists) */
static void play_book(const AbBook *b);
static void ab_pause(int on);
static int playing;   /* (below: 0 stopped, 1 playing, 2 paused) */
static struct { int on, file, resume; double ms; char id[17]; } want;   /* (RESUME: 1 play, 2 cue: audiobooks_resume) */
static int want_try(void) {
	for (int i = 0; want.on && i < nbk; i++)
		if (!strcmp(bk[i].id, want.id)) {
			want.on = 0;
			if (!want.resume) ab_play_at(&bk[i], want.file, want.ms);
			else {
				if (want.resume == 1) play_book(&bk[i]);
				else ab_cue(&bk[i]);
				if (top() != &audiobook_screen) push(&audiobook_screen);
			}
			return 1;
		}
	return 0;
}
/* (apps.h) the last played, again (the control center's play row, the headphones' Play): book ID from its place, PLAY
 * or just in the player; the player shown. NULL: done (or waiting for the index); else why not */
const char *audiobooks_resume(const char *id, int play) {
	if (pb_open && !strcmp(pb.id, id)) {   /* (in the player already) */
		if (play && playing == 2) ab_pause(0);
		else if (play && !playing) play_book(&pb);
		if (top() != &audiobook_screen) push(&audiobook_screen);
		return NULL;
	}
	want.on = 1, want.resume = play ? 1 : 2;
	snprintf(want.id, sizeof(want.id), "%s", id);
	if (want_try()) return NULL;
	if (indexing) return NULL;
	want.on = 0;
	return "That book isn't on the Kindle any more";
}
/* (apps.h) jump to book ID at FILE and MS (keeping the prior listening position via ab_play_at), immediately or once
 * indexing finishes. Returns NULL on success or while indexing, else an error message */
const char *audiobooks_open_at(const char *id, int file, double ms) {
	want.on = 1, want.file = file, want.ms = ms, want.resume = 0;
	snprintf(want.id, sizeof(want.id), "%s", id);
	if (want_try()) return NULL;
	if (indexing) { logm("audiobooks: a bookmark: waiting for the index"); return NULL; }
	want.on = 0;
	return "That book isn't on the Kindle any more";
}
static void indexed(int st, const char *out, void *ctx) {
	(void)ctx;
	indexing = 0;
	logm("audiobooks: index: %s%s", out ? out : "", st ? " (failed)" : "");
	reload();
	if (want.on && !want_try() && !index_again) want.on = 0, logm("audiobooks: a bookmark: the book isn't here");
	if (!host) cue_last();   /* (the first index: nothing was there to put in the player) */
	if (index_again) index_again = 0, index_start();   /* (asked again while it ran: the folder changed since) */
	if (top() == &audiobooks_screen) redraw(RD_FULL);
}
static void index_start(void) {   /* abook-index in a child */
	if (indexing) { index_again = 1; return; }
	char exe[700], cmd[800];
	sh_quote(exe, sizeof(exe), self_exe);
	snprintf(cmd, sizeof(cmd), "%s abook-index", exe);
	indexing = 1;
	spawn(cmd, indexed, NULL);
}
static void fmt_long(double ms, char *o, size_t n) {   /* 3 h 12 min, 45 min, 30 s */
	long m = (long)(ms / 60000 + 0.5);
	if (ms < 60000) snprintf(o, n, "%ld s", (long)(ms / 1000 + 0.5));
	else if (m >= 60) snprintf(o, n, m % 60 ? "%ld h %ld min" : "%ld h", m / 60, m % 60);
	else snprintf(o, n, "%ld min", m);
}
static void place_at(const AbBook *b, double ms, int *file, double *at) {   /* MS from the book's start → file, ms in it */
	if (ms < 0) ms = 0;
	for (int i = 0; i < b->nf; i++) {
		if (ms < b->f[i].ms || i == b->nf - 1) { *file = i, *at = ms < b->f[i].ms ? ms : b->f[i].ms; return; }
		ms -= b->f[i].ms;
	}
	*file = 0, *at = 0;
}

/* ---- the player (cyberslate-play) ------------------------------------------------------------------------------------- */
static Helper pl = HELPER_INIT;   /* the player (cyberslate-play): helper.c */
static int pl_gen;                /* a new player (callbacks of the old one's lines know) */
static double saved_said, saved_book;   /* Smart Speed: the player's total as last said; this book's since it opened */
static int end_pending;   /* a host's book ended: its `ended`, from the next tick (not inside pl_poll) */
static int playing;          /* 0 stopped, 1 playing, 2 paused */
static int out_state = -1;   /* the headphones: -1 not known, 0 none, 1 connected */
static int out_want, out_lost;   /* play once they connect; the card says they went while playing */
static double out_asked;     /* the card's Connect tapped (0: not) */
static double last_save, paused_at, fade_from;
static char note[160];
static double note_until;
static double sleep_at;      /* the sleep timer: when (now_ms), 0 off */
static int sleep_eoc = -1;   /* … or at the end of this chapter (its file; -1 off) */
static int sleep_min;        /* the choice shown (0 off, -1 the chapter's end) */
static int dozing;           /* the sleep screen (podcast sleep) is up */
static int dz_preview_open;   /* (previews: the sleep screen over the player at its first tick) */
static int dz_chapter;       /* (Audiobooks') the chapter it plays to the end of, there */
static int dz_ended;         /* … which ended: the Kindle sleeps now */
static int pk_held;          /* the power button is ours (audiobooks_powerkey(1) said) */
static int kindle_sleeping;  /* told to sleep: the button stays powerd's until something plays again */
static double pk_tap_at;     /* the last tap we took: ours 2 s more, so sshd.sh's watcher, hearing it too, still sees so */
/* Audiobooks, or a host with podcast sleep, playing or its screen up: the power button is ours; otherwise powerd's (it
 * sleeps). FORCE: given back now (the app closing, the Kindle told to sleep), not after the tap's 2 s */
static void powerkey_sync_(int force) {
	int want = (!host || host->doze) && pb_open && (playing == 1 || dozing) && !kindle_sleeping;
	if (!audiobooks_powerkey || want == pk_held) return;
	if (!want && !force && now_ms() - pk_tap_at < 2000) return;   /* (a tick gives it back) */
	pk_held = want;
	audiobooks_powerkey(want);
}
static void powerkey_sync(void) { powerkey_sync_(0); }
static void timer_slept(const char *why);   /* (below: the sleep timer ran out) */
static void pl_send(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void pl_send(const char *fmt, ...) {
	if (pl.wfd < 0) return;
	char b[1400];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof(b) - 1, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
	b[n++] = '\n';
	helper_send(&pl, b, (size_t)n);
}
static void pl_kill(void) {
	helper_stop(&pl);
	out_state = -1, pl_gen++, saved_said = 0;
}
static void pl_poll(void);
static int pl_spawn(void) {
	if (helper_running(&pl)) return 1;
	pl_kill();
	if (!audiobooks_play_cmd) return 0;
	char *const av[] = {(char *)audiobooks_play_cmd, NULL};
	if (!helper_start(&pl, av, NULL)) return 0;
	helper_watch(&pl, pl_poll);
	logm("audiobooks: %s started (pid %d)", audiobooks_play_cmd, (int)pl.pid);
	return 1;
}
static void save_place(int now) {
	if (!pb_open) return;
	if (!now && now_ms() - last_save < 10000) return;
	last_save = now_ms();
	if (host) host->place(&pb);
	else abook_save_place(&pb);
}
/* frontlight dimming: fades slowly to 1 while playing with Playback Dimming enabled and the player screen (or an
 * overlay card over it) is in front; turns fully off on the sleep screen regardless of the setting; fades back up on
 * pause, stop, leaving the player for the list/Apps/Home, opening the Light card, or closing the app. Checked each tick
 * (ab_tick_all) so every exit path restores brightness. */
static int light_saved = -1;
static void light_sync(void) {
	if (dozing) return;   /* (the sleep screen: off, dz_enter) */
	player_light_hold(as.dark && playing == 1 && top() != &ab_light_screen && top_base() == &audiobook_screen, &light_saved,
			  "audiobooks");
}
static void out_card(int lost);
static void ab_go(int file, double ms);
/* the book playing: from its place (or the start, if it was finished) */
static void play_book(const AbBook *b) {
	audio_claim(host ? host->dir : "audiobooks", AUDIO_ABOOK);
	save_place(1);
	pl_kill();
	if (b != &pb) {   /* (another book; Play on a stopped one is pb itself) */
		free_pb();
		copy_book(&pb, b);
		pb_open = 1, saved_book = 0;
		back_load();
	}
	if (pb.finished) pb.finished = 0, pb.file = 0, pb.at = 0;
	pb.when = (long)time(NULL);
	playing = 0;
	sleep_eoc = -1;
	if (!pl_spawn()) {
		snprintf(note, sizeof(note), "%s", audiobooks_play_cmd ? "The player didn't start" : "No player on this Kindle");
		note_until = now_ms() + 4000;
		save_place(1);
		return;
	}
	pl_send("gain %.4f", vol_gain());
	pl_send("rate %.2f", PLAYER_RATES[as.rate]);
	if (host) pl_send("smart %d", as.smart), pl_send("boost %d", as.boost);
	for (int i = 0; i < pb.nf; i++) {   /* (an M4B's chapters: parts of the one file) */
		int part = pb.f[i].start > 0 || (i + 1 < pb.nf && !strcmp(pb.f[i + 1].path, pb.f[i].path));
		if (part) pl_send("part %.0f %.0f %s", pb.f[i].start, pb.f[i].start + pb.f[i].ms, pb.f[i].path);
		else pl_send("add %s", pb.f[i].path);
	}
	pl_send("go %d %.0f", pb.file, pb.at);
	playing = 1, paused_at = 0, kindle_sleeping = 0;
	logm("audiobooks: playing %s, %s at %.0f s", pb.title, pb.f[pb.file].name, pb.at / 1000);
	player_now_playing(host ? host->dir : "audiobooks", pb.id, pb.title, pb.author, pb.cover);   /* (the last played: the control center, the headphones) */
	save_place(1);
	light_sync();
	powerkey_sync();
	if (out_state == 0) out_card(0);
}
static void ab_pause(int on) {
	if (!pb_open || !playing) return;
	if (!on && out_state == 0) { out_want = 1; out_card(0); return; }   /* (nothing to hear it with) */
	if (on && playing == 1) {
		pl_send("pause"), playing = 2, paused_at = now_ms();
		if (fade_from > 0) fade_from = 0, pl_send("gain %.4f", vol_gain());
		save_place(1);
	} else if (!on && playing == 2) {
		audio_claim(host ? host->dir : "audiobooks", AUDIO_ABOOK);
		if (paused_at > 0 && now_ms() - paused_at > 5 * 60000.0) {   /* (a long pause: back 5 s, to pick up the thread) */
			double e = abook_elapsed(&pb) - 5000;
			int f;
			double at;
			place_at(&pb, e, &f, &at);
			ab_go(f, at);
		}
		pl_send("resume"), playing = 1, paused_at = 0, kindle_sleeping = 0;
	}
	light_sync();
	powerkey_sync();
}
static void ab_toggle(void) {
	if (!pb_open) return;
	if (playing == 0) play_book(&pb);
	else ab_pause(playing == 1);
}
static void ab_go(int file, double ms) {   /* to FILE at MS: playing on, or paused still */
	if (!pb_open || file < 0 || file >= pb.nf) return;
	if (ms < 0) ms = 0;
	pb.file = file, pb.at = ms, pb.finished = 0;
	if (sleep_eoc >= 0) sleep_eoc = pb.nch > 0 ? ch_now() : file;   /* (the end of the chapter it went to) */
	if (dozing) dz_chapter = file;
	if (playing) pl_send("go %d %.0f", file, ms);
	save_place(1);
}
static void ab_skip(double d) {   /* D ms on or back, across chapters */
	if (!pb_open) return;
	int f;
	double at;
	place_at(&pb, abook_elapsed(&pb) + d, &f, &at);
	ab_go(f, at);
}
/* play a short audio click (cyberslate-play `click`) for on-screen ⏯, ⏪, ⏩ taps so accidental taps are audible
 * (headphone buttons produce their own feedback) */
static void ab_toggle_tap(void) {
	int was = playing == 1;
	ab_toggle();
	pl_send("click %s", was ? "pause" : "play");
}
static void ab_skip_tap(double d) {
	ab_skip(d);
	if (playing) pl_send("click %s", d > 0 ? "fwd" : "back");
}
static void ab_chapter(int d) {   /* ⏮: this chapter's start, or the one before if near it (3 s); ⏭ the next */
	if (!pb_open) return;
	if (pb.nch > 0) {   /* (chapters marked in the one file) */
		int c = ch_now();
		if (d < 0) c = pb.at - pb.ch[c].ms > 3000 || c == 0 ? c : c - 1;
		else if (c + 1 < pb.nch) c++;
		else return;
		ab_go(0, pb.ch[c].ms);
		logm("audiobooks: chapter %d of %d: %s", c + 1, pb.nch, pb.ch[c].name);
		return;
	}
	if (d < 0) ab_go(pb.at > 3000 || pb.file == 0 ? pb.file : pb.file - 1, 0);
	else if (pb.file + 1 < pb.nf) ab_go(pb.file + 1, 0);
}
static void ab_stop(void) {   /* (leaving the app) */
	if (pb_open && playing) pl_send("pause");
	save_place(1);
	pl_kill();
	playing = 0;
	light_sync();
	powerkey_sync();
}
/* (cyberslate.h) called by Voice Memo before opening the headset mic: stop and exit the player so its A2DP stream closes
 * completely (a headset sends nothing on SCO while an A2DP stream is open, even a paused one). Playing again restarts
 * from the saved place */
void audiobooks_release(void) {
	if (!helper_running(&pl)) return;
	logm("audiobooks: the player let go of the audio (Voice Memo)");
	ab_stop();
}
static void dz_strip(void);
static void ab_redraw(int full) {   /* (the player, or a list with its pill: Audiobooks', or the host's) */
	Screen *t = top();
	if (t == &ab_doze_screen) {   /* (the sleep screen: only the buttons and the line over them change) */
		if (!redraw_pending() && !kindle_sleeping) dz_strip();
		return;
	}
	if (t == &audiobook_screen || t == &audiobooks_screen || (host && t && !t->overlay && t != &ab_add_screen))
		redraw(full ? RD_FULL : RD_FAST);
}
static long prog_shown = -1;
static void pl_line(char *l) {
	int n = 0;
	double ms = 0;
	if (!strncmp(l, "pos ", 4) && sscanf(l + 4, "%d %lf", &n, &ms) == 2) {
		if (!pb_open || n < 0 || n >= pb.nf) return;
		pb.file = n, pb.at = ms;   /* (playing holds the Kindle awake: awake.c reads ab_state; no keep_awake) */
		if (sleep_eoc >= 0 && pb.nch > 0 && playing == 1 && sleep_eoc + 1 < pb.nch && pb.at >= pb.ch[sleep_eoc + 1].ms) {
			int next_c = ch_at(pb.at);
			logm("audiobooks: sleep timer: the end of the chapter");
			sleep_eoc = -1, sleep_min = 0;
			ab_pause(1);
			ab_go(0, pb.ch[next_c].ms);
			save_place(1);
			timer_slept("the sleep timer: the end of the chapter");
			return;
		}
		save_place(0);
		return;
	}
	if (!strncmp(l, "file ", 5) && sscanf(l + 5, "%d %lf", &n, &ms) == 2) {
		if (!pb_open || n < 0 || n >= pb.nf) return;
		if (ms > 0 && fabs(pb.f[n].ms - ms) > 1) {   /* (the real length: a podcast's feed may not have said it) */
			pb.f[n].ms = ms, pb.ms = 0;
			for (int i = 0; i < pb.nf; i++) pb.ms += pb.f[i].ms;
		}
		int changed = n != pb.file;
		if (changed) pb.file = n, pb.at = 0;   /* (the next chapter; a `go` is announced too, at the place it went to) */
		if (!host && dozing && n != dz_chapter && playing == 1) {   /* (Audiobooks' sleep screen: the chapter is over) */
			sleep_eoc = -1, sleep_min = 0, sleep_at = 0;
			ab_pause(1);
			ab_go(n, 0);
			dz_ended = 1;
			save_place(1);
			ab_redraw(0);
			ab_sleep_kindle("the sleep screen: the end of the chapter");
			return;
		}
		if (sleep_eoc >= 0 && n != sleep_eoc && playing == 1) {   /* (the sleep timer: this chapter is over) */
			logm("audiobooks: sleep timer: the end of the chapter");
			sleep_eoc = -1, sleep_min = 0;
			ab_pause(1);
			ab_go(n, 0);
			save_place(1);
			timer_slept("the sleep timer: the end of the chapter");
			return;
		}
		save_place(1);
		if (changed) ab_redraw(0);
		return;
	}
	if (!strncmp(l, "saved ", 6)) {   /* (Smart Speed's total in this player: what's new of it) */
		double v = atof(l + 6), d = v - saved_said;
		saved_said = v;
		if (d > 0) {
			saved_book += d;
			if (host && host->saved) host->saved(d);
		}
		return;
	}
	if (!strcmp(l, "end")) {
		if (!pb_open) return;
		logm("audiobooks: the end of %s", pb.title);
		pb.finished = 1, pb.file = pb.nf - 1, pb.at = pb.f[pb.nf - 1].ms, playing = 0;
		player_last_clear(host ? host->dir : "audiobooks", pb.id);   /* (stops there: nothing next, no last played) */
		save_place(1);
		light_sync();
		powerkey_sync();
		if (host) end_pending = 1;
		ab_redraw(0);
		if (!host && dozing) {
			sleep_eoc = -1, sleep_min = 0, sleep_at = 0;
			ab_sleep_kindle("the sleep screen: the end of the book");
		} else if (sleep_eoc >= 0) {
			sleep_eoc = -1, sleep_min = 0;
			timer_slept("the sleep timer: the end of the chapter");
		}
		return;
	}
	if (!strncmp(l, "err ", 4)) {
		logm("audiobooks: player: %s", l + 4);
		const char *m = strchr(l + 4, ' ');
		snprintf(note, sizeof(note), "%s", m ? m + 1 : l + 4);
		note_until = now_ms() + 5000;
		prog_shown = -1;
		return;
	}
	if (!strncmp(l, "out ", 4)) {
		int on = l[4] == '1', was = out_state;
		out_state = on;
		logm("audiobooks: headphones %s%s", on ? "connected: " : "not connected", on ? l + 6 : "");
		if (!on) {
			if (playing != 1) return;
			ab_pause(1);
			out_want = was != 1;
			ab_redraw(0);
			out_card(was == 1);
			return;
		}
		int want = out_want;
		out_want = 0, out_asked = 0;
		if (top() == &ab_out_screen) pop();
		if (want && playing == 2) ab_pause(0);
		ab_redraw(0);
		return;
	}
	if (!strncmp(l, "button ", 7)) {   /* (headphone buttons: Play toggles, Pause/Stop pause, Next/Previous skip) */
		int c = atoi(l + 7);
		/* (ignore while sleeping: during the ~90 s before powerd suspends, CPU and Bluetooth are still up and a
		 * stray Play press would otherwise start audio under the sleep screen) */
		if (!cyberslate_awake()) { logm("audiobooks: headphone button %d: the Kindle sleeps: nothing", c); return; }
		logm("audiobooks: headphone button %d", c);
		if (c == 0) ab_toggle();
		else if (c == 1 || c == 2) ab_pause(1);
		else if (c == 3 || c == 4) ab_skip(c == 3 ? as.fwd * 1000.0 : -as.back * 1000.0);
		ab_redraw(0);
		return;
	}
	if (!strcmp(l, "ready")) logm("audiobooks: the player is ready");
}
static void pl_poll(void) {
	if (helper_poll(&pl, pl_line) < 0) {
		logm("audiobooks: the player ended");
		pl_kill();
		if (playing) playing = 0, snprintf(note, sizeof(note), "The player stopped"), note_until = now_ms() + 5000, ab_redraw(0);
		powerkey_sync();
	}
}

/* ---- every screen's tick: the player's lines, the sleep timer (idle sleep is handled by awake.c) --------------------- */
static void prog_repaint(void);
/* sleep timer expired after pausing: put the Kindle to sleep unless it was touched within the last minute (in which
 * case normal idle sleep in awake.c takes over) */
static void timer_slept(const char *why) {
	if (now_ms() - ui_last_input() < 60000) { logm("audiobooks: %s: touched a moment ago: no sleep now", why); return; }
	ab_sleep_kindle(why);
}
static void sleep_tick(void) {
	if (!sleep_at || playing != 1) return;
	double left = sleep_at - now_ms();
	if (left <= 0) {
		logm("audiobooks: sleep timer: paused");
		sleep_at = 0, sleep_min = 0, fade_from = 0;
		ab_pause(1);
		pl_send("gain %.4f", vol_gain());   /* (the fade undone, for the next Play) */
		ab_redraw(0);
		timer_slept("the sleep timer");
		return;
	}
	if (left < 10000) {   /* the last 10 s: quieter and quieter */
		if (!fade_from) fade_from = now_ms();
		pl_send("gain %.4f", vol_gain() * left / 10000.0);
	}
}
/* (abook.h) called by awake_sleep before the Kindle sleeps: close the sleep screen and hand the power button back to
 * powerd */
void ab_sleep_prep(void) {
	if (!pb_open && !dozing && !pk_held) return;
	kindle_sleeping = 1;
	/* close the sleep screen before sleeping (dz_leave restores the frontlight) so waking returns to the player
	 * instead of a dark sleep screen where every power-button press sleeps the Kindle again */
	if (dozing) {
		while (top() && top() != &ab_doze_screen && top()->overlay) pop();
		if (top() == &ab_doze_screen) pop(), logm("audiobooks: the sleep screen closed first: the wake shows the player");
	}
	powerkey_sync_(1);   /* (given back first: the press that follows is powerd's) */
}
void ab_sleep_kindle(const char *why) { awake_sleep("audiobooks", why); }   /* (abook.h) */
void ab_tick_all(void) {
	pl_poll();
	if (end_pending) {
		end_pending = 0;
		if (host && host->ended && pb_open) host->ended(&pb);
	}
	sleep_tick();
	ret_tick();
	powerkey_sync();
	light_sync();   /* (the player left for the list, or come back to: the light follows) */
	if (host && host->tick) host->tick();
	if (top() == &audiobook_screen) prog_repaint();
}
static double cpop_until;   /* the struck-through Contents' popover is up till then (a host's episode with neither) */
#define CPOP_MS 5000.0
int ab_ticking(void) { return pl.rfd >= 0 || end_pending; }
/* tick interval for player screens: helper lines wake the loop on their own (helper_watch → pl_poll) and progress
 * labels only step every 10 s, so 1 s (0) suffices during normal playback and pause. Drop to 250 ms only for fast
 * transitions: sleep-timer fade-out, pending book-end callback, or an active popover. */
int ab_tick_ms(void) {
	if (end_pending || cpop_until > 0) return 250;
	if (sleep_at && playing == 1 && sleep_at - now_ms() < 11000) return 250;
	return 0;
}
static void ab_tick(void) {
	if (dz_preview_open && pb_open && top() == &audiobook_screen) { dz_preview_open = 0; push(&ab_doze_screen); return; }
	ab_tick_all();
	Screen *t = top();
	if (cpop_until > 0 && now_ms() >= cpop_until) {   /* (the popover's time up) */
		cpop_until = 0;
		if (t == &audiobook_screen && !redraw_pending()) redraw(RD_FAST);
	}
	if (t) t->tick_ms = indexing ? 250 : ab_tick_ms();
}

/* ---- drawing bits (Read Along's, app_reader.c) ---------------------------------------------------------------------- */
static void icon_moon(double cx, double cy, double s, int g) {   /* the sleep timer: a crescent and a small star */
	disc(cx - s * 0.04, cy + s * 0.02, s * 0.34, g);
	disc(cx + s * 0.12, cy - s * 0.1, s * 0.3, g == WHITE ? BLACK : WHITE);   /* (the bite: the ground's colour) */
	disc(cx + s * 0.3, cy - s * 0.3, s * 0.06, g);
}
static void title_card(double x, double y, double w, double h, const char *t, double pt, int lines) {
	round_rect(x, y, w, h, 8, BLACK);
	text_wrap(SEMI, pt, x + 12, y + h * 0.18, w - 24, lines, line_h(SEMI, pt) * 0.95, CENTRE, WHITE, t);
}
static void cover_or_card(const Gray *g, double x, double y, double s, const char *title, double pt, int lines) {
	if (g && g->px) {   /* (fitted in an S square, centred) */
		double cw = g->w / U, ch = g->h / U, cx = x + (s - cw) / 2, cy = y + (s - ch) / 2;
		image_draw(g, (int)lround(X(cx)), (int)lround(Y(cy)));
		round_frame(cx - 1, cy - 1, cw + 2, ch + 2, 3, 1.5, BLACK);
	} else if (s < 100) {   /* (too small for a title: headphones) */
		round_rect(x, y, s, s, 8, BLACK);
		player_icon_headphones(x + s / 2, y + s * 0.46, s * 0.56, WHITE);
	} else title_card(x, y, s, s, title, pt, lines);
}
#define SLEEP_W 72.0
static double speed_x(void) { return DW - MARGIN - SLEEP_W - PLAYER_ROW_GAP - PLAYER_SPEED_W; }
static double vol_w(void) { return speed_x() - PLAYER_ROW_GAP - PLAYER_VOL_X; }
enum {
	HOT_ROW0 = 100, HOT_MINI = AB_HOT_MINI, HOT_MINI_PLAY = AB_HOT_MINI_PLAY, HOT_ADD, HOT_PLAY, HOT_BACK30, HOT_FWD30,
	HOT_PREVCH, HOT_NEXTCH, HOT_VOLDOWN, HOT_VOLUP, HOT_SLOWER, HOT_FASTER, HOT_SLEEP, HOT_LIGHT, HOT_AUTO, HOT_MARKS, HOT_MARK,
	HOT_SCRUB, HOT_NOTES, HOT_FX, HOT_RET, HOT_RETPILL, HOT_MARKS_NONE, HOT_CPOP, HOT_AI,
};
static void draw_volume(double ry) { player_volume(ry, vol_w(), player_vol_now(as.vol), HOT_VOLDOWN, HOT_VOLUP); }
static void sleep_btn(double ry);
static void bottom_row(double ry) {   /* volume · speed · the sleep timer */
	draw_volume(ry);
	player_speed(speed_x(), ry, as.rate, HOT_SLOWER, HOT_FASTER);
	sleep_btn(ry);
}
/* sleep timer button: filled while active with minutes remaining; repainted in place by prog_repaint each minute */
static double sleep_ry;
static int sleep_shown = -1;
static int sleep_mins(void) { return sleep_at > 0 ? (int)ceil((sleep_at - now_ms()) / 60000.0) : sleep_eoc >= 0 ? -2 : 0; }
static void sleep_btn(double ry) {
	sleep_ry = ry, sleep_shown = sleep_mins();
	double tx = DW - MARGIN - SLEEP_W, ty = ry - SLEEP_W / 2;
	int on = sleep_at > 0 || sleep_eoc >= 0;
	round_rect(tx, ty, SLEEP_W, SLEEP_W, 16, on ? BLACK : WHITE);
	round_frame(tx, ty, SLEEP_W, SLEEP_W, 16, 2.5, BLACK);
	if (on) {
		char m[16];
		if (sleep_eoc >= 0) snprintf(m, sizeof(m), "end");
		else snprintf(m, sizeof(m), "%d", (int)ceil((sleep_at - now_ms()) / 60000.0));
		icon_moon(tx + 24, ty + 26, 26, WHITE);
		text_box(SEMI, 9, tx, ty + 34, SLEEP_W, 36, CENTRE, WHITE, m);
	} else icon_moon(tx + SLEEP_W / 2, ty + SLEEP_W / 2, 40, BLACK);
	hot_shape(HOT_SLEEP, tx - 6, ty - 6, SLEEP_W + 12, SLEEP_W + 12, tx, ty, SLEEP_W, SLEEP_W, 16);
}

/* ---- the library: a 2-column grid of cassette-tape cards -------------------------------------------------------------
 * Each book is drawn as a cassette tape: the label has the title in marker with a per-book slant, and the window shows
 * the reels wound from left to right according to listening progress. Multi-chapter books stack extra tapes behind the
 * front cassette and show the current chapter count on the label; author and time remaining appear underneath. */
#define L_Y (HEADER_H + 14)
#define L_GAP 24.0                             /* between the columns */
#define L_CW ((DW - 2 * MARGIN - L_GAP) / 2)   /* a card */
#define L_BEHIND 7.0                           /* each tape behind: this much up and to the right */
#define L_TW (L_CW - 2 * L_BEHIND)             /* the cassette */
#define L_TH (L_TW * 0.62)                     /* (a Compact Cassette is 100.4 × 63.8 mm: 0.635) */
#define L_CH (2 * L_BEHIND + L_TH + 62)        /* + the two lines under it */
#define L_RGAP 12.0
#define PAGER_H 64.0
static int lpage;
static int l_per(void) {
	int rows = (int)((DH - L_Y - PAGER_H + L_RGAP) / (L_CH + L_RGAP));
	return 2 * (rows < 1 ? 1 : rows);
}
static int l_pages(void) { return nbk > 0 ? (nbk + l_per() - 1) / l_per() : 1; }
static void book_line(const AbBook *b, char *o, size_t n) {   /* "2 h 10 min left · 45%", "Not started · 4 h", "Finished" */
	char t[48];
	if (b->finished) {
		fmt_long(b->ms, t, sizeof(t));
		snprintf(o, n, "Finished · %s", t);
		return;
	}
	double e = abook_elapsed(b);
	if (e < 1000 && !b->when) { fmt_long(b->ms, t, sizeof(t)); snprintf(o, n, "Not started · %s", t); return; }
	fmt_long(b->ms - e, t, sizeof(t));
	snprintf(o, n, "%s left · %d%%", t, b->ms > 0 ? (int)(e * 100 / b->ms) : 0);
}
static int is_playing_book(const AbBook *b) { return pb_open && !strcmp(b->id, pb.id); }
/* S in up to MAX lines of W (whole words; a word wider than W alone on its line); *REST: what didn't fit */
static int wrap_words(const char *s, int f, double pt, double w, char ln[][200], int max, const char **rest) {
	int n = 0;
	while (*s == ' ') s++;
	while (*s && n < max) {
		const char *end = s;
		while (*end) {
			const char *e = end;
			while (*e == ' ') e++;
			while (*e && *e != ' ') e++;
			char t[200];
			size_t len = (size_t)(e - s) < sizeof(t) - 1 ? (size_t)(e - s) : sizeof(t) - 1;
			memcpy(t, s, len), t[len] = 0;
			if (end > s && text_w(f, pt, t) > w) break;
			end = e;
		}
		size_t len = (size_t)(end - s) < 199 ? (size_t)(end - s) : 199;
		memcpy(ln[n], s, len), ln[n][len] = 0;
		n++, s = end;
		while (*s == ' ') s++;
	}
	*rest = s;
	return n;
}
/* a line of marker on a slant, as written by hand: each letter upright on a baseline turned about the line's middle
 * (SLOPE: down per across) */
static void scrawl(double pt, double x, double base, double slope, int g, const char *s) {
	char pre[200], one[8];
	double mid = text_w(MARKER, pt, s) / 2, top = base - ascent(MARKER, pt);
	for (const char *p = s; *p;) {
		const char *q = p;
		utf8_decode(&q);
		size_t k = (size_t)(p - s), n = (size_t)(q - p);
		if (k >= sizeof(pre) || n >= sizeof(one)) break;
		memcpy(pre, s, k), pre[k] = 0;
		memcpy(one, p, n), one[n] = 0;
		double dx = text_w(MARKER, pt, pre);
		if (*one != ' ') text(MARKER, pt, x + dx, top + (dx - mid) * slope, g, one);
		p = q;
	}
}
/* the label's writing: the title in marker, as large as fits in two lines (15 pt down, × SC), in the middle of W × H */
static void label_text(const AbBook *b, double x, double y, double w, double h, double sc) {
	unsigned hsh = (unsigned)strtoul(b->id + 8, NULL, 16);
	double slope = ((int)(hsh % 9) - 5) * 0.007;   /* (each tape its own: −2° … +1.2°) */
	char ln[2][200];
	const char *rest = "";
	double pt = 15 * sc, need = 0;
	int n = 0;
	for (;; pt -= 0.5) {
		n = wrap_words(b->title, MARKER, pt, w, ln, 2, &rest);
		need = cap_h(MARKER, pt) * (1 + 1.5 * (n - 1)) + fabs(slope) * w;
		int wide = 0;
		for (int i = 0; i < n; i++) wide |= text_w(MARKER, pt, ln[i]) > w;
		if ((!*rest && !wide && need <= h) || pt <= 8 * sc) break;
	}
	if (*rest && n > 0) {   /* (still too long: the rest on the last line, cut) */
		size_t l = strlen(ln[n - 1]);
		snprintf(ln[n - 1] + l, sizeof(ln[0]) - l, " %s", rest);
	}
	double cap = cap_h(MARKER, pt), indent = (hsh >> 8) % 3 * 4.0 * sc;
	double base = y + (h - need) / 2 + cap + fabs(slope) * w / 2;
	for (int i = 0; i < n; i++, base += cap * 1.5) {
		fit_text(ln[i], sizeof(ln[i]), MARKER, pt, w - indent);
		scrawl(pt, x + indent, base, slope, BLACK, ln[i]);
	}
}
static void tape_shell(double x, double y, double w, double h, int g) {
	double t = 2.5 * w / L_TW;
	round_rect(x, y, w, h, w * 0.04, BLACK);
	round_rect(x + t, y + t, w - 2 * t, h - 2 * t, w * 0.04 - t, g);
}
static void tape_screw(double cx, double cy, double r) {
	disc(cx, cy, r, LIGHT);
	line(cx - r * 0.55, cy, cx + r * 0.55, cy, r * 0.25, BLACK);
	line(cx, cy - r * 0.55, cx, cy + r * 0.55, r * 0.25, BLACK);
}
static void tape_hub(double cx, double cy, double r) {   /* a reel's hub: white, its hole with six teeth */
	disc(cx, cy, r, WHITE);
	ring(cx, cy, r, r * 0.12, BLACK);
	disc(cx, cy, r * 0.58, BLACK);
	for (int k = 0; k < 6; k++) disc(cx + cos(k * M_PI / 3) * r * 0.58, cy + sin(k * M_PI / 3) * r * 0.58, r * 0.17, WHITE);
}
/* a cassette for B: the shell, the head opening's trapezoid along the foot, the label (the band with "A" and the tape
 * this chapter is, the window), the reels: the tape goes from the left to the right as the book is heard. Drawn for
 * the library's width (L_TW); wider ones (a book without a cover: the player's, the sleep screen's) scale up */
static void cassette(const AbBook *b, double x, double y, double w, double h) {
	double f = b->finished ? 1 : b->ms > 0 ? abook_elapsed(b) / b->ms : 0, sc = w / L_TW;
	f = f < 0 ? 0 : f > 1 ? 1 : f;
	tape_shell(x, y, w, h, DARK);
	double fy = y + h * 0.8, tz[] = {x + w * 0.17, y + h - 2 * sc, x + w * 0.22, fy, x + w * 0.78, fy, x + w * 0.83, y + h - 2 * sc};
	polygon(tz, 4, GRAY);
	for (int k = 0; k < 6; k += 2) line(tz[k], tz[k + 1], tz[k + 2], tz[k + 3], 2 * sc, BLACK);
	for (int k = 0; k < 2; k++) {
		disc(x + w * (k ? 0.68 : 0.32), y + h * 0.9, w * 0.022, BLACK);
		round_rect(x + w * (k ? 0.56 : 0.44) - w * 0.016, y + h * 0.875, w * 0.032, w * 0.032, 2 * sc, BLACK);
	}
	double sr = w * 0.017;
	tape_screw(x + w * 0.033, y + w * 0.033, sr), tape_screw(x + w - w * 0.033, y + w * 0.033, sr);
	tape_screw(x + w * 0.033, y + h - w * 0.04, sr), tape_screw(x + w - w * 0.033, y + h - w * 0.04, sr);
	tape_screw(x + w * 0.5, y + h * 0.84, sr);
	double lx = x + w * 0.065, ly = y + h * 0.06, lw = w * 0.87, lh = h * 0.69;
	round_rect(lx, ly, lw, lh, 7 * sc, WHITE);
	double wx = x + w * 0.25, ww = w * 0.5, wy = y + h * 0.49, wh = h * 0.18, by = wy - 7 * sc, bh = wh + 14 * sc;
	fill_rect(lx, by, lw, bh, LIGHT);
	text_box(BOLD, 12 * sc, lx, by, wx - lx, bh, CENTRE, BLACK, "A");
	if (b->nf > 1) {
		char t[24];
		snprintf(t, sizeof(t), "%d/%d", b->file + 1, b->nf);
		text_box(SEMI, 8 * sc, wx + ww, by, lx + lw - wx - ww, bh, CENTRE, BLACK, t);
	}
	round_rect(wx, wy, ww, wh, 5 * sc, PALE);
	Rect was = current_clip(), r = drect(wx, wy, ww, wh);
	int cx0 = r.x > was.x ? r.x : was.x, cy0 = r.y > was.y ? r.y : was.y;
	int cx1 = r.x + r.w < was.x + was.w ? r.x + r.w : was.x + was.w, cy1 = r.y + r.h < was.y + was.h ? r.y + r.h : was.y + was.h;
	if (cx1 > cx0 && cy1 > cy0) {
		set_clip((Rect){cx0, cy0, cx1 - cx0, cy1 - cy0});
		double hr = wh * 0.34, c1 = wx + wh * 0.62, c2 = wx + ww - wh * 0.62, cy = wy + wh / 2;
		double full = (c2 - c1) / 2 - 1.5 * sc, k = full * full - hr * hr;
		disc(c1, cy, sqrt(hr * hr + k * (1 - f)), DARK);
		disc(c2, cy, sqrt(hr * hr + k * f), DARK);
		tape_hub(c1, cy, hr), tape_hub(c2, cy, hr);
		set_clip(was);
	}
	round_frame(wx, wy, ww, wh, 5 * sc, 2 * sc, BLACK);
	label_text(b, lx + 12 * sc, ly + 5 * sc, lw - 24 * sc, by - 4 * sc - (ly + 5 * sc), sc);
}
/* a book's card: its cassette (the tapes of a book of chapters standing behind), under it the author and the time left */
static void draw_card(int i, double x, double y) {
	AbBook *b = &bk[i];
	if (is_playing_book(b)) b->file = pb.file, b->at = pb.at, b->finished = pb.finished, b->when = pb.when;
	for (int k = b->nf > 2 ? 2 : b->nf - 1; k > 0; k--) tape_shell(x + k * L_BEHIND, y + (2 - k) * L_BEHIND, L_TW, L_TH, k == 2 ? LIGHT : GRAY);
	double ty = y + 2 * L_BEHIND;
	cassette(b, x, ty, L_TW, L_TH);
	char l[96];
	book_line(b, l, sizeof(l));
	double sy = ty + L_TH + 4;
	if (b->author[0]) text_box(SEMI, 9, x + 2, sy, L_CW - 2, 30, LEFT, BLACK, b->author), sy += 28;
	if (is_playing_book(b) && playing == 1) {   /* (the one playing: a small speaker) */
		icon_speaking_head(x + 13, sy + 15, 22, BLACK);
		text_box(SANS, 8.5, x + 32, sy, L_CW - 32, 30, LEFT, DARK, l);
	} else text_box(SANS, 8.5, x + 2, sy, L_CW - 2, 30, LEFT, DARK, l);
	hot(HOT_ROW0 + i, x - 8, y - 6, L_CW + 16, L_CH + 10, 16);
}
/* now-playing widget centred in the header on list screens: rounded rectangle nearly as tall as the header, with the
 * cover (or headphones icon) on the left to open the player and ⏯ on the right */
static Gray pill_cover;
static char pill_for[17];
#define NOW_H 74.0
#define NOW_W 156.0
#define NOW_ART 58.0
void ab_draw_now(const char *title) {
	if (!pb_open) return;
	double h = NOW_H, w = NOW_W, x = (DW - w) / 2, tx = 76 + text_w(SEMI, 15, title) + 14;   /* (header_n's title: SEMI 15 at 76) */
	if (x < tx) x = tx;   /* (centred unless the title reaches past that: then just right of it) */
	if (x + w > header_right_x() - 12) x = header_right_x() - 12 - w;
	double y = (HEADER_H - h) / 2, cy = y + h / 2, cx = x + w - 42;
	fill_rect(x - 4, y - 2, w + 8, h + 4, WHITE);
	round_frame(x, y, w, h, 14, 2.5, BLACK);
	if (strcmp(pill_for, pb.id)) {
		gray_free(&pill_cover);
		snprintf(pill_for, sizeof(pill_for), "%s", pb.id);
		if (pb.cover[0]) pill_cover = image_load(pb.cover, px(NOW_ART), px(NOW_ART));
	}
	if (pill_cover.px) {
		double cw = pill_cover.w / U, ch = pill_cover.h / U, ix = x + 8 + (NOW_ART - cw) / 2, iy = cy - ch / 2;
		image_draw(&pill_cover, (int)lround(X(ix)), (int)lround(Y(iy)));
		round_frame(ix - 1, iy - 1, cw + 2, ch + 2, 4, 1.5, BLACK);
	} else player_icon_headphones(x + 8 + NOW_ART / 2, cy - 3, 42, BLACK);
	/* (no tap highlight over the cover: inverting a grey image with DU leaves a ghost) */
	hot_plain(HOT_MINI, x - 4, 0, w - 78, HEADER_H);
	disc(cx, cy, 28, BLACK);
	if (playing == 1) round_rect(cx - 10.5, cy - 13, 7.5, 26, 2, WHITE), round_rect(cx + 3, cy - 13, 7.5, 26, 2, WHITE);
	else player_tri(cx - 7, cy, 26, 1, WHITE);
	hot(HOT_MINI_PLAY, x + w - 82, 0, 86, HEADER_H, 14);
}
static void lib_draw(void) {
	clear_screen(WHITE);
	HeaderBtn hb[] = {{audiobooks_wifi_on ? "+" : NULL, HOT_ADD}};
	header_n("Audiobooks", hb, 1);
	ab_draw_now("Audiobooks");
	if (nbk < 0 || (nbk == 0 && indexing)) {
		text_box(SANS, 12, MARGIN, 420, DW - 2 * MARGIN, 60, CENTRE, DARK, "Looking for audiobooks…");
		return;
	}
	if (nbk == 0) {
		text_box(SEMI, 14, MARGIN, 330, DW - 2 * MARGIN, 60, CENTRE, BLACK, "No audiobooks yet");
		text_wrap(SANS, 10.5, MARGIN + 30, 410, DW - 2 * MARGIN - 60, 0, 0, CENTRE, DARK,
			  audiobooks_wifi_on ? (audiobooks_youtube ? "Tap + to find one on YouTube, or to send books from a computer or phone."
								      : "Tap + to add them over Wi-Fi, or copy book folders of MP3s (or M4B files) into "
									"the \"audiobooks\" folder over USB.")
					      : "Copy book folders of MP3s (or M4B files) into the \"audiobooks\" folder over USB.");
		return;
	}
	if (lpage >= l_pages()) lpage = l_pages() - 1;
	int per = l_per(), i0 = lpage * per;
	for (int i = i0; i < nbk && i < i0 + per; i++)
		draw_card(i, MARGIN + (i - i0) % 2 * (L_CW + L_GAP), L_Y + (i - i0) / 2 * (L_CH + L_RGAP));
	if (l_pages() > 1) pager(DH - PAGER_H, lpage, l_pages());
}
/* target book for the actions card, stored by ID rather than pointer because reload() frees and replaces bk[] when
 * background indexing completes */
static char act_id[17];
static AbBook *act_bk(void) {
	for (int i = 0; act_id[0] && i < nbk; i++)
		if (!strcmp(bk[i].id, act_id)) return &bk[i];
	return NULL;
}
static void lib_event(const Ev *e) {
	if (pager_event(e, &lpage, l_pages(), PG_WRAP | PG_POP1 | PG_FULL)) return;
	if (e->type == EV_HOLD && e->hot >= HOT_ROW0 && e->hot < HOT_ROW0 + nbk) {
		snprintf(act_id, sizeof(act_id), "%s", bk[e->hot - HOT_ROW0].id);
		push(&ab_actions_screen);
		return;
	}
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_ADD && audiobooks_wifi_on) { push(audiobooks_youtube || audiobooks_ownnet || audiobooks_localsend ? &ab_src_screen : &ab_add_screen); return; }
	if (e->hot == HOT_MINI) { push(&audiobook_screen); return; }
	if (e->hot == HOT_MINI_PLAY) { ab_toggle_tap(); redraw(RD_FAST); return; }
	if (e->hot >= HOT_ROW0 && e->hot < HOT_ROW0 + nbk) {
		AbBook *b = &bk[e->hot - HOT_ROW0];
		if (!is_playing_book(b) || !playing) play_book(b);
		push(&audiobook_screen);
	}
}
static void lib_enter(void) {
	ab_use(NULL);
	lpage = 0;
	reload();
	if (nbk < 0 || abook_stale()) index_start();
	if (getenv("CYBERSLATE_PREVIEW")) ui_run_jobs(8000);
	if (getenv("CYBERSLATE_AB_NOW") && nbk > 0 && !pb_open) copy_book(&pb, &bk[0]), pb_open = 1, playing = 1;   /* (previews: the header's pill) */
	cue_last();
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_PAGE")) lpage = atoi(getenv("CYBERSLATE_PAGE"));   /* (previews: that page) */
	logm("audiobooks: %d books%s", nbk > 0 ? nbk : 0, indexing ? ", indexing" : "");
}
static int lib_added;   /* a book came in (audiobooks_added): looked for at once */
void audiobooks_added(void) {
	if (top() == &audiobooks_screen) index_start();   /* (one running: it runs again after) */
	else lib_added = 1;
}
static void lib_resume(void) {   /* back from the player, or another screen: the list as it is now */
	/* (throttle staleness walks on resume to at most once a minute so dismissing overlay cards doesn't re-walk the folder) */
	static double looked = -1e9;
	if (lib_added) { lib_added = 0, looked = now_ms(); index_start(); return; }
	if (indexing || now_ms() - looked < 60000) return;
	looked = now_ms();
	if (abook_stale()) index_start();
}
static void lib_leave(void) {   /* (the app closes: the sound stops, the place is kept) */
	ab_close();
	if (bk) abook_free(bk, nbk > 0 ? nbk : 0), bk = NULL;
	nbk = -1;
}
/* ---- for a host (Podcasts) ---------------------------------------------------------------------------------------- */
void ab_use(const AbHost *h) {
	host = h;
	kindle_sleeping = 0;
	load_conf();
}
void ab_play(const AbBook *b) { play_book(b); }
void ab_cue(const AbBook *b) {
	if (pb_open && playing) return;
	ab_stop();
	free_pb();
	copy_book(&pb, b);
	pb_open = 1, saved_book = 0, sleep_eoc = -1;
	back_load();
}
/* (abook.h) jump to FILE at MS in B (copied unless already loaded), saving the prior listening position as a persistent
 * return target (ret_kept) unless it was near the start, finished, or within 5 s of the target; opens the player */
void ab_play_at(const AbBook *b, int file, double ms) {
	if (!pb_open || strcmp(pb.id, b->id)) {
		save_place(1);
		ab_stop();
		free_pb();
		copy_book(&pb, b);
		pb_open = 1, saved_book = 0, sleep_eoc = -1;
		back_load();
	}
	if (file < 0 || file >= pb.nf) file = 0;
	if (ms < 0) ms = 0;
	int was_f = pb.file;
	double was_ms = pb.at, here = abook_elapsed(&pb);
	pb.file = file, pb.at = ms;
	double there = abook_elapsed(&pb);
	pb.file = was_f, pb.at = was_ms;
	if (!pb.finished && here > 5000 && fabs(here - there) > 5000) {
		char p[1200], v[64];
		back_path(p, sizeof(p), pb.id);
		snprintf(v, sizeof(v), "%d %.0f\n", was_f, was_ms);
		write_file(p, v);
		ret_file = was_f, ret_ms = was_ms, ret_kept = 1;
		logm("audiobooks: a bookmark: to %.0f s of chapter %d; the way back kept (%.0f s of chapter %d)", ms / 1000, file + 1,
		     was_ms / 1000, was_f + 1);
	} else logm("audiobooks: a bookmark: to %.0f s of chapter %d", ms / 1000, file + 1);
	pb.file = file, pb.at = ms, pb.finished = 0;
	play_book(&pb);
	ret_landed = abook_elapsed(&pb);
	if (top() != &audiobook_screen && top() != &ab_transcript_screen) push(&audiobook_screen);   /* (the transcript: read along there) */
}
const AbBook *ab_now(void) { return pb_open ? &pb : NULL; }
int ab_state(void) { return pb_open ? playing : 0; }
void ab_toggle_play(void) { ab_toggle(); }
double ab_saved_now(void) { return saved_book; }
int ab_dozing(void) { return dozing; }
/* rossini's `powerkey` line: a tap powerd ignored because we hold it (not ours now: a press a moment after we gave it
 * back, which powerd had) */
void ab_power_key(void) {
	if (!pk_held) { logm("audiobooks: power button: not ours now"); return; }
	pk_tap_at = now_ms();
	if (dozing) {   /* on the sleep screen, power always exits back to the player whether playing or paused */
		if (top() != &ab_doze_screen) return;
		logm("audiobooks: power button: back to the player%s", playing == 1 ? "" : " (paused)");
		pop();
		redraw(RD_FLASH);   /* (the artwork's ghost gone) */
		return;
	}
	if (playing != 1) {   /* paused on the player (during the 2 s grace window before returning the key): sleep the Kindle
		for real, waking back to the player */
		ab_sleep_kindle("the power button, paused");
		return;
	}
	logm("audiobooks: power button: the sleep screen");
	while (top() && top()->overlay) pop();   /* (a card) */
	if (top() != &audiobook_screen) push(&audiobook_screen);   /* (so power brings the player back) */
	push(&ab_doze_screen);
	redraw(RD_FLASH);
}
void ab_close(void) {
	ab_stop();
	free_pb();
	sleep_at = 0, sleep_eoc = -1, sleep_min = 0, end_pending = 0;
	powerkey_sync_(1);
}
Screen audiobooks_screen = {.name = "audiobooks", .enter = lib_enter, .draw = lib_draw, .event = lib_event, .tick = ab_tick,
			    .resume = lib_resume, .leave = lib_leave, .moves = 1};

/* ---- the player ----------------------------------------------------------------------------------------------------------- */
#define P_COVER 360.0
#define P_COVER_Y (HEADER_H + 22)
#define P_INFO_Y (P_COVER_Y + P_COVER + 16)
#define P_PROG_Y (P_INFO_Y + 168)
#define P_CTRL_Y (P_PROG_Y + 140)
#define P_ROW_Y (P_CTRL_Y + 128)
#define P_SIDE_X (MARGIN + 34)
/* ---- the AI button ---------------------------------------------------------------------------------------------------
 * Prepares the recording's transcript (transcript.c) and opens a new Agent chat about it; once a transcript exists,
 * tapping shows a card to either Ask the Agent or Read the transcript (where tapping a sentence jumps playback there). */
void (*audiobooks_ai)(const char *dir, const char *title, const char *chat_name);
int wifi_held(void);   /* (cyberslate.h: Wi-Fi is held off; nothing turns it on automatically) */
/* B's transcript folder made (its meta and files: each file once, at where it starts in the whole; an M4B's parts are
 * one file). KEY podcast:ID or abook:ID; URL its address ("" none) */
static int prep_book(const AbBook *b, const char *key, const char *url, char *dir, size_t n) {
	TrFile *f = calloc((size_t)(b->nf ? b->nf : 1), sizeof(TrFile));
	if (!f) return 0;
	int nf = 0;
	double cum = 0;
	for (int i = 0; i < b->nf; i++) {
		if (!nf || strcmp(f[nf - 1].path, b->f[i].path)) f[nf++] = (TrFile){b->f[i].path, (cum - b->f[i].start) / 1000};
		cum += b->f[i].ms;
	}
	int ok = transcript_prepare(key, b->title, b->author, !strncmp(key, "podcast:", 8) ? "podcasts" : "audiobooks", nf == 1 && url ? url : "",
				    f, nf, b->ms / 1000, dir, n) == 0;
	free(f);
	return ok;
}
static int ai_dir(char *dir, size_t n, int prepare) {   /* the player's recording's transcript folder; PREPARE: its meta and files */
	if (!pb_open) return 0;
	char key[64];
	snprintf(key, sizeof(key), "%s:%s", host ? "podcast" : "abook", pb.id);
	if (!prepare) { transcript_dir_of(key, dir, n); return 1; }
	char url[1200] = "";
	if (host && host->url) host->url(&pb, url, sizeof(url));
	return prep_book(&pb, key, url, dir, n);
}
/* (abook.h) the recordings on the Kindle for the Agent's picker (Listening): Podcasts' downloaded episodes, then the
 * audiobooks; ADD(key, title, sub, when) each */
void audio_recordings(void (*add)(const char *key, const char *title, const char *sub, long when)) {
	Pods P = {0};
	char key[64], sub[300];
	pod_load(&P);
	for (int i = 0; i < P.n; i++)
		for (int j = 0; j < P.s[i].nep; j++) {
			PodEp *e = &P.s[i].ep[j];
			if (!pod_have(&P.s[i], e)) continue;
			snprintf(key, sizeof(key), "podcast:%s", e->id);
			snprintf(sub, sizeof(sub), "%s \xc2\xb7 podcast", P.s[i].title && *P.s[i].title ? P.s[i].title : "Podcasts");
			add(key, e->title ? e->title : "Episode", sub, e->when ? e->when : e->pub);
		}
	pod_free(&P);
	AbBook *b = NULL;
	int n = abook_load(&b);
	for (int i = 0; i < n; i++) {
		snprintf(key, sizeof(key), "abook:%s", b[i].id);
		snprintf(sub, sizeof(sub), "%s%saudiobook", b[i].author && *b[i].author ? b[i].author : "", b[i].author && *b[i].author ? " \xc2\xb7 " : "");
		add(key, b[i].title, sub, b[i].when);
	}
	if (b) abook_free(b, n);
}
/* (abook.h) KEY's transcript folder made, for the Agent's picker: 0 when it isn't on the Kindle */
int audio_transcript_dir(const char *key, char *dir, size_t n) {
	int ok = 0;
	if (!strncmp(key, "podcast:", 8)) {
		Pods P = {0};
		pod_load(&P);
		for (int i = 0; i < P.n && !ok; i++)
			for (int j = 0; j < P.s[i].nep && !ok; j++) {
				PodEp *e = &P.s[i].ep[j];
				if (strcmp(e->id, key + 8) || !pod_have(&P.s[i], e)) continue;
				char path[1200];
				pod_file(&P.s[i], e, path, sizeof(path));
				AbFile f = {path, e->title, e->ms > 0 ? e->ms : 0, 0};
				AbBook b = {.f = &f, .nf = 1, .ms = f.ms, .title = e->title, .author = P.s[i].title};
				ok = prep_book(&b, key, e->url, dir, n);
			}
		pod_free(&P);
		return ok;
	}
	AbBook *b = NULL;
	int nb = abook_load(&b);
	for (int i = 0; i < nb && !ok; i++)
		if (!strncmp(key, "abook:", 6) && !strcmp(b[i].id, key + 6)) ok = prep_book(&b[i], key, "", dir, n);
	if (b) abook_free(b, nb);
	return ok;
}
static void ai_go(const char *chat_name) {   /* open Agent chat about this recording (chat_name NULL = new chat) */
	char d[800];
	if (!ai_dir(d, sizeof(d), 1)) { toast("Its transcript couldn't be set up"); return; }
	logm("audiobooks: AI: %s (%s%s%s)", pb.title, d, chat_name ? ", thread " : "", chat_name ? (chat_name[0] ? chat_name : "current") : "");
	char title[300];
	snprintf(title, sizeof(title), "%s", pb.title);
	audiobooks_ai(d, title, chat_name);
}
static void ai_tap(void);
Screen ab_ai_screen, ab_transcript_screen;
#define P_TRACK_X0 MARGIN
#define P_TRACK_X1 (DW - MARGIN)
static Gray p_cover;
static char p_cover_for[17];
static int scrubbing;
static double scrub_ms, scrub_kx;
static void back_arrow(double cx, double cy, double s, int g) {   /* ↶ (Read Along's Back to N%'s, app_reader.c) */
	double r = s * 0.32, top = cy - r, x0 = cx - s * 0.1;
	hline(x0, cx + s * 0.12, top, 3, g);
	arc(cx + s * 0.12, cy, r, 3, 270, 450, g);
	hline(cx - s * 0.3, cx + s * 0.12, cy + r, 3, g);
	double head[] = {cx - s * 0.48, top, x0 + 2, top - s * 0.2, x0 + 2, top + s * 0.2};
	polygon(head, 3, g);
}
static long prog_key(void) {   /* the band's times, to the nearest 10 s: drawn again only when they change */
	return pb_open ? (long)(pb.at / 10000) * 1000 + pb.file * 7 + (now_ms() < note_until) + playing * 3 + (ret_file >= 0) * 500 : -1;
}
static void draw_progress(void) {
	double y = P_PROG_Y;
	fill_rect(0, y - 30, DW, 104, WHITE);
	prog_shown = prog_key();
	if (!pb_open) return;
	double len = pb.f[pb.file].ms, at = scrubbing ? scrub_ms : pb.at, f = len > 0 ? at / len : 0;
	if (f > 1) f = 1;
	double kx = P_TRACK_X0 + (P_TRACK_X1 - P_TRACK_X0) * f;
	scrub_kx = kx;
	line(P_TRACK_X0, y, P_TRACK_X1, y, 6, LIGHT);   /* the chapter's bar: the knob can be slid */
	line(P_TRACK_X0, y, kx, y, 8, BLACK);
	for (int c = 1; c < pb.nch && len > 0; c++) {   /* (chapter starts: ticks across the bar) */
		double cx = P_TRACK_X0 + (P_TRACK_X1 - P_TRACK_X0) * (pb.ch[c].ms / len > 1 ? 1 : pb.ch[c].ms / len);
		line(cx, y - 12, cx, y + 12, 3, pb.ch[c].ms <= at ? BLACK : GRAY);
	}
	if (ret_file == pb.file && len > 0) {   /* the open circle: back to where it was */
		double rx = P_TRACK_X0 + (P_TRACK_X1 - P_TRACK_X0) * (ret_ms / len > 1 ? 1 : ret_ms / len);
		disc(rx, y, 16, WHITE);
		ring(rx, y, 13, 4, BLACK);
	}
	disc(kx, y, scrubbing ? 18 : 13, BLACK);
	if (scrubbing) disc(kx, y, 11, WHITE);
	char a[24], b[32], c[96];
	fmt_clock(at, a, sizeof(a));
	fmt_clock(len - at, b + 1, sizeof(b) - 1), b[0] = '-';
	text_box(SANS, 9, MARGIN, y + 20, 200, 40, LEFT, scrubbing ? BLACK : DARK, a);
	text_box(SANS, 9, DW - MARGIN - 200, y + 20, 200, 40, RIGHT, scrubbing ? BLACK : DARK, b);
	int pill = ret_kept && ret_file >= 0 && !scrubbing && now_ms() >= note_until;
	if (now_ms() < note_until) snprintf(c, sizeof(c), "%s", note);
	else if (pill) {   /* (a bookmark's way back: "Back to 1:02:10", its chapter's number if it's another) */
		char t[24];
		fmt_clock(ret_ms, t, sizeof(t));
		if (ret_file != pb.file && pb.nf > 1) snprintf(c, sizeof(c), "Back to %d \xc2\xb7 %s", ret_file + 1, t);
		else snprintf(c, sizeof(c), "Back to %s", t);
	} else {
		double e = abook_elapsed(&pb) - pb.at + at;   /* (percentage only: remaining time is already shown at the bar's right end) */
		snprintf(c, sizeof(c), "%d%%", pb.ms > 0 ? (int)(e * 100 / pb.ms) : 0);
	}
	if (pill) {
		double tw = text_w(SEMI, 9, c), bw = tw + 64, bx = (DW - bw) / 2, by = y + 22, bh = 40;
		round_frame(bx, by, bw, bh, bh / 2, 2.5, BLACK);
		back_arrow(bx + 24, by + bh / 2, 22, BLACK);
		text_box(SEMI, 9, bx + 42, by, tw + 4, bh, LEFT, BLACK, c);
	} else text_box(SANS, 9, MARGIN + 160, y + 20, DW - 2 * MARGIN - 320, 40, CENTRE, now_ms() < note_until ? BLACK : GRAY, c);
	hot_plain(HOT_SCRUB, P_TRACK_X0 - 16, y - 30, (P_TRACK_X1 - P_TRACK_X0) + 32, 64);
	if (ret_file == pb.file && len > 0 && !scrubbing) {   /* (after the bar's: it wins where they overlap) */
		double rx = P_TRACK_X0 + (P_TRACK_X1 - P_TRACK_X0) * (ret_ms / len > 1 ? 1 : ret_ms / len);
		hot_plain(HOT_RET, rx - 30, y - 30, 60, 64);
	}
	if (pill) {   /* (the pill's tap: after the bar's, so it wins) */
		double bw = text_w(SEMI, 9, c) + 64;
		hot_plain(HOT_RETPILL, (DW - bw) / 2 - 10, y + 16, bw + 20, 54);
	}
}
static void ret_tick(void) {   /* (ab_tick_all) the circle goes once 5 minutes were listened past the last jump */
	if (ret_file < 0 || !pb_open) return;
	if (ret_kept) {   /* (a bookmark's: kept till tapped, or till listening comes to it) */
		if (pb.file == ret_file && pb.at >= ret_ms - 2000 && pb.at <= ret_ms + 15000 && playing == 1) {
			logm("audiobooks: the way back: reached by listening");
			back_clear();
			redraw(RD_FAST);
		}
		return;
	}
	if (abook_elapsed(&pb) - ret_landed < RET_KEEP_MS) return;
	logm("audiobooks: the way back: dropped (5 min listened since the jump)");
	ret_file = -1;
}
static int p_ch_shown = -1;   /* the chapter the title's line shows */
static int nmk;   /* (Contents | Bookmarks, below: the bookmarks of the one in the player) */
static void marks_load(void);

static void prog_repaint(void) {   /* (the tick) the band, if its times moved on */
	if (!scrubbing && !redraw_pending() && pb.nch > 0 && ch_now() != p_ch_shown) { redraw(RD_FAST); return; }   /* (a new chapter) */
	if (!scrubbing && !redraw_pending() && sleep_ry > 0 && sleep_mins() != sleep_shown) {   /* (the timer's minute) */
		sleep_btn(sleep_ry);
		update(drect(DW - MARGIN - SLEEP_W - 4, sleep_ry - SLEEP_W / 2 - 4, SLEEP_W + 8, SLEEP_W + 8), WF_GL16, 0);
	}
	if (scrubbing || redraw_pending() || prog_key() == prog_shown) return;
	draw_progress();
	update(drect(0, P_PROG_Y - 30, DW, 104), WF_GL16, 0);
}
static void p_draw(void) {
	clear_screen(WHITE);
	header_n("", NULL, 0);
	if (!pb_open) { text_box(SANS, 12, MARGIN, 420, DW - 2 * MARGIN, 60, CENTRE, DARK, "Nothing playing"); return; }
	double dim_x = player_dim_button(as.dark, HOT_LIGHT);   /* (Playback Dimming, in the header: the player's light control) */
	double auto_x = player_auto_button(HOT_AUTO, dim_x);    /* (Auto Sleep beside it: player_ui.h) */
	player_header_title(host ? host->name : "Audiobooks", auto_x);
	/* the cover */
	if (strcmp(p_cover_for, pb.id)) {
		gray_free(&p_cover);
		snprintf(p_cover_for, sizeof(p_cover_for), "%s", pb.id);
		if (pb.cover[0]) p_cover = image_load(pb.cover, px(P_COVER), px(P_COVER));
	}
	if (!host && !p_cover.px) cassette(&pb, (DW - P_COVER) / 2, P_COVER_Y + P_COVER * 0.19, P_COVER, P_COVER * 0.62);   /* (no cover: its tape) */
	else cover_or_card(&p_cover, (DW - P_COVER) / 2, P_COVER_Y, P_COVER, pb.title, 15, 6);
	/* left of the cover: Contents | Bookmarks (always shown; struck through with an explanatory popover on tap when
	 * a hosted episode has neither chapters nor bookmarks) and the bookmark+ button */
	double mx = P_SIDE_X, my = P_COVER_Y + 28;
	int c_none = 0;
	if (!host) player_contents_icon(mx, my, HOT_MARKS);
	else {
		marks_load();
		c_none = pb.nch <= 0 && nmk <= 0;
		if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_AB_CPOP")) c_none = 1, cpop_until = now_ms() + CPOP_MS;   /* (previews: struck, its popover) */
		player_contents_icon(mx, my, c_none ? HOT_MARKS_NONE : HOT_MARKS);
		if (c_none) line(mx - 34, my + 30, mx + 34, my - 30, 11, WHITE), line(mx - 30, my + 27, mx + 30, my - 27, 4, BLACK);   /* (struck through) */
	}
	player_bookmark_icon(mx, my + 100, HOT_MARK);
	if (host) {   /* (on the other side: the host's Notes, a page; Effects, three sliders) */
		double rx = DW - P_SIDE_X, ry = PLAYER_SIDE_TOP + 28;   /* (level with Contents) */
		if (host->notes) {
			round_frame(rx - 20, ry - 28, 40, 56, 5, 3, BLACK);
			for (int k = 0; k < 3; k++) hline(rx - 10, rx + (k == 2 ? 2 : 10), ry - 12 + k * 12, 3, BLACK);
			hot(HOT_NOTES, rx - 44, ry - 44, 88, 88, 44);
			ry += 100;
		}
		static const double KNOB[] = {-10, 12, -2};
		for (int k = 0; k < 3; k++) {
			double sx = rx + (k - 1) * 15;
			line(sx, ry - 26, sx, ry + 26, 3, BLACK);
			disc(sx, ry + KNOB[k], 7.5, BLACK);
		}
		if (as.smart || as.boost) disc(rx + 26, ry - 26, 6, BLACK);   /* (a dot: an effect is on) */
		hot(HOT_FX, rx - 44, ry - 44, 88, 88, 44);
	}
	if (audiobooks_ai) {   /* the AI button: under the effects (Audiobooks: level with Contents), the Agent's sign */
		double rx = DW - P_SIDE_X, ry = PLAYER_SIDE_TOP + 28 + (host ? (host->notes ? 200 : 100) : 0);
		char d[800];
		int pct = 0, st = ai_dir(d, sizeof(d), 0) ? transcript_state(d, &pct, NULL, 0) : TR_NONE, off = wifi_held();
		icon_agent(rx, ry, 58, off && st != TR_DONE ? GRAY : BLACK);
		if (st == TR_DONE) disc(rx + 26, ry - 26, 6, BLACK);   /* (a dot: its transcript is here) */
		else if (st == TR_RUNNING) ring(rx + 26, ry - 26, 7, 2.5, BLACK);   /* (being made) */
		hot(HOT_AI, rx - 44, ry - 44, 88, 88, 44);
	}
	/* while playing, draw the bottom-edge LOCK tab over the power button (pressing opens the sleep screen); hide it
	 * when paused, since power then belongs to powerd and puts the Kindle to sleep */
	if ((!host || host->doze) && playing == 1) player_power_tab("LOCK");
	/* the title, the author, the chapter (a host's episode: its title on two lines, the show · its date) */
	if (host && pb.nf == 1) {
		text_wrap(BOLD, 12.5, MARGIN, P_INFO_Y + (text_lines(BOLD, 12.5, DW - 2 * MARGIN, pb.title) > 1 ? 0 : 22), DW - 2 * MARGIN, 2, 0,
			  CENTRE, BLACK, pb.title);
		char l[400];
		int c = ch_now();
		if (c >= 0) {   /* (the chapter playing: its name cut so "N of M" always shows) */
			char nm[300], tail[32];
			snprintf(tail, sizeof(tail), "  ·  %d of %d", c + 1, pb.nch);
			snprintf(nm, sizeof(nm), "%s", pb.ch[c].name);
			fit_text(nm, sizeof(nm), SEMI, 10.5, DW - 2 * MARGIN - text_w(SEMI, 10.5, tail));
			snprintf(l, sizeof(l), "%s%s", nm, tail);
		}
		else snprintf(l, sizeof(l), "%s%s%s", pb.author, pb.author[0] && pb.f[0].name[0] ? " · " : "", pb.f[0].name);
		text_box(c >= 0 ? SEMI : SANS, 10.5, MARGIN, P_INFO_Y + 92, DW - 2 * MARGIN, 40, CENTRE, c >= 0 ? BLACK : DARK, l);
		p_ch_shown = c;
	} else {
		text_box(BOLD, 14, MARGIN, P_INFO_Y, DW - 2 * MARGIN, 52, CENTRE, BLACK, pb.title);
		if (pb.author[0]) text_box(SANS, 10.5, MARGIN, P_INFO_Y + 48, DW - 2 * MARGIN, 40, CENTRE, DARK, pb.author);
		char ch[400];
		int c = ch_now();
		if (c >= 0) {   /* (single-file chapters: the name cut so "N of M" always shows) */
			char nm[300], tail[32];
			snprintf(tail, sizeof(tail), "  ·  %d of %d", c + 1, pb.nch);
			snprintf(nm, sizeof(nm), "%s", pb.ch[c].name);
			fit_text(nm, sizeof(nm), SEMI, 10.5, DW - 2 * MARGIN - text_w(SEMI, 10.5, tail));
			snprintf(ch, sizeof(ch), "%s%s", nm, tail);
		} else if (pb.nf > 1) snprintf(ch, sizeof(ch), "%s  ·  %d of %d", pb.f[pb.file].name, pb.file + 1, pb.nf);
		else snprintf(ch, sizeof(ch), "%s", pb.f[pb.file].name);
		text_box(SEMI, 10.5, MARGIN, P_INFO_Y + 90, DW - 2 * MARGIN, 44, CENTRE, BLACK, ch);
		p_ch_shown = c;
	}
	draw_progress();
	/* ⏮ 30 ⏯ 30 ⏭ (⏭ grey at the last chapter; the skips' seconds as set) */
	const PlayerHots TH = {HOT_PREVCH, HOT_BACK30, HOT_PLAY, HOT_FWD30, HOT_NEXTCH, as.back, as.fwd};
	player_transport(P_CTRL_Y, playing, (pb.nch > 0 ? ch_now() + 1 >= pb.nch : pb.file + 1 >= pb.nf) ? LIGHT : BLACK, &TH);
	bottom_row(P_ROW_Y);
	if (c_none && now_ms() < cpop_until) {   /* the popover: what the struck-through Contents means (a tap anywhere, or CPOP_MS) */
		double bx = mx + 52, by = my - 46, bw = DW - MARGIN - bx, bh = 128;
		double tip[] = {bx + 1, my - 14, bx - 16, my, bx + 1, my + 14};
		round_rect(bx - 3, by - 3, bw + 6, bh + 6, 18, WHITE);
		polygon(tip, 3, BLACK);
		round_rect(bx, by, bw, bh, 16, BLACK);
		text_box(SEMI, 10.5, bx + 22, by + 12, bw - 44, 40, LEFT, WHITE, "No chapters or bookmarks");
		text_wrap(SANS, 9.5, bx + 22, by + 54, bw - 44, 2, 0, LEFT, WHITE,
			  "This episode has no chapters. The bookmark + below adds one where you are.");
		hot(HOT_CPOP, bx, by, bw, bh, 16);
	}
}
static void vol_step(int d) {
	if (!player_vol_step(&as.vol, d)) return;   /* (the headset's own was stepped: player_ui.h) */
	save_conf();
	pl_send("gain %.4f", vol_gain());
	logm("audiobooks: volume %d", as.vol);
}
static void marks_path(char *p, size_t n) {   /* CYBERSLATE_HOME/audiobooks/ID.marks (or the host's folder) */
	snprintf(p, n, "%s/%s", cs_home, host ? host->dir : "audiobooks");
	mkdir(p, 0755);
	snprintf(p, n, "%s/%s/%s.marks", cs_home, host ? host->dir : "audiobooks", pb.id);
}
/* Marks file format: FILE \t MS \t WHEN \t NOTE \t LABEL \t CLIP (note from the bookmark card, "Show — Episode" label
 * for cross-episode bookmark lists, and clip filename in DIR/clips/ or ""). Files written before the last three columns
 * existed contain only the first three fields. */
static int lm_file;    /* the bookmark just made: the card's trash takes it back (mark_undo), its note goes on it (mark_note) */
static double lm_ms;
static char lm_clip[96];
static void clip_drop(const char *dir, const char *name) {   /* a bookmark's clip, and one still being made */
	char c[1400];
	if (!name || !name[0] || strchr(name, '/')) return;
	snprintf(c, sizeof(c), "%s/%s/clips/%s", cs_home, dir, name), unlink(c);
	snprintf(c, sizeof(c), "%s/%s/clips/%s.part", cs_home, dir, name), unlink(c);
}
static void mark_undo(void) {
	char p[1200], pre[48];
	marks_path(p, sizeof(p));
	snprintf(pre, sizeof(pre), "%d\t%.0f\t", lm_file, lm_ms);
	logm("audiobooks: bookmark taken back (file %d at %.0f s): %s", lm_file, lm_ms / 1000, player_marks_drop(p, pre) ? "done" : "not found");
	clip_drop(host ? host->dir : "audiobooks", lm_clip);
	snprintf(note, sizeof(note), "Bookmark deleted"), note_until = now_ms() + 3000;
	ab_redraw(0);
}
static void mark_note(const char *text) {   /* (the card's note: on the bookmark just made) */
	char p[1200], pre[48];
	marks_path(p, sizeof(p));
	snprintf(pre, sizeof(pre), "%d\t%.0f\t", lm_file, lm_ms);
	if (!player_marks_field(p, pre, 3, text)) logm("audiobooks: a note with no bookmark to go on");
}
static void clip_made(int st, const char *out, void *ctx) {
	(void)ctx;
	logm("audiobooks: a bookmark's clip: %s%.100s", st == 0 ? "" : "not made: ", out ? out : "");
}
/* save the 60 s window around the bookmark (30 s before and after) as a standalone WAV via `cyberslate-play clip` in a
 * child, so the bookmark stays playable after the episode file is deleted */
static void clip_make(char *name, size_t n) {
	char dir[1200], out[1400], qs[2600], qo[2900], cmd[6200];
	name[0] = 0;
	if (!host || !host->clips || !audiobooks_play_cmd || pb.file < 0 || pb.file >= pb.nf || !pb.f[pb.file].path) return;
	snprintf(dir, sizeof(dir), "%s/%s/clips", cs_home, host->dir);
	mkdir(dir, 0755);
	snprintf(name, n, "%s-%.0f.wav", pb.id, pb.at);
	snprintf(out, sizeof(out), "%s/%s", dir, name);
	double at = pb.f[pb.file].start + pb.at;
	sh_quote(qs, sizeof(qs), pb.f[pb.file].path), sh_quote(qo, sizeof(qo), out);
	snprintf(cmd, sizeof(cmd), "%s clip %s %.0f %.0f %s 2>&1", audiobooks_play_cmd, qs, at > 30000 ? at - 30000 : 0, at + 30000, qo);
	spawn(cmd, clip_made, NULL);
}
static void bookmark_add(int ask) {   /* ASK: the player's + (a card: a note?), not the sleep screen's */
	if (!pb_open) return;
	lm_file = pb.file, lm_ms = pb.at;
	char p[1200], l[64], label[420] = "";
	if (host) {   /* ("Show — Episode": what the host's list of every bookmark calls it, the episode long gone or not) */
		snprintf(label, sizeof(label), "%.200s \xe2\x80\x94 %.200s", pb.author ? pb.author : "", pb.title ? pb.title : "");
		for (char *c = label; *c; c++) if (*c == '\t' || *c == '\n') *c = ' ';
	}
	clip_make(lm_clip, sizeof(lm_clip));
	marks_path(p, sizeof(p));
	FILE *f = fopen(p, "a");
	if (f) fprintf(f, "%d\t%.0f\t%ld\t\t%s\t%s\n", pb.file, pb.at, (long)time(NULL), label, lm_clip), fclose(f);
	fmt_clock(pb.at, l, sizeof(l));
	snprintf(note, sizeof(note), "Bookmarked at %s", l);
	note_until = now_ms() + 3000;
	logm("audiobooks: bookmark: file %d at %.0f s%s", pb.file, pb.at / 1000, lm_clip[0] ? ", its clip being made" : "");
	if (dozing) player_doze_note(note);
	else if (ask) player_mark_card(l, ab_state, ab_toggle_play, mark_undo, mark_note);
}
/* (apps.h) the power button's screenshot's Bookmark (screenshot.c): what the player has open, where it is now. DRY: only
 * whether there is one. 1: made (there is one) */
int audiobooks_bookmark_now(int dry) {
	if (!pb_open) return 0;
	if (!dry) bookmark_add(0);
	return 1;
}
/* the chapter's bar slid: the band follows (DU), let go plays from there. A touch that starts on the open circle and
 * stays put (< 16 DU) goes back to it; moved, it slides as anywhere on the bar */
static int ret_down;
static double down_x;
static int p_scrub(const Ev *e) {
	if (e->type == EV_DOWN && (e->hot == HOT_SCRUB || e->hot == HOT_RET) && pb_open)
		scrubbing = 1, ret_down = e->hot == HOT_RET, down_x = e->x;
	if (!scrubbing) return 0;
	if (ret_down && fabs(e->x - down_x) >= 16) ret_down = 0;
	if (ret_down) {
		if (e->type != EV_UP) return 1;
		scrubbing = ret_down = 0;
		logm("audiobooks: the way back: to %.0f s of chapter %d", ret_ms / 1000, ret_file + 1);
		int f0 = ret_file;
		double m0 = ret_ms;
		back_clear();
		ab_go(f0, m0);
		redraw(RD_FAST);
		return 1;
	}
	double f = (e->x - P_TRACK_X0) / (P_TRACK_X1 - P_TRACK_X0);
	f = f < 0 ? 0 : f > 1 ? 1 : f;
	double len = pb.f[pb.file].ms;
	double ms = f * len;
	/* Never scrub all the way to EOF: an accidental tap near the right edge must not end and auto-delete a podcast. */
	double cap = len > 20000 ? len - 15000 : len > 2000 ? len - 1000 : len;
	if (ms > cap) ms = cap;
	if (e->type == EV_DOWN || e->type == EV_MOVE) {
		if (e->type == EV_MOVE && fabs(P_TRACK_X0 + (P_TRACK_X1 - P_TRACK_X0) * f - scrub_kx) < 4) return 1;
		scrub_ms = ms;
		draw_progress();
		update_free(drect(0, P_PROG_Y - 30, DW, 104), WF_DU);
		return 1;
	}
	if (e->type == EV_UP) {
		scrubbing = 0;
		logm("audiobooks: slid to %.0f s of chapter %d", ms / 1000, pb.file + 1);
		if (ret_file < 0) ret_file = pb.file, ret_ms = pb.at;   /* (the first jump: where it was; later ones keep it) */
		ab_go(pb.file, ms);
		ret_landed = abook_elapsed(&pb);
		redraw(RD_FAST);
		return 1;
	}
	return 1;
}
static int p_owned;   /* this touch began on the bar: its tap or swipe isn't the screen's */
static void p_event(const Ev *e) {
	if (e->type == EV_DOWN) p_owned = 0;
	if (e->type == EV_DOWN && (e->hot == HOT_SCRUB || e->hot == HOT_RET)) p_owned = 1;
	if (p_scrub(e)) return;
	if (p_owned && (e->type == EV_TAP || e->type == EV_SWIPE || e->type == EV_HOLD)) return;
	if (e->type != EV_TAP) return;   /* (no swipe-back on the player; use the header's ‹ to return to the list) */
	if (cpop_until > 0 && e->hot != HOT_MARKS_NONE) {   /* (the popover up: a tap closes it; on it, nothing more) */
		cpop_until = 0;
		redraw(RD_FAST);
		if (e->hot == HOT_CPOP) return;
	}
	switch (e->hot) {
	case HOT_BACK: pop(); return;
	case HOT_PLAY: ab_toggle_tap(); break;
	case HOT_BACK30: case HOT_FWD30: ab_skip_tap(e->hot == HOT_FWD30 ? as.fwd * 1000.0 : -as.back * 1000.0); break;
	case HOT_PREVCH: case HOT_NEXTCH: ab_chapter(e->hot == HOT_NEXTCH ? 1 : -1); break;
	case HOT_VOLDOWN: case HOT_VOLUP:
		vol_step(e->hot == HOT_VOLUP ? 1 : -1);
		if (!redraw_pending()) draw_volume(P_ROW_Y), update(player_volume_area(P_ROW_Y, vol_w()), WF_GL16, 0);
		return;
	case HOT_SLOWER: case HOT_FASTER: {
		int r = as.rate + (e->hot == HOT_FASTER ? 1 : -1);
		if (r < 0 || r >= PLAYER_NRATES) return;
		as.rate = r;
		save_conf();
		pl_send("rate %.2f", PLAYER_RATES[as.rate]);
		logm("audiobooks: speed %.1f", PLAYER_RATES[as.rate]);
		break;
	}
	case HOT_SLEEP: push(&ab_sleep_screen); return;
	case HOT_AUTO: player_auto_tap(); return;   /* Auto Sleep, on or off */
	case HOT_LIGHT:   /* Dim while listening, on or off */
		as.dark = !as.dark, save_conf();
		logm("audiobooks: dim while listening %s", as.dark ? "on" : "off");
		light_sync();
		redraw(RD_FAST);
		return;
	case HOT_MARKS: push(&audiobook_contents_screen); return;
	case HOT_MARKS_NONE:   /* (struck through: says why; again: closes it) */
		cpop_until = cpop_until > now_ms() ? 0 : now_ms() + CPOP_MS;
		redraw(RD_FAST);
		return;
	case HOT_CPOP: return;
	case HOT_MARK: bookmark_add(1); break;
	case HOT_NOTES: if (host && host->notes) host->notes(); return;
	case HOT_FX: push(&ab_fx_screen); return;
	case HOT_AI: ai_tap(); return;
	case HOT_RETPILL:
		if (ret_file >= 0) {
			logm("audiobooks: the way back (Back to): to %.0f s of chapter %d", ret_ms / 1000, ret_file + 1);
			int f0 = ret_file;
			double m0 = ret_ms;
			back_clear();
			ab_go(f0, m0);
		}
		break;
	default: return;
	}
	redraw(RD_FAST);
}
static void p_enter(void) {
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_DOZE_OPEN")) dz_preview_open = 1;
	if (!pb_open && nbk > 0 && getenv("CYBERSLATE_PREVIEW")) {   /* (previews: the first book, not playing) */
		copy_book(&pb, &bk[0]);
		pb_open = 1;
	}
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_DOZE_PLAYING") && pb_open) playing = 1;   /* (previews: as it plays: the LOCK key) */
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_AB_RET") && pb_open)   /* (previews: the way back's circle at S seconds) */
		ret_file = pb.file, ret_ms = atof(getenv("CYBERSLATE_AB_RET")) * 1000, ret_landed = abook_elapsed(&pb),
		ret_kept = !!getenv("CYBERSLATE_AB_KEPT");   /* (… a bookmark's, kept: its pill too) */
	light_sync();
}
static void p_leave(void) { light_sync(); }
static void p_resume(void) { prog_shown = -1; }
Screen audiobook_screen = {.name = "audiobook", .enter = p_enter, .draw = p_draw, .event = p_event, .tick = ab_tick,
			   .leave = p_leave, .resume = p_resume, .moves = 1};

/* ---- the sleep screen (podcast sleep) --------------------------------------------------------------------------------
 * Three compact buttons along the top (skip back · ⏯ · skip forward, 60 DU tall with narrow, well-separated skip
 * buttons to prevent accidental taps), full-width artwork below, and the title (for books: title + chapter) at the
 * foot. Only the buttons answer (.moves 0; taps and swipes elsewhere are ignored). Partial refreshes update only the
 * button strip and footer lines on taps, headphone buttons, or track/state changes. */
#define DZ_TOP PLAYER_DZ_TOP   /* (shared sleep-screen layout in player_ui.h) */
enum { HOT_DZ_BACK = 1, HOT_DZ_PLAY, HOT_DZ_FWD };
static Gray dz_art;
static char dz_art_for[17];
static long dz_shown = -1;
static double dz_side(void) { return player_doze_side(); }
static double dz_lines_y(void) { return player_doze_lines_y(); }
static long dz_key(void) { return pb_open ? (long)(pb.nch > 0 ? ch_now() : pb.file) * 256 + playing * 2 + dz_ended + player_doze_noting() * 8 : -1; }   /* (redraw key for footer lines; no countdown shown) */
static void dz_lines(void) {   /* what plays: the episode's title alone (a book: its title, then the chapter); WAKE */
	dz_shown = dz_key();
	if (!pb_open) { fill_rect(0, dz_lines_y(), DW, DH - dz_lines_y(), WHITE); return; }
	int c = ch_now();
	const char *sub = host ? pb.title : pb.nf > 1 ? pb.f[pb.file].name : c >= 0 ? pb.ch[c].name : pb.author;
	player_doze_lines(host ? NULL : pb.title, sub);
}
static void dz_buttons(void) { player_doze_buttons(playing == 1, HOT_DZ_BACK, as.back, as.fwd); }
static void dz_strip(void) {   /* (a tap, a headphone button, a pause by the sleep timer) */
	dz_lines();
	dz_buttons();
	update(drect(0, 0, DW, DZ_TOP), WF_GL16, 0);
	double s = dz_lines_y();
	update(drect(0, s, DW, DH - s), WF_GL16, 0);
}
static void dz_draw(void) {
	clear_screen(WHITE);
	if (!pb_open) return;
	double s = dz_side();
	if (strcmp(dz_art_for, pb.id)) {   /* (the host's big picture, else the cover; decoded once) */
		char p[1200] = "";
		gray_free(&dz_art);
		snprintf(dz_art_for, sizeof(dz_art_for), "%s", pb.id);
		if (host && host->doze_art) host->doze_art(&pb, p, sizeof(p));
		if (!p[0] || !exists(p)) snprintf(p, sizeof(p), "%s", pb.cover);
		if (p[0]) dz_art = image_load(p, px(s), px(s));
	}
	if (dz_art.px) image_draw(&dz_art, (int)lround(X((DW - dz_art.w / U) / 2)), (int)lround(Y(DZ_TOP + (s - dz_art.h / U) / 2)));
	else if (!host) cassette(&pb, MARGIN, DZ_TOP + (s - (DW - 2 * MARGIN) * 0.62) / 2, DW - 2 * MARGIN, (DW - 2 * MARGIN) * 0.62);   /* (a book without a cover: its tape) */
	else title_card(MARGIN, DZ_TOP + MARGIN, DW - 2 * MARGIN, s - 2 * MARGIN, pb.title, 22, 6);
	dz_lines();
	dz_buttons();
}
static void dz_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	switch (e->hot) {
	case HOT_DZ_PLAY: ab_toggle_tap(); break;
	case HOT_DZ_BACK: case HOT_DZ_FWD: ab_skip_tap(e->hot == HOT_DZ_FWD ? as.fwd * 1000.0 : -as.back * 1000.0); break;
	default: return;
	}
	if (!redraw_pending()) dz_strip();
}
static void dz_tick(void) {
	ab_tick_all();
	if (top() != &ab_doze_screen || kindle_sleeping) return;   /* (already going to sleep: don't repaint the footer lines) */
	if (!redraw_pending() && dz_key() != dz_shown) {
		dz_lines();
		double s = dz_lines_y();
		update(drect(0, s, DW, DH - s), WF_GL16, 0);
	}
}
static void dz_enter(void) {
	dozing = 1, dz_shown = -1, dz_ended = 0, dz_chapter = pb.file;
	light_mode(LIGHT_OFF, "the sleep screen");
	if (getenv("CYBERSLATE_PREVIEW") && getenv("CYBERSLATE_DOZE_PLAYING") && pb_open) playing = 1;   /* (previews: as it plays) */
	logm("audiobooks: the sleep screen: %s%s", pb_open ? pb.title : "nothing in the player",
	     pb_open && !host && pb.nf > 1 ? ", to the end of the chapter" : "");
}
static void dz_leave(void) {
	dozing = 0;
	light_saved = -1;   /* (from off: up to 1 if it still plays with Dim while listening, else back to the level) */
	if (as.dark && playing == 1) light_saved = 1, light_mode(LIGHT_DIM, "the sleep screen over");
	else light_mode(LIGHT_NORMAL, "the sleep screen over");
	gray_free(&dz_art), dz_art_for[0] = 0;
	powerkey_sync();   /* (paused: the button is powerd's again) */
	logm("audiobooks: the sleep screen: over");
}
Screen ab_doze_screen = {.name = "podcast_sleep", .enter = dz_enter, .leave = dz_leave, .draw = dz_draw, .event = dz_event,
			 .tick = dz_tick, .tick_ms = 500, .no_home = 1};   /* (helper lines, sleep timer, and footer state changes) */

/* ---- Contents | Bookmarks ------------------------------------------------------------------------------------------- */
#define C_TOP (HEADER_H + 100)
#define C_ROW 76.0
#define C_PER ((int)((DH - 76 - C_TOP) / C_ROW))
static int c_tab, c_page;
static struct { int file; double ms; long when; char note[300], label[420], clip[96]; } mk[200];
static int nmk;
static void marks_load(void) {
	char p[1200], line[1200], *f[6];
	nmk = 0;
	marks_path(p, sizeof(p));
	FILE *fp = fopen(p, "r");
	while (fp && nmk < 200 && fgets(line, sizeof(line), fp)) {
		int n = player_mark_fields(line, f, 6);
		if (n < 3) continue;
		mk[nmk].file = atoi(f[0]), mk[nmk].ms = atof(f[1]), mk[nmk].when = atol(f[2]);
		snprintf(mk[nmk].note, sizeof(mk[0].note), "%s", n > 3 ? f[3] : "");
		snprintf(mk[nmk].label, sizeof(mk[0].label), "%s", n > 4 ? f[4] : "");
		snprintf(mk[nmk].clip, sizeof(mk[0].clip), "%s", n > 5 ? f[5] : "");
		if (pb.nf == 1 && mk[nmk].file > 0 && mk[nmk].file < pb.nch) mk[nmk].ms += pb.ch[mk[nmk].file].ms, mk[nmk].file = 0;
		if (mk[nmk].file >= 0 && mk[nmk].file < pb.nf) nmk++;
	}
	if (fp) fclose(fp);
}
static void marks_save(void) {
	char p[1200];
	marks_path(p, sizeof(p));
	FILE *f = fopen(p, "w");
	for (int i = 0; f && i < nmk; i++) fprintf(f, "%d\t%.0f\t%ld\t%s\t%s\t%s\n", mk[i].file, mk[i].ms, mk[i].when, mk[i].note, mk[i].label, mk[i].clip);
	if (f) fclose(f);
}
enum { HOT_TAB0 = 900, HOT_CROW0 = 1000, HOT_MROW0 = 2000, HOT_MDEL0 = 3000 };
static int c_chaps(void) { return pb_open && pb.nch > 0; }   /* (a podcast's chapters: its first tab, Chapters) */
static int c_tabs(void) { return !host || c_chaps(); }   /* (a host's episode without chapters: Bookmarks alone, no tabs) */
static int c_pages(void) {
	int n = c_tab ? nmk : !pb_open ? 0 : c_chaps() ? pb.nch : pb.nf;
	return n ? (n + C_PER - 1) / C_PER : 1;
}
static void c_draw(void) {
	clear_screen(WHITE);
	if (!c_tabs()) c_tab = 1;
	const char *t0 = c_chaps() ? "Chapters" : "Contents";
	header(c_tab ? "Bookmarks" : t0, NULL, 0);
	const char *TL[] = {t0, "Bookmarks"};
	if (c_tabs()) segmented_pill(HOT_TAB0, MARGIN, HEADER_H + 20, DW - 2 * MARGIN, 60, TL, NULL, 2, c_tab);
	if (!pb_open) return;
	if (c_page >= c_pages()) c_page = c_pages() - 1;
	int i0 = c_page * C_PER;
	if (!c_tab && c_chaps()) {   /* (each chapter, where it starts; the one playing marked) */
		int now = ch_now();
		for (int k = 0; k < C_PER && i0 + k < pb.nch; k++) {
			int i = i0 + k;
			double y = C_TOP + k * C_ROW;
			char t[24];
			fmt_clock(pb.ch[i].ms, t, sizeof(t));
			if (i == now) round_rect(MARGIN, y + 16, 6, C_ROW - 32, 3, BLACK);
			text_box(i == now ? SEMI : SANS, 10, MARGIN + 20, y, DW - 2 * MARGIN - 160, C_ROW, LEFT, BLACK, pb.ch[i].name);
			text_box(SANS, 9, DW - MARGIN - 130, y, 130, C_ROW, RIGHT, GRAY, t);
			hline(MARGIN + 20, DW - MARGIN, y + C_ROW - 1, 1, LIGHT);
			hot(HOT_CROW0 + i, MARGIN, y, DW - 2 * MARGIN, C_ROW, 0);
		}
	} else if (!c_tab) {
		for (int k = 0; k < C_PER && i0 + k < pb.nf; k++) {
			int i = i0 + k;
			double y = C_TOP + k * C_ROW;
			char t[24];
			fmt_clock(pb.f[i].ms, t, sizeof(t));
			if (i == pb.file) round_rect(MARGIN, y + 16, 6, C_ROW - 32, 3, BLACK);   /* (the one playing) */
			text_box(i == pb.file ? SEMI : SANS, 10, MARGIN + 20, y, DW - 2 * MARGIN - 160, C_ROW, LEFT, BLACK, pb.f[i].name);
			text_box(SANS, 9, DW - MARGIN - 130, y, 130, C_ROW, RIGHT, GRAY, t);
			hline(MARGIN + 20, DW - MARGIN, y + C_ROW - 1, 1, LIGHT);
			hot(HOT_CROW0 + i, MARGIN, y, DW - 2 * MARGIN, C_ROW, 0);
		}
	} else if (!nmk) text_box(SANS, 11, MARGIN, 420, DW - 2 * MARGIN, 60, CENTRE, DARK, "No bookmarks yet");
	else
		for (int k = 0; k < C_PER && i0 + k < nmk; k++) {
			int i = nmk - 1 - (i0 + k);   /* (newest first) */
			double y = C_TOP + k * C_ROW;
			char t[24], d[32], l[300];
			fmt_clock(mk[i].ms, t, sizeof(t));
			time_t w = (time_t)mk[i].when;
			strftime(d, sizeof(d), "%b %d", localtime(&w));
			int ci = pb.nch > 0 && mk[i].file == 0 ? ch_at(mk[i].ms) : -1;
			snprintf(l, sizeof(l), "%s  ·  %s", ci >= 0 ? pb.ch[ci].name : pb.f[mk[i].file].name, t);
			if (mk[i].note[0]) {   /* (its note under it) */
				char nt[300];
				snprintf(nt, sizeof(nt), "%s", mk[i].note);
				fit_text(nt, sizeof(nt), SANS, 8.5, DW - 2 * MARGIN - 220);
				text_box(SEMI, 10, MARGIN, y + 4, DW - 2 * MARGIN - 220, C_ROW / 2, LEFT, BLACK, l);
				text_box(SANS, 8.5, MARGIN, y + C_ROW / 2 - 2, DW - 2 * MARGIN - 220, C_ROW / 2 - 4, LEFT, DARK, nt);
			} else text_box(SEMI, 10, MARGIN, y, DW - 2 * MARGIN - 220, C_ROW, LEFT, BLACK, l);
			text_box(SANS, 9, DW - MARGIN - 210, y, 130, C_ROW, RIGHT, GRAY, d);
			text_box(SEMI, 13, DW - MARGIN - 60, y, 60, C_ROW, CENTRE, BLACK, "×");
			hline(MARGIN, DW - MARGIN, y + C_ROW - 1, 1, LIGHT);
			hot(HOT_MROW0 + i, MARGIN - 10, y, DW - 2 * MARGIN - 70, C_ROW, 12);
			hot(HOT_MDEL0 + i, DW - MARGIN - 70, y, 80, C_ROW, 12);
		}
	pager(DH - 70, c_page, c_pages());
}
static int mk_del_idx = -1;
static void mk_del_yes(void *ctx) {
	(void)ctx;
	int i = mk_del_idx;
	if (i < 0 || i >= nmk) return;
	logm("audiobooks: a bookmark deleted (file %d at %.0f s)", mk[i].file, mk[i].ms / 1000);
	clip_drop(host ? host->dir : "audiobooks", mk[i].clip);
	memmove(&mk[i], &mk[i + 1], sizeof(mk[0]) * (size_t)(nmk - i - 1));
	nmk--;
	marks_save();
	redraw(RD_FAST);
}
static void c_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	int h = e->hot;
	if (h == HOT_BACK) { pop(); return; }
	if (h == HOT_TAB0 || h == HOT_TAB0 + 1) { c_tab = h - HOT_TAB0, c_page = 0; redraw(RD_FAST); return; }
	if (pager_event(e, &c_page, c_pages(), PG_WRAP | PG_TAPS)) return;
	if (h >= HOT_CROW0 && h < HOT_CROW0 + (c_chaps() ? pb.nch : pb.nf)) {   /* a chapter: from its start, playing */
		pop();
		if (c_chaps()) logm("audiobooks: chapter %d of %d: %s", h - HOT_CROW0 + 1, pb.nch, pb.ch[h - HOT_CROW0].name);
		if (c_chaps()) ab_go(0, pb.ch[h - HOT_CROW0].ms);
		else ab_go(h - HOT_CROW0, 0);
		if (playing == 2) ab_pause(0);
		else if (!playing) play_book(&pb);
		redraw(RD_FAST);
		return;
	}
	if (h >= HOT_MROW0 && h < HOT_MROW0 + nmk) {   /* a bookmark: from there */
		int i = h - HOT_MROW0;
		pop();
		ab_go(mk[i].file, mk[i].ms);
		if (playing == 2) ab_pause(0);
		else if (!playing) play_book(&pb);
		redraw(RD_FAST);
		return;
	}
	if (h >= HOT_MDEL0 && h < HOT_MDEL0 + nmk) {
		mk_del_idx = h - HOT_MDEL0;
		ui_confirm(e->y, "Delete this bookmark?", "Its note and clip go with it.", "Delete", mk_del_yes, NULL);
	}
}
static void c_enter(void) {
	marks_load();
	if (!c_tabs()) c_tab = 1;   /* (Bookmarks alone) */
	else if (c_chaps()) c_tab = 0;
	c_page = c_tab || !pb_open ? 0 : c_chaps() ? (ch_now() < 0 ? 0 : ch_now()) / C_PER : pb.file / C_PER;
}
Screen audiobook_contents_screen = {.name = "audiobook_contents", .enter = c_enter, .draw = c_draw, .event = c_event,
				    .tick = ab_tick};

/* ---- the cards: sleep timer, light, no headphones, a book's actions ------------------------------------------------- */
#define SL_W (DW - 2 * MARGIN)
#define SL_H 470.0
#define SL_X MARGIN
#define SL_Y (P_ROW_Y - 60 - SL_H)
enum { HOT_SL0 = 1, HOT_SLCARD = 20 };
static const int SL_MIN[] = {0, 15, 30, 45, 60, -1};
static const char *SL_LABEL[] = {"Off", "15 min", "30 min", "45 min", "1 hour", "End of chapter"};
/* the first choice disables the countdown timer: playback runs to the end of the episode/book and stops without
 * auto-advancing; the Kindle then sleeps immediately if on the sleep screen, or after the normal idle timeout (awake.c) */
static const char *sl_label(int i) { return i ? SL_LABEL[i] : host ? "End of episode" : "End of book"; }
static Rect sl_area(void) { return drect(SL_X - 8, SL_Y - 8, SL_W + 16, SL_H + 16); }
static void sl_draw(void) {
	card_frame(SL_X, SL_Y, SL_W, SL_H);
	hot_plain(HOT_SLCARD, SL_X, SL_Y, SL_W, SL_H);
	icon_moon(SL_X + 50, SL_Y + 50, 46, BLACK);
	text_box(SEMI, 14, SL_X + 90, SL_Y + 20, SL_W - 120, 60, LEFT, BLACK, "Sleep timer");
	char s[96];
	if (sleep_eoc >= 0) snprintf(s, sizeof(s), "Stops at the end of this chapter");
	else if (sleep_at > 0) snprintf(s, sizeof(s), "Stops in %d min", (int)ceil((sleep_at - now_ms()) / 60000.0));
	else snprintf(s, sizeof(s), "Pauses the %s, then the Kindle sleeps", host ? "episode" : "book");
	text_box(SANS, 10, SL_X + 30, SL_Y + 86, SL_W - 60, 44, LEFT, DARK, s);
	double bw = (SL_W - 60 - 16) / 2, bh = 76;
	for (int i = 0; i < 6; i++) {
		double x = SL_X + 30 + (i % 2) * (bw + 16), y = SL_Y + 146 + (i / 2) * (bh + 16);
		int sel = SL_MIN[i] == sleep_min;
		button(HOT_SL0 + i, x, y, bw, bh, sl_label(i), sel);
	}
}
static void sl_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot >= HOT_SL0 && e->hot < HOT_SL0 + 6) {
		int m = SL_MIN[e->hot - HOT_SL0];
		sleep_min = m, fade_from = 0;
		sleep_at = m > 0 ? now_ms() + m * 60000.0 : 0;
		sleep_eoc = m < 0 && pb_open ? (pb.nch > 0 ? ch_now() : pb.file) : -1;
		pl_send("gain %.4f", vol_gain());
		logm("audiobooks: sleep timer %s", sl_label(e->hot - HOT_SL0));
		pop();
		return;
	}
	if (e->hot == HOT_SLCARD) return;
	pop();
}
Screen ab_sleep_screen = {.name = "audiobook_sleep", .draw = sl_draw, .event = sl_event, .overlay = 1, .area = sl_area,
				 .tick = ab_tick, .blur = 1};

/* Effects (a host's: Podcasts): Smart Speed and Voice Boost, each a row with a switch (cyberslate-play's audio_fx.c) */
#define FX_H 420.0
#define FX_Y (P_ROW_Y - 60 - FX_H)
enum { HOT_FX_SMART = 1, HOT_FX_BOOST, HOT_FXCARD };
static Rect fx_area(void) { return drect(SL_X - 8, FX_Y - 8, SL_W + 16, FX_H + 16); }
static void fx_switch(double x, double cy, int on) {
	if (on) {
		round_rect(x, cy - 28, 104, 56, 28, BLACK);
		disc(x + 104 - 28, cy, 21, WHITE);
	} else {
		round_frame(x, cy - 28, 104, 56, 28, 2.5, BLACK);
		disc(x + 28, cy, 19, BLACK);
	}
}
static void fx_draw(void) {
	card_frame(SL_X, FX_Y, SL_W, FX_H);
	hot_plain(HOT_FXCARD, SL_X, FX_Y, SL_W, FX_H);
	text_box(SEMI, 14, SL_X + 30, FX_Y + 20, SL_W - 60, 60, LEFT, BLACK, "Effects");
	static const char *T[] = {"Smart Speed", "Voice Boost"};
	static const char *S[] = {"Shortens long pauses, never the words", "Evens out loudness: quiet voices louder"};
	for (int i = 0; i < 2; i++) {
		double y = FX_Y + 96 + i * 112;
		text_box(SEMI, 12, SL_X + 30, y + 8, SL_W - 200, 48, LEFT, BLACK, T[i]);
		text_box(SANS, 9.5, SL_X + 30, y + 54, SL_W - 200, 40, LEFT, DARK, S[i]);
		fx_switch(SL_X + SL_W - 30 - 104, y + 50, i ? as.boost : as.smart);
		hot(HOT_FX_SMART + i, SL_X + 10, y, SL_W - 20, 104, 16);
		hline(SL_X + 30, SL_X + SL_W - 30, y + 106, 1, LIGHT);
	}
	char a[48], b[48], l[160];
	fmt_long(saved_book, a, sizeof(a));
	fmt_long(host && host->saved_all ? host->saved_all() : saved_book, b, sizeof(b));
	snprintf(l, sizeof(l), "Smart Speed saved %s of this, %s in all", a, b);
	text_box(SANS, 9.5, SL_X + 30, FX_Y + FX_H - 84, SL_W - 60, 60, LEFT, DARK, l);
}
static void fx_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_FX_SMART || e->hot == HOT_FX_BOOST) {
		int *v = e->hot == HOT_FX_SMART ? &as.smart : &as.boost;
		*v = !*v;
		save_conf();
		pl_send("%s %d", e->hot == HOT_FX_SMART ? "smart" : "boost", *v);
		logm("audiobooks: %s %s", e->hot == HOT_FX_SMART ? "Smart Speed" : "Voice Boost", *v ? "on" : "off");
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_FXCARD) return;
	pop();
}
/* the AI card (always shown on AI button tap): transcript status/action (Transcribe, live progress, or Read + Redo)
 * above the episode/book's Agent chat threads with "+ New chat". */
#define AI_W 644.0
#define AI_TR_H 186.0
#define AI_CH_HEAD 84.0
#define AI_CROW 92.0
#define AI_EMPTY_H 74.0
#define AI_CPER 4
#define AI_CMAX 60
enum { HOT_AI_CARD = 1, HOT_AI_TRANSCRIBE, HOT_AI_READ, HOT_AI_REDO, HOT_AI_NEW, HOT_AI_PREV, HOT_AI_NEXT, HOT_AI_CHAT0 = 100 };
static char ai_d[800];
static AgentChatRef ai_chats[AI_CMAX];
static int ai_nchats, ai_cpage, ai_last_st = -1, ai_last_pct = -1;
static int ai_pages(void) { return ai_nchats ? (ai_nchats + AI_CPER - 1) / AI_CPER : 1; }
static int ai_shown(void) {
	int rem = ai_nchats - ai_cpage * AI_CPER;
	return rem > AI_CPER ? AI_CPER : rem > 0 ? rem : 0;
}
static void ai_geom(double *cx, double *cy, double *ch) {
	int pages = ai_pages(), shown = ai_shown();
	double list_h = ai_nchats > 0 ? shown * AI_CROW : AI_EMPTY_H;
	double foot = pages > 1 ? 70.0 : 16.0;
	*ch = AI_TR_H + AI_CH_HEAD + list_h + foot;
	*cx = (DW - AI_W) / 2;
	*cy = (DH - *ch) / 2;
	if (*cy < HEADER_H + 24) *cy = HEADER_H + 24;
}
static Rect ai_area(void) {
	double cx, cy, ch;
	ai_geom(&cx, &cy, &ch);
	return drect(cx - 8, cy - 8, AI_W + 20, ch + 20);
}
static void ai_when(long ts, char *o, size_t n) {
	if (!ts) { o[0] = 0; return; }
	time_t t = (time_t)ts, now_t = time(NULL);
	struct tm lt, nt;
	localtime_r(&t, &lt), localtime_r(&now_t, &nt);
	int hr = lt.tm_hour % 12;
	if (!hr) hr = 12;
	const char *ap = lt.tm_hour >= 12 ? "PM" : "AM";
	if (lt.tm_year == nt.tm_year && lt.tm_yday == nt.tm_yday) snprintf(o, n, "Today \xc2\xb7 %d:%02d %s", hr, lt.tm_min, ap);
	else {
		char m[16];
		strftime(m, sizeof(m), "%b", &lt);
		snprintf(o, n, "%s %d \xc2\xb7 %d:%02d %s", m, lt.tm_mday, hr, lt.tm_min, ap);
	}
}
static void ai_refresh(void) {
	if (!ai_dir(ai_d, sizeof(ai_d), 0)) ai_d[0] = 0;
	ai_nchats = ai_d[0] ? agent_chats_about(ai_d, ai_chats, AI_CMAX) : 0;
	if (ai_nchats > AI_CMAX) ai_nchats = AI_CMAX;
	if (ai_cpage >= ai_pages()) ai_cpage = ai_pages() - 1;
	if (ai_cpage < 0) ai_cpage = 0;
	int pct = 0;
	ai_last_st = ai_d[0] ? transcript_state(ai_d, &pct, NULL, 0) : TR_NONE;
	ai_last_pct = pct;
}
static void ai_enter(void) { ai_cpage = 0; ai_refresh(); }
static void ai_resume(void) { ai_refresh(); }
static void ai_tick(void) {
	ab_tick();
	if (!ai_d[0]) return;
	int pct = 0, st = transcript_state(ai_d, &pct, NULL, 0);
	if (st != ai_last_st || pct != ai_last_pct) {
		ai_last_st = st, ai_last_pct = pct;
		redraw(RD_FAST);
	}
}
static void ai_draw(void) {
	int pages = ai_pages();
	if (ai_cpage >= pages) ai_cpage = pages - 1;
	if (ai_cpage < 0) ai_cpage = 0;
	double cx, cy, ch;
	ai_geom(&cx, &cy, &ch);
	card_frame(cx, cy, AI_W, ch);
	hot_plain(HOT_AI_CARD, cx, cy, AI_W, ch);

	double tx = cx + 28, tw = AI_W - 56;
	char why[64] = "";
	int pct = 0, st = ai_d[0] ? transcript_state(ai_d, &pct, why, sizeof(why)) : TR_NONE;
	ai_last_st = st, ai_last_pct = pct;

	/* ---- Transcript section ---- */
	if (st == TR_DONE) {
		double rw = 104.0, rx = cx + AI_W - 28 - rw, ry = cy + 22;
		text_box(BOLD, 12.5, tx, ry, tw - rw - 16, 46, LEFT, BLACK, "Transcript");
		round_frame(rx, ry, rw, 44, 14, 2, BLACK);
		text_box(SEMI, 9, rx, ry, rw, 44, CENTRE, BLACK, "Redo");
		hot_shape(HOT_AI_REDO, rx - 8, ry - 8, rw + 16, 60, rx, ry, rw, 44, 14);
		button(HOT_AI_READ, tx, cy + 84, tw, 76, "Read transcript", 0);
	} else if (st == TR_RUNNING) {
		char head[96];
		if (pct > 0) snprintf(head, sizeof(head), "%s \xc2\xb7 %d%%", why[0] ? why : "Transcribing", pct);
		else snprintf(head, sizeof(head), "%s\xe2\x80\xa6", why[0] ? why : "Transcribing");
		text_box(BOLD, 12.5, tx, cy + 22, tw, 46, LEFT, BLACK, head);
		double py = cy + 88, fw = fmax(24.0, tw * (pct > 100 ? 100 : pct < 0 ? 0 : pct) / 100.0);
		round_rect(tx, py, tw, 16, 8, LIGHT);
		round_rect(tx, py, fw, 16, 8, BLACK);
		text_box(SANS, 9.5, tx, cy + 120, tw, 42, LEFT, DARK, "Working in the background \xe2\x80\x94 keep listening.");
	} else {
		text_box(BOLD, 12.5, tx, cy + 22, 220, 46, LEFT, BLACK, "Transcript");
		if (st == TR_FAILED) {
			char err[96];
			snprintf(err, sizeof(err), "%s", why[0] ? why : "Last attempt failed");
			fit_text(err, sizeof(err), SANS, 9, tw - 220);
			text_box(SANS, 9, tx + 220, cy + 24, tw - 220, 42, RIGHT, DARK, err);
		}
		button(HOT_AI_TRANSCRIBE, tx, cy + 84, tw, 76, "Transcribe", 0);
	}

	/* ---- Chats section ---- */
	double y0 = cy + AI_TR_H;
	hline(cx + 24, cx + AI_W - 24, y0, 1.5, LIGHT);
	double nw = 204.0;
	text_box(BOLD, 12.5, tx, y0 + 14, tw - nw - 16, 56, LEFT, BLACK, "Chats");
	small_button(HOT_AI_NEW, cx + AI_W - 28 - nw, y0 + 14, nw, 56, "+ New chat", 1);
	hline(cx + 24, cx + AI_W - 24, y0 + AI_CH_HEAD - 4, 1, LIGHT);

	double y = y0 + AI_CH_HEAD;
	if (ai_nchats == 0) {
		text_box(SANS, 9.5, tx, y + 8, tw, AI_EMPTY_H - 16, LEFT, GRAY,
			 host ? "No chats about this episode yet" : "No chats about this book yet");
	} else {
		int i0 = ai_cpage * AI_CPER, shown = ai_shown();
		for (int k = 0; k < shown; k++) {
			const AgentChatRef *c = &ai_chats[i0 + k];
			if (k) hline(cx + 28, cx + AI_W - 28, y, 1, LIGHT);
			char ttl[200], w[48], sub[140];
			snprintf(ttl, sizeof(ttl), "%s", c->title[0] ? c->title : c->voice ? "Voice chat" : "(no question yet)");
			fit_text(ttl, sizeof(ttl), SEMI, 10.5, AI_W - 92);
			ai_when(c->when, w, sizeof(w));
			size_t sl = 0;
			sub[0] = 0;
			if (w[0]) sl += (size_t)snprintf(sub + sl, sizeof(sub) - sl, "%s", w);
			if (c->voice && c->title[0]) sl += (size_t)snprintf(sub + sl, sizeof(sub) - sl, "%sVoice", sl ? " \xc2\xb7 " : "");
			if (c->turns > 0) sl += (size_t)snprintf(sub + sl, sizeof(sub) - sl, "%s%d msg%s", sl ? " \xc2\xb7 " : "", c->turns, c->turns == 1 ? "" : "s");
			if (!c->name[0]) snprintf(sub + sl, sizeof(sub) - sl, "%sCurrent", sl ? " \xc2\xb7 " : "");
			text_box(SEMI, 10.5, cx + 30, y + 10, AI_W - 92, 40, LEFT, BLACK, ttl);
			text_box(SANS, 8.5, cx + 30, y + 50, AI_W - 92, 32, LEFT, GRAY, sub);
			text_box(SEMI, 12, cx + AI_W - 54, y, 32, AI_CROW, CENTRE, GRAY, "\xe2\x80\xba");
			hot(HOT_AI_CHAT0 + k, cx + 14, y + 4, AI_W - 28, AI_CROW - 8, 16);
			y += AI_CROW;
		}
		if (pages > 1) {
			hline(cx + 24, cx + AI_W - 24, y, 1, LIGHT);
			double fy = y + 8;
			if (ai_cpage > 0) small_button(HOT_AI_PREV, cx + 28, fy, 136, 52, "\xe2\x80\xb9 Prev", 0);
			char pg[24];
			snprintf(pg, sizeof(pg), "%d / %d", ai_cpage + 1, pages);
			text_box(SANS, 9, cx + 170, fy, AI_W - 340, 52, CENTRE, GRAY, pg);
			if (ai_cpage + 1 < pages) small_button(HOT_AI_NEXT, cx + AI_W - 28 - 136, fy, 136, 52, "Next \xe2\x80\xba", 0);
		}
	}
}
static void ai_start_transcribe(int redo) {
	if (wifi_held()) { toast("Wi-Fi is off: transcribing needs it"); return; }
	if (transcript_busy()) { toast("Another recording is being transcribed"); return; }
	char d[800], p[900];
	if (!ai_dir(d, sizeof(d), 1)) { toast("Its transcript couldn't be set up"); return; }
	if (redo) {
		snprintf(p, sizeof(p), "%s/paper.md", d), unlink(p);
		snprintf(p, sizeof(p), "%s/sentences.tsv", d), unlink(p);
		snprintf(p, sizeof(p), "%s/status", d), unlink(p);
	}
	int r = transcript_start(d);
	if (r == TR_START_NOKEY) toast("Transcripts need ABVStudio's key");
	else if (r == TR_START_BUSY) toast("Another recording is being transcribed");
	ai_refresh();
	redraw(RD_FAST);
}
static void ai_event(const Ev *e) {
	int pages = ai_pages();
	if (e->type == EV_SWIPE) {
		if (e->dir == 'd') { pop(); return; }
		if (e->dir == 'l' && ai_cpage + 1 < pages) { ai_cpage++; redraw(RD_FAST); return; }
		if (e->dir == 'r' && ai_cpage > 0) { ai_cpage--; redraw(RD_FAST); return; }
		return;
	}
	if (e->type != EV_TAP) return;
	int h = e->hot;
	if (h == HOT_AI_CARD) return;
	if (h == HOT_AI_PREV && ai_cpage > 0) { ai_cpage--; redraw(RD_FAST); return; }
	if (h == HOT_AI_NEXT && ai_cpage + 1 < pages) { ai_cpage++; redraw(RD_FAST); return; }
	if (h == HOT_AI_TRANSCRIBE) { ai_start_transcribe(0); return; }
	if (h == HOT_AI_REDO) { ai_start_transcribe(1); return; }
	if (h == HOT_AI_READ) { pop(); push(&ab_transcript_screen); return; }
	if (h == HOT_AI_NEW) {
		if (wifi_held()) { toast("Wi-Fi is off: the AI needs it"); return; }
		pop();
		ai_go(NULL);
		return;
	}
	if (h >= HOT_AI_CHAT0 && h < HOT_AI_CHAT0 + AI_CPER) {
		int idx = ai_cpage * AI_CPER + (h - HOT_AI_CHAT0);
		if (idx >= 0 && idx < ai_nchats) {
			char name[24];
			snprintf(name, sizeof(name), "%s", ai_chats[idx].name);
			pop();
			ai_go(name);
			return;
		}
	}
	pop();
}
Screen ab_ai_screen = {.name = "audiobook_ai", .enter = ai_enter, .resume = ai_resume, .draw = ai_draw, .event = ai_event,
		       .tick = ai_tick, .overlay = 1, .area = ai_area, .blur = 1};
static void ai_tap(void) {
	char d[800];
	if (!audiobooks_ai || !ai_dir(d, sizeof(d), 0)) return;
	push(&ab_ai_screen);
}
/* read-along transcript screen: groups sentences from sentences.tsv (falling back to paper.md) into timestamped
 * paragraphs (roughly every TR_PARA_S seconds), paged to fit. Underlines the active sentence with a partial refresh
 * and auto-advances pages while playing unless turned away manually. Tapping any sentence jumps playback there
 * (keeping the prior position as a return target). The header shows the now-playing pill with ⏯ and cover-to-player. */
#define TR_TOP (HEADER_H + 18)
#define PAGER_H_TR 74.0
#define TR_BOT (DH - PAGER_H_TR - 6)
#define TR_W (DW - 2 * MARGIN)
#define TR_PT 10.0
#define TR_PARA_S 45.0
#define TR_TIME_H 40.0
#define TR_GAP 18.0
#define HOT_TR_TEXT 900
typedef struct { double s; char *text; } TrSent;
typedef struct { int page; float x, y, w; int sent; const char *s; int n; } TrWord;   /* (S, N: its letters in the sentence) */
typedef struct { int page; float y; int sent; } TrHead;   /* a paragraph's time, over its first sentence */
static TrSent *trs;
static TrWord *trw;
static TrHead *trh;
static int ntrs, ntrw, ntrh, tr_page, tr_npages, tr_cur = -1, tr_follow = 1;
static void tr_free(void) {
	for (int i = 0; i < ntrs; i++) free(trs[i].text);
	free(trs), free(trw), free(trh);
	trs = NULL, trw = NULL, trh = NULL, ntrs = ntrw = ntrh = tr_npages = 0, tr_cur = -1;
}
static void tr_add_sent(double st, const char *t, int *cap) {
	if (ntrs == *cap) *cap = *cap ? *cap * 2 : 256, trs = realloc(trs, (size_t)*cap * sizeof(TrSent));
	trs[ntrs++] = (TrSent){st, strdup(t)};
}
static void tr_load(void) {   /* sentences.tsv (else paper.md's paragraphs, a sentence each), then the layout */
	tr_free();
	char d[800], p[900], line[4096];
	if (!ai_dir(d, sizeof(d), 0)) return;
	int cap = 0;
	snprintf(p, sizeof(p), "%s/sentences.tsv", d);
	FILE *f = fopen(p, "r");
	while (f && fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\n")] = 0;
		char *t1 = strchr(line, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
		if (t2 && t2[1]) tr_add_sent(atof(line), t2 + 1, &cap);
	}
	if (f) fclose(f);
	if (!ntrs) {
		snprintf(p, sizeof(p), "%s/paper.md", d);
		f = fopen(p, "r");
		while (f && fgets(line, sizeof(line), f)) {
			line[strcspn(line, "\n")] = 0;
			char *e = strchr(line, ']');
			double st = line[0] == '[' && e ? transcript_time_of(line + 1) : -1;
			if (st >= 0) tr_add_sent(st, e[1] == ' ' ? e + 2 : e + 1, &cap);
		}
		if (f) fclose(f);
	}
	/* the layout: words in lines across the pages (a paragraph may go on over a page); each paragraph's time first */
	int wcap = 0, hcap = 0;
	double y = TR_TOP, lh = line_h(SANS, TR_PT) * 1.3, sp = text_w(SANS, TR_PT, " "), para = -1e9;
	int page = 0;
	for (int k = 0; k < ntrs; k++) {
		int head = trs[k].s - para >= TR_PARA_S;
		double x;
		if (head) {
			para = trs[k].s;
			if (k) y += TR_GAP;
			if (y + TR_TIME_H + lh > TR_BOT) page++, y = TR_TOP;
			if (ntrh == hcap) hcap = hcap ? hcap * 2 : 64, trh = realloc(trh, (size_t)hcap * sizeof(TrHead));
			trh[ntrh++] = (TrHead){page, (float)y, k};
			y += TR_TIME_H;
			x = MARGIN;
		} else x = ntrw && trw[ntrw - 1].sent == k - 1 ? trw[ntrw - 1].x + trw[ntrw - 1].w + sp : MARGIN, y = ntrw ? trw[ntrw - 1].y : y;
		if (!head && ntrw && trw[ntrw - 1].page != page) page = trw[ntrw - 1].page;
		for (const char *c = trs[k].text; *c;) {
			while (*c == ' ') c++;
			if (!*c) break;
			int n = (int)strcspn(c, " ");
			char w[256];
			snprintf(w, sizeof(w), "%.*s", n < 255 ? n : 255, c);
			double ww = text_w(SANS, TR_PT, w);
			if (x > MARGIN && x + ww > MARGIN + TR_W) x = MARGIN, y += lh;
			if (y + lh > TR_BOT) page++, y = TR_TOP;
			if (ntrw == wcap) wcap = wcap ? wcap * 2 : 1024, trw = realloc(trw, (size_t)wcap * sizeof(TrWord));
			trw[ntrw++] = (TrWord){page, (float)x, (float)y, (float)ww, k, c, n};
			x += ww + sp, c += n;
		}
		if (head || ntrw) y = ntrw ? trw[ntrw - 1].y : y;
		if (k + 1 < ntrs && trs[k + 1].s - para >= TR_PARA_S) y += lh;   /* (the paragraph ends: below its last line) */
	}
	tr_npages = ntrs ? page + 1 : 0;
}
static int tr_now(void) {   /* the sentence playing */
	double now = abook_elapsed(&pb) / 1000;
	int k = 0;
	for (int i = 0; i < ntrs; i++) if (trs[i].s <= now + 0.05) k = i;
	return ntrs ? k : -1;
}
static int tr_page_of(int sent) {
	for (int i = 0; i < ntrw; i++) if (trw[i].sent == sent) return trw[i].page;
	return 0;
}
static void tr_enter(void) {
	tr_load();
	tr_cur = tr_now(), tr_follow = 1;
	tr_page = tr_cur >= 0 ? tr_page_of(tr_cur) : 0;
	ab_transcript_screen.tick_ms = 500;
}
static void tr_sent_box(int sent, double *y0, double *y1) {   /* its lines on this page (none: y1 < y0) */
	*y0 = 1e9, *y1 = -1e9;
	double lh = line_h(SANS, TR_PT) * 1.3;
	for (int i = 0; i < ntrw; i++)
		if (trw[i].sent == sent && trw[i].page == tr_page) {
			if (trw[i].y < *y0) *y0 = trw[i].y;
			if (trw[i].y + lh > *y1) *y1 = trw[i].y + lh;
		}
}
static void tr_draw(void) {
	clear_screen(WHITE);
	header("Transcript", NULL, 0);
	ab_draw_now("Transcript");   /* (⏯ in the top bar; its cover: the player) */
	if (!ntrs) { text_box(SANS, 10.5, MARGIN, TR_TOP + 60, TR_W, 50, CENTRE, DARK, "No transcript yet"); return; }
	for (int i = 0; i < ntrh; i++) {
		if (trh[i].page != tr_page) continue;
		char c[24];
		transcript_clock(trs[trh[i].sent].s, c, sizeof(c));
		text_box(SEMI, 9, MARGIN, trh[i].y, TR_W, TR_TIME_H, LEFT, DARK, c);
	}
	double asc = ascent(SANS, TR_PT), em = TR_PT * DDPI / 72.0;
	for (int i = 0; i < ntrw; i++) {
		if (trw[i].page != tr_page) continue;
		char w[256];
		snprintf(w, sizeof(w), "%.*s", trw[i].n < 255 ? trw[i].n : 255, trw[i].s);
		text(SANS, TR_PT, trw[i].x, trw[i].y, BLACK, w);
		if (trw[i].sent == tr_cur) {   /* the sentence playing: underlined, joined across the spaces on a line */
			double x1 = trw[i].x + trw[i].w;
			if (i + 1 < ntrw && trw[i + 1].sent == tr_cur && trw[i + 1].page == tr_page && trw[i + 1].y == trw[i].y) x1 = trw[i + 1].x;
			hline(trw[i].x, x1, trw[i].y + asc + em * 0.16, 2.5, BLACK);
		}
	}
	hot_plain(HOT_TR_TEXT, 0, TR_TOP, DW, TR_BOT - TR_TOP);
	pager(DH - PAGER_H_TR, tr_page, tr_npages);
}
static int tr_hit(double x, double y) {   /* the sentence under a tap on this page (-1 none) */
	double lh = line_h(SANS, TR_PT) * 1.3;
	int best = -1;
	double bd = 1e9;
	for (int i = 0; i < ntrw; i++) {
		if (trw[i].page != tr_page || y < trw[i].y - 6 || y > trw[i].y + lh + 6) continue;
		double dx = x < trw[i].x ? trw[i].x - x : x > trw[i].x + trw[i].w ? x - trw[i].x - trw[i].w : 0;
		if (dx < bd) bd = dx, best = trw[i].sent;
	}
	for (int i = 0; i < ntrh; i++)   /* (a paragraph's time: its first sentence) */
		if (trh[i].page == tr_page && y >= trh[i].y && y < trh[i].y + TR_TIME_H) return trh[i].sent;
	return bd < 60 ? best : -1;
}
static void tr_tick(void) {
	ab_tick_all();
	if (top() != &ab_transcript_screen || !ntrs) return;
	int now = tr_now();
	if (now == tr_cur) return;
	int was = tr_cur, followed = was < 0 || tr_page_of(was) == tr_page;
	tr_cur = now;
	if (tr_follow && followed && tr_page_of(now) != tr_page) {   /* (it read on past this page: the next one) */
		tr_page = tr_page_of(now);
		redraw(RD_FAST);
		return;
	}
	if (redraw_pending()) return;
	double a0, a1, b0, b1;   /* (only the old and the new sentence's lines refreshed, as Read Along's) */
	tr_sent_box(was, &a0, &a1), tr_sent_box(now, &b0, &b1);
	if (b0 < a0) a0 = b0;
	if (b1 > a1) a1 = b1;
	if (a1 < a0) return;
	ui_draw_now();
	update(drect(0, a0 - 4, DW, a1 - a0 + 8), WF_GL16, 0);
}
static void tr_event(const Ev *e) {
	int was = tr_page;
	if (pager_event(e, &tr_page, tr_npages, PG_WRAP | PG_POP)) {
		if (tr_page != was) tr_follow = tr_page == tr_page_of(tr_cur);   /* (turned away: it stops following; back: it follows) */
		return;
	}
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK || e->hot == HOT_MINI) { pop(); return; }
	if (e->hot == HOT_MINI_PLAY) { ab_toggle_play(); redraw(RD_FAST); return; }
	if (e->hot != HOT_TR_TEXT) return;
	int k = tr_hit(e->x, e->y);
	if (k < 0) return;
	logm("audiobooks: the transcript: from %.0f s", trs[k].s);
	tr_cur = k, tr_follow = 1;
	ab_play_at_s(&pb, trs[k].s);   /* (stays here: read along) */
	redraw(RD_FAST);
}
static void tr_leave(void) { tr_free(); }
Screen ab_transcript_screen = {.name = "audiobook_transcript", .enter = tr_enter, .draw = tr_draw, .event = tr_event, .tick = tr_tick,
			       .leave = tr_leave};
/* (abook.h) B from S seconds of the whole: the file it falls in found */
int ab_play_at_s(const AbBook *b, double s) {
	double ms = s * 1000, cum = 0;
	int file = 0;
	for (int i = 0; i < b->nf; i++) {
		if (b->f[i].ms <= 0 || ms < cum + b->f[i].ms || i == b->nf - 1) { file = i; break; }
		cum += b->f[i].ms;
	}
	ab_play_at(b, file, ms - cum);
	return file;
}
const char *audiobooks_open_at_s(const char *id, double s) {   /* (abook.h) */
	for (int i = 0; i < nbk; i++)
		if (!strcmp(bk[i].id, id)) { ab_play_at_s(&bk[i], s); return NULL; }
	return indexing ? "Its library is being read: try again in a moment" : "That book isn't on the Kindle any more";
}
Screen ab_fx_screen = {.name = "audiobook_effects", .draw = fx_draw, .event = fx_event, .overlay = 1, .area = fx_area,
		       .tick = ab_tick, .blur = 1};

static const LightCard LP = {.y = HEADER_H - 6, .off_while = &as.dark, .changed = save_conf, .saved = &light_saved};
static Rect lp_area(void) { return light_card_area(&LP); }
static void lp_draw(void) { light_card_draw(&LP); }
static void lp_event(const Ev *e) {
	if (!light_card_event(&LP, e)) pop();
}
static void lp_enter(void) { light_sync(); light_card_open(); }
static void lp_leave(void) { light_sync(); }
Screen ab_light_screen = {.name = "audiobook_light", .enter = lp_enter, .leave = lp_leave, .draw = lp_draw,
				 .event = lp_event, .overlay = 1, .area = lp_area, .tick = ab_tick};

/* No headphones (Read Along's card): the Kindle Basic plays only through Bluetooth headphones */
static const OutCard OC = {.who = "audiobooks", .paused = "Paused. This Kindle plays only through Bluetooth headphones.",
			  .waiting = "This Kindle plays only through Bluetooth headphones. The book plays when they connect.",
			  .lost = &out_lost, .want = &out_want, .asked = &out_asked};
static void out_card(int lost) {
	out_lost = lost;
	out_card_auto(&OC);
	if (top() == &ab_out_screen) { redraw(RD_FAST); return; }
	if (top() == &audiobook_screen || top() == &audiobooks_screen) {
		if (redraw_pending()) redraw_now(RD_FAST);
		push(&ab_out_screen);
	}
}
static Rect ac_area(void) { return out_card_area(); }
static void ac_draw(void) { out_card_draw(&OC); }
static void ac_event(const Ev *e) {
	out_card_event(&OC, e);
}
static void ac_tick(void) {   /* (as Pink Noise's and the Reader's: "Connecting…" ends on the card too) */
	static int look = -1;
	ab_tick();
	int l = out_card_look(&OC);
	if (l != look && look >= 0 && top() == &ab_out_screen && !redraw_pending()) redraw(RD_FAST);
	look = l;
}
Screen ab_out_screen = {.name = "audiobook_headphones", .draw = ac_draw, .event = ac_event, .overlay = 1, .area = ac_area, .blur = 1,
			       .tick = ac_tick};

/* a book's actions (a hold on its row): Start over, Mark as finished (or not), Remove from Kindle (asked again) */
#define BA_W (DW - 2 * MARGIN)
#define BA_H 470.0
#define BA_X MARGIN
#define BA_Y ((DH - BA_H) / 2)
enum { HOT_BA_START = 1, HOT_BA_FINISH, HOT_BA_REMOVE, HOT_BA_CANCEL, HOT_BA_SURE, HOT_BA_CARD };
static int ba_confirm;
static Rect ba_area(void) { return drect(BA_X - 8, BA_Y - 8, BA_W + 16, BA_H + 16); }
static void ba_draw(void) {
	card_frame(BA_X, BA_Y, BA_W, BA_H);
	hot_plain(HOT_BA_CARD, BA_X, BA_Y, BA_W, BA_H);
	AbBook *act_book = act_bk();
	if (!act_book) return;
	text_wrap(SEMI, 13, BA_X + 30, BA_Y + 26, BA_W - 60, 2, 0, LEFT, BLACK, act_book->title);
	double bw = BA_W - 60, bh = 72, y = BA_Y + 130;
	if (ba_confirm) {
		text_wrap(SANS, 11, BA_X + 30, y, bw, 3, 0, LEFT, DARK,
			  "Remove this book from the Kindle? Its files are deleted; your place and bookmarks go with them.");
		y = BA_Y + BA_H - 2 * (bh + 16) - 14;
		button(HOT_BA_SURE, BA_X + 30, y, bw, bh, "Remove", 1);
		button(HOT_BA_CANCEL, BA_X + 30, y + bh + 16, bw, bh, "Cancel", 0);
		return;
	}
	button(HOT_BA_START, BA_X + 30, y, bw, bh, "Start over", 0);
	button(HOT_BA_FINISH, BA_X + 30, y + bh + 16, bw, bh, act_book->finished ? "Mark as not finished" : "Mark as finished", 0);
	button(HOT_BA_REMOVE, BA_X + 30, y + 2 * (bh + 16), bw, bh, "Remove from Kindle", 0);
	text_box(SANS, 9, BA_X + 30, y + 3 * (bh + 16), bw, 40, CENTRE, GRAY, "A tap outside closes this");
}
static void ba_remove(AbBook *b) {   /* the book's files (only under AUDIOBOOKS_DIR), its place, its marks, its cover */
	const char *root = abook_root();
	size_t rl = strlen(root);
	if (strncmp(b->dir, root, rl) || b->dir[rl] != '/' || strstr(b->dir, "/../")) { logm("audiobooks: not removing %s", b->dir); return; }
	if (is_playing_book(b)) ab_stop(), free_pb();
	/* rename out of the library immediately (dot-prefixed so the index skips it) and delete in the background so
	 * removing a large book never stalls the UI loop; the glob also cleans up any leftover .removing-* dirs */
	char q[1300], cmd[3000], p[1200], gone[1200];
	snprintf(gone, sizeof(gone), "%s/.removing-%ld-%d", root, (long)time(NULL), (int)getpid());
	logm("audiobooks: remove %s", b->dir);
	if (rename(b->dir, gone) == 0) sh_quote(q, sizeof(q), root), snprintf(cmd, sizeof(cmd), "rm -rf %s/.removing-*", q);
	else {
		logm("audiobooks: can't move %s aside (%s): removed where it is", b->dir, strerror(errno));
		sh_quote(q, sizeof(q), b->dir), snprintf(cmd, sizeof(cmd), "rm -rf %s", q);
	}
	run_bg(cmd);
	snprintf(p, sizeof(p), "%s/audiobooks/%s.state", cs_home, b->id), unlink(p);
	snprintf(p, sizeof(p), "%s/audiobooks/%s.marks", cs_home, b->id), unlink(p);
	if (strstr(b->cover, "/cache/audiobooks/covers/")) unlink(b->cover);
}
static void ba_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	AbBook *b = act_bk();
	switch (e->hot) {
	case HOT_BA_START:
		if (!b) break;
		b->file = 0, b->at = 0, b->finished = 0;
		abook_save_place(b);
		if (is_playing_book(b)) ab_go(0, 0);
		break;
	case HOT_BA_FINISH:
		if (!b) break;
		b->finished = !b->finished;
		if (b->finished) b->file = b->nf - 1, b->at = b->nf ? b->f[b->nf - 1].ms : 0;
		abook_save_place(b);
		if (is_playing_book(b)) {
			if (b->finished && playing) ab_pause(1);
			pb.finished = b->finished, pb.file = b->file, pb.at = b->at;
		}
		break;
	case HOT_BA_REMOVE: ba_confirm = 1; redraw(RD_FAST); return;
	case HOT_BA_SURE:
		if (b) {   /* (gone from the list at once: the index catches up in its child) */
			ba_remove(b);
			int i = (int)(b - bk);
			abook_chaps_free(b->ch, b->nch);
			free(b->dir), free(b->title), free(b->author), free(b->cover);
			for (int k = 0; k < b->nf; k++) free(b->f[k].path), free(b->f[k].name);
			free(b->f);
			memmove(&bk[i], &bk[i + 1], sizeof(AbBook) * (size_t)(nbk - i - 1));
			nbk--;
		}
		act_id[0] = 0;
		pop();
		index_start();
		redraw(RD_FULL);
		return;
	case HOT_BA_CARD: return;
	default: break;
	}
	act_id[0] = 0;
	pop();
	redraw(RD_FAST);
}
static void ba_enter(void) {
	ba_confirm = 0;
	if (!act_id[0] && nbk > 0 && getenv("CYBERSLATE_PREVIEW")) snprintf(act_id, sizeof(act_id), "%s", bk[0].id);   /* (previews) */
}
Screen ab_actions_screen = {.name = "audiobook_actions", .enter = ba_enter, .draw = ba_draw, .event = ba_event, .overlay = 1, .blur = 1,
				   .area = ba_area, .tick = ab_tick};

/* ---- + : source picker card over the library -------------------------------------------------------------------------
 * Offers Search YouTube (Python app `youtube`), Over Wi-Fi (upload page on home Wi-Fi), From the LocalSend app, and
 * Over the Kindle's own network (ownnet.c); each option is shown only when rossini set its hook. */
enum { HOT_SRC_YT = 1, HOT_SRC_WIFI, HOT_SRC_OWN, HOT_SRC_CARD, HOT_SRC_LS };
static int add_own;   /* ab_add_screen on the Kindle's own network (set by the card, until it closes) */
#define SRC_W (DW - 2 * MARGIN)
typedef struct { int hot; const char *label, *sub; } SrcRow;
static int src_rows(SrcRow *r) {
	int n = 0;
	if (audiobooks_youtube) r[n++] = (SrcRow){HOT_SRC_YT, "Search YouTube", "A video's sound, kept as a book"};
	r[n++] = (SrcRow){HOT_SRC_WIFI, "Over Wi-Fi", "From a computer or phone on this Wi-Fi"};
	if (audiobooks_localsend) r[n++] = (SrcRow){HOT_SRC_LS, "From the LocalSend app", "A phone or computer on this Wi-Fi sends them"};
	if (audiobooks_ownnet) r[n++] = (SrcRow){HOT_SRC_OWN, "Over the Kindle's own network", "From a phone, where there's no Wi-Fi"};
	return n;
}
static double src_h(void) { SrcRow r[4]; return 110 + src_rows(r) * 128.0 + 40; }
static Rect src_area(void) { double h = src_h(); return drect(MARGIN - 8, (DH - h) / 2 - 8, SRC_W + 16, h + 16); }
static void src_draw(void) {
	SrcRow r[4];
	int n = src_rows(r);
	double h = src_h(), x = MARGIN, y = (DH - h) / 2, bw = SRC_W - 60;
	card_frame(x, y, SRC_W, h);
	hot_plain(HOT_SRC_CARD, x, y, SRC_W, h);
	text_box(SEMI, 13, x + 30, y + 28, bw, 50, LEFT, BLACK, "Add audiobooks");
	for (int i = 0; i < n; i++) {
		double by = y + 110 + i * 128.0;
		button(r[i].hot, x + 30, by, bw, 72, r[i].label, i == 0);
		text_box(SANS, 9, x + 30, by + 78, bw, 36, CENTRE, DARK, r[i].sub);
	}
	text_box(SANS, 9, x + 30, y + h - 46, bw, 36, CENTRE, GRAY, "A tap outside closes this");
}
static void src_event(const Ev *e) {
	if (e->type != EV_TAP || e->hot == HOT_SRC_CARD) return;
	pop();
	if (e->hot == HOT_SRC_YT && audiobooks_youtube) audiobooks_youtube();
	else if (e->hot == HOT_SRC_LS && audiobooks_localsend) audiobooks_localsend();
	else if (e->hot == HOT_SRC_WIFI) add_own = 0, push(&ab_add_screen);
	else if (e->hot == HOT_SRC_OWN && audiobooks_ownnet) add_own = 1, push(&ab_add_screen);
	else redraw(RD_FAST);
}
Screen ab_src_screen = {.name = "audiobook_source", .draw = src_draw, .event = src_event, .overlay = 1, .blur = 1, .area = src_area,
			.tick = ab_tick};

/* ---- Add audiobooks: uploads over Wi-Fi while this screen is open -----------------------------------------------------
 * Wi-Fi on (the session's: it goes off as the app closes, if it was off), then `abook-serve AUDIOBOOKS_DIR CODE 8080`
 * in a child (abook_serve.c: one page, PUTs into a book's folder, the port open in the firewall only while it runs).
 * The address and a QR code; the files listed as they arrive, the one coming in with a bar (its rect alone, GL16, at
 * most every 1.5 s). The Kindle is kept awake meanwhile. Leaving stops the server; the library looks again. */
#define SV_PORT 8080
#define SV_STATUS_Y 690.0
static Helper sv = HELPER_INIT;   /* `rossini abook-serve` (abook_serve.c): helper.c */
static int sv_ready, sv_files, sv_dirty;
static char sv_code[8], sv_cur[300], sv_last[3][300], sv_err[200], sv_root[1100];
static long long sv_done, sv_size, sv_bytes;
static double sv_opened, sv_drawn;
static void sv_kill(void) {
	helper_stop(&sv);
	sv_ready = 0;
}
static void sv_poll(void);
static void sv_spawn(void) {
	char port[8];
	snprintf(port, sizeof(port), "%d", SV_PORT);
	char *const av[] = {self_exe, "abook-serve", sv_root, sv_code, port, host ? "podcasts" : NULL, NULL};
	if (!helper_start(&sv, av, NULL)) return;
	helper_watch(&sv, sv_poll);
	logm("audiobooks: add: abook-serve started (pid %d)", (int)sv.pid);   /* (not the code: the log is on USB storage) */
}
static void sv_line(char *l) {
	long long a = 0, b = 0;
	int k = 0;
	if (!strncmp(l, "ready ", 6)) sv_ready = 1;
	else if (sscanf(l, "file %lld %n", &a, &k) == 1 && k) snprintf(sv_cur, sizeof(sv_cur), "%s", l + k), sv_size = a, sv_done = 0;
	else if (sscanf(l, "prog %lld %lld %n", &a, &b, &k) == 2 && k) sv_done = a, sv_size = b;
	else if (sscanf(l, "got %lld %n", &a, &k) == 1 && k) {
		memmove(sv_last[1], sv_last[0], sizeof(sv_last[0]) * 2);
		snprintf(sv_last[0], sizeof(sv_last[0]), "%s", l + k);
		sv_files++, sv_bytes += a, sv_cur[0] = 0;
		logm("audiobooks: add: got %s (%.1f MB)", l + k, a / 1e6);
		if (host && host->added) {   /* (the host takes it: its line instead of the file's name) */
			char p[1500];
			snprintf(p, sizeof(p), "%s/%s", sv_root, l + k);
			snprintf(sv_last[0], sizeof(sv_last[0]), "%s", host->added(p));
		}
	} else if (!strncmp(l, "bad ", 4)) snprintf(sv_err, sizeof(sv_err), "%s", l + 4), sv_cur[0] = 0, logm("audiobooks: add: %s", l + 4);
	sv_dirty = 1;
}
static void sv_on_line(char *l) {
	int was = sv_ready;
	sv_line(l);
	if (sv_ready != was) sv_dirty = 2;   /* (the address and the code: the whole screen) */
}
static void sv_poll(void) {
	if (helper_poll(&sv, sv_on_line) < 0) {
		logm("audiobooks: add: the server ended");
		sv_kill();
		if (!sv_err[0]) snprintf(sv_err, sizeof(sv_err), "The server stopped");
		sv_dirty = 2;
	}
}
static void add_status(void) {   /* what came in: the file coming, the files and MB so far, the last three */
	double y = SV_STATUS_Y;
	fill_rect(0, y, DW, DH - 110 - y, WHITE);
	sv_drawn = now_ms(), sv_dirty = 0;
	char t[200];
	if (sv_cur[0]) {
		snprintf(t, sizeof(t), "Receiving %s", sv_cur);
		text_box(SEMI, 10, MARGIN, y, DW - 2 * MARGIN, 40, LEFT, BLACK, t);
		progress_bar(MARGIN, y + 46, DW - 2 * MARGIN, 14, sv_size > 0 ? (double)sv_done / sv_size : 0);
	} else if (sv_err[0]) text_box(SEMI, 10, MARGIN, y, DW - 2 * MARGIN, 40, LEFT, BLACK, sv_err);
	if (!sv_files) return;
	if (host) snprintf(t, sizeof(t), "Received %d list%s", sv_files, sv_files == 1 ? "" : "s");
	else snprintf(t, sizeof(t), "Added %d file%s, %.0f MB", sv_files, sv_files == 1 ? "" : "s", sv_bytes / 1e6);
	text_box(SEMI, 10, MARGIN, y + 76, DW - 2 * MARGIN, 40, LEFT, BLACK, t);
	for (int i = 0; i < 3 && sv_last[i][0]; i++) text_box(SANS, 9, MARGIN, y + 118 + i * 34, DW - 2 * MARGIN, 32, LEFT, DARK, sv_last[i]);
}
enum { HOT_ADD_DONE = 1 };
static int add_ip(char *ip, size_t n) {   /* the address the page is served at: Wi-Fi's, or the Kindle's own network's */
	if (!add_own) return wifi_ip(ip, n);
	const AbNet *o = audiobooks_ownnet_state ? audiobooks_ownnet_state() : NULL;
	if (!o || o->state != 2) return 0;
	snprintf(ip, n, "%s", o->ip);
	return 1;
}
static void own_draw(void) {   /* the Kindle's own network: 1. join it (a WIFI: code), 2. open the page (its address) */
	const AbNet *o = audiobooks_ownnet_state ? audiobooks_ownnet_state() : NULL;
	char url[160], wq[200];
	if (!o || o->state != 2 || !sv_ready) {
		const char *m = sv_err[0] ? sv_err : o && o->state < 0 ? o->why : !o || o->state != 2 ? "Starting the Kindle's own network…" : "Starting…";
		text_wrap(SANS, 12, MARGIN + 20, 400, DW - 2 * MARGIN - 40, 4, 0, CENTRE, DARK, m);
		return;
	}
	snprintf(url, sizeof(url), "http://%s:%d/%s", o->ip, SV_PORT, sv_code);
	snprintf(wq, sizeof(wq), "WIFI:T:WPA;S:%s;P:%s;;", o->ssid, o->psk);
	double cw = (DW - 2 * MARGIN - 30) / 2, q = 300, y = HEADER_H + 22;
	for (int k = 0; k < 2; k++) {
		double cx = MARGIN + cw / 2 + k * (cw + 30);
		text_box(SEMI, 11, cx - cw / 2, y, cw, 40, CENTRE, BLACK, k ? "2. Then open" : "1. Join its Wi-Fi");
		if (audiobooks_qr) audiobooks_qr(k ? url : wq, cx, y + 52, q);
		else round_frame(cx - q / 2, y + 52, q, q, 8, 2, LIGHT);
	}
	double ty = y + 52 + q + 14, lx = MARGIN, rx = MARGIN + cw + 30;
	double pt = 10;
	while (pt > 7 && text_w(MONO_BOLD, pt, o->ssid) > cw) pt -= 0.5;
	text_box(MONO_BOLD, pt, lx, ty, cw, 34, CENTRE, BLACK, o->ssid);
	double kw = text_w(SANS, 9.5, "Password "), pw = text_w(MONO_BOLD, 10, o->psk), px0 = lx + (cw - kw - pw) / 2;
	text_box(SANS, 9.5, px0, ty + 38, kw, 34, LEFT, DARK, "Password ");
	text_box(MONO_BOLD, 10, px0 + kw, ty + 38, cw - (px0 + kw - lx), 34, LEFT, BLACK, o->psk);
	pt = 10;
	while (pt > 7 && text_w(MONO_BOLD, pt, url) > cw) pt -= 0.5;
	text_box(MONO_BOLD, pt, rx, ty, cw, 34, CENTRE, BLACK, url);
	text_wrap(SANS, 9.5, MARGIN + 10, ty + 86, DW - 2 * MARGIN - 20, 2, 0, CENTRE, DARK,
		  "A phone stays on its mobile data beside it. Drop a book's folder of MP3s, or an M4B, on the page.");
}
static void add_draw(void) {
	clear_screen(WHITE);
	header(host && host->add_title ? host->add_title : add_own ? "Kindle's own network" : "Add audiobooks", NULL, 0);
	char ip[64] = "", url[160];
	if (add_own) {
		own_draw();
		add_status();
		button(HOT_ADD_DONE, MARGIN, DH - 100, DW - 2 * MARGIN, 72, "Done", 1);
		return;
	}
	int has_ip = wifi_ip(ip, sizeof(ip));
	if (!has_ip || !sv_ready) {
		const char *m = sv_err[0] ? sv_err : !has_ip && now_ms() - sv_opened > 45000 ? "Wi-Fi isn't connected. Connect it in Apps › Settings › Wi-Fi, then come back."
			      : !has_ip ? "Turning on Wi-Fi…" : "Starting…";
		text_wrap(SANS, 12, MARGIN + 20, 400, DW - 2 * MARGIN - 40, 4, 0, CENTRE, DARK, m);
	} else {
		snprintf(url, sizeof(url), "http://%s:%d/%s", ip, SV_PORT, sv_code);
		text_box(SANS, 11, MARGIN, HEADER_H + 24, DW - 2 * MARGIN, 40, CENTRE, DARK, "On a computer or phone on this Wi-Fi, open");
		double pt = 14;   /* (as large as fits: it's what gets typed) */
		while (pt > 8 && text_w(MONO_BOLD, pt, url) > DW - 2 * MARGIN) pt -= 0.5;
		text_box(MONO_BOLD, pt, MARGIN, HEADER_H + 70, DW - 2 * MARGIN, 50, CENTRE, BLACK, url);
		if (audiobooks_qr) audiobooks_qr(url, DW / 2, HEADER_H + 136, 340);
		else round_frame(DW / 2 - 170, HEADER_H + 136, 340, 340, 8, 2, LIGHT);
		text_wrap(SANS, 10, MARGIN + 20, HEADER_H + 490, DW - 2 * MARGIN - 40, 3, 0, CENTRE, DARK,
			  host && host->add_hint ? host->add_hint
						 : "Drop a book's folder of MP3s, or an M4B, on the page. Keep this screen open until they're in.");
	}
	add_status();
	button(HOT_ADD_DONE, MARGIN, DH - 100, DW - 2 * MARGIN, 72, "Done", 1);
}
static void add_tick(void) {   /* (a book may be playing under it: its lines and the sleep timer; not the idle sleep) */
	pl_poll();
	sleep_tick();
	keep_awake();   /* (uploads take minutes, untouched: a job, awake.c's 30 min cap) */
	char ip[64];
	int has_ip = add_ip(ip, sizeof(ip));
	static int own_was = -9;   /* (the Kindle's network starting, up or failed: the whole screen) */
	int own_now = add_own && audiobooks_ownnet_state ? audiobooks_ownnet_state()->state : -9;
	if (own_now != own_was) own_was = own_now, sv_dirty = 2;
	if (sv.rfd < 0 && has_ip && !sv_err[0]) sv_spawn(), sv_dirty = 2;
	sv_poll();
	if (top() != &ab_add_screen || redraw_pending()) return;
	static int had_ip = -1;
	if (has_ip != had_ip) had_ip = has_ip, sv_dirty = 2;
	if (sv_dirty == 2 || (!add_own && !has_ip && now_ms() - sv_opened > 45000 && now_ms() - sv_drawn > 45000)) { redraw(RD_FAST); sv_dirty = 0; sv_drawn = now_ms(); return; }
	if (sv_dirty && now_ms() - sv_drawn > 1500) {
		add_status();
		update(drect(0, SV_STATUS_Y, DW, DH - 110 - SV_STATUS_Y), WF_GL16, 0);
	}
}
static void add_event(const Ev *e) {
	if (e->type == EV_TAP && (e->hot == HOT_BACK || e->hot == HOT_ADD_DONE)) pop();
}
static void add_enter(void) {
	unsigned rnd = (unsigned)time(NULL) ^ (unsigned)getpid();   /* (the code: /dev/urandom, not rand() of the clock) */
	int ur = open("/dev/urandom", O_RDONLY);
	if (ur >= 0) { if (read(ur, &rnd, sizeof(rnd)) != (ssize_t)sizeof(rnd)) rnd ^= (unsigned)now_ms(); close(ur); }
	snprintf(sv_code, sizeof(sv_code), "%04u", 1000 + rnd % 9000);
	sv_files = 0, sv_bytes = 0, sv_cur[0] = sv_err[0] = 0, sv_dirty = 0, sv_opened = now_ms();
	memset(sv_last, 0, sizeof(sv_last));
	if (host && host->add_dir) host->add_dir(sv_root, sizeof(sv_root));
	else snprintf(sv_root, sizeof(sv_root), "%s", abook_root());
	mkdir(sv_root, 0755);
	ab_add_screen.tick_ms = 500;
	if (getenv("CYBERSLATE_AB_ADD_OWN")) add_own = 1;   /* (previews: on the Kindle's own network) */
	if (add_own && audiobooks_ownnet) audiobooks_ownnet(1);
	else if (audiobooks_wifi_on) audiobooks_wifi_on();
	if (getenv("CYBERSLATE_AB_ADD_DEMO")) {   /* (previews: a server running, a file coming in) */
		sv_ready = 1, sv_files = 2, sv_bytes = 41200000, sv_size = 20730094, sv_done = 8000000;
		snprintf(sv_code, sizeof(sv_code), "4821");
		snprintf(sv_cur, sizeof(sv_cur), "The Tao of Philosophy/04 Seeing Through the Net.mp3");
		snprintf(sv_last[0], sizeof(sv_last[0]), "The Tao of Philosophy/03 Coincidence of Opposites.mp3");
		snprintf(sv_last[1], sizeof(sv_last[1]), "The Tao of Philosophy/02 Images Of God.mp3");
	}
	logm("audiobooks: add: open%s", add_own ? " (the Kindle's own network)" : "");
}
static void add_leave(void) {
	sv_kill();
	if (add_own && audiobooks_ownnet) audiobooks_ownnet(0);
	add_own = 0;
	logm("audiobooks: add: closed (%d files, %.0f MB)", sv_files, sv_bytes / 1e6);
	if (sv_files && !host) index_start();
}
Screen ab_add_screen = {.name = "audiobook_add", .enter = add_enter, .draw = add_draw, .event = add_event, .tick = add_tick,
			.leave = add_leave, .tick_ms = 500};
