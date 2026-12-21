/*
 * dictate.c — system-wide voice dictation into any active editor via the keyboard's microphone key (keyboard.h's
 * kb_mic, shown while a headset is connected for calls).
 *
 *   tap mic:      pauses other audio (audio_quiet), starts `cyberslate-mic record` (beeps in the headset when live),
 *                 and opens the Listening overlay;
 *   tap Done:     sends `stop`; writes the WAV without noise cleaning (MIC_NO_CLEAN: cleaning takes a third of the
 *                 recording's length without improving transcription) and posts it to ABVStudio's transcription
 *                 endpoint (API key via curl stdin);
 *   on response:  inserts the words at the editor cursor (editor.h's ed_dictated, adding surrounding spaces where
 *                 needed) if the editor is still open, and deletes the recording.
 * Stops automatically after 2 minutes. Errors show as a toast. The recording stays in /var/tmp until deleted.
 *
 * While listening and fetching, a blurred overlay card (Listening…, Done, Cancel) blocks taps on the underlying screen
 * so navigation cannot switch fields before the words arrive. Cancel stops recording and drops any pending result.
 *
 * Above the card while listening sits a white plate with the halftone dot waveform glyph (vglyph.c), driven by
 * cyberslate-mic's `wave` lines (mic_wave.h, every 0.18 s). Each update refreshes only the glyph box in A2 (fast 2-level
 * waveform): the box must sit inside the white plate because A2 turns any grey it touches black or white. Frames with
 * no changed dots are skipped, and when listening ends (Done, Cancel, or error) the whole screen flashes once to clear
 * A2 ghosting.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "call.h"
#include "os.h"
#include "editor.h"
#include "helper.h"
#include "cyberslate.h"
#include "vglyph.h"

static const char *d_wav(void) {
	static char p[256];
	if (!p[0]) snprintf(p, sizeof(p), "%s/dictate-%d.wav", cs_run_dir(), (int)getpid());
	return p;
}
#define D_MAX_S "120"
static Helper mic = HELPER_INIT;
static int st;        /* 0 idle, 1 listening, 2 the words being fetched */
static int dropped;   /* Cancel was tapped: what comes back goes nowhere */
static int via_call;  /* 1 when borrowing an active voice call's SCO link instead of running cyberslate-mic */

extern Screen dictate_screen;
#define DC_H 330.0              /* the card */
#define DC_X (MARGIN + 10)
#define DC_W (DW - 2 * DC_X)
#define DC_Y (DH - DC_H - 70)
/* ---- the voice, on its plate: a card like the one under it, the glyph (vglyph.h) in its middle, 27 units of white
 * round the box each side. A frame never lands on one still inking (this panel holds it, and has flashed black what
 * was under it): none sooner than 170 ms after the last (vglyph_frame), and the first waits GV_OPEN for the card's own
 * refresh ---- */
#define GV_OPEN 900.0
#define GV_PY 170.0
static VGlyph gv = {.rows = 8};
static void gv_draw(void) {
	gv.x = (DW - VG_W) / 2, gv.y = GV_PY + 24;
	card_frame(DC_X, GV_PY, DC_W, vglyph_h(&gv) + 48);
	vglyph_draw(&gv);
}
static void gv_line(const char *l) {   /* "L B0 … B19": the box alone, at once (a redraw on its way draws it) */
	vglyph_wave(&gv, l);
	if (st == 1 && top() == &dictate_screen) vglyph_frame(&gv, 0);
}

