/*
 * radio.c — CyberSlate radio modes (Boondocking / No emissions) persisted in config/radio.conf (`mode=boondocking|no-emissions`,
 * `since=EPOCH`), enforced directly by cyberslate-netd, cyberslate-btd, and Shell gates (`radio_hold_hook`).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "btstate.h"
#include "cfg.h"
#include "cyberslate.h"
#include "plat.h"
#include "ssh.h"

static const char *const WORD[] = {NULL, "Boondocking", "No emissions"};
static const char *const ID[] = {"", "boondocking", "no-emissions"};
static long mt = -2;
static int mode;
static void conf(char *p, size_t n) { cfg_path(p, n, "radio.conf"); }
int radio_mode(void) {
	char p[600], v[32] = "";
	struct stat st;
	if (!cs_home) return 0;
	conf(p, sizeof(p));
	long m = stat(p, &st) == 0 ? (long)st.st_mtime : -1;
	if (m == mt) return mode;
	mt = m;
	cfg_get(p, "mode", v, sizeof(v));
	mode = !v[0] ? RADIO_NORMAL : !strcmp(v, ID[1]) ? RADIO_BOONDOCKING : RADIO_NO_EMISSIONS;
	return mode;
}
static const char *hold(int which) {
	int m = radio_mode();
	if (!m || (which == RADIO_BT && m != RADIO_NO_EMISSIONS)) return NULL;
	return WORD[m];
}
long radio_mode_since(void) {
	char p[600];
	conf(p, sizeof(p));
	return cfg_int(p, "since", 0);
}
void radio_mode_set(int m, const char *who) {
	char p[600], t[24];
	int was = radio_mode();
	if (m == was) return;
	conf(p, sizeof(p));
	cfg_set(p, "mode", ID[m]);
	snprintf(t, sizeof(t), "%ld", (long)time(NULL));
	cfg_set(p, "since", m ? t : "");
	mt = -2;
	if (!m) {   /* (awake and in standby the radios are on: what the mode held off is asked for again) */
		logm("radio: %s off (%s): Wi-Fi%s asked for again", WORD[was], who, was == RADIO_NO_EMISSIONS ? " and Bluetooth" : "");
		wifi_retry(WORD[was]);   /* (not if the owner's own switch keeps it off) */
		if (was == RADIO_NO_EMISSIONS) bt_set(1);
		return;
	}
	logm("radio: %s on (%s): %s", WORD[m], who, m == RADIO_BOONDOCKING ? "Wi-Fi off and held off; Bluetooth as it was"
									   : "Wi-Fi and Bluetooth off and held off");
	{
		char scmd[600];
		const char *sc = ssh_ctl_script();
		snprintf(scmd, sizeof(scmd), "[ -f '%s' ] && [ -f '%s' ] && sh '%s' stop >/dev/null 2>&1",
			 awake_ssh_pidfile(), sc, sc);
		run_bg(scmd);
	}
	wifi_off(WORD[m]);
	if (m == RADIO_NO_EMISSIONS) bt_set(0);
}
void radio_init(void) { radio_hold_hook = hold; }
