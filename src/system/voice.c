/*
 * voice.c — system voice/headset-mic configuration: helper paths, transcription endpoint, and
 * the Bluetooth headset-mic stack switch (Settings › hold Bluetooth).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "rossini.h"
#include "settings.h"

const char *voice_mic_cmd, *voice_play_cmd, *tone_cmd;

int transcribe_endpoint(char *url, size_t un, char *key, size_t kn) {
	abv_studio_key(key, kn);
	if (!secret_get("voice.env", "TRANSCRIBE_URL", url, un))
		snprintf(url, un, "https://api.abvstudio.net/v1/audio/transcriptions");
	return key[0] != 0 && !strchr(url, '\'');
}

/* ---- headset mic switch (Settings › hold Bluetooth) ---------------------------------------------------------------- */
enum { HOT_SET_STACK = SETTING_HOT0 };
static long conf_get(const char *file, const char *key, long def) { char p[700]; cfg_path(p, sizeof(p), file); return cfg_int(p, key, def); }
static void stack_done(int status, const char *out, void *ctx) {
	(void)ctx;
	logm("voice: btstack.sh: %d %.*s", status, (int)strcspn(out ? out : "", "\n"), out ? out : "");
	redraw(RD_FAST);
}
double voice_settings(double y) {
	y = setting_section(y, "THE HEADSET MIC");
	if (btd_active())
		return setting_switch(y, HOT_SET_STACK, "Native Bluetooth stack", "BlueKitchen BTstack (headset mic + dual audio)", 1);
	y = setting_switch(y, HOT_SET_STACK, "Headset mic", "Our own Bluetooth stack (restarts Bluetooth)", conf_get("btstack.conf", "on", 1) != 0);
	return y;
}
int voice_settings_tap(const Ev *e) {
	if (e->hot != HOT_SET_STACK) return 0;
	if (btd_active()) return 1;
	int on = conf_get("btstack.conf", "on", 1) == 0;
	char p[700], cmd[800];
	cfg_path(p, sizeof(p), "btstack.conf");
	if (cfg_seti(p, "on", on)) logm("voice: can't write %s", p);
	snprintf(cmd, sizeof(cmd), "sh '%s/btstack.sh' %s", kapps_dir, on ? "start" : "stop");
	logm("voice: headset mic %s", on ? "on" : "off");
	spawn(cmd, stack_done, NULL);
	redraw(RD_FAST);
	return 1;
}
