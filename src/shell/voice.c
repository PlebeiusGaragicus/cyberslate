/*
 * voice.c — system voice/headset-mic configuration and transcription endpoint.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "call.h"
#include "cfg.h"
#include "cyberslate.h"
#include "helper.h"
#include "pyapp.h"
#include "settings.h"

const char *voice_mic_cmd, *voice_play_cmd, *tone_cmd, *noise_cmd;

/* Single coordinator for shell-spawned programs that claim the headset microphone
 * (voice memos, early-press recording, keyboard dictation, and calls). */
int voice_mic_busy(void) {
	return (pyapp_sound_busy() & 1) || pyapp_record_early_on() || dictate_state() > 0 || call_busy();
}

int voice_mic_start(struct Helper *h, char *const av[], const char *const *env, void (*poll)(void), const char *who) {
	if (!h || !av || !av[0] || voice_mic_busy() || helper_running(h)) return 0;
	audio_quiet(who);
	if (!helper_start(h, av, env)) {
		audio_back(who);
		return 0;
	}
	if (poll) helper_watch(h, poll);
	return 1;
}

int transcribe_endpoint(char *url, size_t un, char *key, size_t kn) {
	abv_studio_key(key, kn);
	if (!secret_get("voice.env", "TRANSCRIBE_URL", url, un)) {
		char orig[220];
		abv_studio_origin(orig, sizeof(orig));
		snprintf(url, un, "%s/v1/audio/transcriptions", orig);
	}
	return key[0] != 0 && !strchr(url, '\'');
}

double voice_settings(double y) {
	y = setting_section(y, "BLUETOOTH STACK");
	return y + text_wrap(SANS, 10, MARGIN, y + 6, DW - 2 * MARGIN, 3, 0, LEFT, DARK,
			     "BlueKitchen BTstack handles dual A2DP headphones, headset mic (HFP/mSBC), keyboards, and BLE.") + 14;
}
int voice_settings_tap(const Ev *e) {
	(void)e;
	return 0;
}
