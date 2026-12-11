/*
 * pyapp_media.c — Python app audio recording/playback/transcription, tone instrument, voice calls, and handoffs.
 */
#include "pyapp_internal.h"

/* ---- sound: the headset's microphone and a file's playback, for an app (2026-11-30: Journal's voice memos; the C
 * Voice Memo of 2026-11-28 did these itself) ---------------------------------------------------------------------------
 *   {"c":"record","path":P,"max":S,"clean":0|1,"wave":0|1[,"copy":P2]}   rossini-mic records (a beep in the headset once it listens) into P,
 *        opened here beneath the app's data folder, walked with no symlink followed (jail.h), its folder there
 *        already, and handed to it open (`record @FD`). It writes P as it records (2026-11-30, the user: "it should
 *        always be saving"): a power cut leaves P with all but its last 2 s. CLEAN 0: no noise cleaning. WAVE 1: how
 *        loud the voice is and its twenty bands (rossini-mic's `wave` lines, mic_wave.h: dictation's dial), told
 *        every 0.18 s while the app is in front ("what":"wave","v":[L,B0…B19], each 0–99): Journal's recording glyph.
 *        COPY P2 (2026-12-04): P as heard (levelled, not cleaned: the transcriber's), P2 the same cleaned (to listen to),
 *        opened as P is.
 *   {"c":"record_stop"}                           it ends ("done" follows at once: the file is whole; the recorder
 *        goes on for a moment, playing the end beeps and closing the headset's microphone: a new recording
 *        started meanwhile ends that first, a call waits for it, sco_session.c's lock)
 *   {"c":"play","path":P[,"keep":1]}, {"c":"play_stop"}   rossini-play plays P (a WAV, an MP3…) through the headphones.
 *        KEEP (2026-12-08, Music: "music files I'd like to … listen to"): it plays on after the app closes (its process
 *        kept up while it plays, no 30-minute cap; paused and closed: stopped after PLY_KEEP_PAUSED_MS)
 *   {"c":"transcribe","id":N,"path":P[,"times":1]}   P sent to ABVStudio's transcription (the key rossini's, on curl's
 *        stdin: never the app's); its words come as the job's answer ({"ev":"job","id":N,"status":0,"out":"…"}). TIMES
 *        (2026-12-04): the answer is the transcriber's own (mlx_audio's ndjson: a line {"text","sentences":[{"text",
 *        "start","end","tokens":[…]}]}, seconds: Parakeet's), not plain text
 * What happens is told as {"ev":"sound","kind":"record","what":"rec"|"done"|"err","v":…} (done: its seconds; err: why)
 * and {"ev":"sound","kind":"play","what":"pos"|"len"|"button"|"end"|"err","v":…} (pos: ms, once a second; len: the
 * file's length in ms, as it begins to be heard; button: a headphone button, rossini-play's numbers: 0 Play, 1 Pause,
 * 2 Stop, 3 Next, 4 Previous, only while the Kindle is awake; end: 0 it played to its end, 1 another sound or app took
 * the headphones), a text's speaking (below)
 * as {"ev":"sound","kind":"speak","what":"end"|"err","v":…}. One recorder and one player
 * for all the apps; dictation (dictate.c) has the recorder too, so not both at once. An app that ends stops its
 * recording (what was said is kept in P) and its playing. */
Helper pa_snd_mic = HELPER_INIT;
static Helper snd_ply = HELPER_INIT;
static PyApp *mic_app, *ply_app;
static int ply_keep, ply_paused, ply_heard;   /* (play's KEEP; paused by play_ctl; audio started) */
static double ply_paused_at, ply_rate = 1.0;
static char ply_path[700];
#define PLY_KEEP_PAUSED_MS (10 * 60 * 1000.0)   /* a kept player paused with its app closed: the app stopped after this */
static char mic_dest[700], mic_dest2[700];   /* (P; its cleaned copy: "" none) */
static double ply_ms;
/* No-headphones card for Python audio (play, speak, tone; ticket #224, 2026-12-10): shares player_ui.h's OutCard with
 * Audiobooks, Read Along and Pink Noise; connecting headphones automatically pops the card and resumes playback. */
enum { PA_OUT_NONE = 0, PA_OUT_PLAY, PA_OUT_SPEAK, PA_OUT_TONE };
static int pa_out_kind;
static PyApp *pa_out_app, *spk_app;
static struct { PyApp *app; char path[700]; long ms; double rate; int keep, waiting; } ply_pend;
static int pa_out_lost, pa_out_want;
static double pa_out_asked;
static const OutCard PA_OC = {
	.who = "pyapp",
	.paused = "Paused. This Kindle plays only through Bluetooth headphones.",
	.waiting = "This Kindle plays only through Bluetooth headphones. Playback starts when they connect.",
	.lost = &pa_out_lost, .want = &pa_out_want, .asked = &pa_out_asked,
};
static Screen pa_out_screen;
static int pa_ply_launch(PyApp *a, const char *p, long ms, double r, int keep);
static void snd_say(PyApp *a, const char *kind, const char *what, const char *v, int quoted) {
	char *o = NULL;
	size_t ol = 0, oc = 0;
	char h[120];
	if (!a || !pa_alive(a)) return;
	int n = snprintf(h, sizeof(h), "{\"ev\":\"sound\",\"kind\":\"%s\",\"what\":\"%s\",\"v\":", kind, what);
	json_put(&o, &ol, &oc, h, (size_t)n);
	if (quoted) json_quote(&o, &ol, &oc, v, strlen(v));
	else json_put(&o, &ol, &oc, v, strlen(v));
	json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(a, o);
	free(o);
}
static void mic_drop(PyApp *a) {   /* P (and its copy) removed (nothing was recorded into it) */
	char dd[700], name[256];
	pa_data(a->id, dd, sizeof(dd));
	int dfd = beneath_dir(dd, mic_dest, name, sizeof(name));
	if (dfd >= 0) unlinkat(dfd, name, 0), close(dfd);
	if (mic_dest2[0] && (dfd = beneath_dir(dd, mic_dest2, name, sizeof(name))) >= 0) unlinkat(dfd, name, 0), close(dfd);
}
static void mic_err(PyApp *a, const char *why) {
	char m[200];
	snprintf(m, sizeof(m), "%c%s", why[0] >= 'a' && why[0] <= 'z' ? why[0] - 32 : why[0], why + 1);
	pa_log(a, "record: %s", m);
	snd_say(a, "record", "err", m, 1);
}
/* THE RECORDER STARTED AT THE PRESS (2026-12-03, docs/proposal-headset-start.md task 3). The headset's voice button
 * opens Journal, which draws its screen and then asks for a recording: 0.13–0.16 s when it runs, 0.44–0.50 s when it
 * is started first, and only then did the call audio begin to open (1.4 s and more). So the one who hears the press
 * (cyberslate.c journal_voice_press) starts the recorder for the app at once (pyapp_record_early), into `.early.wav`
 * in the app's data folder, and the app's own request, when it comes with the same wishes, takes that recorder over:
 * the file renamed to the path it asked for (the recorder writes through its descriptor and never notices), its `rec`
 * handed on if it was already said. An early recorder nobody asks for within EARLY_MS is stopped and its file removed;
 * one that fails is cleared (the app's request then starts one as ever and gets the fault to show). */
