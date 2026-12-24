/*
 * media_session.c — Single OS-layer media coordinator: exclusive audio ownership, AVRCP routing,
 * Control Center Now Playing bridge, and unified playback state queries.
 *
 * Every C and Python media player registers as a MediaEngine at startup (`media_init`). Claiming
 * audio (`audio_claim` -> `media_claim`) releases every other player cleanly so two players never
 * mix over A2DP or fight over AVRCP buttons. Mic consumers (`audio_quiet` / `audio_back`) pause all
 * players cleanly and resume the last active player once dictation, call, or voice memo finishes.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "abook.h"
#include "call.h"
#include "cyberslate.h"
#include "dict.h"
#include "editor.h"
#include "media_session.h"
#include "player_ui.h"
#include "pod.h"
#include "reader/reader.h"
#include "shell.h"
#include "speak.h"

#define MEDIA_MAX_ENGINES 8
static MediaEngine g_engines[MEDIA_MAX_ENGINES];
static int g_nengines;
static unsigned g_owner;
static int g_quiet_was;
static PlayerLast g_last;

/* ---- Engine adapter helpers ------------------------------------------------------------------------------------- */
static int ab_is_playing(void) { return ab_state() == 1; }
static int ab_is_paused(void) { return ab_state() == 2; }
static int rd_is_playing(void) { return reader_listen_state() == 1; }
static int rd_is_paused(void) { return reader_listen_state() == 2; }
static int py_is_playing(void) { return (pyapp_sound_busy() & 2) != 0; }
static int spk_avrcp(int b) { return (b == 0 || b == 1) ? pyapp_speak_button(b) : 0; }

void media_register(const MediaEngine *eng) {
	if (!eng || !eng->mask) return;
	for (int i = 0; i < g_nengines; i++) {
		if (g_engines[i].mask == eng->mask) {
			g_engines[i] = *eng;
			return;
		}
	}
	if (g_nengines < MEDIA_MAX_ENGINES) g_engines[g_nengines++] = *eng;
}

void media_init(void) {
	g_nengines = 0;
	g_owner = 0;
	g_quiet_was = 0;
	static const MediaEngine BUILTIN[] = {
		{AUDIO_ABOOK,     "the player",          ab_is_playing,     ab_is_paused, audiobooks_release, ab_media_button,         ab_ticking},
		{AUDIO_READER,    "Books Listen",        rd_is_playing,     rd_is_paused, reader_release,     reader_media_button,     reader_hears_buttons},
		{AUDIO_PINKNOISE, "Pink Noise",          pinknoise_playing, NULL,         pinknoise_release,  pinknoise_media_button,  pinknoise_hears_buttons},
		{AUDIO_PYAPP,     "an app's player",     py_is_playing,     NULL,         pyapp_sound_quiet,  pyapp_play_media_button, pyapp_play_hears_buttons},
		{AUDIO_SPEAK,     "read aloud",          speak_busy,        NULL,         speak_close,        spk_avrcp,               NULL},
	};
	for (size_t i = 0; i < sizeof(BUILTIN) / sizeof(BUILTIN[0]); i++)
		media_register(&BUILTIN[i]);
}

/* ---- Last-played helpers ---------------------------------------------------------------------------------------- */
static const char *app_label(const char *a) {
	return !strcmp(a, "podcasts") ? "Podcasts"
	     : !strcmp(a, "audiobooks") ? "Audiobooks"
	     : !strcmp(a, "reader") ? "Books" : a;
}

static int last_audio(void) { return strcmp(g_last.app, "reader") != 0; }

static int last_live(void) {
	if (last_audio()) {
		const AbBook *b = ab_now();
		return b && !strcmp(b->id, g_last.id);
	}
	const char *s = reader_open_sha();
	return s && !strcmp(s, g_last.id);
}

static int last_playing(void) {
	if (!player_last(&g_last) || !last_live()) return 0;
	return (last_audio() ? ab_state() : reader_listen_state()) == 1;
}

