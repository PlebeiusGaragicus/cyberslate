/*
 * Wi-Fi — opened from the Wi-Fi symbol in the home screen's status bar.
 *
 * The network name, IP, signal and saved networks; airplane mode on/off;
 * reconnect. Airplane mode is Amazon's own switch (com.lab126.cmd
 * wirelessEnable), so it applies in Amazon's UI too. The Block Clock still
 * connects for a moment at its update times even in airplane mode.
 * Joining a NEW network needs a keyboard: do it once in Amazon's UI.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "apps.h"
#include "icons.h"
#include "cyberslate.h"

static struct { int radio, signal_ok; char state[32], signal[16], profiles[8], ssid[96], ip[32]; } w, shown;
static int busy, have, working;
static double asked_at, working_since;
enum { HOT_RADIO = 1, HOT_RECONNECT };

static void got(int st, const char *out, void *ctx) {
	(void)st, (void)ctx;
	busy = 0;
	char radio[8] = "", state[32] = "", sig[16] = "", prof[8] = "";
	const char *p = out;
	char line[128];
	int i = 0;
	while (*p && i < 5) {
		size_t n = strcspn(p, "\n");
		snprintf(line, sizeof(line), "%.*s", (int)(n < sizeof(line) - 1 ? n : sizeof(line) - 1), p);
		if (i == 0) snprintf(radio, sizeof(radio), "%s", line);
		if (i == 1) snprintf(state, sizeof(state), "%s", line);
		if (i == 2) snprintf(sig, sizeof(sig), "%s", line);
		if (i == 3) snprintf(prof, sizeof(prof), "%s", line);
		if (i == 4) snprintf(w.ssid, sizeof(w.ssid), "%s", line);
		p += n + (p[n] == '\n');
		i++;
	}
	if (i < 5) w.ssid[0] = 0;
	w.radio = atoi(radio) == 1;
	snprintf(w.state, sizeof(w.state), "%s", state);
	snprintf(w.signal, sizeof(w.signal), "%s", sig);
	snprintf(w.profiles, sizeof(w.profiles), "%s", prof);
	wifi_ip(w.ip, sizeof(w.ip));
	have = 1;
	int changed = memcmp(&w, &shown, sizeof(w)) != 0;
	if (working && (changed || now_ms() - working_since > 10000)) working = 0, changed = 1;
	if (changed) redraw(RD_FAST);
}
static void ask(void) {
	if (busy) return;
	asked_at = now_ms();
	if (netd_active()) {
		int r = 0, sig = 0;
		char st[32] = "", ssid[96] = "", b[256];
		if (netd_status(&r, st, sizeof(st), &sig, ssid, sizeof(ssid), NULL, 0) == 0) {
			snprintf(b, sizeof(b), "%d\n%s\n%d/5\n\n%s\n", r, st, sig, ssid);
			got(0, b, NULL);
			return;
		}
	}
	busy = 1;
	/* the SSID: wpa_cli, else wifid's currentEssid (hash-array property) */
	spawn("for p in 'cmd wirelessEnable -i' 'wifid cmState -s' 'wifid signalStrength -s' 'wifid profileCount -i'; do"
	      " set -- $p; echo \"$(lipc-get-prop $3 com.lab126.$1 $2 2>/dev/null)\"; done;"
	      "n=$(wpa_cli -i wlan0 status 2>/dev/null | sed -n 's/^ssid=//p');"
	      "[ -n \"$n\" ] || n=$(echo '{}' | lipc-hash-prop com.lab126.wifid currentEssid 2>/dev/null |"
	      " sed -n 's/^[[:space:]]*essid = \"\\(.*\\)\"$/\\1/p' | head -n 1); echo \"$n\"",
	      got, NULL);
}

static void enter(void) {
	have = working = 0;
	memset(&shown, 0, sizeof(shown));
	unsigned m = spawn_mark();
	ask();
	ui_run_since(m, 800);   /* show it once, complete, rather than "…" then the data */
}