#define EARLY_MS 5000.0
#define EARLY_NAME ".early.wav"
#define EARLY_COPY ".early-copy.wav"
static struct { int on, rec, clean, wave, copy; long max; double t0; char app[40]; } early;
static void early_path_of(char *p, size_t n, const char *name) {
	char dd[700];
	pa_data(early.app, dd, sizeof(dd));
	snprintf(p, n, "%s/%s", dd, name);
}
static void early_path(char *p, size_t n) { early_path_of(p, n, EARLY_NAME); }
void pa_early_clear(const char *why, int stop) {   /* nobody took it: its file goes, the audio is given back */	char dd[700], p[760], name[64];
	if (!early.on) return;
	early.on = 0;
	logm("pyapp %s: record: the recorder started at the press is let go (%s)", early.app, why);
	if (stop && helper_running(&pa_snd_mic)) helper_stop(&pa_snd_mic);
	pa_data(early.app, dd, sizeof(dd));
	early_path(p, sizeof(p));
	int dfd = beneath_dir(dd, p, name, sizeof(name));
	if (dfd >= 0) unlinkat(dfd, name, 0), close(dfd);
	early_path_of(p, sizeof(p), EARLY_COPY);
	if ((dfd = beneath_dir(dd, p, name, sizeof(name))) >= 0) unlinkat(dfd, name, 0), close(dfd);
	if (stop) audio_back("record");
}
static void mic_line(char *l) {
	PyApp *a = mic_app;
	if (!a && early.on) {   /* (before its app has asked: what must not be lost is kept, the rest isn't for anyone yet) */
		if (!strcmp(l, "rec")) early.rec = 1;
		else if (!strncmp(l, "err ", 4) || !strncmp(l, "done ", 5)) pa_early_clear(l, 0);
		return;
	}
	if (!a) return;
	if (!strncmp(l, "wave ", 5)) {   /* "L B0 … B19": drive d.vglyph() directly in C when drawn, else send JSON list */
		if (pa_vg_on && pa_vg_app == a) {
			if (a->visible && top() == a->screen) vglyph_wave(&pa_vg, l + 5), vglyph_frame(&pa_vg, 1);
			return;
		}
		char v[200];
		size_t k = 0;
		if (!a->visible || top() != a->screen) return;
		v[k++] = '[';
		for (const char *p = l + 5; *p; p++) {
			if (k >= sizeof(v) - 2 || !((*p >= '0' && *p <= '9') || *p == ' ')) return;
			if (*p != ' ') v[k++] = *p;
			else if (k > 1 && v[k - 1] != ',') v[k++] = ',';
		}
		if (k > 1 && v[k - 1] == ',') k--;
		v[k++] = ']', v[k] = 0;
		snd_say(a, "record", "wave", v, 0);
		return;
	}
	if (!strcmp(l, "rec")) pa_log(a, "record: listening"), snd_say(a, "record", "rec", "0", 0);
	else if (!strncmp(l, "done ", 5)) {
		mic_app = NULL;
		if (pa_vg_app == a) vglyph_reset(&pa_vg, 0);
		char v[32];
		snprintf(v, sizeof(v), "%.1f", atof(l + 5));
		pa_log(a, "record: %s s written", v);
		snd_say(a, "record", "done", v, 0);
	} else if (!strncmp(l, "err ", 4)) {
		mic_app = NULL;
		if (pa_vg_app == a) vglyph_reset(&pa_vg, 0);
		mic_drop(a), mic_err(a, l + 4);
	}
}
static void mic_poll(void) {
	if (helper_poll(&pa_snd_mic, mic_line) >= 0) return;
	if (early.on) pa_early_clear("it ended", 0);
	if (mic_app) {   /* (it ended with nothing said) */
		PyApp *a = mic_app;
		mic_app = NULL;
		mic_err(a, "the recorder stopped");   /* (what it wrote is kept: P's header says how much) */
	}
	audio_back("record");   /* (the headset's microphone closed: what was playing before plays on) */
}
static void pa_out_clear(int kind) {
	if (kind && pa_out_kind != kind) return;
	if (pa_out_kind == PA_OUT_NONE && !ply_pend.waiting && !pa_out_want && !stack_has(&pa_out_screen)) return;
	if (!kind || kind == PA_OUT_PLAY) ply_pend.waiting = 0, ply_pend.app = NULL;
	pa_out_kind = PA_OUT_NONE, pa_out_app = NULL;
	pa_out_want = 0, pa_out_asked = 0;
	if (top() == &pa_out_screen) pop();
}
static void pa_out_open(PyApp *a, int kind, int lost) {
	pa_out_kind = kind, pa_out_app = a;
	pa_out_lost = lost, pa_out_want = 1, pa_out_asked = 0;
	out_card_auto(&PA_OC);
	if (top() == &pa_out_screen) { redraw(RD_FAST); return; }
	if (redraw_pending()) redraw_now(RD_FAST);
	push(&pa_out_screen);
}
static void pa_out_check(void) {
	if (pa_out_kind == PA_OUT_NONE) return;
	PyApp *a = pa_out_app;
	if (!a || !pa_alive(a) || !stack_has(&pa_out_screen)) {
		if (pa_out_kind == PA_OUT_SPEAK && spk_app == a) spk_app = NULL, speak_stop();
		pa_out_clear(0);
		return;
	}
	if (bt_state() == 2 && top() == &pa_out_screen) {
		int k = pa_out_kind;
		pa_out_kind = PA_OUT_NONE, pa_out_app = NULL;
		pa_out_want = 0, pa_out_asked = 0;
		if (k == PA_OUT_PLAY && ply_pend.waiting) {
			char p[700];
			long ms = ply_pend.ms;
			double r = ply_pend.rate;
			int kp = ply_pend.keep;
			snprintf(p, sizeof(p), "%s", ply_pend.path);
			ply_pend.waiting = 0, ply_pend.app = NULL;
			pop();
			pa_log(a, "play: headphones connected: starting playback");
			pa_ply_launch(a, p, ms, r, kp);
		} else {
			pop();
			pa_log(a, "%s: headphones connected: resuming", k == PA_OUT_SPEAK ? "speak" : "tone");
		}
	}
}
static Rect pa_out_area(void) { return out_card_area(); }
static void pa_out_draw(void) { out_card_draw(&PA_OC); }
static void pa_out_event(const Ev *e) {
	out_card_event(&PA_OC, e);
	if (!pa_out_want && pa_out_kind != PA_OUT_NONE) {   /* (Not now, or a tap outside: card popped; tell the app) */
		int k = pa_out_kind;
		PyApp *a = pa_out_app;
		pa_out_kind = PA_OUT_NONE, pa_out_app = NULL;
		if (k == PA_OUT_PLAY) {
			ply_pend.waiting = 0, ply_pend.app = NULL;
			pa_log(a, "play: headphones card dismissed");
			snd_say(a, "play", "err", "No headphones connected", 1);
		} else if (k == PA_OUT_SPEAK) {
			if (spk_app == a) spk_app = NULL, speak_stop();
			pa_log(a, "speak: headphones card dismissed");
			snd_say(a, "speak", "err", "No headphones connected", 1);
		} else if (k == PA_OUT_TONE) {
			if (pa_tone_app == a) pa_tone_stop();
			pa_log(a, "tone: headphones card dismissed");
			snd_say(a, "tone", "err", "No headphones connected", 1);
		}
	}
}
static void pa_out_tick(void) {
	static int look = -1;
	bt_tick(3000);
	pa_out_check();
	if (top() != &pa_out_screen) { look = -1; return; }
	int l = out_card_look(&PA_OC);
	if (l != look && look >= 0 && !redraw_pending()) redraw(RD_FAST);
	look = l;
}
static Screen pa_out_screen = {
	.name = "pyapp_headphones", .draw = pa_out_draw, .event = pa_out_event,
	.overlay = 1, .area = pa_out_area, .blur = 1, .tick = pa_out_tick,
};
void pa_ply_stop(void) {
	if (helper_running(&snd_ply)) helper_stop(&snd_ply);
	ply_app = NULL, ply_ms = 0, ply_keep = ply_paused = ply_heard = 0;
	pa_out_clear(PA_OUT_PLAY);
}
static void ply_line(char *l) {
	PyApp *a = ply_app;
	int n;
	double ms;
	if (!a) return;
	if (sscanf(l, "pos %d %lf", &n, &ms) == 2) {
		ply_heard = 1;
		if ((long)(ms / 1000) != (long)(ply_ms / 1000)) {
			char v[32];
			snprintf(v, sizeof(v), "%.0f", ms);
			snd_say(a, "play", "pos", v, 0);
		}
		ply_ms = ms;
	} else if (sscanf(l, "file %d %lf", &n, &ms) == 2) {
		ply_heard = 1;
		char v[32];
		snprintf(v, sizeof(v), "%.0f", ms);
		snd_say(a, "play", "len", v, 0);
	} else if (sscanf(l, "button %d", &n) == 1) {
		/* (not while the Kindle sleeps: Audiobooks' rule of 2026-11-13, a paused player played under the sleep screen) */
		if (!rossini_awake()) { pa_log(a, "play: headphone button %d: the Kindle sleeps: nothing", n); return; }
		char v[16];
		snprintf(v, sizeof(v), "%d", n);
		pa_log(a, "play: headphone button %d", n);
		snd_say(a, "play", "button", v, 0);
	} else if (!strncmp(l, "out 1", 5)) {
		ply_heard = 1;
	} else if (!strcmp(l, "end")) pa_ply_stop(), snd_say(a, "play", "end", "0", 0);
	else if (!strcmp(l, "out 0")) {
		int lost = ply_heard;
		char p[700];
		long at_ms = (long)(ply_ms < 0 ? 0 : ply_ms);
		double r = ply_rate;
		int kp = ply_keep;
		snprintf(p, sizeof(p), "%s", ply_path);
		if (helper_running(&snd_ply)) helper_stop(&snd_ply);
		ply_app = NULL, ply_ms = 0, ply_keep = ply_paused = ply_heard = 0;
		if (a->visible && top() == a->screen && !pa_sandboxed() && bt_state() >= 0 && p[0]) {
			ply_pend.app = a;
			snprintf(ply_pend.path, sizeof(ply_pend.path), "%s", p);
			ply_pend.ms = at_ms, ply_pend.rate = r, ply_pend.keep = kp, ply_pend.waiting = 1;
			pa_log(a, "play: no headphones (%s): showing headphones card", lost ? "disconnected" : "not connected");
			snd_say(a, "play", "wait", "No headphones connected", 1);
			pa_out_open(a, PA_OUT_PLAY, lost);
		} else {
			pa_log(a, "play: no headphones");
			snd_say(a, "play", "err", "No headphones connected", 1);
		}
	} else if (!strncmp(l, "err ", 4)) pa_ply_stop(), pa_log(a, "play: %s", l), snd_say(a, "play", "err", "It can't be played", 1);
}
static void ply_poll(void) {
	if (helper_poll(&snd_ply, ply_line) < 0 && ply_app) {
		PyApp *a = ply_app;
		ply_app = NULL;
		snd_say(a, "play", "end", "0", 0);
	}
}
static int snd_path_of(PyApp *a, const char *l, const jtok *t, const char *key, char *p, size_t n, int must_exist) {   /* its KEY: a path in its folder */
	int pi = json_get(l, t, 0, key);
	char dd[700];
	p[0] = 0;
	if (pi >= 0) json_str(l, t, pi, p, n);
	if (!p[0] || !pa_in_data(a, p) || strchr(p, '\'')) return 0;
	if (!must_exist) return 1;
	struct stat st;
	pa_data(a->id, dd, sizeof(dd));
	int fd = open_beneath(dd, p, O_RDONLY | O_NONBLOCK, 0), ok = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode);
	if (fd >= 0) close(fd);
	return ok;
}
static int snd_path(PyApp *a, const char *l, const jtok *t, char *p, size_t n, int must_exist) { return snd_path_of(a, l, t, "path", p, n, must_exist); }
void pa_ply_stop(void);int pyapp_record_early(const char *app, long max_s, int clean, int wave, int copy) {   /* (rossini.h) 1: the recorder runs, for APP to take over */
	char dd[700], p[760], maxs[24], at[16], at2[16] = "";
	if (!voice_mic_cmd || !headset_stack() || !headset_calls() || !pyapp_screen(app)) return 0;
	if (mic_app || early.on || helper_running(&pa_snd_mic) || dictate_state() > 0 || call_busy()) return 0;
	snprintf(early.app, sizeof(early.app), "%s", app);
	pa_data(app, dd, sizeof(dd));
	mkdir(dd, 0777);
	early_path(p, sizeof(p));
	int fd = open_beneath(dd, p, O_RDWR | O_CREAT | O_TRUNC, 0644), fd2 = -1;
	if (fd >= 0 && fd < 3) { int f2 = fcntl(fd, F_DUPFD_CLOEXEC, 3); close(fd), fd = f2; }
	if (fd < 0) return 0;
	if (copy) {
		early_path_of(p, sizeof(p), EARLY_COPY);
		fd2 = open_beneath(dd, p, O_RDWR | O_CREAT | O_TRUNC, 0644);
		if (fd2 >= 0 && fd2 < 3) { int f2 = fcntl(fd2, F_DUPFD_CLOEXEC, 3); close(fd2), fd2 = f2; }
		if (fd2 < 0) { close(fd); return 0; }
		snprintf(at2, sizeof(at2), "@%d", fd2);
		fcntl(fd2, F_SETFD, 0);
	}
	pa_ply_stop();
	audio_quiet(app);
	snprintf(maxs, sizeof(maxs), "%ld", max_s > 0 ? max_s : 3600L);
	snprintf(at, sizeof(at), "@%d", fd);
	const char *env[5];
	int ne = 0;
	if (!clean) env[ne++] = "MIC_NO_CLEAN", env[ne++] = "1";
	if (wave) env[ne++] = "MIC_WAVE", env[ne++] = "1";
	env[ne] = NULL;
	char *const av[] = {(char *)voice_mic_cmd, "record", at, maxs, copy ? at2 : NULL, NULL};
	fcntl(fd, F_SETFD, 0);
	int ok = helper_start(&pa_snd_mic, av, ne ? env : NULL);
	close(fd);
	if (fd2 >= 0) close(fd2);
	early.on = 1, early.rec = 0, early.clean = clean != 0, early.wave = wave != 0, early.copy = copy != 0, early.max = atol(maxs), early.t0 = now_ms();
	if (!ok) { pa_early_clear("the recorder didn't start", 1); return 0; }
	helper_watch(&pa_snd_mic, mic_poll);
	logm("pyapp %s: record: started at the press (%s s at most), for the app to take over", app, maxs);
	return 1;
}
int pyapp_record_early_on(void) { return early.on; }   /* (rossini.h) one runs that no app has taken yet */
/* the app's request meets the recorder the press started: 1 taken over (A has the recording, at P), 0 there was none
 * for it (one that was for another wish is stopped first) */
