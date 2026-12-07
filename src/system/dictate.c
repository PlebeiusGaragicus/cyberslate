/*
 * dictate.c — dictation into whatever is being typed (2026-11-30; the user: "I also want dictation opened up
 * everywhere!"). Every text field on the CyberSlate is the toolkit's editor with its keyboard, so this is one key:
 * the keyboard's microphone (keyboard.h's kb_mic, there while a headset is connected for calls).
 *
 *   a tap:        every player lets go of the audio (audio_quiet), `rossini-mic record` starts (a beep in the headset
 *                 when its microphone is live), the key turns black;
 *   a tap again:  `stop`; the recording is written without the noise cleaning (MIC_NO_CLEAN: it would take a third of
 *                 the recording's length and changes nothing in the words), sent to ABVStudio's transcription as Voice
 *                 Memo's are (the key on curl's stdin), the key shows …;
 *   the words:    into the editor at the cursor (editor.h's ed_dictated: a space before where one is needed, one
 *                 after), if it is still open; the recording is removed.
 * It stops by itself after 2 minutes. What goes wrong is said in a toast. The recording never leaves /var/tmp but to
 * the transcriber.
 *
 * While it listens and while the words are fetched, a card is over the screen (2026-11-30 evening; the user, 13:41 and
 * 13:43: "I closed out and opened up journal. I'm now in a new journal entry, but the dictation feature was still
 * active", "I pushed the done button on the top, and it closed out … then I stopped dictation and it dumped out … we
 * need to get rid of the back button and all the top bar buttons and everything if dictation is running … some
 * special UI … you can tap here to cancel, perhaps. Or maybe a tap here to be done"): Listening…, Done and Cancel,
 * the screen blurred behind. Nothing under it can be tapped, so the text it was started in is the text the words go
 * into. Cancel: the recording stops and its words are dropped.
 *
 * Over the card, while it listens, a plate with the voice on it (2026-12-02; the user: "use the top portion blurred
 * part of the screen to have a waveform glyph that moves with the volume being picked up from the mic … I really just
 * want to show reactivity to voice and volume … I want it to look cool. When we 'clean up' the screen after hitting
 * Done we can ensure that we wipe the screen to prevent ghosting"). The glyph is the voice memo's (the same evening,
 * the user: "the glyph during voice mode is very good! Let's have dictation use the same one and get rid of the
 * circle one"): a waveform of dots, big along its middle line and smaller towards its edge, over a faint grid; the
 * round dial with forty rays that was here first is gone. It is vglyph.c's (Voice mode's call has a small one). It
 * moves by rossini-mic's
 * `wave` lines (mic_wave.h: one every 0.18 s): a line draws the glyph's box alone and refreshes it in A2, the
 * quickest frame the panel has: two levels, rough, and it leaves traces. So the box is all black and white (it lies
 * inside the white plate: on this Kindle a two-level frame turns any grey it touches black or white), a line that
 * changes no dot draws nothing, and when the listening ends, by Done, Cancel or a fault, the whole screen flashes once.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "editor.h"
#include "helper.h"
#include "rossini.h"
#include "vglyph.h"

#define D_WAV "/var/tmp/rossini-dictate.wav"
#define D_MAX_S "120"
static Helper mic = HELPER_INIT;
static int st;   /* 0 idle, 1 listening, 2 the words being fetched */
static int dropped;   /* Cancel was tapped: what comes back goes nowhere */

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
	return (voice_mic_cmd || getenv("KAPPS_HEADSET")) && headset_calls() ? 0 : -1;   /* (the env: previews) */
}
static void said(int status, const char *out, void *ctx) {
	(void)ctx;
	unlink(D_WAV);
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
	if (!transcribe_endpoint(url, sizeof(url), key, sizeof(key))) { unlink(D_WAV), set(0), toast("Dictation needs ABVStudio's key"); return; }
	if (!wifi_online()) { unlink(D_WAV), set(0), toast("Dictation needs Wi-Fi"); return; }
	/* the key in the child's environment and curl's stdin, never on a command line (ps shows those) */
	snprintf(cmd, sizeof(cmd), "printf 'Authorization: Bearer %%s\\n' \"$ST_KEY\" | curl -sS -f -m 60 -H @- "
		 "-F 'file=@" D_WAV "' -F response_format=text '%s'", url);
	setenv("ST_KEY", key, 1);
	spawn(cmd, said, NULL);
	unsetenv("ST_KEY");
	set(2);
}
void dictate_tap(void);
static void mic_line(char *l) {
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
static void mic_poll(void) {
	if (helper_poll(&mic, mic_line) >= 0) return;
	if (st == 1) set(0);   /* (the recorder ended with nothing said) */
	audio_back("dictation");   /* (the microphone closed: what was playing before plays on) */
}
static void cancel(void) {
	if (st == 1) {   /* (listening: the recorder ended; nothing is sent) */
		helper_stop(&mic);
		unlink(D_WAV);
		logm("dictate: cancelled");
		set(0);
		audio_back("dictation");
	} else if (st == 2) dropped = 1, card_gone();   /* (the words are on their way: dropped when they come) */
}
static void dc_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_DDONE) dictate_tap();
	else if (e->hot == HOT_DCANCEL) cancel();
}
/* back on top after a screen that came over it: a card whose dictation ended meanwhile goes (2026-12-02: it stayed,
 * with nothing behind it, and couldn't be closed) */
static void dc_resume(void) {
	if (!st || (st == 2 && dropped)) pop();
}
Screen dictate_screen = {.name = "dictate", .draw = dc_draw, .event = dc_event, .overlay = 1, .area = dc_area, .blur = 1,
			 .resume = dc_resume};
/* (rossini.h) dictation ends here and now, nothing typed: the power button (the user, 2026-12-02: a press while it
 * listened opened the shortcuts, a screenshot, a ticket; the dictation went on under them and its words went into the
 * ticket; back in Journal the card was stuck). The card is still on top when this is called: it goes */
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
		if (st == 1) helper_stop(&mic), unlink(D_WAV), st = 0, ed_mic_show(), audio_back("dictation");
		return;
	}
	if (st == 1) {
		helper_sendf(&mic, "stop");
		return;   /* (its `done` comes next: the key stays black till the recording is written) */
	}
	if (!voice_mic_cmd) return;
	if ((pyapp_sound_busy() & 1) || pyapp_record_early_on()) { toast("A recording is on"); return; }   /* (Journal's voice memo has the microphone) */
	audio_quiet("dictation");
	static const char *const env[] = {"MIC_NO_CLEAN", "1", "MIC_WAVE", "1", NULL};
	char *const av[] = {(char *)voice_mic_cmd, "record", D_WAV, D_MAX_S, NULL};
	if (!helper_start(&mic, av, env)) { toast("The recorder didn't start"); return; }
	helper_watch(&mic, mic_poll);
	logm("dictate: start");
	vglyph_reset(&gv, GV_OPEN);
	st = 1;
	ed_mic_show();
	push(&dictate_screen);
}
