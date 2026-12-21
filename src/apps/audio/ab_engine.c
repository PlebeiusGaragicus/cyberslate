/*
 * ab_engine.c — Audiobooks/Podcasts shared playback engine (cyberslate-play IPC,
 * settings, indexing, sleep timer, playback session, and AbHost hooks).
 */
#include "ab_int.h"
#include "os.h"


const char *audiobooks_play_cmd;   /* cyberslate-play (set by rossini); NULL: the screens draw, nothing plays */
void (*audiobooks_wifi_on)(void);    /* Wi-Fi on, if it's off (rossini's wifi_auto_on); NULL: no Add audiobooks */
void (*audiobooks_qr)(const char *text, double cx, double y, double box);   /* a QR code (rossini's qrcodegen) */
void (*audiobooks_powerkey)(int on);   /* the power button taken from powerd, or given back (rossini's); NULL: never */
void (*audiobooks_localsend)(void);          /* Audiobooks › + › From the LocalSend app (rossini's: localsend.c's card, audio only) */
void (*audiobooks_youtube)(void);            /* Audiobooks › + › Search YouTube (rossini's: the Python app `youtube`) */
void (*audiobooks_ownnet)(int on);           /* … › Over the Kindle's own network (rossini's ownnet.c) */
const AbNet *(*audiobooks_ownnet_state)(void);
const AbHost *ab_host;   /* another app's player (Podcasts), NULL: Audiobooks' own */

/* ---- settings (CYBERSLATE_HOME/config/audiobooks.conf, or the host's) -------------------------------------------------- */
/* skip_back/skip_fwd: skip intervals in seconds for the player's ⏪ ⏩ buttons, the sleep screen, and headphone
 * Prev/Next (configured in Apps › Podcasts or Audiobooks from PLAYER_SKIPS; 30 s by default) */
AbSettings ab_as = {2, 100, 0, 1, 1, 30, 30};
static int skip_ok(long s) {
	for (int k = 0; k < PLAYER_SKIPS_N; k++)
		if (PLAYER_SKIPS[k] == s) return 1;
	return 0;
}
static void conf_path(char *p, size_t n) { snprintf(p, n, "%s/config/%s.conf", cs_home, ab_host ? ab_host->conf : "audiobooks"); }
void ab_load_conf(void) {
	char p[1200];
	conf_path(p, sizeof(p));
	long r = cfg_int(p, "rate", 2), v = cfg_int(p, "volume", 100);
	ab_as.rate = r >= 0 && r < PLAYER_NRATES ? (int)r : 2, ab_as.vol = v >= 0 && v <= 100 ? (int)v : 100;
	ab_as.dark = !!cfg_int(p, "light_off", 0), ab_as.smart = !!cfg_int(p, "smart_speed", 1), ab_as.boost = !!cfg_int(p, "voice_boost", 1);
	long b = cfg_int(p, "skip_back", 30), f = cfg_int(p, "skip_fwd", 30);
	ab_as.back = skip_ok(b) ? (int)b : 30, ab_as.fwd = skip_ok(f) ? (int)f : 30;
}
void ab_save_conf(void) {
	char p[1200], b[200];
	snprintf(p, sizeof(p), "%s/config", cs_home);
	mkdir(p, 0755);
	conf_path(p, sizeof(p));
	int n = snprintf(b, sizeof(b), "rate=%d\nvolume=%d\nlight_off=%d\nskip_back=%d\nskip_fwd=%d\nsmart_speed=%d\nvoice_boost=%d\n",
			 ab_as.rate, ab_as.vol, ab_as.dark, ab_as.back, ab_as.fwd, ab_as.smart, ab_as.boost);
	(void)n;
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
	if (!strcmp(conf, ab_host ? ab_host->conf : "audiobooks")) *(fwd ? &ab_as.fwd : &ab_as.back) = secs;   /* (its player open: now) */
	logm("%s: skip %s %d s", conf, fwd ? "forward" : "back", secs);
}
float ab_vol_gain(void) { return player_vol_gain(ab_as.vol); }   /* (the level squared, as in Books; full when the pill sets the headset's own) */