static int early_take(PyApp *a, const char *p, const char *p2, long max_s, int clean, int wave) {
	char dd[700], ep[760], n1[64], n2[256];
	if (!early.on) return 0;
	if (strcmp(a->id, early.app) || max_s != early.max || clean != early.clean || wave != early.wave || (p2 != NULL) != early.copy ||
	    !helper_running(&pa_snd_mic)) {
		pa_early_clear(strcmp(a->id, early.app) ? "another app asks" : "the app asks for another kind of recording", 1);
		return 0;
	}
	pa_data(a->id, dd, sizeof(dd));
	early_path(ep, sizeof(ep));
	int d1 = beneath_dir(dd, ep, n1, sizeof(n1)), d2 = beneath_dir(dd, p, n2, sizeof(n2));
	int ok = d1 >= 0 && d2 >= 0 && renameat(d1, n1, d2, n2) == 0;
	if (d1 >= 0) close(d1);
	if (d2 >= 0) close(d2);
	if (ok && p2) {   /* (its cleaned copy too) */
		early_path_of(ep, sizeof(ep), EARLY_COPY);
		d1 = beneath_dir(dd, ep, n1, sizeof(n1)), d2 = beneath_dir(dd, p2, n2, sizeof(n2));
		ok = d1 >= 0 && d2 >= 0 && renameat(d1, n1, d2, n2) == 0;
		if (d1 >= 0) close(d1);
		if (d2 >= 0) close(d2);
	}
	if (!ok) { pa_early_clear("its file couldn't be given the app's name", 1); return 0; }
	early.on = 0;
	snprintf(mic_dest, sizeof(mic_dest), "%s", p);
	snprintf(mic_dest2, sizeof(mic_dest2), "%s", p2 ? p2 : "");
	mic_app = a;
	if (wave) vglyph_reset(&pa_vg, 400);
	pa_log(a, "record: taken over from the press (started %.0f ms earlier; %ld s at most)", now_ms() - early.t0, max_s);
	if (early.rec) pa_log(a, "record: listening"), snd_say(a, "record", "rec", "0", 0);
	return 1;
}
void pa_snd_record(PyApp *a, const char *l, const jtok *t) {	char p[700], p2[700] = "", dd[700], maxs[24], at[16], at2[16] = "";
	int mx = json_get(l, t, 0, "max"), cl = json_get(l, t, 0, "clean"), wv = json_get(l, t, 0, "wave"), cp = json_get(l, t, 0, "copy");
	if (!voice_mic_cmd) { mic_err(a, "no recorder on this Kindle"); return; }
	if (cp >= 0 && !snd_path_of(a, l, t, "copy", p2, sizeof(p2), 0)) { mic_err(a, "the copy must go in the app's data folder"); return; }
	if (early.on) {   /* (the press started one: this request takes it over, or it is stopped and this goes on as ever) */
		if (snd_path(a, l, t, p, sizeof(p), 0) &&
		    early_take(a, p, p2[0] ? p2 : NULL, mx >= 0 && json_int(l, t, mx) > 0 ? (long)json_int(l, t, mx) : 3600L,
			       !(cl >= 0 && !json_int(l, t, cl)), wv >= 0 && json_int(l, t, wv)))
			return;
		if (early.on) pa_early_clear("the app's path isn't its own", 1);
	}
	if ((mic_app && helper_running(&pa_snd_mic)) || dictate_state() > 0) { mic_err(a, "a recording is on already"); return; }
	if (!headset_stack()) { mic_err(a, "the headset mic is off (Settings: hold Bluetooth)"); return; }
	if (!snd_path(a, l, t, p, sizeof(p), 0)) { mic_err(a, "the recording must go in the app's data folder"); return; }
	pa_data(a->id, dd, sizeof(dd));
	int fd = open_beneath(dd, p, O_RDWR | O_CREAT | O_TRUNC, 0644);   /* (O_CLOEXEC: taken off for the recorder alone) */
	if (fd >= 0 && fd < 3) { int f2 = fcntl(fd, F_DUPFD_CLOEXEC, 3); close(fd), fd = f2; }   /* (0–2: the child's pipes) */
	if (fd < 0) { mic_err(a, "the recording couldn't be made in the app's folder"); return; }
	int fd2 = -1;
	if (p2[0]) {
		fd2 = open_beneath(dd, p2, O_RDWR | O_CREAT | O_TRUNC, 0644);
		if (fd2 >= 0 && fd2 < 3) { int f2 = fcntl(fd2, F_DUPFD_CLOEXEC, 3); close(fd2), fd2 = f2; }
		if (fd2 < 0) { close(fd); mic_err(a, "the copy couldn't be made in the app's folder"); return; }
		snprintf(at2, sizeof(at2), "@%d", fd2);
		fcntl(fd2, F_SETFD, 0);
	}
	pa_ply_stop();
	audio_quiet(a->id);
	snprintf(mic_dest, sizeof(mic_dest), "%s", p);
	snprintf(mic_dest2, sizeof(mic_dest2), "%s", p2);
	snprintf(maxs, sizeof(maxs), "%ld", mx >= 0 && json_int(l, t, mx) > 0 ? (long)json_int(l, t, mx) : 3600L);
	snprintf(at, sizeof(at), "@%d", fd);
	const char *env[5];
	int ne = 0;
	if (cl >= 0 && !json_int(l, t, cl)) env[ne++] = "MIC_NO_CLEAN", env[ne++] = "1";
	if (wv >= 0 && json_int(l, t, wv)) env[ne++] = "MIC_WAVE", env[ne++] = "1";
	env[ne] = NULL;
	char *const av[] = {(char *)voice_mic_cmd, "record", at, maxs, p2[0] ? at2 : NULL, NULL};
	fcntl(fd, F_SETFD, 0);
	int ok = helper_start(&pa_snd_mic, av, ne ? env : NULL);
	close(fd);
	if (fd2 >= 0) close(fd2);
	if (!ok) { mic_drop(a); mic_err(a, "the recorder didn't start"); return; }
	helper_watch(&pa_snd_mic, mic_poll);
	mic_app = a;
	if (wv >= 0 && json_int(l, t, wv)) vglyph_reset(&pa_vg, 400);
	pa_log(a, "record: started (%s s at most)", maxs);
}
static int pa_ply_launch(PyApp *a, const char *p, long ms, double r, int keep) {
	audio_claim(a->id, 0);
	if (bt_state() == 1 && headset_calls() == 1) {
		pa_log(a, "play: headphones on HFP (A2DP idle): reconnecting");
		snd_say(a, "play", "wait", "Reconnecting headphones…", 1);
	}
	char *const av[] = {(char *)voice_play_cmd, NULL};
	if (!helper_start(&snd_ply, av, NULL)) { snd_say(a, "play", "err", "The player didn't start", 1); return 0; }
	helper_watch(&snd_ply, ply_poll);
	helper_sendf(&snd_ply, "add %s", p);
	if (r >= 0.5 && r <= 4 && (r < 0.99 || r > 1.01)) helper_sendf(&snd_ply, "rate %.2f", r);
	helper_sendf(&snd_ply, "go 0 %ld", ms < 0 ? 0L : ms);
	(void)keep;
	ply_app = a, ply_ms = ms < 0 ? 0 : ms, ply_rate = r, ply_keep = 0, ply_paused = 0, ply_heard = 0;
	snprintf(ply_path, sizeof(ply_path), "%s", p);
	pa_log(a, "play: %s", p);
	return 1;
}
void pa_snd_play(PyApp *a, const char *l, const jtok *t) {	char p[700];
	PyApp *was = ply_app ? ply_app : (ply_pend.waiting ? ply_pend.app : NULL);
	pa_ply_stop();
	if (was && was != a && pa_alive(was)) snd_say(was, "play", "end", "1", 0);   /* (another app's: taken, it hears so) */
	if (!voice_play_cmd) { snd_say(a, "play", "err", "No player on this Kindle", 1); return; }
	if (mic_app || dictate_state() > 0) { snd_say(a, "play", "err", "A recording is on: stop it first", 1); return; }
	if (!snd_path(a, l, t, p, sizeof(p), 1)) { snd_say(a, "play", "err", "It isn't there to play", 1); return; }
	int at = json_get(l, t, 0, "at"), rt = json_get(l, t, 0, "rate"), kp = json_get(l, t, 0, "keep");
	long ms = at >= 0 ? (long)json_int(l, t, at) : 0;
	double r = rt >= 0 ? strtod(l + t[rt].start, NULL) : 1;
	pa_ply_launch(a, p, ms, r, kp >= 0 && json_int(l, t, kp));
}
/* {"c":"play_ctl","op":"seek"|"pause"|"resume"|"rate","v":N}: the one playing, moved (ms), paused, on again, sped (the
 * players' controls in an app: 2026-11-30, the user: "voice memo playback to use elements from our audio player so we
 * can have scrubbing, skipping, etc.") */