/* ---- Ownership & exclusivity ------------------------------------------------------------------------------------ */
void media_quiet(const char *who) {
	g_quiet_was |= last_playing();
	g_owner = 0;
	logm("%s: every player lets go of the audio", who);
	for (int i = 0; i < g_nengines; i++)
		if (g_engines[i].release) g_engines[i].release();
}

void media_claim(const char *who, unsigned keep_mask) {
	g_quiet_was = 0;
	g_owner = keep_mask;
	logm("%s: claiming the audio", who);
	for (int i = 0; i < g_nengines; i++)
		if (!(keep_mask & g_engines[i].mask) && g_engines[i].release) g_engines[i].release();
}

void media_back(const char *who) {
	if (!g_quiet_was) return;
	if (call_busy() || (pyapp_sound_busy() & 1) || dictate_state() == 1) return;
	g_quiet_was = 0;
	if (!player_last(&g_last) || !last_live()) {
		logm("%s: what was playing isn't in its player any more: not played on", who);
		return;
	}
	logm("%s: what was playing plays on (%s)", who, g_last.title);
	if (last_audio()) {
		if (ab_state() != 1) ab_toggle_play();
	} else if (reader_listen_state() != 1) {
		reader_listen_toggle();
	}
}

void audio_quiet(const char *who) { media_quiet(who); }
void audio_claim(const char *who, unsigned keep) { media_claim(who, keep); }
void audio_back(const char *who) { media_back(who); }

/* ---- Queries ---------------------------------------------------------------------------------------------------- */
static const MediaEngine *find_engine(unsigned mask) {
	for (int i = 0; i < g_nengines; i++)
		if (g_engines[i].mask == mask) return &g_engines[i];
	return NULL;
}

const char *media_sounding(void) {
	/* Preserve exact priority order for awake.c logs (voice memo before Python player, call before read aloud). */
	static const unsigned FIRST[] = {AUDIO_ABOOK, AUDIO_READER, AUDIO_PINKNOISE};
	for (size_t i = 0; i < sizeof(FIRST) / sizeof(FIRST[0]); i++) {
		const MediaEngine *e = find_engine(FIRST[i]);
		if (e && e->playing && e->playing()) return e->label;
	}
	if (pyapp_sound_busy() & 1) return "a voice memo";
	const MediaEngine *py = find_engine(AUDIO_PYAPP);
	if (py && py->playing && py->playing()) return py->label;
	if (call_busy()) return "a call";
	const MediaEngine *spk = find_engine(AUDIO_SPEAK);
	if (spk && spk->playing && spk->playing()) return spk->label;
	for (int i = 0; i < g_nengines; i++) {
		unsigned m = g_engines[i].mask;
		if (m == AUDIO_ABOOK || m == AUDIO_READER || m == AUDIO_PINKNOISE || m == AUDIO_PYAPP || m == AUDIO_SPEAK) continue;
		if (g_engines[i].playing && g_engines[i].playing()) return g_engines[i].label;
	}
	return NULL;
}

int media_is_playing(void) {
	for (int i = 0; i < g_nengines; i++)
		if (g_engines[i].playing && g_engines[i].playing()) return 1;
	return 0;
}

int media_program_running(unsigned but) {
	for (int i = 0; i < g_nengines; i++)
		if (!(g_engines[i].mask & but) && g_engines[i].legacy_busy && g_engines[i].legacy_busy()) return 1;
	return 0;
}
int media_any_paused(void) {
	for (int i = 0; i < g_nengines; i++)
		if (g_engines[i].paused && g_engines[i].paused()) return 1;
	return 0;
}

/* ---- Now Playing & Resume Last Played --------------------------------------------------------------------------- */
int media_last_state(char *t, size_t tn, char *s, size_t sn) {
	if (!player_last(&g_last)) return 0;
	snprintf(t, tn, "%s", g_last.title[0] ? g_last.title : app_label(g_last.app));
	snprintf(s, sn, "%s%s%s", app_label(g_last.app), g_last.sub[0] ? " \xc2\xb7 " : "", g_last.sub);
	return last_live() && (last_audio() ? ab_state() : reader_listen_state()) == 1 ? 1 : 2;
}

