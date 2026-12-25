/*
 * media_session.c — Single OS-layer media coordinator: exclusive audio ownership, AVRCP routing,
 * Control Center Now Playing bridge, and unified playback state queries.
 *
 * Every player is a row (os.h: OsPlayer): the C apps' as each gives it at its setup (os_player), then the system's own
 * two, a Python app's sound and read aloud. Claiming audio (`audio_claim` -> `media_claim`) releases every other player
 * cleanly so two players never mix over A2DP or fight over AVRCP buttons. Mic consumers (`audio_quiet` / `audio_back`)
 * pause all players cleanly and resume the last active player once dictation, call, or voice memo finishes.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "call.h"
#include "cyberslate.h"
#include "dict.h"
#include "editor.h"
#include "media_session.h"
#include "player_ui.h"
#include "shell.h"
#include "speak.h"

#define MAXPLAYERS 8
static const OsPlayer *apps[MAXPLAYERS];
static int napps;
static const OsPlayer *g_owner;
static int g_quiet_was;
static PlayerLast g_last;

void os_player(const OsPlayer *p) {
	if (napps == MAXPLAYERS) { logm("media: no room for the player %s", p->name); return; }
	apps[napps++] = p;
	if (p->face) standby_face(p->face);
}
int media_has_face(const StandbyFace *f) {
	for (int i = 0; f && i < napps; i++)
		if (apps[i]->face == f) return 1;
	return 0;
}

/* ---- The system's own players ----------------------------------------------------------------------------------- */
static int py_state(void) { return (pyapp_sound_busy() & 2) != 0; }
static int spk_state(void) { return speak_busy() != 0; }
static int spk_button(int b) { return (b == 0 || b == 1) ? pyapp_speak_button(b) : 0; }
static int spk_runs(void) { return 0; }   /* (not counted: a press while it reads is offered to it after: media_avrcp) */
const OsPlayer player_pyapp = {.name = "an app's player", .state = py_state, .release = pyapp_sound_quiet,
			       .button = pyapp_play_media_button, .runs = pyapp_play_hears_buttons};
const OsPlayer player_speak = {.name = "read aloud", .state = spk_state, .release = speak_close, .button = spk_button, .runs = spk_runs};

static const OsPlayer *row(int i) {   /* the players in their order, which is who is asked first; NULL after the last */
	return i < napps ? apps[i] : i == napps ? &player_pyapp : i == napps + 1 ? &player_speak : NULL;
}

/* ---- Last-played helpers ---------------------------------------------------------------------------------------- */
const OsPlayer *media_player_of(const char *app) {
	for (int i = 0; i < napps; i++)
		if (apps[i]->plays && apps[i]->plays(app)) return apps[i];
	return NULL;
}
static const OsPlayer *last_player(void) {   /* the last played (g_last)'s; NULL: nothing was */
	return player_last(&g_last) ? media_player_of(g_last.app) : NULL;
}

/* ---- Ownership & exclusivity ------------------------------------------------------------------------------------ */
void media_quiet(const char *who) {
	const OsPlayer *p = last_player();
	g_quiet_was |= p && p->holds(g_last.id) && p->state() == 1;
	g_owner = NULL;
	logm("%s: every player lets go of the audio", who);
	for (int i = 0; (p = row(i)); i++) p->release();
}

void media_claim(const char *who, const OsPlayer *keep) {
	g_quiet_was = 0;
	g_owner = keep;
	logm("%s: claiming the audio", who);
	const OsPlayer *p;
	for (int i = 0; (p = row(i)); i++)
		if (p != keep) p->release();
}

void media_back(const char *who) {
	if (!g_quiet_was) return;
	if (call_busy() || (pyapp_sound_busy() & 1) || dictate_state() == 1) return;
	g_quiet_was = 0;
	const OsPlayer *p = last_player();
	if (!p || !p->holds(g_last.id)) {
		logm("%s: what was playing isn't in its player any more: not played on", who);
		return;
	}
	logm("%s: what was playing plays on (%s)", who, g_last.title);
	if (p->state() != 1) p->toggle();
}

void audio_quiet(const char *who) { media_quiet(who); }
void audio_claim(const char *who, const OsPlayer *keep) { media_claim(who, keep); }
void audio_back(const char *who) { media_back(who); }

/* ---- Queries ---------------------------------------------------------------------------------------------------- */
const char *media_sounding(void) {
	for (int i = 0; i < napps; i++)
		if (apps[i]->state() == 1) return apps[i]->name;
	if (pyapp_sound_busy() & 1) return "a voice memo";
	if (player_pyapp.state() == 1) return player_pyapp.name;
	if (call_busy()) return "a call";
	return player_speak.state() == 1 ? player_speak.name : NULL;
}