void pa_snd_play_ctl(PyApp *a, const char *l, const jtok *t) {	int o = json_get(l, t, 0, "op"), v = json_get(l, t, 0, "v");
	double x = v >= 0 ? strtod(l + t[v].start, NULL) : 0;
	if (ply_app != a || !helper_running(&snd_ply) || o < 0) return;
	if (json_eq(l, t, o, "seek")) helper_sendf(&snd_ply, "go 0 %ld", x < 0 ? 0L : (long)x), ply_ms = x;
	else if (json_eq(l, t, o, "pause")) helper_sendf(&snd_ply, "pause"), ply_paused = 1, ply_paused_at = now_ms();
	else if (json_eq(l, t, o, "resume")) audio_claim(a->id, AUDIO_PYAPP), helper_sendf(&snd_ply, "resume"), ply_paused = 0;
	else if (json_eq(l, t, o, "rate") && x >= 0.5 && x <= 4) helper_sendf(&snd_ply, "rate %.2f", x);
}
/* ---- the instrument (2026-12-03, the user's music app: "touch on certain spots on the screen and you get music out
 * of it"): {"c":"tone","cmd":LINE}, LINE one of rossini-tone's commands (on, off, note, loop, unloop, hush, warm: see
 * rossini_tone.c), made by slate.py's note_on, note_off, note, loop, loop_stop, hush, tone_events. Only the app in
 * front plays: rossini-tone starts at its first note (every other player lets go first: audio_quiet), and stops when
 * the app leaves the front or ends, when a recording or another player takes the audio. Its news, as
 * {"ev":"sound","kind":"tone","what":"step"|"err","v":…}: the loop's step heard now; why nothing is heard */