/* ---- the card ---- */
enum { HOT_DDONE = 1, HOT_DCANCEL };
static Rect dc_area(void) { return drect(DC_X - 4, DC_Y - 4, DC_W + 12, DC_H + 14); }
static void dc_draw(void) {
	double x = DC_X + 30, w = DC_W - 60;
	if (st == 1) gv_draw();
	card_frame(DC_X, DC_Y, DC_W, DC_H);
	text_box(BOLD, 14, x, DC_Y + 18, w, 60, CENTRE, BLACK, st == 2 ? "Getting your words\xe2\x80\xa6" : "Listening\xe2\x80\xa6");
	text_box(SANS, 9.5, x, DC_Y + 78, w, 44, CENTRE, DARK,
		 st == 2 ? "They go in at the cursor" : "Talk, then tap Done");
	if (st != 2) button(HOT_DDONE, x, DC_Y + 136, w, 92, "Done", 1);
	small_button(HOT_DCANCEL, DC_X + DC_W / 2 - 110, DC_Y + DC_H - 82, 220, 60, "Cancel", 0);
}
static void card_gone(void) { if (top() == &dictate_screen) pop(); }
static void set(int s) {
	if (s == st) return;
	int heard = st == 1;
	st = s;
	if (!s) card_gone();
	else if (top() == &dictate_screen) redraw(RD_FAST);
	if (heard) redraw(RD_FLASH);   /* (the glyph's two-level frames leave their traces: one flash takes them) */
	ed_mic_show();
}
int dictate_state(void) {
	if (st) return st;
	if (!((voice_mic_cmd || call_busy() || getenv("CYBERSLATE_HEADSET")) && headset_calls())) return -1;   /* (the env: previews) */
	return wifi_online() ? 0 : -2;   /* -2: headset present, disabled while away from Wi-Fi */
}
static void said(int status, const char *out, void *ctx) {
	(void)ctx;
	unlink(d_wav());
	int front = top() == &dictate_screen;
	set(0);   /* (the card goes first: the words are drawn into the text under it) */
	if (dropped) { dropped = 0; logm("dictate: cancelled: the words dropped"); return; }
	if (!front) { logm("dictate: another screen came over its card: the words dropped (never into that screen's text)"); return; }
	if (status || !out || !out[0]) { logm("dictate: no words came back (exit %d)", status); toast("No words came back"); return; }
	logm("dictate: %d characters", (int)strlen(out));
	if (!ed_dictated(out)) logm("dictate: nowhere to put them (the text was closed)");
}
static void fetch(void) {
	char url[320], key[220], cmd[1200];
	const char *wav = d_wav();
	if (!transcribe_endpoint(url, sizeof(url), key, sizeof(key))) { unlink(wav), set(0), toast("Dictation needs ABVStudio's key"); return; }
	if (!wifi_online()) { unlink(wav), set(0), toast("Dictation needs Wi-Fi"); return; }
	/* the key in the child's environment and curl's stdin, never on a command line (ps shows those) */
	snprintf(cmd, sizeof(cmd), "printf 'Authorization: Bearer %%s\\n' \"$ST_KEY\" | curl -sS -f -m 60 -H @- "
		 "-F 'file=@%s' -F response_format=text '%s'", wav, url);
	setenv("ST_KEY", key, 1);
	spawn(cmd, said, NULL);
	unsetenv("ST_KEY");
	set(2);
}
void dictate_tap(void);
static void mic_line_(const char *l) {
	if (!strncmp(l, "wave ", 5)) gv_line(l + 5);
	else if (!strcmp(l, "rec")) logm("dictate: listening");
	else if (!strncmp(l, "done ", 5)) { logm("dictate: %s s heard", l + 5); fetch(); }
	else if (!strncmp(l, "err ", 4)) {
		char m[160];
		logm("dictate: %s", l);
		snprintf(m, sizeof(m), "%c%s", l[4] >= 'a' && l[4] <= 'z' ? l[4] - 32 : l[4], l + 5);
		set(0);
		toast(m);
	}
}
static void mic_line(char *l) { mic_line_(l); }
static void call_mic_line(const char *l) {
	if (!strncmp(l, "done ", 5) || !strncmp(l, "err ", 4)) via_call = 0;
	mic_line_(l);
}
static void mic_poll(void) {
	if (helper_poll(&mic, mic_line) >= 0) return;
	if (st == 1) set(0);   /* (the recorder ended with nothing said) */
	audio_back("dictation");   /* (the microphone closed: what was playing before plays on) */
}
static void cancel(void) {
	if (st == 1) {   /* (listening: the recorder ended; nothing is sent) */
		int was_call = via_call;
		if (via_call) call_dictate_cancel(), via_call = 0;
		else helper_stop(&mic);
		unlink(d_wav());
		logm("dictate: cancelled");
		set(0);
		if (!was_call) audio_back("dictation");
	} else if (st == 2) dropped = 1, card_gone();   /* (the words are on their way: dropped when they come) */
}
static void dc_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_DDONE) dictate_tap();
	else if (e->hot == HOT_DCANCEL) cancel();
}
/* pop the card on resume if dictation ended while another screen covered it, so a stale card cannot stay stuck */
static void dc_resume(void) {
	if (!st || (st == 2 && dropped)) pop();
}
Screen dictate_screen = {.name = "dictate", .draw = dc_draw, .event = dc_event, .overlay = 1, .area = dc_area, .blur = 1,
			 .resume = dc_resume};
/* (cyberslate.h) abort active dictation without inserting text (e.g. on power-button press), popping the card so
 * recording cannot continue under another screen and paste into the wrong field */
void dictate_cancel(const char *why) {
	if (!st) return;
	logm("dictate: %s: it ends, nothing typed", why);
	cancel();
}
void dictate_tap(void) {
	if (st == 2) return;   /* (the words are on their way) */
	dropped = 0;
	if (st && top() != &dictate_screen) {   /* (the key of another screen's keyboard, come over the card: never its text) */
		logm("dictate: its card isn't in front: it ends, nothing typed");
		if (st == 1) {
			int was_call = via_call;
			if (via_call) call_dictate_cancel(), via_call = 0;
			else helper_stop(&mic);
			unlink(d_wav()), st = 0, ed_mic_show();
			if (!was_call) audio_back("dictation");
		}
		return;
	}
	if (st == 1) {
		if (via_call) call_dictate_stop();
		else helper_sendf(&mic, "stop");
		return;   /* (its `done` comes next: the key stays black till the recording is written) */
	}
	if (!wifi_online()) { toast("Dictation needs Wi-Fi"); return; }
	if ((pyapp_sound_busy() & 1) || pyapp_record_early_on()) { toast("A recording is on"); return; }   /* (Journal's voice memo has the microphone) */
	if (call_busy()) {
		if (!call_dictate_start(d_wav(), atoi(D_MAX_S), call_mic_line)) { toast("A call is ending"); return; }
		via_call = 1;
		logm("dictate: start");
		logm("dictate: sharing the call's microphone");
		vglyph_reset(&gv, GV_OPEN);
		st = 1;
		os_mic_sync();
		ed_mic_show();
		push(&dictate_screen);
		return;
	}
	if (!voice_mic_cmd) return;
	audio_quiet("dictation");
	static const char *const env[] = {"MIC_NO_CLEAN", "1", "MIC_WAVE", "1", NULL};
	char *const av[] = {(char *)voice_mic_cmd, "record", (char *)d_wav(), D_MAX_S, NULL};
	if (!helper_start(&mic, av, env)) { toast("The recorder didn't start"); return; }
	helper_watch(&mic, mic_poll);
	logm("dictate: start");
	vglyph_reset(&gv, GV_OPEN);
	st = 1;
	os_mic_sync();
	ed_mic_show();
	push(&dictate_screen);
}