void media_resume_last(int play, const char *why) {
	if (lock_showing()) { logm("the last played (%s): the lock is up: nothing", why); return; }
	if (!player_last(&g_last)) { logm("the last played (%s): nothing played yet", why); return; }
	standby_lower();   /* (in standby the player opens under the face, which never leaves the screen) */
	while (top() && top()->overlay) pop();
	logm("the last played (%s): %s %s (%s)%s", why, g_last.app, g_last.id, g_last.title, play ? ", playing" : "");
	if (last_live()) {
		if (last_audio()) {
			if (play && ab_state() != 1) ab_toggle_play();
			int at = stack_has(&audio_screen);
			if (!at) at = stack_has(&audiobook_screen);
			if (at) while (depth() > at) pop();
			else push(getenv("CYBERSLATE_ALL_APPS") ? &audiobook_screen : &audio_screen);
		} else if (play && reader_listen_state() != 1) {
			reader_listen_toggle();
		}
		standby_raise();
		redraw(RD_FAST);
		return;
	}
	cyberslate_close_app();
	const char *e = NULL;
	const char *all = getenv("CYBERSLATE_ALL_APPS");
	cyberslate_open(!last_audio() ? "reader" : (all && *all == '1') ? g_last.app : "audio");
	if (!last_audio()) e = reader_resume_last(g_last.id, g_last.sub, g_last.cover, play) ? NULL : "the book isn't in Books any more";
	else e = !strcmp(g_last.app, "podcasts") ? podcasts_resume(g_last.id, play) : audiobooks_resume(g_last.id, play);
	if (e) logm("the last played: %s", e), pop();
	standby_raise();
}

void media_last_toggle(void) {
	if (player_last(&g_last) && last_live()) {
		if (last_audio()) ab_toggle_play();
		else reader_listen_toggle();
		return;
	}
	media_resume_last(1, "the control center's play");
}

void media_last_open(void) { media_resume_last(0, "the control center"); }

/* ---- Button & AVRCP routing ------------------------------------------------------------------------------------- */
int media_route_button(int b) {
	if (b < 0 || b > 7) return 0;
	/* Prefer the active session owner first, then fall through remaining registered engines. */
	if (g_owner) {
		const MediaEngine *own = find_engine(g_owner);
		if (own && own->avrcp && own->avrcp(b)) return 1;
	}
	for (int i = 0; i < g_nengines; i++) {
		if (g_engines[i].mask == g_owner) continue;
		if (g_engines[i].avrcp && g_engines[i].avrcp(b)) return 1;
	}
	return 0;
}

void media_avrcp(int b) {
	if (b < 0 || b > 4) return;
	if (b == 0 || b == 1) {
		if (dictate_state() == 1) { logm("the headphones' Play/Pause: dictating: done"); dictate_tap(); return; }
		if (call_busy() && (pyapp_headset_press(CHAT_APP) || pyapp_headset_press("assistant"))) return;
		if (call_busy()) { logm("the headphones' Play/Pause: in a call: it ends"); call_end(); return; }
		if (pyapp_sound_busy() & 1) {
			const char *mic = pyapp_mic_owner();
			if (mic && !strcmp(mic, "journal")) {
				logm("the headphones' Play/Pause: a recording: it stops");
				journal_voice_press();
			} else {
				logm("the headphones' Play/Pause: %s recording: it stops", mic ? mic : "app");
				pyapp_record_stop_active();
			}
			return;
		}
	}
	if (btd_active()) {
		if (media_route_button(b)) return;
	} else {
		if (media_program_running(0)) return;
		if ((b == 0 || b == 1) && pyapp_speak_button(b)) return;
	}
	if (b != 0) return;
	if (!cyberslate_awake()) { logm("the headphones' Play: asleep: nothing"); return; }
	if (!headset_stack()) { logm("the headphones' Play: no headset: nothing"); return; }   /* (nothing makes a sound by itself) */
	media_resume_last(1, "the headphones' Play");
}