static Helper snd_tone = HELPER_INIT;
PyApp *pa_tone_app;
void pa_tone_stop(void) {
	if (helper_running(&snd_tone)) helper_stop(&snd_tone);
	pa_tone_app = NULL;
	pa_out_clear(PA_OUT_TONE);
}
static void tone_line(char *l) {
	PyApp *a = pa_tone_app;
	if (!a) return;
	if (!strncmp(l, "step ", 5) && l[5] >= '0' && l[5] <= '9') {
		char v[16];
		snprintf(v, sizeof(v), "%d", atoi(l + 5));
		snd_say(a, "tone", "step", v, 0);
	} else if (!strcmp(l, "out 0")) {
		if (pa_out_kind == PA_OUT_TONE && pa_out_app == a) return;
		if (a->visible && top() == a->screen && !pa_sandboxed() && bt_state() >= 0) {
			pa_log(a, "tone: no headphones: showing headphones card");
			pa_out_open(a, PA_OUT_TONE, 0);
		} else {
			pa_log(a, "tone: no headphones");
			snd_say(a, "tone", "err", "No headphones connected", 1);
		}
	} else if (!strncmp(l, "err ", 4)) pa_log(a, "tone: %s", l), snd_say(a, "tone", "err", "The instrument can't play now", 1);
}
static void tone_poll(void) {
	if (helper_poll(&snd_tone, tone_line) < 0 && pa_tone_app) {
		PyApp *a = pa_tone_app;
		pa_tone_app = NULL;
		pa_log(a, "tone: the instrument ended");
		snd_say(a, "tone", "err", "The instrument stopped", 1);
	}
}
void pa_snd_tone_cmd(PyApp *a, const char *l, const jtok *t) {	static char c[16384];
	static const char *const ok[] = {"on ", "off ", "note ", "loop ", "unloop", "hush", "warm"};
	int li = json_get(l, t, 0, "cmd"), k = 0, n;
	if (li < 0 || !json_str(l, t, li, c, sizeof(c) - 1)) return;
	for (const char *p = c; *p; p++)   /* (numbers, wave names, and the loop's : , | between them: nothing else) */
		if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || strchr(" .:,|-", *p))) return;
	while (k < 7 && strncmp(c, ok[k], strlen(ok[k]))) k++;
	if (k == 7) return;
	if (pa_tone_app != a || !helper_running(&snd_tone)) {
		if (k == 1 || k == 4 || k == 5) return;   /* (off, unloop, hush: nothing sounds) */
		if (!a->visible || top_base() != a->screen) return;   /* (only the app in front) */
		if (!tone_cmd) { snd_say(a, "tone", "err", "No instrument on this Kindle", 1); return; }
		if (mic_app || dictate_state() > 0) { snd_say(a, "tone", "err", "A recording is on: stop it first", 1); return; }
		if (call_busy()) { snd_say(a, "tone", "err", "A call is on", 1); return; }
		pa_tone_stop();
		audio_claim(a->id, 0);
		char *const av[] = {(char *)tone_cmd, NULL};
		if (!helper_start(&snd_tone, av, NULL)) { snd_say(a, "tone", "err", "The instrument didn't start", 1); return; }
		helper_watch(&snd_tone, tone_poll);
		pa_tone_app = a;
		pa_log(a, "tone: the instrument started");
	}
	n = (int)strlen(c);
	c[n++] = '\n';
	helper_send(&snd_tone, c, (size_t)n);
}
/* {"c":"hand","to":ID,"open":SCREEN,"item":{…},"keep":0|1}: something for another app, handed by the user's tap (Journal's "Add to
 * To-do", "Share with Agent": 2026-11-30). The item goes in ID's inbox (pyapp_inbox: it files it itself; no app
 * reads another's files) and ID opens at its screen SCREEN over what was in front (the app that handed it, if it was
 * over something, closes first: the new one comes over that). "chat" is the Agent: ITEM's "text" starts a new chat. */
static int word_ok(const char *s) {
	if (!*s || strlen(s) > 40) return 0;
	for (; *s; s++)
		if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '_' || *s == '-')) return 0;
	return 1;
}
/* {"c":"chat_about","file":NAME,"title":T,"key":K,"url":U,"author":A[,"start":"chat"|"voice"]} (2026-12-03, kit.ArticleScreen's Ask; the user: "Ask
 * should also pop open Agent into book chat mode with the article name shown where a book/paper would be"): the text in
 * NAME (a file at the top of its data folder: Markdown, 4 MB at most) given to the Agent as a paper is
 * (cache/books/article-HASH/: meta kind=article, paper.md, HASH from the app and K), and the Agent opened over the app
 * about it, its last chat about that article coming back. START (2026-12-04, Journal's Share with Agent): "chat" a new chat
 * about it (its options set before it begins), "voice" Voice mode about it (before Call). Not on the check's run (it has no Agent) */
void pa_chat_about(PyApp *a, const char *l, const jtok *t) {	char file[120] = "", title[300] = "", key[600] = "", url[600] = "", au[200] = "", st[16] = "", dd[700], dir[800], p[900];
	int k;
	if ((k = json_get(l, t, 0, "file")) >= 0) json_str(l, t, k, file, sizeof(file));
	if ((k = json_get(l, t, 0, "title")) >= 0) json_str(l, t, k, title, sizeof(title));
	if ((k = json_get(l, t, 0, "key")) >= 0) json_str(l, t, k, key, sizeof(key));
	if ((k = json_get(l, t, 0, "url")) >= 0) json_str(l, t, k, url, sizeof(url));
	if ((k = json_get(l, t, 0, "author")) >= 0) json_str(l, t, k, au, sizeof(au));
	if ((k = json_get(l, t, 0, "start")) >= 0) json_str(l, t, k, st, sizeof(st));
	if (pa_sandboxed() || !a->visible || !file[0] || strchr(file, '/') || !strcmp(file, "..") || !strcmp(file, ".")) { pa_log(a, "chat_about: refused (%s)", file); return; }
	pa_data(a->id, dd, sizeof(dd));
	snprintf(p, sizeof(p), "%s/%s", dd, file);
	char *md = pa_slurp_beneath(dd, p, 4 << 20);
	int words = 0;
	if (!md || !*md) { pa_log(a, "chat_about: %s unreadable", file); free(md); return; }
	for (char *c = title; *c; c++) if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
	int bad = agent_article_cache(a->id, key, title, au, url, md, dir, sizeof(dir), &words);
	free(md);
	if (bad) { pa_log(a, "chat_about: can't write %s", dir); return; }
	pa_log(a, "chat_about: %s (%d words) to the Agent%s", title, words, !strcmp(st, "voice") ? ", Voice mode" : !strcmp(st, "chat") ? ", a new chat" : "");
	if (!strcmp(st, "voice")) agent_call_open_about(dir, title[0] ? title : "Article");
	else if (!strcmp(st, "chat")) agent_article_new(dir, title[0] ? title : "Article");
	else agent_article(dir, title[0] ? title : "Article");
}
/* {"c":"chat_seed","file":NAME} (2026-12-05, Journal's Continue with Agent): NAME (a file at the top of its data folder,
 * {"user": TEXT, "answer": TEXT[, "key": K]}, 1 MB at most) as a chat in the Agent that has begun: that question and that answer,
 * the next question the user's. Optional KEY links the chat so the app can resume it later. Only from the app in front; not on the check's run */
