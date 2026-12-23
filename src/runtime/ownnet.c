/*
 * ownnet.c — ad-hoc Wi-Fi network helper for screens that serve a local page (e.g. Audiobooks › + › "Over the
 * Kindle's own network"). Runs hostnet.sh start PID local, as Piggyback (piggyback.c) does: no router and no DNS are
 * handed out, so a phone that joins keeps its mobile data and reaches the page by the slate's IP. One owner at a
 * time; never starts while Piggyback owns the network. Ends at ownnet_stop, when cyberslate exits, when the slate sleeps,
 * after 30 minutes (hostnet.sh's guard), or at the control center's Wi-Fi tile, which asks first (ownnet_hosted). Holds
 * the radio on via wifi_need while active.
 * Tests (the Mac): CYBERSLATE_HOSTNET (a stand-in for hostnet.sh), HOSTNET_RUN (its folder), as piggyback.c's.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "abook.h"
#include "cyberslate.h"

static AbNet st;
static char owner[32];
static const char *run_dir(void) { return env_or("HOSTNET_RUN", "/var/run/hostnet"); }
static void hostnet(char *cmd, size_t n, const char *args) {
	char q[700], hp[640];
	const char *h = getenv("CYBERSLATE_HOSTNET");
	if (h) snprintf(hp, sizeof(hp), "%s", h);
	else snprintf(hp, sizeof(hp), "%s/hostnet.sh", cs_dir);
	sh_quote(q, sizeof(q), hp);
	snprintf(cmd, n, "sh %s %s", q, args);
}
static void fail(const char *why) {
	snprintf(st.why, sizeof(st.why), "%s", why);
	st.state = -1;
	logm("ownnet: %s", why);
}
static void started(int status, const char *out, void *ctx) {
	(void)ctx;
	if (st.state != 1) return;   /* (stopped meanwhile: hostnet.sh's stop waits for the start) */
	if (status == 0 && sscanf(out, "on %63s %31s %63s", st.ssid, st.psk, st.ip) == 3) {
		st.state = 2;
		logm("ownnet: up for %s: %s at %s", owner, st.ssid, st.ip);
	} else {
		char why[200];
		snprintf(why, sizeof(why), "The slate's own network didn't start: %.140s", out && out[0] ? out : "hostnet.sh failed");
		why[strcspn(why, "\n")] = 0;
		fail(why);
		wifi_need_off("ownnet");
	}
	redraw(RD_FAST);
}
static void ownnet_start(const char *who) {   /* (audiobooks_ownnet(1)) */
	if (st.state == 1 || st.state == 2) return;
	memset(&st, 0, sizeof(st));
	snprintf(owner, sizeof(owner), "%s", who);
	if (piggyback_up()) { fail("Piggyback is using the slate's own network: stop it first (Apps › Settings › Piggyback)."); return; }
	st.state = 1;
	wifi_need_on("ownnet", 1, 0);
	if (getenv("CYBERSLATE_PREVIEW")) {   /* (previews: up at once, its name and password made up) */
		st.state = 2;
		snprintf(st.ssid, sizeof(st.ssid), "CyberSlate-D3B5"), snprintf(st.psk, sizeof(st.psk), "k7Q2m9Xa"), snprintf(st.ip, sizeof(st.ip), "10.42.0.1");
		return;
	}
	char cmd[900], args[80];
	snprintf(args, sizeof(args), "start %d local 2>&1", (int)getpid());
	hostnet(cmd, sizeof(cmd), args);
	spawn(cmd, started, NULL);
	logm("ownnet: starting for %s", who);
}
static void ownnet_stop(void) {   /* (audiobooks_ownnet(0)) the slate's Wi-Fi comes back */
	int was = st.state;
	memset(&st, 0, sizeof(st));
	if (was != 1 && was != 2) return;
	wifi_need_off("ownnet");
	if (getenv("CYBERSLATE_PREVIEW")) return;
	char cmd[900];
	hostnet(cmd, sizeof(cmd), "stop ownnet > /dev/null 2>&1");
	run_bg(cmd);
	logm("ownnet: stopped (%s); the slate's Wi-Fi coming back", owner);
}
const AbNet *ownnet_state(void) {   /* (audiobooks_ownnet_state) as it is now: a network that went (a sleep, 30 min) failed */
	if (st.state == 2 && !getenv("CYBERSLATE_PREVIEW")) {
		char p[400];
		snprintf(p, sizeof(p), "%s/state", run_dir());
		if (!exists(p)) {
			fail("The slate's own network stopped (it slept, or 30 minutes went by).");
			wifi_need_off("ownnet");
		}
	}
	return &st;
}
/* The control center's Wi-Fi tile (cyberslate.h): who hosts it, as the tile says it; its End stops it and leaves the
 * state failed, so that the owner's screen says why its page is gone */
static void ownnet_end(void) {
	if (st.state != 1 && st.state != 2) return;
	ownnet_stop();
	fail("The slate's own network was ended at the control center.");
}
int ownnet_hosted(WifiOwn *o) {
	int up = ownnet_state()->state;   /* (as it is: one that went by itself is not hosted) */
	if (up != 1 && up != 2) return 0;
	int cashu = !strcmp(owner, "cashu");
	*o = (WifiOwn){.who = cashu ? "Cashu" : "Audiobooks", .end = ownnet_end};
	o->says = up == 2 ? o->who : cashu ? "Cashu\xe2\x80\xa6" : "Audiobooks\xe2\x80\xa6";
	return 1;
}
void ownnet_onoff_for(int on, const char *who) {
	if (on) ownnet_start(who && *who ? who : "audiobooks");
	else ownnet_stop();
}
void ownnet_onoff(int on) { ownnet_onoff_for(on, "audiobooks"); }
