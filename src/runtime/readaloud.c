/*
 * readaloud.c — the one voice and speed answers are read aloud in, by a call and by every Python app that speaks
 * (config/bot-voice.conf: voice=ID, rate=INDEX).
 */
#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "call.h"
#include "cfg.h"
#include "cyberslate.h"
#include "media_session.h"
#include "speak.h"
#include "ui.h"
#include "voices.h"

/* the speed: the Reader's steps, kept in CYBERSLATE_HOME/config/bot-voice.conf ("rate=INDEX") */
static const double TTS_RATES[] = {0.6, 0.8, 1.0, 1.2, 1.4, 1.6, 1.8, 2.0, 2.2, 2.4, 2.6, 2.8, 3.0, 3.2, 3.4};
#define TTS_NRATES ((int)(sizeof(TTS_RATES) / sizeof(TTS_RATES[0])))
static int tts_rate = -1;   /* an index; -1: not read yet */
/* Read-aloud voice: bot-voice.conf "voice=ID" (default "kindle:joanna"), chosen via voice_pick() from the popover's
 * Voice row. Studio voices cache audio in CYBERSLATE_HOME/cache/bot-voice (cleared by speak.c when started). */
static char tts_voice[64];
static void tts_voice_apply(void) {
	const char *url = NULL, *key = NULL;
	char d[640];
	snprintf(d, sizeof(d), "%s/cache/bot-voice", cs_home);
	if (strncmp(tts_voice, "kindle:", 7) && studio_voice_key(&url, &key)) speak_voice(tts_voice, url, key, d);
	else speak_voice(tts_voice, NULL, NULL, NULL);
}
static void tts_rate_load(void) {
	if (tts_rate >= 0) return;
	char p[640];
	cfg_path(p, sizeof(p), "bot-voice.conf");
	long r = cfg_int(p, "rate", 2);
	tts_rate = r >= 0 && r < TTS_NRATES ? (int)r : 2;
	speak_rate(TTS_RATES[tts_rate]);
	if (!cfg_get(p, "voice", tts_voice, sizeof(tts_voice))) snprintf(tts_voice, sizeof(tts_voice), "kindle:joanna");
	tts_voice_apply();
}
#define TTS_SAMPLE "Hello! This is how I'll read my answers to you."
static void tts_voice_chosen(const char *id) {   /* (the picker's tap) kept, and heard */
	char p[640];
	if (strcmp(id, tts_voice)) {
		snprintf(tts_voice, sizeof(tts_voice), "%s", id);
		cfg_path(p, sizeof(p), "bot-voice.conf");
		cfg_set(p, "voice", tts_voice);
		logm("read aloud in %s (%s)", voice_label(tts_voice), tts_voice);
	}
	tts_voice_apply();
	if (call_busy()) {
		if (call_voice(tts_voice)) call_sample(TTS_SAMPLE);
		return;
	}
	audio_claim("agent", &player_speak);
	speak_stop();
	speak_say(TTS_SAMPLE, strlen(TTS_SAMPLE));
}
static void tts_rate_set(int r) {
	if (r < 0 || r >= TTS_NRATES || r == tts_rate) return;
	tts_rate = r;
	speak_rate(TTS_RATES[r]);
	char p[640];
	cfg_path(p, sizeof(p), "bot-voice.conf");
	cfg_seti(p, "rate", r);
	logm("read aloud at %g×", TTS_RATES[r]);
}
/* (agent.h) Shared read-aloud voice and speed (bot-voice.conf), used by Agent and by Python apps (pyapp.c speak with
 * voice="chosen") so all read-aloud shares one voice and speed setting. */
void readaloud_apply(void) { tts_rate_load(), tts_voice_apply(), speak_rate(TTS_RATES[tts_rate]); }
const char *readaloud_voice(void) { tts_rate_load(); return tts_voice; }
int readaloud_rate(void) { tts_rate_load(); return tts_rate; }
int readaloud_nrates(void) { return TTS_NRATES; }
double readaloud_rate_x(int i) { return TTS_RATES[i < 0 ? 0 : i >= TTS_NRATES ? TTS_NRATES - 1 : i]; }
void readaloud_rate_set(int r) { tts_rate_load(), tts_rate_set(r); }
static void (*ra_after)(void);
static void ra_chosen(const char *id) { tts_voice_chosen(id); if (ra_after) ra_after(); }
void readaloud_pick(void (*after)(void)) {
	tts_rate_load(), ra_after = after;
	int call = call_busy();   /* (a call speaks in the Studio's only) */
	voice_pick(&(VoicePick){.title = call ? "Voice" : "Read-aloud voice", .cur = call && !strncmp(tts_voice, "kindle:", 7) ? "bm_george" : tts_voice,
				.studio = call, .chose = ra_chosen});
}