void pa_chat_seed(PyApp *a, const char *l, const jtok *t) {	char file[120] = "", dd[700], p[900], key[160] = "", tag[220] = "";
	int k = json_get(l, t, 0, "file");
	if (k >= 0) json_str(l, t, k, file, sizeof(file));
	if (pa_sandboxed() || !a->visible || !file[0] || strchr(file, '/') || file[0] == '.') { pa_log(a, "chat_seed: refused (%s)", file); return; }
	pa_data(a->id, dd, sizeof(dd));
	snprintf(p, sizeof(p), "%s/%s", dd, file);
	char *js = pa_slurp_beneath(dd, p, 1 << 20);
	static jtok st[24];
	int n = js ? json_parse(js, strlen(js), st, 24) : -1, ui = n > 0 ? json_get(js, st, 0, "user") : -1, ai = n > 0 ? json_get(js, st, 0, "answer") : -1;
	int ki = n > 0 ? json_get(js, st, 0, "key") : -1;
	if (ki >= 0 && st[ki].type == J_STR) json_str(js, st, ki, key, sizeof(key));
	if (key[0]) snprintf(tag, sizeof(tag), "%s:%s", a->id, key);
	char *u = ui >= 0 && st[ui].type == J_STR ? json_strdup(js, st, ui) : NULL, *an = ai >= 0 && st[ai].type == J_STR ? json_strdup(js, st, ai) : NULL;
	if (u && an && *u && *an) pa_log(a, "chat_seed: a chat begun in the Agent%s%s", tag[0] ? " " : "", tag), agent_seed(u, an, tag[0] ? tag : NULL);
	else pa_log(a, "chat_seed: %s unreadable", file);
	free(u), free(an), free(js);
}
/* {"c":"chat_resume","key":K[,"name":N]}: reopen an Agent chat previously seeded with KEY by this app (omitting name = newest, "" = current, "STAMP.jsonl" = that chat) */
void pa_chat_resume(PyApp *a, const char *l, const jtok *t) {	char key[160] = "", name[40] = "", tag[220];
	int k = json_get(l, t, 0, "key"), ni = json_get(l, t, 0, "name");
	if (k >= 0) json_str(l, t, k, key, sizeof(key));
	int has_name = ni >= 0 && t[ni].type == J_STR;
	if (has_name) json_str(l, t, ni, name, sizeof(name));
	if (pa_sandboxed() || !a->visible || !key[0]) { pa_log(a, "chat_resume: refused"); return; }
	snprintf(tag, sizeof(tag), "%s:%s", a->id, key);
	if (agent_seeded_resume(tag, has_name ? name : NULL)) pa_log(a, "chat_resume: resumed (%s%s%s)", tag, has_name ? " " : "", has_name ? (name[0] ? name : "current") : "");
	else pa_log(a, "chat_resume: no chat for %s", tag);
}
void pa_hand(PyApp *a, const char *l, const jtok *t) {	int ti = json_get(l, t, 0, "to"), oi = json_get(l, t, 0, "open"), ii = json_get(l, t, 0, "item");
	char to[40] = "", op[40] = "";
	if (ti >= 0) json_str(l, t, ti, to, sizeof(to));
	if (oi >= 0) json_str(l, t, oi, op, sizeof(op));
	if (!word_ok(to) || ii < 0 || t[ii].type != J_OBJ || (op[0] && !word_ok(op)) || !strcmp(to, a->id)) { pa_log(a, "hand: refused (%s)", to); return; }
	int kp = json_get(l, t, 0, "keep");
	if (op[0] && !(kp >= 0 && json_int(l, t, kp)) && a->visible && a->over && top() == a->screen) a->over = 0, pop();   /* (it was
		over something: the new one over that. Nothing opens, or "keep": it stays, the new one over it: a chat that goes on) */
	if (!strcmp(to, "voice") || !strcmp(to, "chat")) {   /* (voice: a Voice mode call that begins with TEXT said, as
		any call of the Agent's (its tools, what it asks before it changes anything); the chat when it can't be had.
		Until 2026-12-02 there was "assistant" too, the call with tools: every call has them now) */
		int x = json_get(l, t, ii, "text");
		char *s = x >= 0 && t[x].type == J_STR ? json_strdup(l, t, x) : NULL;
		if (s && *s && strcmp(to, "chat") && agent_call_with(s)) pa_log(a, "hand: a Voice mode call");
		else if (s && *s) pa_log(a, "hand: a new chat in the Agent"), agent_start(s);
		free(s);
		return;
	}
	Screen *s = pyapp_screen(to);
	if (!s) { pa_log(a, "hand: %s isn't here", to); return; }
	char *it = strndup(l + t[ii].start, (size_t)(t[ii].end - t[ii].start));
	if (it) pyapp_inbox(to, it), free(it);
	pa_log(a, "hand: to %s%s%s", to, op[0] ? ", at " : "", op);
	if (op[0]) pyapp_push_at(s, op);
	else pyapp_sync_now(to);   /* (nothing opens: it files what it was handed now, and its sync sends it on) */
}
/* ---- a voice call, for an app (2026-11-30, docs/proposal-debate.md; the user: "an element of our C SDK that allows for
 * python apps to have voice chat functionality"): call.c's call with the app's own instructions and tools ----------
 *   {"c":"call","req":PATH}   PATH (in its data folder, read beneath it): {"instructions", "first" | "open", "model",
 *        "voice", "speed", "tools": […], "can_end": 0|1}; what is left out is Voice mode's setting. Only the app in
 *        front starts one; one call on the slate. Refused: "err" with a sentence to show, then "ended".
 *        Or {"contact": ID, "engine": E}: one of ABVStudio's full-duplex voices instead of Claude (call.h; the id
 *        and the engine are a-z, 0-9, - and _); {"c":"call_mute","v":0|1} sends silence instead of the mic.
 *   {"c":"call_say","text":T} a typed turn · {"c":"call_speed","v":F} · {"c":"call_result","id":ID,"text":T} (a
 *        tool's answer) · {"c":"call_end"} · push to talk (2026-12-04 evening, kit.CallScreen as the Agent's call):
 *        "ptt": 1 in the request, {"c":"call_ptt","v":0|1}, {"c":"call_talk"} · {"c":"call_pause"} · {"c":"call_send"}.
 *        "wave": 1 in the request: the voice's glyph, drawn where the app's frame put ["vglyph", x, y, rows, cols] and
 *        moved here from the call's `wave` lines (they never go to the app: six a second over its pipe for nothing)
 * Every line of the call comes as {"ev":"call","what":W,"v":V} (call.h's CallLine). The call ends with the app's
 * process, and when the app is closed (slate.py). */
static PyApp *call_app;
VGlyph pa_vg = {.rows = 3};   /* (the call's glyph, as the app's last frame placed it) */PyApp *pa_vg_app;int pa_vg_on;static void call_say_ev(PyApp *a, const char *what, const char *v) {
	char *o = NULL, h[80];
	size_t ol = 0, oc = 0;
	if (!pa_alive(a)) return;
	int n = snprintf(h, sizeof(h), "{\"ev\":\"call\",\"what\":\"%s\",\"v\":", what);
	json_put(&o, &ol, &oc, h, (size_t)n);
	json_quote(&o, &ol, &oc, v, strlen(v));
	json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(a, o);
	free(o);
}
static void call_line(const char *what, const char *v, void *ctx) {
	PyApp *a = ctx;
	if (call_app != a) return;
	if (!strcmp(what, "wave")) {   /* (the glyph's frame, here: nothing to the app) */
		if (pa_vg_on && pa_vg_app == a && a->visible && top() == a->screen) vglyph_wave(&pa_vg, v), vglyph_frame(&pa_vg, 1);
		return;
	}
	if (!strcmp(what, "ended")) call_app = NULL, pa_log(a, "call: ended");
	call_say_ev(a, what, v);
}
void pa_py_call(PyApp *a, const char *l, const jtok *t) {	static char rq[64 * 1024];
	static jtok rt[256];
	char req[700] = "", dd[700], why[160] = "", model[64] = "", voice[64] = "", contact[64] = "", engine[24] = "";
	int ri = json_get(l, t, 0, "req");
	if (ri >= 0) json_str(l, t, ri, req, sizeof(req));
	pa_data(a->id, dd, sizeof(dd));
	int n = req[0] && pa_in_data(a, req) ? (int)read_beneath(dd, req, rq, sizeof(rq)) : -1;
	if (n <= 0 || json_parse(rq, (size_t)n, rt, 256) <= 0) snprintf(why, sizeof(why), "The call's request couldn't be read");
	else if (!a->visible) snprintf(why, sizeof(why), "Only the app in front can start a call");
	if (why[0]) { pa_log(a, "call: refused: %s", why); call_say_ev(a, "err", why), call_say_ev(a, "ended", ""); return; }
	CallOpts o = {.owner = a->name[0] ? a->name : a->id};
	char *pr = NULL, *fi = NULL, *op = NULL, *tl = NULL;
	int k;
#define STR(key, dst) do { if ((k = json_get(rq, rt, 0, key)) >= 0 && rt[k].type == J_STR) dst = json_strdup(rq, rt, k); } while (0)
	STR("instructions", pr); STR("first", fi); STR("open", op);
#undef STR
	if ((k = json_get(rq, rt, 0, "tools")) >= 0 && rt[k].type == J_ARR) tl = strndup(rq + rt[k].start, (size_t)(rt[k].end - rt[k].start));
	if ((k = json_get(rq, rt, 0, "model")) >= 0 && rt[k].type == J_STR) json_str(rq, rt, k, model, sizeof(model));
	if ((k = json_get(rq, rt, 0, "voice")) >= 0 && rt[k].type == J_STR) json_str(rq, rt, k, voice, sizeof(voice));
	if ((k = json_get(rq, rt, 0, "speed")) >= 0 && rt[k].type == J_PRIM) o.speed = strtod(rq + rt[k].start, NULL);
	if ((k = json_get(rq, rt, 0, "can_end")) >= 0 && rt[k].type == J_PRIM) o.can_end = json_int(rq, rt, k) != 0;
	if ((k = json_get(rq, rt, 0, "wave")) >= 0 && rt[k].type == J_PRIM) o.wave = json_int(rq, rt, k) != 0;
	if ((k = json_get(rq, rt, 0, "ptt")) >= 0 && rt[k].type == J_PRIM) o.ptt = json_int(rq, rt, k) != 0;
	if ((k = json_get(rq, rt, 0, "contact")) >= 0 && rt[k].type == J_STR) json_str(rq, rt, k, contact, sizeof(contact));
	if ((k = json_get(rq, rt, 0, "engine")) >= 0 && rt[k].type == J_STR) json_str(rq, rt, k, engine, sizeof(engine));
	if (strspn(contact, "abcdefghijklmnopqrstuvwxyz0123456789-_") != strlen(contact)) contact[0] = 0;   /* (they go on a command line) */
	if (strspn(engine, "abcdefghijklmnopqrstuvwxyz0123456789-_") != strlen(engine)) engine[0] = 0;
	o.contact = contact[0] ? contact : NULL, o.engine = engine[0] ? engine : NULL;
	o.prompt = pr, o.first = fi, o.open = op, o.tools = tl;
	o.model = model[0] ? model : NULL, o.voice = voice[0] ? voice : NULL;
	call_app = a;
	if (!call_start(&o, call_line, a, why, sizeof(why))) {
		call_app = NULL;
		pa_log(a, "call: refused: %s", why);
		call_say_ev(a, "err", why), call_say_ev(a, "ended", "");
	} else pa_log(a, "call: started");
	free(pr), free(fi), free(op), free(tl);
}
void pa_py_call_ctl(PyApp *a, const char *l, const jtok *t, const char *c) {	if (call_app != a) return;
	int ti = json_get(l, t, 0, "text"), vi = json_get(l, t, 0, "v"), ii = json_get(l, t, 0, "id");
	char *s = ti >= 0 && t[ti].type == J_STR ? json_strdup(l, t, ti) : NULL, id[64] = "";
	if (ii >= 0) json_str(l, t, ii, id, sizeof(id));
	if (!strcmp(c, "call_end")) call_end();
	else if (!strcmp(c, "call_say") && s) call_say(s);
	else if (!strcmp(c, "call_speed") && vi >= 0) call_speed(strtod(l + t[vi].start, NULL));
	else if (!strcmp(c, "call_mute") && vi >= 0) call_mute(strtol(l + t[vi].start, NULL, 10) != 0);
	else if (!strcmp(c, "call_talk")) call_talk();   /* (push to talk: a finger down on the glyph, its lift, Send) */
	else if (!strcmp(c, "call_pause")) call_pause();
	else if (!strcmp(c, "call_send")) call_send();
	else if (!strcmp(c, "call_ptt") && vi >= 0) call_ptt(strtol(l + t[vi].start, NULL, 10) != 0);
	else if (!strcmp(c, "call_result") && id[0]) call_tool_result(id, s ? s : "");
	free(s);
}
void pa_snd_transcribe(PyApp *a, const char *l, const jtok *t) {	int id = json_get(l, t, 0, "id"), ti = json_get(l, t, 0, "times");
	const char *fmt = ti >= 0 && json_int(l, t, ti) ? "response_format=ndjson" : "response_format=text";   /* (ndjson: mlx_audio's own,
		the sentences and their tokens' times; its "json" is the text alone) */
	char p[700], url[320], key[220], cmd[2400];
	if (id < 0) return;
	PaJob *j = malloc(sizeof(PaJob));
	if (!j) return;
	*j = (PaJob){a, (long)json_int(l, t, id), a->jobs_gen, 0, ""};
	if (!snd_path(a, l, t, p, sizeof(p), 1)) { pa_llm_done(1, "The recording isn't there", j); return; }
	if (!transcribe_endpoint(url, sizeof(url), key, sizeof(key))) { pa_llm_done(1, "Transcripts need ABVStudio's key (llm.env)", j); return; }
	if (!wifi_online()) {   /* (no internet of the Kindle's own: through a phone's page, if one is linked: piggyback.c) */
		if (piggyback_post_file(url, key, p, fmt, pa_llm_done, j)) {
			pa_log(a, "transcribe %ld: through the phone (Piggyback)", j->id);
			for (int i = 0; i < PA_JOBS; i++)   /* (among its jobs, with no child of ours: the app is working while it is out) */
				if (!pa_jobs[i]) { pa_jobs[i] = j; break; }
		} else pa_llm_done(1, "Transcripts need Wi-Fi", j);
		memset(key, 0, sizeof(key));
		return;
	}
	/* the key in the child's environment and curl's stdin, never on a command line (ps shows those) */
	snprintf(cmd, sizeof(cmd), "printf 'Authorization: Bearer %%s\\n' \"$ST_KEY\" | curl -sS -f -m 180 -H @- "
		 "-F 'file=@%s' -F %s '%s' 2>>%s/logs/pyapp-%s.txt", p, fmt, url, kapps_home, a->id);
	setenv("ST_KEY", key, 1);
	j->pid = spawn(cmd, pa_llm_done, j);
	unsetenv("ST_KEY");
	pa_log(a, "transcribe %ld: sent", j->id);
	if (j->pid <= 0) return;   /* (llm_done comes anyway) */
	for (int i = 0; i < PA_JOBS; i++)
		if (!pa_jobs[i]) { pa_jobs[i] = j; break; }
}
/* {"c":"speak","text":T,"rate":F}, {"c":"speak_stop"} (2026-12-01, the user's Tarot: "we can use TTS if offline"): T said
 * through the headphones by the Kindle's own voice (speak.c: rossini-tts, Joanna; no network, no key), Markdown read as
 * its words, a sentence at a time, at F × her speed (0.5–3). A new text takes the place of the one being said. Every
 * other player lets go first (audio_quiet), as for "play". Only the app in front speaks. "end": all of it was said, or
 * something else took the audio; "err": why not (no headphones: nothing is kept waiting for them) */