/* ---- the books ---------------------------------------------------------------------------------------------------- */
AbBook *ab_bk;
int ab_nbk = -1, ab_indexing, ab_index_again;
AbBook ab_pb;     /* the book in the player: its own copy (the list can be read again under it) */
int ab_pb_open;
void ab_copy_book(AbBook *d, const AbBook *s) {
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
int ab_ch_at(double ms) {   /* the chapter at MS (-1: none) */
	if (!ab_pb_open || ab_pb.nch <= 0) return -1;
	int c = 0;
	while (c + 1 < ab_pb.nch && ab_pb.ch[c + 1].ms <= ms + 500) c++;
	return c;
}
int ab_ch_now(void) { return ab_ch_at(ab_pb.at); }
/* return-to-previous-position marker after scrubbing or tapping the progress bar (for accidental taps and searching
 * around): remembers where playback was before the first jump, stays put across further scrubs, and draws as an open
 * circle on that chapter's bar; tapping it jumps back and clears it. Also clears after 5 min of listening past the
 * last jump (RET_KEEP_MS), or on switching books/episodes. */
int ab_ret_file = -1;          /* -1: none */
double ab_ret_ms, ab_ret_landed;  /* where to go back to; the book's elapsed ms where the last jump landed */
/* RET_KEPT: persistent return target from a bookmark/transcript jump (ab_play_at), saved in CYBERSLATE_HOME/<dir>/ID.back
 * ("FILE MS") across closes and sleeps. Unlike a scrub return, it doesn't expire after 5 min and also shows a "Back to"
 * pill under the bar (since it may be in another chapter); clears when tapped, when listening reaches it, or on a new jump */
int ab_ret_kept;
void ab_back_path(char *p, size_t n, const char *id) { snprintf(p, n, "%s/%s/%s.back", cs_home, ab_host ? ab_host->dir : "audiobooks", id); }
void ab_back_clear(void) {
	if (ab_ret_kept && ab_pb_open) {
		char p[1200];
		ab_back_path(p, sizeof(p), ab_pb.id);
		unlink(p);
	}
	ab_ret_file = -1, ab_ret_kept = 0;
}
void ab_back_load(void) {   /* (a book into the player) its kept way back, if any */
	char p[1200], b[64];
	ab_back_path(p, sizeof(p), ab_pb.id);
	int f;
	double ms;
	ab_ret_file = -1, ab_ret_kept = 0;
	if (read_file(p, b, sizeof(b)) <= 0 || sscanf(b, "%d %lf", &f, &ms) != 2) return;
	if (ab_pb.nf == 1 && f > 0 && f < ab_pb.nch) ms += ab_pb.ch[f].ms, f = 0;
	if (f < 0 || f >= ab_pb.nf) return;
	ab_ret_file = f, ab_ret_ms = ms, ab_ret_kept = 1, ab_ret_landed = abook_elapsed(&ab_pb);
}
void ab_free_pb(void) {
	ab_ret_file = -1, ab_ret_kept = 0;
	if (!ab_pb_open) return;
	abook_chaps_free(ab_pb.ch, ab_pb.nch);
	for (int i = 0; i < ab_pb.nf; i++) free(ab_pb.f[i].path), free(ab_pb.f[i].name);
	free(ab_pb.f), free(ab_pb.dir), free(ab_pb.title), free(ab_pb.author), free(ab_pb.cover);
	memset(&ab_pb, 0, sizeof(ab_pb));
	ab_pb_open = 0;
}
void ab_reload(void) {   /* the index, read again; the playing book's place kept in the list */
	if (ab_bk) abook_free(ab_bk, ab_nbk > 0 ? ab_nbk : 0), ab_bk = NULL;
	ab_nbk = abook_load(&ab_bk);
	for (int i = 0; ab_pb_open && i < ab_nbk; i++)
		if (!strcmp(ab_bk[i].id, ab_pb.id)) ab_bk[i].file = ab_pb.file, ab_bk[i].at = ab_pb.at, ab_bk[i].when = ab_pb.when, ab_bk[i].finished = ab_pb.finished;
}
/* the book last played that isn't finished, in the player as the app opens (stopped): the header's pill, ▶ to go on
 * (as Podcasts' last episode) */
void ab_cue_last(void) {
	if (ab_pb_open || ab_nbk <= 0) return;
	AbBook *c = NULL;
	for (int i = 0; i < ab_nbk; i++)
		if (ab_bk[i].when > 0 && !ab_bk[i].finished && (!c || ab_bk[i].when > c->when)) c = &ab_bk[i];
	if (!c) return;
	logm("audiobooks: in the player: %s at %.0f s of chapter %d", c->title, c->at / 1000, c->file + 1);
	ab_cue(c);
}
/* pending open/resume waiting for the index (audiobooks_open_at / audiobooks_resume before the index exists) */
static struct { int on, file, resume; double ms; char id[17]; } want;   /* (RESUME: 1 play, 2 cue: audiobooks_resume) */
int ab_want_try(void) {
	for (int i = 0; want.on && i < ab_nbk; i++)
		if (!strcmp(ab_bk[i].id, want.id)) {
			want.on = 0;
			if (!want.resume) ab_play_at(&ab_bk[i], want.file, want.ms);
			else {
				if (want.resume == 1) ab_play_book(&ab_bk[i]);
				else ab_cue(&ab_bk[i]);
				if (top() != &audiobook_screen && top() != &audio_screen) push(&audiobook_screen);
			}
			return 1;
		}
	return 0;
}
/* (apps.h) the last played, again (the control center's play row, the headphones' Play): book ID from its place, PLAY
 * or just in the player; the player shown. NULL: done (or waiting for the index); else why not */
const char *audiobooks_resume(const char *id, int play) {
	if (ab_pb_open && !strcmp(ab_pb.id, id)) {   /* (in the player already) */
		if (play && ab_playing == 2) ab_pause(0);
		else if (play && !ab_playing) ab_play_book(&ab_pb);
		if (top() != &audiobook_screen && top() != &audio_screen) push(&audiobook_screen);
		return NULL;
	}
	if (ab_host != NULL) {
		ab_save_place(1);
		ab_use(NULL);
	}
	want.on = 1, want.resume = play ? 1 : 2;
	snprintf(want.id, sizeof(want.id), "%s", id);
	if (ab_want_try()) return NULL;
	if (ab_indexing) return NULL;
	want.on = 0;
	return "That book isn't on the Kindle any more";
}
/* (apps.h) jump to book ID at FILE and MS (keeping the prior listening position via ab_play_at), immediately or once
 * indexing finishes. Returns NULL on success or while indexing, else an error message */
const char *audiobooks_open_at(const char *id, int file, double ms) {
	want.on = 1, want.file = file, want.ms = ms, want.resume = 0;
	snprintf(want.id, sizeof(want.id), "%s", id);
	if (ab_want_try()) return NULL;
	if (ab_indexing) { logm("audiobooks: a bookmark: waiting for the index"); return NULL; }
	want.on = 0;
	return "That book isn't on the Kindle any more";
}
static void indexed(int st, const char *out, void *ctx) {
	(void)ctx;
	ab_indexing = 0;
	logm("audiobooks: index: %s%s", out ? out : "", st ? " (failed)" : "");
	ab_reload();
	if (want.on && !ab_want_try() && !ab_index_again) want.on = 0, logm("audiobooks: a bookmark: the book isn't here");
	if (!ab_host && !ab_pb_open) ab_cue_last();   /* (the first index: nothing was there to put in the player) */
	if (ab_index_again) ab_index_again = 0, ab_index_start();   /* (asked again while it ran: the folder changed since) */
	if (top() == &audiobooks_screen || top() == &audio_screen) redraw(RD_FULL);
}
void ab_index_start(void) {   /* abook-index in a child */
	if (ab_indexing) { ab_index_again = 1; return; }
	char exe[700], cmd[800];
	sh_quote(exe, sizeof(exe), self_exe);
	snprintf(cmd, sizeof(cmd), "%s abook-index", exe);
	ab_indexing = 1;
	spawn(cmd, indexed, NULL);
}
void ab_fmt_long(double ms, char *o, size_t n) {   /* 3 h 12 min, 45 min, 30 s */
	long m = (long)(ms / 60000 + 0.5);
	if (ms < 60000) snprintf(o, n, "%ld s", (long)(ms / 1000 + 0.5));
	else if (m >= 60) snprintf(o, n, m % 60 ? "%ld h %ld min" : "%ld h", m / 60, m % 60);
	else snprintf(o, n, "%ld min", m);
}
void ab_place_at(const AbBook *b, double ms, int *file, double *at) {   /* MS from the book's start → file, ms in it */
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
static double saved_said;
double ab_saved_book;   /* Smart Speed: the player's total as last said; this book's since it opened */
static int end_pending;   /* a host's book ended: its `ended`, from the next tick (not inside pl_poll) */
int ab_playing;          /* 0 stopped, 1 playing, 2 paused */
int ab_out_state = -1;   /* the headphones: -1 not known, 0 none, 1 connected */
int ab_out_want, ab_out_lost;   /* play once they connect; the card says they went while playing */
double ab_out_asked;     /* the card's Connect tapped (0: not) */
static double last_save, paused_at;
char ab_note[160];
double ab_note_until;
PlayerTimer ab_timer = {.fade_ms = 10000.0};   /* countdown timer + 10 s fade-out */
int ab_sleep_eoc = -1;   /* … or at the end of this chapter (its file; -1 off) */
PlayerSession ab_sess = PLAYER_SESSION_INIT("audiobooks", "the player", &audiobook_screen, &ab_doze_screen, 1, &audiobooks_powerkey);
int ab_dz_preview_open;   /* (previews: the sleep screen over the player at its first tick) */
int ab_dz_chapter;       /* (Audiobooks') the chapter it plays to the end of, there */
int ab_dz_ended;         /* … which ended: the Kindle sleeps now */
/* Audiobooks, or a host with podcast sleep, playing or its screen up: the power button is ours; otherwise powerd's (it
 * sleeps). FORCE: given back now (the app closing, the Kindle told to sleep), not after the tap's 2 s */
void ab_powerkey_sync_(int force) {
	int want = (!ab_host || ab_host->doze) && ab_pb_open && (ab_playing == 1 || ab_sess.dozing);
	player_session_pk_sync(&ab_sess, want, force);
}
void ab_powerkey_sync(void) { ab_powerkey_sync_(0); }
static void timer_slept(const char *why);   /* (below: the sleep timer ran out) */
void ab_pl_send(const char *fmt, ...) {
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
void ab_pl_kill(void) {
	helper_stop(&pl);
	ab_out_state = -1, pl_gen++, saved_said = 0;
}
static int pl_spawn(void) {
	if (helper_running(&pl)) return 1;
	ab_pl_kill();
	if (!audiobooks_play_cmd) return 0;
	char *const av[] = {(char *)audiobooks_play_cmd, NULL};
	if (!helper_start(&pl, av, NULL)) return 0;
	helper_watch(&pl, ab_pl_poll);
	logm("audiobooks: %s started (pid %d)", audiobooks_play_cmd, (int)pl.pid);
	return 1;
}
static int ab_is_transient_pb(void) {
	return ab_pb_open && (!strncmp(ab_pb.id, "radiostream", 11) || !strncmp(ab_pb.id, "musicqueue", 10));
}
static int ab_is_live_pb(void) {
	return ab_pb_open && ab_pb.nf > 0 && ab_pb.f[0].path &&
	       (!strncmp(ab_pb.f[0].path, "http://", 7) || !strncmp(ab_pb.f[0].path, "https://", 8));
}
void ab_save_place(int now) {
	if (!ab_pb_open || ab_is_transient_pb()) return;
	if (!now && now_ms() - last_save < 10000) return;
	last_save = now_ms();
	if (ab_host) ab_host->place(&ab_pb);
	else abook_save_place(&ab_pb);
}
/* frontlight dimming: fades slowly to 1 while playing with Playback Dimming enabled and the player screen (or an
 * overlay card over it) is in front; turns fully off on the sleep screen regardless of the setting; fades back up on
 * pause, stop, leaving the player for the list/Apps/Home, opening the Light card, or closing the app. Checked each tick
 * (ab_tick_all) so every exit path restores brightness. */
void ab_light_sync(void) {
	player_session_light_sync(&ab_sess, ab_as.dark && ab_playing == 1 &&
					    (top_base() == &audiobook_screen || top_base() == &audio_screen));
}
/* the book playing: from its place (or the start, if it was finished) */
void ab_play_book(const AbBook *b) {
	audio_claim(ab_host ? ab_host->dir : "audiobooks", AUDIO_ABOOK);
	ab_save_place(1);
	ab_pl_kill();
	if (b != &ab_pb) {   /* (another book; Play on a stopped one is pb itself) */
		ab_free_pb();
		ab_copy_book(&ab_pb, b);
		ab_pb_open = 1, ab_saved_book = 0;
		ab_back_load();
	}
	if (ab_pb.finished) ab_pb.finished = 0, ab_pb.file = 0, ab_pb.at = 0;
	ab_pb.when = (long)time(NULL);
	ab_playing = 0;
	ab_sleep_eoc = -1;
	if (!pl_spawn()) {
		snprintf(ab_note, sizeof(ab_note), "%s", audiobooks_play_cmd ? "The player didn't start" : "No player on this Kindle");
		ab_note_until = now_ms() + 4000;
		ab_save_place(1);
		return;
	}
	ab_pl_send("gain %.4f", ab_vol_gain());
	ab_pl_send("rate %.2f", PLAYER_RATES[ab_as.rate]);
	ab_pl_send("smart %d", ab_as.smart), ab_pl_send("boost %d", ab_as.boost);
	for (int i = 0; i < ab_pb.nf; i++) {   /* (an M4B's chapters: parts of the one file) */
		int part = ab_pb.f[i].start > 0 || (i + 1 < ab_pb.nf && !strcmp(ab_pb.f[i + 1].path, ab_pb.f[i].path));
		if (part) ab_pl_send("part %.0f %.0f %s", ab_pb.f[i].start, ab_pb.f[i].start + ab_pb.f[i].ms, ab_pb.f[i].path);
		else ab_pl_send("add %s", ab_pb.f[i].path);
	}
	ab_pl_send("go %d %.0f", ab_pb.file, ab_pb.at);
	ab_playing = 1, paused_at = 0, ab_sess.kindle_sleeping = 0;
	logm("audiobooks: playing %s, %s at %.0f s", ab_pb.title, ab_pb.f[ab_pb.file].name, ab_pb.at / 1000);
	if (!ab_is_transient_pb())
		player_now_playing(ab_host ? ab_host->dir : "audiobooks", ab_pb.id, ab_pb.title, ab_pb.author, ab_pb.cover);   /* (the last played: the control center, the headphones) */
	ab_save_place(1);
	ab_light_sync();
	ab_powerkey_sync();
	if (ab_out_state == 0) ab_out_card(0);
}
void ab_pause(int on) {
	if (!ab_pb_open || !ab_playing) return;
	if (!on && ab_out_state == 0) { ab_out_want = 1; ab_out_card(0); return; }   /* (nothing to hear it with) */
	if (on && ab_playing == 1) {
		ab_pl_send("pause"), ab_playing = 2, paused_at = now_ms();
		if (ab_timer.fading) ab_timer.fading = 0, ab_pl_send("gain %.4f", ab_vol_gain());
		ab_save_place(1);
	} else if (!on && ab_playing == 2) {
		audio_claim(ab_host ? ab_host->dir : "audiobooks", AUDIO_ABOOK);
		if (paused_at > 0 && now_ms() - paused_at > 5 * 60000.0) {   /* (a long pause: back 5 s, to pick up the thread) */
			double e = abook_elapsed(&ab_pb) - 5000;
			int f;
			double at;
			ab_place_at(&ab_pb, e, &f, &at);
			ab_go(f, at);
		}
		ab_pl_send("resume"), ab_playing = 1, paused_at = 0, ab_sess.kindle_sleeping = 0;
	}
	ab_light_sync();
	ab_powerkey_sync();
}
void ab_toggle(void) {
	if (!ab_pb_open) return;
	if (ab_playing == 0) ab_play_book(&ab_pb);
	else ab_pause(ab_playing == 1);
}
void ab_go(int file, double ms) {   /* to FILE at MS: playing on, or paused still */
	if (!ab_pb_open || file < 0 || file >= ab_pb.nf) return;
	if (ms < 0) ms = 0;
	ab_pb.file = file, ab_pb.at = ms, ab_pb.finished = 0;
	if (ab_sleep_eoc >= 0) ab_sleep_eoc = ab_pb.nch > 0 ? ab_ch_now() : file;   /* (the end of the chapter it went to) */
	if (ab_sess.dozing) ab_dz_chapter = file;
	if (ab_playing) ab_pl_send("go %d %.0f", file, ms);
	ab_save_place(1);
}
void ab_skip(double d) {   /* D ms on or back, across chapters */
	if (!ab_pb_open) return;
	if (ab_pb.nf == 1 && ab_pb.f[0].ms <= 0) return;
	int f;
	double at;
	ab_place_at(&ab_pb, abook_elapsed(&ab_pb) + d, &f, &at);
	ab_go(f, at);
}
/* play a short audio click (cyberslate-play `click`) for on-screen ⏯, ⏪, ⏩ taps so accidental taps are audible
 * (headphone buttons produce their own feedback) */
void ab_toggle_tap(void) {
	int was = ab_playing == 1;
	ab_toggle();
	ab_pl_send("click %s", was ? "pause" : "play");
}
void ab_skip_tap(double d) {
	ab_skip(d);
	if (ab_playing) ab_pl_send("click %s", d > 0 ? "fwd" : "back");
}
void ab_chapter(int d) {   /* ⏮: this chapter's start, or the one before if near it (3 s); ⏭ the next */
	if (!ab_pb_open) return;
	if (ab_pb.nch > 0) {   /* (chapters marked in the one file) */
		int c = ab_ch_now();
		if (d < 0) c = ab_pb.at - ab_pb.ch[c].ms > 3000 || c == 0 ? c : c - 1;
		else if (c + 1 < ab_pb.nch) c++;
		else return;
		ab_go(0, ab_pb.ch[c].ms);
		logm("audiobooks: chapter %d of %d: %s", c + 1, ab_pb.nch, ab_pb.ch[c].name);
		return;
	}
	if (d < 0) ab_go(ab_pb.at > 3000 || ab_pb.file == 0 ? ab_pb.file : ab_pb.file - 1, 0);
	else if (ab_pb.file + 1 < ab_pb.nf) ab_go(ab_pb.file + 1, 0);
}
void ab_stop(void) {   /* (leaving the app) */
	if (ab_pb_open && ab_playing) ab_pl_send("pause");
	ab_save_place(1);
	ab_pl_kill();
	ab_playing = 0;
	ab_light_sync();
	ab_powerkey_sync();
}
/* (cyberslate.h) called by Voice Memo before opening the headset mic: stop and exit the player so its A2DP stream closes
 * completely (a headset sends nothing on SCO while an A2DP stream is open, even a paused one). Playing again restarts
 * from the saved place */
void audiobooks_release(void) {
	if (!helper_running(&pl)) return;
	logm("audiobooks: the player let go of the audio (Voice Memo)");
	ab_stop();
}
void ab_redraw(int full) {   /* (the player, or a list with its pill: Audiobooks', or the host's) */
	Screen *t = top();
	if (t == &ab_doze_screen) {   /* (the sleep screen: only the buttons and the line over them change) */
		if (!redraw_pending() && !ab_sess.kindle_sleeping) ab_dz_strip();
		return;
	}
	if (t == &audiobook_screen || t == &audiobooks_screen || t == &audio_screen || (ab_host && t && !t->overlay && t != &ab_add_screen))
		redraw(full ? RD_FULL : RD_FAST);
}
static void ab_handle_button(int c) {   /* (headphone buttons: Play toggles, Pause/Stop pause, Next/Previous skip) */
	/* (ignore while sleeping: during the ~90 s before powerd suspends, CPU and Bluetooth are still up and a
	 * stray Play press would otherwise start audio under the sleep screen) */
	if (!cyberslate_awake()) { logm("audiobooks: headphone button %d: the Kindle sleeps: nothing", c); return; }
	logm("audiobooks: headphone button %d", c);
	if (c == 0) ab_toggle();
	else if (c == 1 || c == 2) ab_pause(1);
	else if (c == 5) { if (ab_playing != 1) ab_toggle(); }
	else if (c == 6 || c == 7) {
		ab_skip(c == 6 ? ab_as.fwd * 1000.0 : -ab_as.back * 1000.0);
	} else if (c == 3 || c == 4) {
		if (ab_pb_open && !strncmp(ab_pb.id, "musicqueue", 10) && ab_pb.nf > 1) ab_chapter(c == 3 ? 1 : -1);
		else ab_skip(c == 3 ? ab_as.fwd * 1000.0 : -ab_as.back * 1000.0);
	}
	ab_redraw(0);
}
int ab_media_button(int b) {
	if (!ab_ticking() && !ab_pb_open) return 0;
	ab_handle_button(b);
	return 1;
}
long ab_prog_shown = -1;
static void pl_line(char *l) {
	int n = 0;
	double ms = 0;
	if (!strncmp(l, "pos ", 4) && sscanf(l + 4, "%d %lf", &n, &ms) == 2) {
		if (!ab_pb_open || n < 0 || n >= ab_pb.nf) return;
		ab_pb.file = n, ab_pb.at = ms;   /* (playing holds the Kindle awake: awake.c reads ab_state; no keep_awake) */
		if (ab_sleep_eoc >= 0 && ab_pb.nch > 0 && ab_playing == 1 && ab_sleep_eoc + 1 < ab_pb.nch && ab_pb.at >= ab_pb.ch[ab_sleep_eoc + 1].ms) {
			int next_c = ab_ch_at(ab_pb.at);
			logm("audiobooks: sleep timer: the end of the chapter");
			ab_sleep_eoc = -1, ab_timer.mins = 0;
			ab_pause(1);
			ab_go(0, ab_pb.ch[next_c].ms);
			ab_save_place(1);
			timer_slept("the sleep timer: the end of the chapter");
			return;
		}
		ab_save_place(0);
		return;
	}
	if (!strncmp(l, "file ", 5) && sscanf(l + 5, "%d %lf", &n, &ms) == 2) {
		if (!ab_pb_open || n < 0 || n >= ab_pb.nf) return;
		if (ms > 0 && fabs(ab_pb.f[n].ms - ms) > 1) {   /* (the real length: a podcast's feed may not have said it) */
			ab_pb.f[n].ms = ms, ab_pb.ms = 0;
			for (int i = 0; i < ab_pb.nf; i++) ab_pb.ms += ab_pb.f[i].ms;
		}
		int changed = n != ab_pb.file;
		if (changed) ab_pb.file = n, ab_pb.at = 0;   /* (the next chapter; a `go` is announced too, at the place it went to) */
		if (!ab_host && ab_sess.dozing && n != ab_dz_chapter && ab_playing == 1) {   /* (Audiobooks' sleep screen: the chapter is over) */
			ab_sleep_eoc = -1, player_timer_clear(&ab_timer);
			ab_pause(1);
			ab_go(n, 0);
			ab_dz_ended = 1;
			ab_save_place(1);
			ab_redraw(0);
			ab_sleep_kindle("the sleep screen: the end of the chapter");
			return;
		}
		if (ab_sleep_eoc >= 0 && n != ab_sleep_eoc && ab_playing == 1) {   /* (the sleep timer: this chapter is over) */
			logm("audiobooks: sleep timer: the end of the chapter");
			ab_sleep_eoc = -1, ab_timer.mins = 0;
			ab_pause(1);
			ab_go(n, 0);
			ab_save_place(1);
			timer_slept("the sleep timer: the end of the chapter");
			return;
		}
		ab_save_place(1);
		if (changed) ab_redraw(0);
		return;
	}
	if (!strncmp(l, "saved ", 6)) {   /* (Smart Speed's total in this player: what's new of it) */
		double v = atof(l + 6), d = v - saved_said;
		saved_said = v;
		if (d > 0) {
			ab_saved_book += d;
			if (ab_host && ab_host->saved) ab_host->saved(d);
		}
		return;
	}
	if (!strcmp(l, "end")) {
		if (!ab_pb_open) return;
		logm("audiobooks: the end of %s", ab_pb.title);
		ab_pb.finished = 1, ab_pb.file = ab_pb.nf - 1, ab_pb.at = ab_pb.f[ab_pb.nf - 1].ms, ab_playing = 0;
		player_last_clear(ab_host ? ab_host->dir : "audiobooks", ab_pb.id);   /* (stops there: nothing next, no last played) */
		ab_save_place(1);
		ab_light_sync();
		ab_powerkey_sync();
		if (ab_host) end_pending = 1;
		ab_redraw(0);
		if (!ab_host && ab_sess.dozing) {
			ab_sleep_eoc = -1, player_timer_clear(&ab_timer);
			ab_sleep_kindle("the sleep screen: the end of the book");
		} else if (ab_sleep_eoc >= 0) {
			ab_sleep_eoc = -1, ab_timer.mins = 0;
			timer_slept("the sleep timer: the end of the chapter");
		}
		return;
	}
	if (!strncmp(l, "err ", 4)) {
		logm("audiobooks: player: %s", l + 4);
		const char *m = strchr(l + 4, ' ');
		snprintf(ab_note, sizeof(ab_note), "%s", m ? m + 1 : l + 4);
		ab_note_until = now_ms() + 5000;
		ab_prog_shown = -1;
		return;
	}
	if (!strncmp(l, "out ", 4)) {
		int on = l[4] == '1', was = ab_out_state;
		ab_out_state = on;
		logm("audiobooks: headphones %s%s", on ? "connected: " : "not connected", on ? l + 6 : "");
		if (!on) {
			if (ab_playing != 1) return;
			ab_pause(1);
			ab_out_want = was != 1;
			ab_redraw(0);
			ab_out_card(was == 1);
			return;
		}
		int want = ab_out_want;
		ab_out_want = 0, ab_out_asked = 0;
		if (top() == &ab_out_screen) pop();
		if (want && ab_playing == 2) ab_pause(0);
		ab_redraw(0);
		return;
	}
	if (!strncmp(l, "button ", 7)) {   /* (legacy / fake-helper button line) */
		ab_handle_button(atoi(l + 7));
		return;
	}
	if (!strcmp(l, "ready")) logm("audiobooks: the player is ready");
}
void ab_pl_poll(void) {
	if (helper_poll(&pl, pl_line) < 0) {
		logm("audiobooks: the player ended");
		ab_pl_kill();
		if (ab_playing) ab_playing = 0, snprintf(ab_note, sizeof(ab_note), "The player stopped"), ab_note_until = now_ms() + 5000, ab_redraw(0);
		ab_powerkey_sync();
	}
}

/* ---- every screen's tick: the player's lines, the sleep timer (idle sleep is handled by awake.c) --------------------- */
/* sleep timer expired after pausing: put the Kindle to sleep unless it was touched within the last minute (in which
 * case normal idle sleep in awake.c takes over) */
static void timer_slept(const char *why) {
	if (now_ms() - ui_last_input() < 60000) { logm("audiobooks: %s: touched a moment ago: no sleep now", why); return; }
	ab_sleep_kindle(why);
}
void ab_sleep_tick(void) {
	double scale = 1.0;
	int r = player_timer_tick(&ab_timer, ab_playing == 1, &scale);
	if (r == 2) {
		logm("audiobooks: sleep timer: paused");
		ab_pause(1);
		ab_pl_send("gain %.4f", ab_vol_gain());   /* (the fade undone, for the next Play) */
		ab_redraw(0);
		timer_slept("the sleep timer");
	} else if (r == 1) {
		ab_pl_send("gain %.4f", ab_vol_gain() * scale);
	}
}
/* (abook.h) called by awake_sleep before the Kindle sleeps: close the sleep screen and hand the power button back to
 * powerd */
void ab_sleep_prep(void) {
	player_session_sleep_prep(&ab_sess, ab_pb_open, 1);
}
void ab_sleep_kindle(const char *why) { awake_sleep("audiobooks", why); }   /* (abook.h) */
void ab_tick_all(void) {
	ab_pl_poll();
	if (ab_playing == 1 && ab_is_live_pb()) {
		static double last_net_keep;
		if (now_ms() - last_net_keep >= 15000.0) {
			last_net_keep = now_ms();
			os_net_need("Radio", 60000, 0);
		}
	}
	if (end_pending) {
		end_pending = 0;
		if (ab_host && ab_host->ended && ab_pb_open) ab_host->ended(&ab_pb);
	}
	ab_sleep_tick();
	ab_ret_tick();
	ab_powerkey_sync();
	ab_light_sync();   /* (the player left for the list, or come back to: the light follows) */
	if (ab_host && ab_host->tick) ab_host->tick();
	if (top() == &audiobook_screen) ab_prog_repaint();
	else if (top() == &audio_screen) audio_prog_repaint();
}
double ab_cpop_until;   /* the struck-through Contents' popover is up till then (a host's episode with neither) */
int ab_ticking(void) { return pl.rfd >= 0 || end_pending; }
/* tick interval for player screens: helper lines wake the loop on their own (helper_watch → pl_poll) and progress
 * labels only step every 10 s, so 1 s (0) suffices during normal playback and pause. Drop to 250 ms only for fast
 * transitions: sleep-timer fade-out, pending book-end callback, or an active popover. */
int ab_tick_ms(void) {
	if (end_pending || ab_cpop_until > 0) return 250;
	if (player_timer_fast(&ab_timer, ab_playing == 1)) return 250;
	return 0;
}
void ab_tick(void) {
	if (ab_dz_preview_open && ab_pb_open && (top() == &audiobook_screen || top() == &audio_screen)) {
		ab_dz_preview_open = 0;
		push(&ab_doze_screen);
		return;
	}
	ab_tick_all();
	Screen *t = top();
	if (ab_cpop_until > 0 && now_ms() >= ab_cpop_until) {   /* (the popover's time up) */
		ab_cpop_until = 0;
		if ((t == &audiobook_screen || t == &audio_screen) && !redraw_pending()) redraw(RD_FAST);
	}
	if (t) t->tick_ms = ab_indexing ? 250 : ab_tick_ms();
}


char ab_act_id[17];
AbBook *ab_act_bk(void) {
	for (int i = 0; ab_act_id[0] && i < ab_nbk; i++)
		if (!strcmp(ab_bk[i].id, ab_act_id)) return &ab_bk[i];
	return NULL;
}

/* ---- for a host (Podcasts) ---------------------------------------------------------------------------------------- */
void ab_use(const AbHost *h) {
	ab_host = h;
	ab_sess.kindle_sleeping = 0;
	ab_load_conf();
}
void ab_play(const AbBook *b) { ab_play_book(b); }
void ab_cue(const AbBook *b) {
	if (ab_pb_open && ab_playing) return;
	ab_stop();
	ab_free_pb();
	ab_copy_book(&ab_pb, b);
	ab_pb_open = 1, ab_saved_book = 0, ab_sleep_eoc = -1;
	ab_back_load();
}
/* (abook.h) jump to FILE at MS in B (copied unless already loaded), saving the prior listening position as a persistent
 * return target (ret_kept) unless it was near the start, finished, or within 5 s of the target; opens the player */
void ab_play_at(const AbBook *b, int file, double ms) {
	if (!ab_pb_open || strcmp(ab_pb.id, b->id)) {
		ab_save_place(1);
		ab_stop();
		ab_free_pb();
		ab_copy_book(&ab_pb, b);
		ab_pb_open = 1, ab_saved_book = 0, ab_sleep_eoc = -1;
		ab_back_load();
	}
	if (file < 0 || file >= ab_pb.nf) file = 0;
	if (ms < 0) ms = 0;
	int was_f = ab_pb.file;
	double was_ms = ab_pb.at, here = abook_elapsed(&ab_pb);
	ab_pb.file = file, ab_pb.at = ms;
	double there = abook_elapsed(&ab_pb);
	ab_pb.file = was_f, ab_pb.at = was_ms;
	if (!ab_pb.finished && here > 5000 && fabs(here - there) > 5000) {
		char p[1200], v[64];
		ab_back_path(p, sizeof(p), ab_pb.id);
		snprintf(v, sizeof(v), "%d %.0f\n", was_f, was_ms);
		write_file(p, v);
		ab_ret_file = was_f, ab_ret_ms = was_ms, ab_ret_kept = 1;
		logm("audiobooks: a bookmark: to %.0f s of chapter %d; the way back kept (%.0f s of chapter %d)", ms / 1000, file + 1,
		     was_ms / 1000, was_f + 1);
	} else logm("audiobooks: a bookmark: to %.0f s of chapter %d", ms / 1000, file + 1);
	ab_pb.file = file, ab_pb.at = ms, ab_pb.finished = 0;
	ab_play_book(&ab_pb);
	ab_ret_landed = abook_elapsed(&ab_pb);
	if (top() != &audiobook_screen && top() != &audio_screen && top() != &ab_transcript_screen) push(&audiobook_screen);   /* (the transcript stays open there) */
}
const AbBook *ab_now(void) { return ab_pb_open ? &ab_pb : NULL; }
int ab_state(void) { return ab_pb_open ? ab_playing : 0; }
void ab_toggle_play(void) { ab_toggle(); }
void ab_toggle_play_tap(void) { ab_toggle_tap(); }
double ab_saved_now(void) { return ab_saved_book; }
int ab_dozing(void) { return ab_sess.dozing; }
/* rossini's `powerkey` line: a tap powerd ignored because we hold it (not ours now: a press a moment after we gave it
 * back, which powerd had) */
void ab_power_key(void) {
	player_session_power_key(&ab_sess, ab_playing == 1, 1, "the power button, paused");
}
void ab_close(void) {
	ab_stop();
	ab_free_pb();
	player_timer_clear(&ab_timer);
	ab_sleep_eoc = -1, end_pending = 0;
	ab_powerkey_sync_(1);
}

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
	for (int i = 0; i < ab_nbk; i++)
		if (!strcmp(ab_bk[i].id, id)) { ab_play_at_s(&ab_bk[i], s); return NULL; }
	return ab_indexing ? "Its library is being read: try again in a moment" : "That book isn't on the Kindle any more";
}