static int any_state(int st) {
	const OsPlayer *p;
	for (int i = 0; (p = row(i)); i++)
		if (p->state() == st) return 1;
	return 0;
}
int media_is_playing(void) { return any_state(1); }
int media_any_paused(void) { return any_state(2); }

int media_program_running(const OsPlayer *but) {
	const OsPlayer *p;
	for (int i = 0; (p = row(i)); i++)
		if (p != but && p->runs()) return 1;
	return 0;
}

/* ---- What the system asks of whichever there are ---------------------------------------------------------------- */
int media_bookmark(int dry) {
	for (int i = napps - 1; i >= 0; i--)   /* (from the last: the first player's recording may only be waiting in it) */
		if (apps[i]->bookmark && apps[i]->bookmark(dry)) return 1;
	return 0;
}
const char *media_fetching(void) {
	const char *say = NULL;
	for (int i = 0; i < napps && !say; i++)
		if (apps[i]->fetching) say = apps[i]->fetching();
	return say;
}
void media_sync(void) {
	for (int i = 0; i < napps; i++)
		if (apps[i]->sync) apps[i]->sync();
}
void media_again(const char *screen) {
	for (int i = 0; i < napps; i++)
		if (apps[i]->again) apps[i]->again(screen);
}
void media_quit(void) {
	for (int i = 0; i < napps; i++)
		if (apps[i]->quit) apps[i]->quit();
}

/* ---- Now Playing & Resume Last Played --------------------------------------------------------------------------- */
int media_last_state(char *t, size_t tn, char *s, size_t sn) {
	const OsPlayer *p = last_player();
	if (!p) return 0;
	const char *name = p->plays(g_last.app);
	snprintf(t, tn, "%s", g_last.title[0] ? g_last.title : name);
	snprintf(s, sn, "%s%s%s", name, g_last.sub[0] ? " \xc2\xb7 " : "", g_last.sub);
	return p->holds(g_last.id) && p->state() == 1 ? 1 : 2;
}

void media_resume_last(int play, const char *why) {
	if (lock_showing()) { logm("the last played (%s): the lock is up: nothing", why); return; }
	const OsPlayer *p = last_player();
	if (!p) { logm("the last played (%s): nothing played yet", why); return; }
	standby_lower();   /* (in standby the player opens under the face, which never leaves the screen) */
	while (top() && top()->overlay) pop();
	logm("the last played (%s): %s %s (%s)%s", why, g_last.app, g_last.id, g_last.title, play ? ", playing" : "");
	if (p->holds(g_last.id)) {
		if (play && p->state() != 1) p->toggle();
		if (p->show) p->show();
		standby_raise();
		redraw(RD_FAST);
		return;
	}
	cyberslate_close_app();
	const char *e = p->open(&g_last, play, -1);
	if (e) logm("the last played: %s", e), pop();
	standby_raise();
}

void media_last_toggle(void) {
	const OsPlayer *p = last_player();
	if (p && p->holds(g_last.id)) p->toggle();
	else media_resume_last(1, "the control center's play");
}

void media_last_open(void) { media_resume_last(0, "the control center"); }

/* ---- Button & AVRCP routing ------------------------------------------------------------------------------------- */
int media_route_button(int b) {
	if (b < 0 || b > 7) return 0;
	/* Prefer the active session owner first, then fall through the other players. */
	if (g_owner && g_owner->button(b)) return 1;
	const OsPlayer *p;
	for (int i = 0; (p = row(i)); i++)
		if (p != g_owner && p->button(b)) return 1;
	return 0;
}

void media_avrcp(int b) {
	if (b < 0 || b > 4) return;
	if (b == 0 || b == 1) {
		if (dictate_state() == 1) { logm("the headphones' Play/Pause: dictating: done"); dictate_tap(); return; }
		if (call_busy() && pyapp_headset_call_press()) return;
		if (call_busy()) { logm("the headphones' Play/Pause: in a call: it ends"); call_end(); return; }
		if (pyapp_sound_busy() & 1) {
			const char *mic = pyapp_mic_owner(), *vm = pyapp_role(PA_ROLE_VOICE_MEMO);
			if (mic && vm && !strcmp(mic, vm)) {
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
		if (media_program_running(NULL)) return;
		if ((b == 0 || b == 1) && pyapp_speak_button(b)) return;
	}
	if (b != 0) return;
	if (!cyberslate_awake()) { logm("the headphones' Play: asleep: nothing"); return; }
	if (!headset_stack()) { logm("the headphones' Play: no headset: nothing"); return; }   /* (nothing makes a sound by itself) */
	media_resume_last(1, "the headphones' Play");
}