static PyApp *vp_app;
void pa_vp_chosen(void) {
	PyApp *a = vp_app;
	vp_app = NULL;
	if (a) snd_say(a, "voice", "chose", voice_label(readaloud_voice()), 1);
}
void pa_voice_pick(PyApp *a) { vp_app = a, readaloud_pick(pa_vp_chosen); }
void pa_snd_record_stop(PyApp *a) {
	if (mic_app == a && helper_running(&pa_snd_mic)) helper_sendf(&pa_snd_mic, "stop");
	if (pa_vg_app == a) vglyph_reset(&pa_vg, 0);
}
void pa_snd_play_stop(PyApp *a) { if (ply_app == a || (ply_pend.waiting && ply_pend.app == a)) pa_ply_stop(); }
void pa_snd_speak_stop(PyApp *a) { if (spk_app == a) spk_app = NULL, speak_stop(), pa_out_clear(PA_OUT_SPEAK); }
void pa_media_tick(void) {
	if (early.on && now_ms() - early.t0 > EARLY_MS) pa_early_clear("no app asked for it in 5 s", 1);
	pa_out_check();
}
int pa_mic_is(const PyApp *a) { return mic_app == a; }
static int spk_first, spk_at;   /* (parts: the first one's speak.c id; the one last said to have started) */
static int other_audio(void) { return ab_ticking() || reader_hears_buttons() || pinknoise_hears_buttons(); }   /* (another player has the headphones) */
PyApp *pa_spk_owner;        /* the app that spoke last (till another sound takes the headphones): its next text goes on				 * in the same voice program, with no stop between; with spk_btn the headphones' Play is its */
int pa_spk_btn;
#define SPK_MARKS 64
static int spk_mk[SPK_MARKS][2], spk_nmk;   /* "marks": [part, byte offset]: "mark" PART once the voice reaches that word */
static void spk_watch(void) {   /* (speak.c's: its program said something, or ended) */
	PyApp *a = spk_app;
	if (!a) return;
	int st = speak_started();
	if (spk_first > 0 && st >= spk_first && st - spk_first != spk_at && !speak_failed()) {   /* ("at": a part begins) */
		char v[16];
		spk_at = st - spk_first;
		snprintf(v, sizeof(v), "%d", spk_at);
		snd_say(a, "speak", "at", v, 0);
	}
	int wat, wid = speak_word(&wat);
	for (int k = 0; k < spk_nmk && spk_first > 0; k++)   /* ("mark": the voice has reached a part's marked word: its page's turn) */
		if (wid - spk_first == spk_mk[k][0] && wat >= spk_mk[k][1]) {
			char v[16];
			snprintf(v, sizeof(v), "%d", spk_mk[k][0]);
			snd_say(a, "speak", "mark", v, 0);
			spk_mk[k][0] = spk_mk[--spk_nmk][0], spk_mk[k][1] = spk_mk[spk_nmk][1], k--;
		} else if (wid - spk_first > spk_mk[k][0] && wid > 0) spk_mk[k][0] = spk_mk[--spk_nmk][0], spk_mk[k][1] = spk_mk[spk_nmk][1], k--;
	if (speak_failed()) spk_app = NULL, pa_out_clear(PA_OUT_SPEAK), pa_log(a, "speak: the voice stopped"), snd_say(a, "speak", "err", "The voice stopped", 1);
	else if (speak_out() == 0) {
		if (pa_out_kind == PA_OUT_SPEAK && pa_out_app == a) return;
		if (a->visible && top() == a->screen && !pa_sandboxed() && bt_state() >= 0) {
			pa_log(a, "speak: no headphones: showing headphones card");
			snd_say(a, "speak", "wait", "No headphones connected", 1);
			pa_out_open(a, PA_OUT_SPEAK, spk_at >= 0);
		} else {
			spk_app = NULL, speak_stop();
			pa_log(a, "speak: no headphones");
			snd_say(a, "speak", "err", "No headphones connected", 1);
		}
	} else if (!speak_busy()) spk_app = NULL, pa_out_clear(PA_OUT_SPEAK), pa_log(a, "speak: said"), snd_say(a, "speak", "end", "0", 0);
}
/* "parts": [P0, P1, …] instead of a text (2026-12-03, kit.ArticleScreen: the sentence being said underlined, as Read Along
 * does): each said as one sentence, as it is (plain text), and {"what":"at","v":K} as part K begins. "voice": "chosen":
 * the Agent's read-aloud voice and speed (its ▾: the same for every reading app), RATE then unused.
 * "append": 1: the parts go after what is queued, numbered on from it, nothing stopped (the user, 2026-12-03: "TTS over
 * page boundaries seems slow and not as fluid and refined as Read Along": each page was a new text: the voice program
 * closed by audio_quiet and started again, the next page's first sentence made only once the last one had ended).
 * "marks": [[K, BYTE], …]: "mark" K once the voice says the word at BYTE of part K (a sentence that runs on to the next
 * page: the page turns there, as Read Along's does). "buttons": 1: the headphones' Play comes to the app ("button")
 * while it is the last to have spoken (pyapp_speak_button) */