static void draw(void) {
	clear_screen(WHITE);
	header("Wi-Fi", NULL, 0);
	int connected = have && w.radio && !strcmp(w.state, "CONNECTED");
	double cy = 210;
	round_rect(DW / 2 - 64, cy - 64, 128, 128, 30, BLACK);
	icon_wifi(DW / 2, cy + 4, 100, !have || connected || !w.radio ? 1 : 0, WHITE);
	if (have && !w.radio) {   /* airplane: strike the symbol */
		line(DW / 2 - 40, cy - 40, DW / 2 + 40, cy + 40, 9, BLACK);
		line(DW / 2 - 40, cy - 40, DW / 2 + 40, cy + 40, 5, WHITE);
	}
	const char *title, *sub;
	char subbuf[96];
	if (!have) title = "…", sub = "";
	else if (!w.radio) title = "Airplane mode", sub = "Wi-Fi is off";
	else if (connected) title = w.ssid[0] ? w.ssid : "Connected", sub = "Connected";
	else {
		title = "Not connected";
		snprintf(subbuf, sizeof(subbuf), "State: %s", w.state[0] ? w.state : "?");
		for (char *c = subbuf + 7; *c; c++) if (*c >= 'A' && *c <= 'Z') *c += 32;
		sub = subbuf;
	}
	if (working) sub = "Working…";
	text_box(SEMI, 20, MARGIN, 300, DW - 2 * MARGIN, 70, CENTRE, BLACK, title);
	text_box(SANS, 11, MARGIN, 368, DW - 2 * MARGIN, 40, CENTRE, DARK, sub);

	double py = 440;
	panel(MARGIN, py, DW - 2 * MARGIN, 3 * 56 + 24);
	char ip[40];
	snprintf(ip, sizeof(ip), "%s", have && w.ip[0] ? w.ip : "—");
	kv_row(MARGIN + 24, py + 12, DW - 2 * MARGIN - 48, "IP address", ip);
	kv_row(MARGIN + 24, py + 68, DW - 2 * MARGIN - 48, "Signal", have && w.signal[0] && connected ? w.signal : "—");
	kv_row(MARGIN + 24, py + 124, DW - 2 * MARGIN - 48, "Saved networks", have && w.profiles[0] ? w.profiles : "—");

	double by = 700;
	button(HOT_RADIO, MARGIN, by, DW - 2 * MARGIN, 96, have && !w.radio ? "Turn Wi-Fi on" : "Turn Wi-Fi off",
	       1);
	button(HOT_RECONNECT, MARGIN, by + 116, DW - 2 * MARGIN, 96, "Reconnect", 0);
	footer_note("New network? Join it once in Amazon's UI: Kindle → Settings → Wi-Fi.");
	shown = w;
}

static void event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if ((e->hot == HOT_RADIO || e->hot == HOT_RECONNECT) && wifi_mode_held() && (e->hot == HOT_RECONNECT || !w.radio)) {
		logm("wifi: on asked (the Wi-Fi screen): %s holds Wi-Fi off", wifi_mode_held());
		return;
	}
	if (e->hot == HOT_RADIO && have) {
		const char *v = w.radio ? "0" : "1";
		if (netd_active()) {
			logm("wifi: %s (cyberslate-netd)", w.radio ? "off" : "on");
			netd_cmd(w.radio ? "off" : "on", NULL, 0);
		} else {
			logm("wifi: wirelessEnable %s", v);
			lipc_set_bg("com.lab126.cmd", "wirelessEnable", v);
		}
		working = 1, working_since = now_ms();
		redraw(RD_FAST);
	} else if (e->hot == HOT_RECONNECT) {
		logm("wifi: reconnect");
		if (netd_active()) {
			netd_cmd("reconnect", NULL, 0);
		} else {
			run_bg(w.radio ? "lipc-set-prop -s com.lab126.wifid cmDisconnect '' 2>/dev/null; sleep 1; lipc-set-prop -s com.lab126.cmd ensureConnection wifi 2>/dev/null"
				       : "lipc-set-prop -i com.lab126.cmd wirelessEnable 1 2>/dev/null; sleep 2; lipc-set-prop -s com.lab126.cmd ensureConnection wifi 2>/dev/null");
		}
		working = 1, working_since = now_ms();
		redraw(RD_FAST);
	}
}

static void tick(void) {
	if (now_ms() - asked_at > (working ? 1500 : 3000)) ask();
}

Screen wifi_screen = {.name = "wifi", .enter = enter, .draw = draw, .event = event, .tick = tick};