void pa_snd_speak(PyApp *a, const char *l, const jtok *t) {	int ti = json_get(l, t, 0, "text"), rt = json_get(l, t, 0, "rate"), pi = json_get(l, t, 0, "parts"), vi = json_get(l, t, 0, "voice"),
	    ai = json_get(l, t, 0, "append"), mi = json_get(l, t, 0, "marks"), bi = json_get(l, t, 0, "buttons");
	char *s = ti >= 0 && t[ti].type == J_STR ? json_strdup(l, t, ti) : NULL, vv[16] = "";
	if (vi >= 0 && t[vi].type == J_STR) json_str(l, t, vi, vv, sizeof(vv));
	int parts = pi >= 0 && t[pi].type == J_ARR && t[pi].size > 0;
	if (parts && (!s || !*s)) free(s), s = strdup(" ");
	const char *why = NULL;
	if (!speak_available()) why = "No voice on this Kindle";
	else if (mic_app || dictate_state() > 0) why = "A recording is on: stop it first";
	else if (call_busy()) why = "A call is on";
	else if (!a->visible) why = "Only the app in front can speak";
	else if (!s || !*s) why = "Nothing to say";
	if (why) { pa_log(a, "speak: refused: %s", why); snd_say(a, "speak", "err", why, 1); free(s); return; }
	if (other_audio()) pa_spk_owner = NULL;   /* (a player started since: it is quieted first, as for any new sound) */
	int append = ai >= 0 && json_int(l, t, ai) && pa_spk_owner == a && spk_first > 0 && parts;
	if (pa_spk_owner == a) { if (!append && speak_busy()) speak_stop(); }   /* (its own: the new text instead, or after it) */
	else audio_claim(a->id, 0);                       /* (another app's speaking hears "end": pyapp_sound_quiet) */
	pa_spk_owner = a;
	if (bi >= 0) pa_spk_btn = (int)json_int(l, t, bi);
	double r = rt >= 0 ? strtod(l + t[rt].start, NULL) : 1;
	if (!strcmp(vv, "chosen")) readaloud_apply();
	else {
		speak_voice("kindle:joanna", NULL, NULL, NULL);   /* (the Agent sets its own again at its next answer) */
		speak_rate(r >= 0.5 && r <= 3 ? r : 1);
	}
	speak_watch(spk_watch);
	int n = 0, base = 0;
	if (append) base = speak_last_id() + 1 - spk_first;
	else spk_first = speak_last_id() + 1, spk_at = -1, spk_nmk = 0;
	for (int k = 0; mi >= 0 && t[mi].type == J_ARR && k < t[mi].size && spk_nmk < SPK_MARKS; k++) {
		int m = json_at(t, mi, k), m0 = m >= 0 ? json_at(t, m, 0) : -1, m1 = m >= 0 ? json_at(t, m, 1) : -1;
		if (m0 >= 0 && m1 >= 0) spk_mk[spk_nmk][0] = base + (int)json_int(l, t, m0), spk_mk[spk_nmk][1] = (int)json_int(l, t, m1), spk_nmk++;
	}
	if (parts) {
		for (int k = 0; k < t[pi].size; k++) {
			int x = json_at(t, pi, k);
			char *p = x >= 0 && t[x].type == J_STR ? json_strdup(l, t, x) : NULL;
			speak_say(p && *p ? p : " ", p && *p ? strlen(p) : 1), n++;   /* (an empty part still takes its number) */
			free(p);
		}
	} else {
		spk_first = 0;
		char *pl = speak_plain(s);
		size_t at = 0, b, e;
		while (pl && speak_next(pl, &at, &b, &e, 1)) speak_say(pl + b, e - b), n++;
		free(pl);
	}
	free(s);
	if (!n || speak_failed()) { spk_app = NULL; pa_log(a, "speak: the voice didn't start"); snd_say(a, "speak", "err", n ? "The voice didn't start" : "Nothing to say", 1); return; }
	spk_app = a;
	if (bt_state() == 1 && headset_calls() == 1) {
		pa_log(a, "speak: headphones on HFP (A2DP idle): reconnecting");
		snd_say(a, "speak", "wait", "Reconnecting headphones…", 1);
	}
	pa_log(a, "speak: %d sentence%s%s", n, n == 1 ? "" : "s", append ? " more" : "");
	if (speak_out() == 0) spk_watch();
}
/* (rossini.h) the headphones' Play (cyberslate.c's headphones): the app's, if it spoke last, still asks for it ("buttons")
 * and is in front: {"what":"button"}; 1 if so */
int pyapp_speak_button(int b) {
	PyApp *a = pa_spk_owner;
	if (b != 0 || !a || !pa_spk_btn || !pa_alive(a) || !a->visible || other_audio()) return 0;
	pa_log(a, "speak: the headphones' Play");
	snd_say(a, "speak", "button", "0", 0);
	return 1;
}
void pa_snd_gone(PyApp *a) {   /* the app's process ended: its recording (not kept) and its playing end */	if (mic_app == a) {
		mic_app = NULL;
		if (helper_running(&pa_snd_mic)) helper_stop(&pa_snd_mic);   /* (its SIGTERM: what it has is kept, whole) */
		pa_log(a, "record: ended with the app (what was said is kept)");
	}
	if (ply_app == a || (ply_pend.waiting && ply_pend.app == a)) pa_ply_stop();
	if (pa_tone_app == a) pa_tone_stop();
	if (spk_app == a) spk_app = NULL, speak_stop(), pa_out_clear(PA_OUT_SPEAK);
	if (pa_spk_owner == a) pa_spk_owner = NULL, pa_spk_btn = 0;
	if (call_app == a) call_app = NULL, call_end(), pa_log(a, "call: ended with the app");
}
int pyapp_sound_busy(void) { return (mic_app ? 1 : 0) | (ply_app && !ply_paused ? 2 : 0); }   /* (rossini.h; paused: nothing heard, the Kindle may sleep) */
const char *pyapp_mic_owner(void) { return mic_app ? mic_app->id : early.on ? early.app : NULL; }
void pyapp_record_stop_active(void) {
	if (mic_app) pa_snd_record_stop(mic_app);
	else if (early.on) pa_early_clear("stopped", 1);
}
int pyapp_play_hears_buttons(void) { return ply_app && helper_running(&snd_ply); }   /* (pyapp.h: rossini-play hears the headphones' buttons) */
int pa_ply_holds(const PyApp *a) {   /* no app plays audio in the background after exiting to Apps (2026-12-10) */
	(void)a;
	return 0;
}
void pa_media_leave(PyApp *a) {   /* (pa_leave) every audio app stops immediately when exiting to Apps home */
	if (pa_tone_app == a) pa_tone_stop(), pa_log(a, "tone: stopped (the app left the front)");
	if (ply_app == a || (ply_pend.waiting && ply_pend.app == a)) pa_ply_stop(), pa_log(a, "play: stopped (the app left the front)");
	if (spk_app == a) spk_app = NULL, speak_stop(), pa_out_clear(PA_OUT_SPEAK), pa_log(a, "speak: stopped (the app left the front)");
	if (pa_spk_owner == a) pa_spk_owner = NULL, pa_spk_btn = 0;
}
void pyapp_sound_quiet(void) {   /* (rossini.h: audio_quiet) the player lets go; its app hears "end" */
	PyApp *a = spk_app;
	pa_spk_owner = NULL, pa_spk_btn = 0;   /* (another sound has the headphones: their Play is that one's) */
	if (a) spk_app = NULL, speak_stop(), pa_out_clear(PA_OUT_SPEAK), snd_say(a, "speak", "end", "1", 0);   /* (an app's speaking, "end" 1: taken; speak.c's program is closed by audio_quiet) */
	if ((a = pa_tone_app)) pa_tone_stop(), pa_log(a, "tone: stopped (another sound took the headphones)"), snd_say(a, "tone", "err", "Another sound took the headphones", 1);
	a = ply_app ? ply_app : (ply_pend.waiting ? ply_pend.app : NULL);
	if (!a) { pa_out_clear(0); return; }
	pa_ply_stop();
	snd_say(a, "play", "end", "1", 0);   /* (1: taken, not over) */
}

