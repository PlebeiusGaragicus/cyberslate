/*
 * pyapp_media.c — Python app audio recording/playback/transcription, tone instrument, voice calls, and handoffs.
 */
#include "btstate.h"
#include "os.h"
#include "media_session.h"
#include "pyapp_internal.h"

/* ---- sound: headset microphone recording, file playback, and transcription for Python apps ---------------------------
 *   {"c":"record","path":P,"max":S,"clean":0|1,"wave":0|1[,"copy":P2]}   cyberslate-mic records (beeping in the headset
 *        once listening) into P, opened beneath the app's data folder with no symlinks followed (jail.h) and passed as
 *        an open descriptor (`record @FD`). Streams to disk as it records so a power cut loses at most the last ~2 s.
 *        CLEAN 0 disables noise cleaning. WAVE 1 reports level and 20 bands (cyberslate-mic `wave` lines, mic_wave.h)
 *        every 0.18 s while in front ("what":"wave","v":[L,B0…B19], each 0–99, or directly to d.vglyph()).
 *        COPY P2 writes P levelled/uncleaned (for transcription) and P2 cleaned (for listening), both opened beneath
 *        the app's data folder.
 *   {"c":"record_stop"}   stops recording ("done" follows immediately with P complete; the recorder finishes its end
 *        beeps and releases the headset mic shortly after, serialized with calls via sco_session.c's lock).
 *        "sent":1: the words go on to another program that listens next (a hand-over): the "sent" chime, no end beeps.
 *   {"c":"play","path":P[,"keep":1]}, {"c":"play_stop"}   cyberslate-play plays P (WAV, MP3, …) over Bluetooth
 *        headphones; playback stops when leaving an app (`pa_media_leave`; "keep" is ignored).
 *   {"c":"transcribe","id":N,"path":P[,"times":1]}   sends P to ABVStudio's transcription endpoint (API key passed on
 *        curl's stdin, never visible to the app) and returns the result as {"ev":"job","id":N,"status":0,"out":"…"}.
 *        TIMES 1 requests mlx_audio ndjson ({"text","sentences":[{"text","start","end","tokens":[…]}]}, seconds)
 *        instead of plain text.
 * Events: {"ev":"sound","kind":"record","what":"rec"|"done"|"err","v":…} (done: seconds),
 * {"ev":"sound","kind":"play","what":"pos"|"len"|"button"|"end"|"err","v":…} (pos: ms once/s; len: ms on start; button:
 * 0 Play, 1 Pause, 2 Stop, 3 Next, 4 Previous while awake; end: 0 finished, 1 preempted), and
 * {"ev":"sound","kind":"speak","what":"end"|"err","v":…}. One recorder and one player are shared across all apps
 * (recording is also mutually exclusive with dictation). Ending an app stops its recording (keeping P) and playback. */
Helper pa_snd_mic = HELPER_INIT;
static Helper snd_ply = HELPER_INIT;
static PyApp *mic_app, *ply_app, *pa_noise_app, *pa_bc_app;
static void pa_noise_stop(void);
static void pa_bc_stop(void);
static int mic_paused;
static int ply_keep, ply_paused, ply_heard;   /* (play's KEEP; paused by play_ctl; audio started) */
static double ply_paused_at, ply_rate = 1.0;
static char ply_path[700], ply_to[16];
#define PLY_KEEP_PAUSED_MS (10 * 60 * 1000.0)   /* a kept player paused with its app closed: the app stopped after this */
static char mic_dest[700], mic_dest2[700];   /* (P; its cleaned copy: "" none) */
static double ply_ms;
/* No-headphones card for Python audio (play, speak, tone, noise): shares player_ui.h's OutCard with Audiobooks and
 * Books; connecting headphones automatically pops the card and resumes playback. */
enum { PA_OUT_NONE = 0, PA_OUT_PLAY, PA_OUT_SPEAK, PA_OUT_TONE, PA_OUT_NOISE };
static int pa_out_kind;
static PyApp *pa_out_app, *spk_app;
static struct { PyApp *app; char path[700]; char to[16]; long ms; double rate; int keep, waiting; } ply_pend;
static int pa_out_lost, pa_out_want;
static double pa_out_asked;
static const OutCard PA_OC = {
	.who = "pyapp",
	.paused = "Paused. This slate plays only through Bluetooth headphones.",
	.waiting = "This slate plays only through Bluetooth headphones. Playback starts when they connect.",
	.lost = &pa_out_lost, .want = &pa_out_want, .asked = &pa_out_asked,
};
static Screen pa_out_screen;
static int pa_ply_launch(PyApp *a, const char *p, long ms, double r, int keep, const char *to);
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
/* Early recording started on headset button press (pyapp_record_early, called from cyberslate.c journal_voice_press).
 * Opening Journal and drawing its first frame takes ~0.13–0.16 s warm (0.44–0.50 s cold), whereas opening SCO call
 * audio takes ≥1.4 s. Starting the recorder immediately into `.early.wav` overlaps those waits; when the app sends a
 * matching record request, early_take renames the open file to the requested path (the recorder keeps writing via its
 * fd) and forwards `rec` if already received. Unclaimed early recordings expire after EARLY_MS and are deleted; a
 * failed early start clears itself so the app's own request starts fresh and receives the error. */
#define EARLY_MS 10000.0
#define EARLY_NAME ".early.wav"
#define EARLY_COPY ".early-copy.wav"
static struct {
	int on, rec, clean, wave, copy, stream, offrecord, stream_on, stream_miss;
	long max;
	double t0;
	char app[40];
	char partial[1024];
	char finals[4][1024];
	int nfinals;
	char marks[6][24];   /* off the record's lines, in order: "off", "cut MS", "on" */
	int nmarks;
} early;
/* What goes with a recorder that acts on "off the record" (App.record's offrecord): the wish, and the clips it says
 * in the headset when asked whether it hears (device/spoken/). ENV gets up to 6 more entries; P1, P2: room for the paths. */
static int mic_offrecord_env(const char **env, int ne, char *p1, char *p2, size_t pn) {
	snprintf(p1, pn, "%s/spoken/recording.wav", cs_dir);
	snprintf(p2, pn, "%s/spoken/off-the-record.wav", cs_dir);
	env[ne++] = "MIC_OFFRECORD", env[ne++] = "1";
	env[ne++] = "MIC_SAY_REC", env[ne++] = p1;
	env[ne++] = "MIC_SAY_OFF", env[ne++] = p2;
	return ne;
}
static void mic_mark(PyApp *a, const char *l) {   /* `off`, `cut MS`, `on` told to the app */
	if (!strncmp(l, "cut ", 4)) {
		char v[32];
		snprintf(v, sizeof(v), "%ld", atol(l + 4));
		snd_say(a, "record", "cut", v, 0);
	} else {
		pa_log(a, "record: %s the record", l);
		snd_say(a, "record", l, "1", 0);
	}
}
static int mic_mark_is(const char *l) { return !strcmp(l, "off") || !strcmp(l, "on") || !strncmp(l, "cut ", 4); }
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
		else if (!strcmp(l, "stream_on")) early.stream_on = 1;
		else if (!strcmp(l, "stream_miss")) early.stream_miss = 1;
		else if (!strncmp(l, "partial ", 8)) snprintf(early.partial, sizeof(early.partial), "%s", l + 8);
		else if (!strncmp(l, "final ", 6) && early.nfinals < 4) snprintf(early.finals[early.nfinals++], sizeof(early.finals[0]), "%s", l + 6);
		else if (mic_mark_is(l) && early.nmarks < 6) snprintf(early.marks[early.nmarks++], sizeof(early.marks[0]), "%s", l);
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
	if (!strcmp(l, "rec")) mic_paused = 0, os_mic_sync(), pa_log(a, "record: listening"), snd_say(a, "record", "rec", "0", 0);
	else if (!strcmp(l, "paused")) {
		mic_paused = 1, os_mic_sync();
		if (pa_vg_app == a) vglyph_reset(&pa_vg, 0);
		snd_say(a, "record", "paused", "1", 0);
	} else if (!strcmp(l, "resumed")) {
		mic_paused = 0, os_mic_sync();
		if (pa_vg_app == a) vglyph_reset(&pa_vg, 400);
		snd_say(a, "record", "resumed", "1", 0);
	} else if (!strncmp(l, "partial ", 8)) snd_say(a, "record", "partial", l + 8, 1);
	else if (mic_mark_is(l)) mic_mark(a, l);
	else if (!strncmp(l, "final_words ", 12)) snd_say(a, "record", "final_words", l + 12, 1);
	else if (!strncmp(l, "final ", 6)) snd_say(a, "record", "final", l + 6, 1);
	else if (!strcmp(l, "stream_on")) snd_say(a, "record", "stream_on", "1", 0);
	else if (!strcmp(l, "stream_miss")) snd_say(a, "record", "stream_miss", "1", 0);
	else if (!strncmp(l, "play_pos ", 9)) {
		char v[32];
		snprintf(v, sizeof(v), "%ld", atol(l + 9));
		snd_say(a, "record", "play_pos", v, 0);
	} else if (!strcmp(l, "play_done")) snd_say(a, "record", "play_done", "1", 0);
	else if (!strncmp(l, "time ", 5)) {
		char v[32];
		snprintf(v, sizeof(v), "%d", atoi(l + 5));
		snd_say(a, "record", "time", v, 0);
	} else if (!strncmp(l, "done ", 5)) {
		mic_app = NULL, mic_paused = 0, os_mic_sync();
		if (pa_vg_app == a) vglyph_reset(&pa_vg, 0);
		char v[32];
		snprintf(v, sizeof(v), "%.1f", atof(l + 5));
		pa_log(a, "record: %s s written", v);
		snd_say(a, "record", "done", v, 0);
	} else if (!strncmp(l, "err ", 4)) {
		mic_app = NULL, mic_paused = 0, os_mic_sync();
		if (pa_vg_app == a) vglyph_reset(&pa_vg, 0);
		mic_drop(a), mic_err(a, l + 4);
	}
}
static void mic_poll(void) {
	if (helper_poll(&pa_snd_mic, mic_line) >= 0) return;
	if (early.on) pa_early_clear("it ended", 0);
	if (mic_app) {   /* (it ended with nothing said) */
		PyApp *a = mic_app;
		mic_app = NULL, mic_paused = 0;
		mic_err(a, "the recorder stopped");   /* (what it wrote is kept: P's header says how much) */
	}
	os_mic_sync();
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
			char p[700], to[16];
			long ms = ply_pend.ms;
			double r = ply_pend.rate;
			int kp = ply_pend.keep;
			snprintf(p, sizeof(p), "%s", ply_pend.path);
			snprintf(to, sizeof(to), "%s", ply_pend.to);
			ply_pend.waiting = 0, ply_pend.app = NULL;
			pop();
			pa_log(a, "play: headphones connected: starting playback");
			pa_ply_launch(a, p, ms, r, kp, to);
		} else {
			pop();
			pa_log(a, "%s: headphones connected: resuming", k == PA_OUT_SPEAK ? "speak" : k == PA_OUT_NOISE ? "noise" : "tone");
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
		} else if (k == PA_OUT_NOISE) {
			if (pa_noise_app == a) pa_noise_stop();
			pa_log(a, "noise: headphones card dismissed");
			snd_say(a, "noise", "err", "No headphones connected", 1);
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
static void ply_handle_button(PyApp *a, int n) {
	/* ignore headphone buttons while asleep so a paused player cannot resume under the sleep screen */
	if (!cyberslate_awake()) { pa_log(a, "play: headphone button %d: the slate sleeps: nothing", n); return; }
	char v[16];
	snprintf(v, sizeof(v), "%d", n);
	pa_log(a, "play: headphone button %d", n);
	snd_say(a, "play", "button", v, 0);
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
		ply_handle_button(a, n);
	} else if (!strncmp(l, "out 1", 5)) {
		ply_heard = 1;
	} else if (!strcmp(l, "end")) pa_ply_stop(), snd_say(a, "play", "end", "0", 0);
	else if (!strcmp(l, "out 0")) {
		int lost = ply_heard;
		char p[700], to[16];
		long at_ms = (long)(ply_ms < 0 ? 0 : ply_ms);
		double r = ply_rate;
		int kp = ply_keep;
		snprintf(p, sizeof(p), "%s", ply_path);
		snprintf(to, sizeof(to), "%s", ply_to);
		if (helper_running(&snd_ply)) helper_stop(&snd_ply);
		ply_app = NULL, ply_ms = 0, ply_keep = ply_paused = ply_heard = 0;
		if (a->visible && top() == a->screen && !pa_sandboxed() && bt_state() >= 0 && p[0]) {
			ply_pend.app = a;
			snprintf(ply_pend.path, sizeof(ply_pend.path), "%s", p);
			snprintf(ply_pend.to, sizeof(ply_pend.to), "%s", to);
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
void pa_ply_stop(void);int pyapp_record_early(const char *app, long max_s, int clean, int wave, int copy, int stream, int offrecord) {   /* (cyberslate.h) 1: the recorder runs, for APP to take over */
	char dd[700], p[760], maxs[24], at[16], at2[16] = "", say1[760], say2[760];
	if (!voice_mic_cmd || !headset_mic() || !pyapp_screen(app)) return 0;
	if (voice_mic_busy() || helper_running(&pa_snd_mic)) return 0;
	snprintf(early.app, sizeof(early.app), "%s", app);
	pa_data(app, dd, sizeof(dd));
	mkdir(dd, 0755);
	pa_own(app, dd);
	early_path(p, sizeof(p));
	int fd = open_beneath(dd, p, O_RDWR | O_CREAT | O_TRUNC, 0644), fd2 = -1;
	if (fd >= 0 && geteuid() == 0) { uid_t u = jail_uid(app); if (fchown(fd, u, u) != 0) {} }
	if (fd >= 0 && fd < 3) { int f2 = fcntl(fd, F_DUPFD_CLOEXEC, 3); close(fd), fd = f2; }
	if (fd < 0) return 0;
	if (copy) {
		early_path_of(p, sizeof(p), EARLY_COPY);
		fd2 = open_beneath(dd, p, O_RDWR | O_CREAT | O_TRUNC, 0644);
		if (fd2 >= 0 && geteuid() == 0) { uid_t u = jail_uid(app); if (fchown(fd2, u, u) != 0) {} }
		if (fd2 >= 0 && fd2 < 3) { int f2 = fcntl(fd2, F_DUPFD_CLOEXEC, 3); close(fd2), fd2 = f2; }
		if (fd2 < 0) { close(fd); return 0; }
		snprintf(at2, sizeof(at2), "@%d", fd2);
		fcntl(fd2, F_SETFD, 0);
	}
	pa_ply_stop();
	snprintf(maxs, sizeof(maxs), "%ld", max_s > 0 ? max_s : 3600L);
	snprintf(at, sizeof(at), "@%d", fd);
	const char *env[13];
	int ne = 0;
	if (!clean) env[ne++] = "MIC_NO_CLEAN", env[ne++] = "1";
	if (wave) env[ne++] = "MIC_WAVE", env[ne++] = "1";
	if (stream) env[ne++] = "MIC_STREAM", env[ne++] = "1";
	if (stream && offrecord) ne = mic_offrecord_env(env, ne, say1, say2, sizeof(say1));
	env[ne] = NULL;
	char *const av[] = {(char *)voice_mic_cmd, "record", at, maxs, copy ? at2 : NULL, NULL};
	fcntl(fd, F_SETFD, 0);
	pa_snd_mic.line_max = 1024 * 1024;
	int ok = voice_mic_start(&pa_snd_mic, av, ne ? env : NULL, mic_poll, app);
	close(fd);
	if (fd2 >= 0) close(fd2);
	early.on = 1, early.rec = 0, early.clean = clean != 0, early.wave = wave != 0, early.copy = copy != 0,
	early.stream = stream != 0, early.offrecord = stream && offrecord, early.stream_on = 0, early.stream_miss = 0, early.max = atol(maxs),
	early.t0 = now_ms(), early.partial[0] = 0, early.nfinals = 0, early.nmarks = 0;
	if (!ok) { pa_early_clear("the recorder didn't start", 0); return 0; }
	os_mic_sync();
	logm("pyapp %s: record: started at the press (%s s at most), for the app to take over", app, maxs);
	return 1;
}
int pyapp_record_early_on(void) { return early.on; }   /* (cyberslate.h) one runs that no app has taken yet */
int pyapp_mic_recording(void) { return mic_app != NULL && !mic_paused; }
/* the app's request meets the recorder the press started: 1 taken over (A has the recording, at P), 0 there was none
 * for it (one that was for another wish is stopped first) */
static int early_take(PyApp *a, const char *p, const char *p2, long max_s, int clean, int wave, int stream, int offrecord, int paused) {
	char dd[700], ep[760], n1[64], n2[256];
	if (!early.on) return 0;
	if (paused || strcmp(a->id, early.app) || max_s != early.max || clean != early.clean || wave != early.wave ||
	    stream != early.stream || offrecord != early.offrecord || (p2 != NULL) != early.copy || !helper_running(&pa_snd_mic)) {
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
	mic_app = a, mic_paused = 0, os_mic_sync();
	if (wave) vglyph_reset(&pa_vg, 400);
	pa_log(a, "record: taken over from the press (started %.0f ms earlier; %ld s at most)", now_ms() - early.t0, max_s);
	if (early.rec) pa_log(a, "record: listening"), snd_say(a, "record", "rec", "0", 0);
	if (early.stream_on) snd_say(a, "record", "stream_on", "1", 0);
	if (early.stream_miss) snd_say(a, "record", "stream_miss", "1", 0);
	for (int i = 0; i < early.nfinals; i++) snd_say(a, "record", "final", early.finals[i], 1);
	if (early.partial[0]) snd_say(a, "record", "partial", early.partial, 1);
	for (int i = 0; i < early.nmarks; i++) mic_mark(a, early.marks[i]);
	early.nfinals = 0, early.nmarks = 0, early.partial[0] = 0, early.stream_on = 0, early.stream_miss = 0;
	return 1;
}
void pa_snd_record(PyApp *a, const char *l, const jtok *t) {	char p[700], p2[700] = "", dd[700], maxs[24], at[16], at2[16] = "", say1[760], say2[760];
	int mx = json_get(l, t, 0, "max"), cl = json_get(l, t, 0, "clean"), wv = json_get(l, t, 0, "wave"), cp = json_get(l, t, 0, "copy"),
	    sl = json_get(l, t, 0, "slot"), st = json_get(l, t, 0, "stream"), ps = json_get(l, t, 0, "paused"), of = json_get(l, t, 0, "offrecord");
	int slot = sl >= 0 ? (int)json_int(l, t, sl) : 0;
	int stream = st >= 0 && json_int(l, t, st);
	int offrecord = stream && of >= 0 && json_int(l, t, of);
	int paused = ps >= 0 && json_int(l, t, ps);
	if (slot < 0 || slot > 2) slot = 0;
	if (!voice_mic_cmd) { mic_err(a, "no recorder on this slate"); return; }
	if (cp >= 0 && !snd_path_of(a, l, t, "copy", p2, sizeof(p2), 0)) { mic_err(a, "the copy must go in the app's data folder"); return; }
	if (early.on) {   /* (the press started one: this request takes it over, or it is stopped and this goes on as ever) */
		if (slot == 0 && snd_path(a, l, t, p, sizeof(p), 0) &&
		    early_take(a, p, p2[0] ? p2 : NULL, mx >= 0 && json_int(l, t, mx) > 0 ? (long)json_int(l, t, mx) : 3600L,
			       !(cl >= 0 && !json_int(l, t, cl)), wv >= 0 && json_int(l, t, wv), stream, offrecord, paused))
			return;
		if (early.on) pa_early_clear(slot ? "an explicit headset slot was requested" : "the app's path isn't its own", 1);
	}
	if (call_busy()) { mic_err(a, "a call is on"); return; }
	if (voice_mic_busy() || helper_running(&pa_snd_mic)) { mic_err(a, "a recording is on already"); return; }
	if (!headset_stack()) { mic_err(a, "the headset mic is off (Settings: hold Bluetooth)"); return; }
	if (!headset_mic()) { mic_err(a, "no microphone connected"); return; }   /* (the slate has none of its own) */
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
	snprintf(mic_dest, sizeof(mic_dest), "%s", p);
	snprintf(mic_dest2, sizeof(mic_dest2), "%s", p2);
	snprintf(maxs, sizeof(maxs), "%ld", mx >= 0 && json_int(l, t, mx) > 0 ? (long)json_int(l, t, mx) : 3600L);
	snprintf(at, sizeof(at), "@%d", fd);
	const char *env[17];
	int ne = 0;
	if (cl >= 0 && !json_int(l, t, cl)) env[ne++] = "MIC_NO_CLEAN", env[ne++] = "1";
	if (wv >= 0 && json_int(l, t, wv)) env[ne++] = "MIC_WAVE", env[ne++] = "1";
	if (stream) env[ne++] = "MIC_STREAM", env[ne++] = "1";
	if (offrecord) ne = mic_offrecord_env(env, ne, say1, say2, sizeof(say1));
	if (paused) env[ne++] = "MIC_PAUSED", env[ne++] = "1";
	if (slot == 1 || slot == 2) env[ne++] = "SCO_SLOT", env[ne++] = slot == 1 ? "1" : "2";
	env[ne] = NULL;
	char *const av[] = {(char *)voice_mic_cmd, "record", at, maxs, p2[0] ? at2 : NULL, NULL};
	fcntl(fd, F_SETFD, 0);
	pa_snd_mic.line_max = 1024 * 1024;
	int ok = voice_mic_start(&pa_snd_mic, av, ne ? env : NULL, mic_poll, a->id);
	close(fd);
	if (fd2 >= 0) close(fd2);
	if (!ok) { mic_drop(a); mic_err(a, "the recorder didn't start"); return; }
	mic_app = a, mic_paused = paused, os_mic_sync();
	if (wv >= 0 && json_int(l, t, wv)) vglyph_reset(&pa_vg, paused ? 0 : 400);
	pa_log(a, "record: started (%s s at most%s%s%s)", maxs, stream ? ", stream" : "", offrecord ? ", off the record by voice" : "", paused ? ", paused" : "");
}
static int pa_ply_launch(PyApp *a, const char *p, long ms, double r, int keep, const char *to) {
	audio_claim(a->id, NULL);
	if (bt_state() == 1 && headset_calls() == 1) {
		pa_log(a, "play: headphones on HFP (A2DP idle): reconnecting");
		snd_say(a, "play", "wait", "Reconnecting headphones…", 1);
	}
	char *const av[] = {(char *)voice_play_cmd, NULL};
	if (!helper_start(&snd_ply, av, NULL)) { snd_say(a, "play", "err", "The player didn't start", 1); return 0; }
	helper_watch(&snd_ply, ply_poll);
	helper_sendf(&snd_ply, "add %s", p);
	if (to && (!strcmp(to, "1") || !strcmp(to, "2") || !strcmp(to, "both"))) {
		helper_sendf(&snd_ply, "route %s", to);
		snprintf(ply_to, sizeof(ply_to), "%s", to);
	} else {
		ply_to[0] = 0;
	}
	if (r >= 0.5 && r <= 4 && (r < 0.99 || r > 1.01)) helper_sendf(&snd_ply, "rate %.2f", r);
	helper_sendf(&snd_ply, "go 0 %ld", ms < 0 ? 0L : ms);
	(void)keep;
	ply_app = a, ply_ms = ms < 0 ? 0 : ms, ply_rate = r, ply_keep = 0, ply_paused = 0, ply_heard = 0;
	snprintf(ply_path, sizeof(ply_path), "%s", p);
	pa_log(a, "play: %s", p);
	return 1;
}
void pa_snd_play(PyApp *a, const char *l, const jtok *t) {	char p[700], to[16] = "";
	PyApp *was = ply_app ? ply_app : (ply_pend.waiting ? ply_pend.app : NULL);
	pa_ply_stop();
	if (was && was != a && pa_alive(was)) snd_say(was, "play", "end", "1", 0);   /* (another app's: taken, it hears so) */
	if (!voice_play_cmd) { snd_say(a, "play", "err", "No player on this slate", 1); return; }
	if (mic_app || dictate_state() > 0) { snd_say(a, "play", "err", "A recording is on: stop it first", 1); return; }
	if (!snd_path(a, l, t, p, sizeof(p), 1)) { snd_say(a, "play", "err", "It isn't there to play", 1); return; }
	int at = json_get(l, t, 0, "at"), rt = json_get(l, t, 0, "rate"), kp = json_get(l, t, 0, "keep"),
	    toi = json_get(l, t, 0, "to");
	if (toi >= 0) json_str(l, t, toi, to, sizeof(to));
	long ms = at >= 0 ? (long)json_int(l, t, at) : 0;
	double r = rt >= 0 ? strtod(l + t[rt].start, NULL) : 1;
	pa_ply_launch(a, p, ms, r, kp >= 0 && json_int(l, t, kp), to);
}
/* {"c":"play_ctl","op":"seek"|"pause"|"resume"|"rate","v":N}: seek (ms), pause, resume, or change playback speed */
void pa_snd_play_ctl(PyApp *a, const char *l, const jtok *t) {	int o = json_get(l, t, 0, "op"), v = json_get(l, t, 0, "v");
	double x = v >= 0 ? strtod(l + t[v].start, NULL) : 0;
	if (ply_app != a || !helper_running(&snd_ply) || o < 0) return;
	if (json_eq(l, t, o, "seek")) helper_sendf(&snd_ply, "go 0 %ld", x < 0 ? 0L : (long)x), ply_ms = x;
	else if (json_eq(l, t, o, "pause")) helper_sendf(&snd_ply, "pause"), ply_paused = 1, ply_paused_at = now_ms();
	else if (json_eq(l, t, o, "resume")) audio_claim(a->id, &player_pyapp), helper_sendf(&snd_ply, "resume"), ply_paused = 0;
	else if (json_eq(l, t, o, "rate") && x >= 0.5 && x <= 4) helper_sendf(&snd_ply, "rate %.2f", x);
}
/* ---- tone instrument: {"c":"tone","cmd":LINE}, where LINE is a cyberslate-tone command (on, off, note, loop, unloop,
 * hush, warm; see cyberslate_tone.c), emitted by slate.py's note_on/note_off/note/loop/loop_stop/hush/tone_events.
 * Only the foreground app plays: cyberslate-tone starts on its first note (preempting other players via audio_claim) and
 * stops when the app leaves the foreground, ends, or loses audio to a recording or player. Events arrive as
 * {"ev":"sound","kind":"tone","what":"step"|"err","v":…}. */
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
	static const char *const ok[] = {"on ", "off ", "note ", "loop ", "unloop", "hush", "warm", "route "};
	int li = json_get(l, t, 0, "cmd"), k = 0, n;
	if (li < 0 || !json_str(l, t, li, c, sizeof(c) - 1)) return;
	for (const char *p = c; *p; p++)   /* (numbers, wave names, and the loop's : , | between them: nothing else) */
		if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || strchr(" .:,|-", *p))) return;
	while (k < 8 && strncmp(c, ok[k], strlen(ok[k]))) k++;
	if (k == 8) return;
	if (pa_tone_app != a || !helper_running(&snd_tone)) {
		if (k == 1 || k == 4 || k == 5) return;   /* (off, unloop, hush: nothing sounds) */
		if (!a->visible || top_base() != a->screen) return;   /* (only the app in front) */
		if (!tone_cmd) { snd_say(a, "tone", "err", "No instrument on this slate", 1); return; }
		if (mic_app || dictate_state() > 0) { snd_say(a, "tone", "err", "A recording is on: stop it first", 1); return; }
		if (call_busy()) { snd_say(a, "tone", "err", "A call is on", 1); return; }
		pa_tone_stop();
		audio_claim(a->id, NULL);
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
/* ---- ambient sound mixer (cyberslate-noise): {"c":"noise","cmd":"mix …"|"gain …"|"play"|"pause"|"stop"|"click"} ---- */
static Helper snd_noise = HELPER_INIT;
static int pa_noise_playing;
static void pa_noise_stop(void) {
	if (helper_running(&snd_noise)) helper_stop(&snd_noise);
	pa_noise_app = NULL, pa_noise_playing = 0;
	pa_out_clear(PA_OUT_NOISE);
}
static void noise_line(char *l) {
	PyApp *a = pa_noise_app;
	if (!a) return;
	if (!strcmp(l, "out 0")) {
		pa_noise_playing = 0;
		snd_say(a, "noise", "out", "0", 0);
		if (pa_out_kind == PA_OUT_NOISE && pa_out_app == a) return;
		if (a->visible && top() == a->screen && !pa_sandboxed() && bt_state() >= 0) {
			pa_log(a, "noise: no headphones: showing headphones card");
			pa_out_open(a, PA_OUT_NOISE, 0);
		}
	} else if (!strcmp(l, "out 1")) {
		snd_say(a, "noise", "out", "1", 0);
	} else if (!strncmp(l, "button ", 7)) {
		media_avrcp(atoi(l + 7));
	} else if (!strcmp(l, "ready")) {
		snd_say(a, "noise", "ready", "1", 0);
	} else if (!strncmp(l, "err ", 4)) {
		pa_log(a, "noise: %s", l + 4);
		snd_say(a, "noise", "err", l + 4, 1);
	}
}
static void noise_poll(void) {
	if (helper_poll(&snd_noise, noise_line) < 0 && pa_noise_app) {
		PyApp *a = pa_noise_app;
		pa_noise_app = NULL, pa_noise_playing = 0;
		pa_log(a, "noise: cyberslate-noise ended");
		snd_say(a, "noise", "playing", "0", 0);
	}
}
void pa_snd_noise_cmd(PyApp *a, const char *l, const jtok *t) {
	static char c[512];
	static const char *const ok[] = {"mix ", "gain ", "play", "pause", "stop", "click"};
	int li = json_get(l, t, 0, "cmd"), k = 0;
	if (li < 0 || !json_str(l, t, li, c, sizeof(c) - 1)) return;
	for (const char *p = c; *p; p++)
		if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || strchr(" .:-", *p))) return;
	while (k < 6 && strncmp(c, ok[k], strlen(ok[k]))) k++;
	if (k == 6) return;
	if (k == 4) {   /* stop */
		if (pa_noise_app == a) pa_noise_stop();
		return;
	}
	if (pa_noise_app != a || !helper_running(&snd_noise)) {
		if (k == 3) return;   /* pause while stopped: nothing to do */
		if (!a->visible || top_base() != a->screen) return;
		if (!noise_cmd) { snd_say(a, "noise", "err", "No sound on this slate", 1); return; }
		if (mic_app || dictate_state() > 0) { snd_say(a, "noise", "err", "A recording is on: stop it first", 1); return; }
		if (call_busy()) { snd_say(a, "noise", "err", "A call is on", 1); return; }
		pa_noise_stop();
		audio_claim(a->id, &player_pyapp);
		char *const av[] = {(char *)noise_cmd, NULL};
		if (!helper_start(&snd_noise, av, NULL)) { snd_say(a, "noise", "err", "The sound didn't start", 1); return; }
		helper_watch(&snd_noise, noise_poll);
		pa_noise_app = a;
		pa_log(a, "noise: %s started (pid %d)", noise_cmd, (int)snd_noise.pid);
	}
	if (k == 2) {   /* play */
		audio_claim(a->id, &player_pyapp);
		pa_noise_playing = 1;
	} else if (k == 3) {   /* pause */
		pa_noise_playing = 0;
	}
	int n = (int)strlen(c);
	c[n++] = '\n';
	helper_send(&snd_noise, c, (size_t)n);
}
int pyapp_noise_playing(void) { return pa_noise_app != NULL && pa_noise_playing; }

/* ---- persistent sidecar helper (cyberslate-bitchat) & wnkit IPC bridge for core Python apps ---------------------- */
static Helper snd_bc = HELPER_INIT;
static void pa_bc_stop(void) {
	if (snd_bc.wfd >= 0) helper_sendf(&snd_bc, "quit");
	helper_release(&snd_bc);
	pa_bc_app = NULL;
}
static void bc_say(PyApp *a, const char *line, int eof, int wiped) {
	if (!a || !pa_alive(a)) return;
	char *o = NULL;
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, "{\"ev\":\"helper\",\"name\":\"bitchat\"", 31);
	if (line) json_put(&o, &ol, &oc, ",\"line\":", 8), json_quote(&o, &ol, &oc, line, strlen(line));
	if (eof) json_put(&o, &ol, &oc, ",\"eof\":1", 8);
	if (wiped) json_put(&o, &ol, &oc, ",\"wiped\":1", 10);
	json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(a, o), free(o);
}
static void bc_line(char *l) { bc_say(pa_bc_app, l, 0, 0); }
static void bc_poll(void) {
	if (helper_poll(&snd_bc, bc_line) < 0 && pa_bc_app) {
		PyApp *a = pa_bc_app;
		pa_bc_app = NULL;
		pa_log(a, "bitchat: helper ended");
		bc_say(a, NULL, 1, 0);
	}
}
static void bc_wiped(int st, const char *out, void *ctx) {
	(void)st, (void)out;
	PyApp *a = ctx;
	if (a && pa_alive(a)) bc_say(a, NULL, 0, 1);
}
static int bc_enabled(void) {
	char p[600], v[16] = "";
	cfg_path(p, sizeof(p), "messages.conf");
	return cfg_get(p, "bitchat", v, sizeof(v)) && !strcmp(v, "1");
}
void pa_helper_cmd(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed()) return;
	char name[32] = "", op[16] = "";
	int nk = json_get(l, t, 0, "name"), ok = json_get(l, t, 0, "op");
	if (nk < 0 || ok < 0) return;
	json_str(l, t, nk, name, sizeof(name));
	json_str(l, t, ok, op, sizeof(op));
	if (strcmp(name, "bitchat") != 0) return;
	if (!strcmp(op, "stop")) {
		if (pa_bc_app == a) pa_bc_stop();
		return;
	}
	if (!strcmp(op, "start")) {
		if (pa_bc_app == a && helper_running(&snd_bc)) return;
		if (!bc_enabled()) { pa_log(a, "bitchat: off in Messages' settings: no helper"); return; }
		const char *bc = os_program("bitchat", NULL);
		if (!bc) { bc_say(a, "state\tno_helper", 0, 0); return; }
		pa_bc_stop();
		char *const av[] = {(char *)bc, NULL};
		if (!helper_start(&snd_bc, av, NULL)) { bc_say(a, "state\terror", 0, 0); return; }
		helper_watch(&snd_bc, bc_poll);
		pa_bc_app = a;
		pa_log(a, "bitchat: %s started (pid %d)", bc, (int)snd_bc.pid);
		return;
	}
	if (!strcmp(op, "send")) {
		if (pa_bc_app != a || snd_bc.wfd < 0) return;
		int lk = json_get(l, t, 0, "line");
		if (lk < 0 || t[lk].type != J_STR) return;
		char line[2400];
		json_str(l, t, lk, line, sizeof(line) - 1);
		size_t n = strlen(line);
		line[n++] = '\n';
		helper_send(&snd_bc, line, n);
		return;
	}
	if (!strcmp(op, "wipe")) {
		if (pa_bc_app == a) pa_bc_stop();
		const char *bc = os_program("bitchat", NULL);
		if (!bc) { bc_say(a, NULL, 0, 1); return; }
		char q[1200], cmd[1600];
		sh_quote(q, sizeof(q), bc);
		snprintf(cmd, sizeof(cmd), "%s -W >/dev/null 2>&1", q);
		spawn(cmd, bc_wiped, a);
	}
}

static void wn_wipe_buf(void *p, size_t n) { volatile unsigned char *v = p; while (n--) *v++ = 0; }
void pa_wnkit_cmd(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed()) return;
	char op[16] = "";
	int ok = json_get(l, t, 0, "op");
	if (ok < 0) return;
	json_str(l, t, ok, op, sizeof(op));
	const char *hold = env_or("WNKIT_HOLD", "/var/run/wnkit.hold");
	const char *run_dir = env_or("WNKIT_RUN", "/var/run/wnkit");
	const char *sh = env_or("WNKIT_SH", CS_DEFAULT_DIR "/whitenoise/wnkit.sh");
	if (!strcmp(op, "start")) {
		char me[24];
		snprintf(me, sizeof(me), "%d\n", (int)getpid());
		write_file(hold, me);
		char q[1200], cmd[1600];
		sh_quote(q, sizeof(q), sh);
		snprintf(cmd, sizeof(cmd), "[ -f %s ] && sh %s start >/dev/null 2>&1", q, q);
		run_bg(cmd);
	} else if (!strcmp(op, "stop")) {
		unlink(hold);
	} else if (!strcmp(op, "cmd")) {
		int lk = json_get(l, t, 0, "line");
		if (lk < 0 || t[lk].type != J_STR) return;
		char line[4096], fifo[600];
		json_str(l, t, lk, line, sizeof(line) - 1);
		size_t n = strlen(line);
		line[n++] = '\n';
		snprintf(fifo, sizeof(fifo), "%s/cmd", run_dir);
		int fd = open(fifo, O_WRONLY | O_NONBLOCK);
		if (fd >= 0) {
			if (write(fd, line, n) != (ssize_t)n) {}
			close(fd);
		}
		wn_wipe_buf(line, sizeof(line));
	}
}
/* {"c":"hand","to":ID,"open":SCREEN,"item":{…},"keep":0|1}: hand an item to another app (e.g. Journal's "Add to To-do"
 * or "Share with Agent"). Drops the item into ID's inbox (pyapp_inbox; apps never read each other's files) and opens
 * ID at SCREEN over the current app (closing the sender first if it was itself an overlay, unless "keep" is set).
 * "chat"/"voice" hand ITEM's "text" to the Agent. */
static int word_ok(const char *s) {
	if (!*s || strlen(s) > 40) return 0;
	for (; *s; s++)
		if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '_' || *s == '-')) return 0;
	return 1;
}
/* {"c":"chat_about","file":NAME,"title":T,"key":K,"url":U,"author":A[,"start":"chat"|"voice"]}: a Markdown file NAME
 * (top-level in the app's data folder, ≤ 4 MB) kept as an article (cache/books/article-HASH/: meta with kind=article,
 * paper.md; HASH from the app's id and K) and Blank Slate opened over the app on a chat about it: the last one about
 * it, or with START a new one. Disabled in app-check. */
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
	int bad = chat_article_cache(a->id, key, title, au, url, md, dir, sizeof(dir), &words);
	free(md);
	if (bad) { pa_log(a, "chat_about: can't write %s", dir); return; }
	pa_log(a, "chat_about: %s (%d words) to Blank Slate%s", title, words, st[0] ? ", a new chat" : "");
	chat_about(dir, title[0] ? title : "Article", st[0] != 0);
}
/* ---- a conversation about something the user has (bookctx.h): for the app with the root grant SECRETS/grants/ID
 * "books=1" (Blank Slate). The thing is named by its folder in the Reader's cache (cache/books/NAME), never by a path. */
static int pa_books_allowed(const PyApp *a) {
	char g[800], v[16] = "";
	snprintf(g, sizeof(g), "%s/grants/%s", secrets_dir(), a->id);
	return !pa_sandboxed() && cfg_get(g, "books", v, sizeof(v)) && !strcmp(v, "1");
}
int pa_books_ok(const PyApp *a) { return pa_books_allowed(a); }
static int about_dir(const char *name, char *dir, size_t n) {   /* 1 = NAME is a folder of the cache */
	if (!name[0] || name[0] == '.' || strlen(name) > 120 || strchr(name, '/')) return 0;
	snprintf(dir, n, "%s/cache/books/%s", cs_home, name);
	char m[900];
	snprintf(m, sizeof(m), "%s/meta", dir);
	return exists(m);
}
/* the answer to "about" [[NAME…], voice, whole]: {"kind", "title", "author", "system", "tools": […], "book": NAME of the
 * book among them or "", "tokens": its size, "fits": 1 if it fits whole}; {"kind": "recording", "wait": why,
 * "running": 0|1} while a transcript among them is being made; null if one is gone or the grant isn't there */
void pa_about_json(PyApp *a, const char *l, const jtok *t, int arr, int voice, int whole, char **o, size_t *ol, size_t *oc) {
	char dirs[BOOKCTX_MAX][800], err[200], first[160] = "";
	const char *dp[BOOKCTX_MAX];
	int n = 0;
	BookCtx c;
	LlmEndpoint ep;
	memset(&ep, 0, sizeof(ep));
	for (int i = 0; arr >= 0 && t[arr].type == J_ARR && i < t[arr].size && n < BOOKCTX_MAX; i++) {
		char nm[160] = "";
		int e = json_at(t, arr, i);
		if (e >= 0) json_str(l, t, e, nm, sizeof(nm));
		if (!pa_books_allowed(a) || !about_dir(nm, dirs[n], sizeof(dirs[0]))) { pa_log(a, "about: refused (%s)", nm); json_put(o, ol, oc, "null", 4); return; }
		if (!n) snprintf(first, sizeof(first), "%s", nm);
		dp[n] = dirs[n], n++;
	}
	if (!n) { json_put(o, ol, oc, "null", 4); return; }
	for (int i = 0; i < n; i++) {   /* a transcript being made: {"wait": why} */
		char m[4096] = "", mp[900], why[100] = "", w[200];
		int pct = 0, st;
		snprintf(mp, sizeof(mp), "%s/meta", dirs[i]);
		read_file(mp, m, sizeof(m));
		if (!strstr(m, "\nkind=transcript") || (st = transcript_state(dirs[i], &pct, why, sizeof(why))) == TR_DONE) continue;
		if (st == TR_RUNNING) snprintf(w, sizeof(w), "%s %d%%", why[0] ? why : "Transcribing", pct);
		else snprintf(w, sizeof(w), "%s", st == TR_FAILED ? (why[0] ? why : "Its transcript couldn't be made") : "It has no transcript yet");
		json_put(o, ol, oc, "{\"kind\":\"recording\",\"wait\":", 27), json_quote(o, ol, oc, w, strlen(w));
		snprintf(w, sizeof(w), ",\"running\":%d}", st == TR_RUNNING);
		json_put(o, ol, oc, w, strlen(w));
		return;
	}
	llm_resolve_endpoint("", &ep, err, sizeof(err));
	if (bookctx_load_many(dp, n, cs_home, voice, whole, ep.context, &c) != 0) { json_put(o, ol, oc, "null", 4); return; }
	const char *bn = c.book[0] ? strrchr(c.book, '/') : NULL;
	long tokens = 0;
	int fits = c.book[0] && bookctx_fits(c.book, cs_home, ep.context, &tokens);
	char num[80];
	json_put(o, ol, oc, "{\"kind\":", 8), json_quote(o, ol, oc, c.kind, strlen(c.kind));
	json_put(o, ol, oc, ",\"title\":", 9), json_quote(o, ol, oc, c.title, strlen(c.title));
	json_put(o, ol, oc, ",\"author\":", 10), json_quote(o, ol, oc, c.author, strlen(c.author));
	json_put(o, ol, oc, ",\"book\":", 8), json_quote(o, ol, oc, bn ? bn + 1 : "", bn ? strlen(bn + 1) : 0);
	snprintf(num, sizeof(num), ",\"tokens\":%ld,\"fits\":%d", tokens, fits);
	json_put(o, ol, oc, num, strlen(num));
	json_put(o, ol, oc, ",\"system\":", 10), json_quote(o, ol, oc, c.system, strlen(c.system));
	char *tl = c.tools ? bookctx_tools() : NULL;
	json_put(o, ol, oc, ",\"tools\":", 9), json_put(o, ol, oc, tl ? tl : "[]", tl ? strlen(tl) : 2), json_put(o, ol, oc, "}", 1);
	pa_log(a, "about: %s%s (%s, %zu bytes told%s%s)", first, n > 1 ? " and more" : "", c.kind, strlen(c.system), voice ? ", spoken" : "", whole && !c.tools && c.book[0] ? ", the book whole" : "");
	free(tl), free(c.system);
}
/* {"c":"about_tool","id":N,"name":NAME,"tool":T,"args":JSON}: one of the book's tools (ls, read, grep, search) run in a
 * child (`cyberslate book-tool`); its answer is the tool's text */
void pa_about_tool(PyApp *a, const char *l, const jtok *t) {
	int id = json_get(l, t, 0, "id"), ni = json_get(l, t, 0, "name"), ti = json_get(l, t, 0, "tool"), ai = json_get(l, t, 0, "args");
	char name[160] = "", tool[16] = "", dir[800], qs[1100], qd[1700];
	if (id < 0 || ni < 0 || ti < 0) return;
	json_str(l, t, ni, name, sizeof(name)), json_str(l, t, ti, tool, sizeof(tool));
	PaJob *j = malloc(sizeof(PaJob));
	if (!j) return;
	*j = (PaJob){a, (long)json_int(l, t, id), a->jobs_gen, 0, ""};
	char *args = ai >= 0 && t[ai].type == J_STR ? json_strdup(l, t, ai) : NULL;
	int known = !strcmp(tool, "ls") || !strcmp(tool, "read") || !strcmp(tool, "grep") || !strcmp(tool, "search");
	if (!pa_books_allowed(a) || !known || !about_dir(name, dir, sizeof(dir)) || (args && strlen(args) > 4000)) {
		free(args);
		pa_llm_done(1, "refused", j);
		return;
	}
	size_t cn = 8000 + (args ? strlen(args) * 4 : 0);
	char *qa = malloc(cn), *cmd = malloc(cn + 3000);
	sh_quote(qs, sizeof(qs), self_exe), sh_quote(qd, sizeof(qd), dir), sh_quote(qa, cn, args ? args : "{}");
	snprintf(cmd, cn + 3000, "exec %s book-tool %s %s %s 2>>%s/logs/pyapp-%s.txt", qs, qd, tool, qa, cs_home, a->id);
	j->pid = spawn(cmd, pa_llm_done, j);
	free(args), free(qa), free(cmd);
	if (j->pid <= 0) return;   /* (llm_done comes anyway) */
	for (int i = 0; i < PA_JOBS; i++)
		if (!pa_jobs[i]) { pa_jobs[i] = j; break; }
}
/* {"c":"about_open","name":NAME[,"at":SECONDS]}: the thing itself opened: a book or a paper in the Reader over the app,
 * a recording in its player (from SECONDS; without: where it was) */
void pa_about_open(PyApp *a, const char *l, const jtok *t) {
	int ni = json_get(l, t, 0, "name"), ti = json_get(l, t, 0, "at");
	char name[160] = "", dir[800], m[4096] = "", p[900];
	if (ni >= 0) json_str(l, t, ni, name, sizeof(name));
	if (!a->visible || !pa_books_allowed(a) || !about_dir(name, dir, sizeof(dir))) { pa_log(a, "about_open: refused (%s)", name); return; }
	snprintf(p, sizeof(p), "%s/meta", dir);
	read_file(p, m, sizeof(m));
	pa_log(a, "about_open: %s", name);
	if (strstr(m, "\nkind=transcript")) os_listen_at(dir, ti >= 0 ? strtod(l + t[ti].start, NULL) : -1);
	else if (strstr(m, "\nkind=article")) toast("Open it from its app");
	else bookdirs_open_dir(dir, 1);
}
/* {"c":"chat_seed","file":NAME}: Blank Slate opened on a chat that has begun with one exchange from NAME (top-level in
 * the app's data folder, {"user": TEXT, "answer": TEXT[, "shown": TEXT, "key": K]}, ≤ 1 MB): USER what the model was
 * sent, SHOWN what its bubble says. KEY tags the chat so the app can list and reopen it (chat_resume). Foreground app
 * only; disabled in app-check. */
void pa_chat_seed(PyApp *a, const char *l, const jtok *t) {	char file[120] = "", dd[700], p[900], key[160] = "", tag[220] = "";
	int k = json_get(l, t, 0, "file");
	if (k >= 0) json_str(l, t, k, file, sizeof(file));
	if (pa_sandboxed() || !a->visible || !file[0] || strchr(file, '/') || file[0] == '.') { pa_log(a, "chat_seed: refused (%s)", file); return; }
	pa_data(a->id, dd, sizeof(dd));
	snprintf(p, sizeof(p), "%s/%s", dd, file);
	char *js = pa_slurp_beneath(dd, p, 1 << 20);
	static jtok st[24];
	int n = js ? json_parse(js, strlen(js), st, 24) : -1, ui = n > 0 ? json_get(js, st, 0, "user") : -1, ai = n > 0 ? json_get(js, st, 0, "answer") : -1;
	int ki = n > 0 ? json_get(js, st, 0, "key") : -1, si = n > 0 ? json_get(js, st, 0, "shown") : -1;
	if (ki >= 0 && st[ki].type == J_STR) json_str(js, st, ki, key, sizeof(key));
	if (key[0]) snprintf(tag, sizeof(tag), "%s:%s", a->id, key);
	char *u = ui >= 0 && st[ui].type == J_STR ? json_strdup(js, st, ui) : NULL, *an = ai >= 0 && st[ai].type == J_STR ? json_strdup(js, st, ai) : NULL;
	char *sh = si >= 0 && st[si].type == J_STR ? json_strdup(js, st, si) : NULL;
	if (u && an && *u && *an) pa_log(a, "chat_seed: a chat begun in Blank Slate%s%s", tag[0] ? " " : "", tag), chat_seed(u, sh, an, tag[0] ? tag : NULL);
	else pa_log(a, "chat_seed: %s unreadable", file);
	free(u), free(an), free(sh), free(js);
}
/* {"c":"chat_resume","key":K[,"name":N]}: a chat begun with KEY by this app taken up again (no name: the newest; N: that
 * one, an id of chat_seeded_list) */
void pa_chat_resume(PyApp *a, const char *l, const jtok *t) {	char key[160] = "", name[40] = "", tag[220];
	int k = json_get(l, t, 0, "key"), ni = json_get(l, t, 0, "name");
	if (k >= 0) json_str(l, t, k, key, sizeof(key));
	int has_name = ni >= 0 && t[ni].type == J_STR;
	if (has_name) json_str(l, t, ni, name, sizeof(name));
	if (pa_sandboxed() || !a->visible || !key[0]) { pa_log(a, "chat_resume: refused"); return; }
	snprintf(tag, sizeof(tag), "%s:%s", a->id, key);
	if (chat_take_key(tag, has_name && name[0] ? name : NULL)) pa_log(a, "chat_resume: resumed (%s%s%s)", tag, has_name ? " " : "", has_name ? name : "");
	else pa_log(a, "chat_resume: no chat for %s", tag);
}
void pa_hand(PyApp *a, const char *l, const jtok *t) {	int ti = json_get(l, t, 0, "to"), oi = json_get(l, t, 0, "open"), ii = json_get(l, t, 0, "item");
	char to[40] = "", op[40] = "";
	if (ti >= 0) json_str(l, t, ti, to, sizeof(to));
	if (oi >= 0) json_str(l, t, oi, op, sizeof(op));
	if (!word_ok(to) || ii < 0 || t[ii].type != J_OBJ || (op[0] && !word_ok(op)) || !strcmp(to, a->id)) { pa_log(a, "hand: refused (%s)", to); return; }
	int kp = json_get(l, t, 0, "keep");
	int keep = kp >= 0 && json_int(l, t, kp);
	/* Copy payload before pop(), which may tear down `a` and free its line buffer `l`. */
	char *it = strndup(l + t[ii].start, (size_t)(t[ii].end - t[ii].start));
	char *chat_s = NULL;
	if (!strcmp(to, "voice") || !strcmp(to, "chat")) {
		int x = json_get(l, t, ii, "text");
		chat_s = x >= 0 && t[x].type == J_STR ? json_strdup(l, t, x) : NULL;
	}
	if (op[0] && !keep && a->visible && a->over && top() == a->screen) a->over = 0, pop();   /* (it was
		over something: the new one over that. Nothing opens, or "keep": it stays, the new one over it: a chat that goes on) */
	if (!strcmp(to, "voice") || !strcmp(to, "chat")) {   /* a new chat in Blank Slate, TEXT its first message (spoken with a
		headset, typed without: the one screen decides) */
		if (chat_s && *chat_s) pa_log(a, "hand: a new chat in Blank Slate"), chat_start(chat_s);
		free(chat_s), free(it);
		return;
	}
	Screen *s = pyapp_screen(to);
	if (!s) { pa_log(a, "hand: %s isn't here", to); free(it); return; }
	if (it) pyapp_inbox(to, it), free(it);
	pa_log(a, "hand: to %s%s%s", to, op[0] ? ", at " : "", op);
	if (op[0]) pyapp_push_at(s, op);
	else pyapp_sync_now(to);   /* (nothing opens: it files what it was handed now, and its sync sends it on) */
}
/* ---- voice calls for Python apps: bridges call.c with an app's own instructions and tools ---------------------------
 *   {"c":"call","req":PATH}   PATH (inside the app's data folder): {"instructions", "first" | "open", "model",
 *        "voice", "speed", "tools": […], "can_end": 0|1}; omitted fields default to Voice mode's settings. Foreground
 *        app only; one call system-wide. Refusal emits "err" then "ended".
 *        Or {"contact": ID, "engine": E} for an ABVStudio full-duplex voice (call.h; id/engine restricted to
 *        a-z, 0-9, -, _); {"c":"call_mute","v":0|1} sends silence instead of the mic.
 *   {"c":"call_say","text":T} typed turn · {"c":"call_speed","v":F} · {"c":"call_result","id":ID,"text":T} tool reply ·
 *        {"c":"call_end"} · push-to-talk: "ptt": 1 in request, {"c":"call_ptt","v":0|1}, {"c":"call_talk"},
 *        {"c":"call_pause"}, {"c":"call_send"}.
 *        "wave": 1 animates ["vglyph", x, y, rows, cols] directly in C from call `wave` lines without flooding the
 *        app's pipe at 6 Hz.
 * Call events arrive as {"ev":"call","what":W,"v":V} (call.h's CallLine). Ending or closing the app ends its call. */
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
static int pa_local_only(const char *id) {   /* root grant SECRETS/grants/ID "local=1": never sends to paid 3rd-party APIs */
	char g[800], v[16] = "";
	snprintf(g, sizeof(g), "%s/grants/%s", secrets_dir(), id);
	return cfg_get(g, "local", v, sizeof(v)) && !strcmp(v, "1");
}
void pa_py_call(PyApp *a, const char *l, const jtok *t) {	static char rq[128 * 1024];
	static jtok rt[2048];
	char req[700] = "", hist_p[700] = "", dd[700], why[160] = "", model[64] = "", voice[64] = "", contact[64] = "", engine[24] = "";
	int ri = json_get(l, t, 0, "req");
	if (ri >= 0) json_str(l, t, ri, req, sizeof(req));
	pa_data(a->id, dd, sizeof(dd));
	int n = req[0] && pa_in_data(a, req) ? (int)read_beneath(dd, req, rq, sizeof(rq)) : -1;
	if (n <= 0 || json_parse(rq, (size_t)n, rt, 2048) <= 0) snprintf(why, sizeof(why), "The call's request couldn't be read");
	else if (!a->visible) snprintf(why, sizeof(why), "Only the app in front can start a call");
	if (why[0]) { pa_log(a, "call: refused: %s", why); call_say_ev(a, "err", why), call_say_ev(a, "ended", ""); return; }
	CallOpts o = {.owner = a->name[0] ? a->name : a->id};
	char *pr = NULL, *fi = NULL, *op = NULL, *tl = NULL, *hi = NULL;
	int k;
#define STR(key, dst) do { if ((k = json_get(rq, rt, 0, key)) >= 0 && rt[k].type == J_STR) dst = json_strdup(rq, rt, k); } while (0)
	STR("instructions", pr); STR("first", fi); STR("open", op);
#undef STR
	if ((k = json_get(rq, rt, 0, "tools")) >= 0 && rt[k].type == J_ARR) tl = strndup(rq + rt[k].start, (size_t)(rt[k].end - rt[k].start));
	if ((k = json_get(rq, rt, 0, "history")) >= 0 && rt[k].type == J_STR) {
		json_str(rq, rt, k, hist_p, sizeof(hist_p));
		if (hist_p[0] && pa_in_data(a, hist_p)) hi = pa_slurp_beneath(dd, hist_p, 512 << 10);
	}
	if ((k = json_get(rq, rt, 0, "model")) >= 0 && rt[k].type == J_STR) json_str(rq, rt, k, model, sizeof(model));
	if ((k = json_get(rq, rt, 0, "voice")) >= 0 && rt[k].type == J_STR) json_str(rq, rt, k, voice, sizeof(voice));
	if ((k = json_get(rq, rt, 0, "speed")) >= 0 && rt[k].type == J_PRIM) o.speed = strtod(rq + rt[k].start, NULL);
	if ((k = json_get(rq, rt, 0, "can_end")) >= 0 && rt[k].type == J_PRIM) o.can_end = json_int(rq, rt, k) != 0;
	if ((k = json_get(rq, rt, 0, "wave")) >= 0 && rt[k].type == J_PRIM) o.wave = json_int(rq, rt, k) != 0;
	if ((k = json_get(rq, rt, 0, "ptt")) >= 0 && rt[k].type == J_PRIM) o.ptt = json_int(rq, rt, k) != 0;
	if ((k = json_get(rq, rt, 0, "long_replies")) >= 0 && rt[k].type == J_PRIM) o.long_replies = json_int(rq, rt, k) != 0;
	if ((k = json_get(rq, rt, 0, "contact")) >= 0 && rt[k].type == J_STR) json_str(rq, rt, k, contact, sizeof(contact));
	if ((k = json_get(rq, rt, 0, "engine")) >= 0 && rt[k].type == J_STR) json_str(rq, rt, k, engine, sizeof(engine));
	if (pa_local_only(a->id)) {
		if (model[0] && llm_is_claude(model)) {
			pa_log(a, "call: refused: local-only app requested third-party model %s", model);
			call_say_ev(a, "err", "This app runs on your local Studio only");
			call_say_ev(a, "ended", "");
			free(pr), free(fi), free(op), free(tl), free(hi);
			return;
		}
		if (!model[0]) snprintf(model, sizeof(model), "default");
	}
	if (strspn(contact, "abcdefghijklmnopqrstuvwxyz0123456789-_") != strlen(contact)) contact[0] = 0;   /* (they go on a command line) */
	if (strspn(engine, "abcdefghijklmnopqrstuvwxyz0123456789-_") != strlen(engine)) engine[0] = 0;
	o.contact = contact[0] ? contact : NULL, o.engine = engine[0] ? engine : NULL;
	o.prompt = pr, o.history = hi, o.first = fi, o.open = op, o.tools = tl;
	o.model = model[0] ? model : NULL, o.voice = voice[0] ? voice : NULL;
	char sdir[740] = "";
	if (!contact[0]) {
		snprintf(sdir, sizeof(sdir), "%s/audio", dd);
		mkdir(sdir, 0755);
		pa_own(a->id, sdir);
		o.save_dir = sdir;
	}
	call_app = a;
	if (!call_start(&o, call_line, a, why, sizeof(why))) {
		call_app = NULL;
		pa_log(a, "call: refused: %s", why);
		call_say_ev(a, "err", why), call_say_ev(a, "ended", "");
	} else pa_log(a, "call: started");
	free(pr), free(fi), free(op), free(tl), free(hi);
}
void pa_py_call_ctl(PyApp *a, const char *l, const jtok *t, const char *c) {	if (call_app != a) return;
	int ti = json_get(l, t, 0, "text"), vi = json_get(l, t, 0, "v"), ii = json_get(l, t, 0, "id");
	char *s = ti >= 0 && t[ti].type == J_STR ? json_strdup(l, t, ti) : NULL, id[64] = "";
	if (ii >= 0) json_str(l, t, ii, id, sizeof(id));
	if (!strcmp(c, "call_end")) {
		int si = json_get(l, t, 0, "sent");
		if (si >= 0 && t[si].type == J_PRIM && (l[t[si].start] == 't' || json_int(l, t, si) != 0)) call_end_sent();
		else call_end();
	}
	else if (!strcmp(c, "call_say") && s) call_say(s);
	else if (!strcmp(c, "call_speed") && vi >= 0) call_speed(strtod(l + t[vi].start, NULL));
	else if (!strcmp(c, "call_voice") && s) call_voice(s);
	else if (!strcmp(c, "call_mute") && vi >= 0) call_mute(strtol(l + t[vi].start, NULL, 10) != 0);
	else if (!strcmp(c, "call_talk")) call_talk();   /* (push to talk: a finger down on the glyph, its lift, Send) */
	else if (!strcmp(c, "call_cut")) call_cut();
	else if (!strcmp(c, "call_pause")) call_pause();
	else if (!strcmp(c, "call_send")) call_send();
	else if (!strcmp(c, "call_retry")) call_retry();
	else if (!strcmp(c, "call_play_wav")) {
		char wp[700];
		if (snd_path(a, l, t, wp, sizeof(wp), 1)) call_play_wav(wp);
		else call_say_ev(a, "wav_done", "");
	} else if (!strcmp(c, "call_play_wav_stop")) call_play_wav_stop();
	else if (!strcmp(c, "call_context") && s) call_context(s);
	else if (!strcmp(c, "call_reset")) {
		char *pr = NULL;
		if (s && s[0] && pa_in_data(a, s)) {
			char dd[700];
			pa_data(a->id, dd, sizeof(dd));
			pr = pa_slurp_beneath(dd, s, 4 << 20);
		}
		call_reset(pr);
		free(pr);
	}
	else if (!strcmp(c, "call_continuous") && vi >= 0) call_continuous(strtol(l + t[vi].start, NULL, 10) != 0);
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
	if (!wifi_online()) {   /* (no internet of the slate's own: through a phone's page, if one is linked: piggyback.c) */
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
		 "-F 'file=@%s' -F %s '%s' 2>>%s/logs/pyapp-%s.txt", p, fmt, url, cs_home, a->id);
	setenv("ST_KEY", key, 1);
	j->pid = spawn(cmd, pa_llm_done, j);
	unsetenv("ST_KEY");
	pa_log(a, "transcribe %ld: sent", j->id);
	if (j->pid <= 0) return;   /* (llm_done comes anyway) */
	for (int i = 0; i < PA_JOBS; i++)
		if (!pa_jobs[i]) { pa_jobs[i] = j; break; }
}
/* {"c":"speak","text":T,"rate":F}, {"c":"speak_stop"}: speak T over Bluetooth headphones using the slate's offline
 * voice (speak.c: cyberslate-tts, Joanna; no network or API key), stripping Markdown and queueing one sentence at a time
 * at F× speed (0.5–3). Replaces any current speech (unless "append": 1 below), claims audio from other players, and
 * requires the foreground app. Emits "end" (0 finished, 1 preempted), "wait" (headphones card shown), or "err". */
static PyApp *vp_app;
void pa_vp_chosen(void) {
	if (vp_app) snd_say(vp_app, "voice", "chose", voice_label(readaloud_voice()), 1);
}
void pa_voice_pick(PyApp *a) { vp_app = a, readaloud_pick(pa_vp_chosen); }
void pa_snd_record_stop(PyApp *a, int sent) {
	if (mic_app == a && helper_running(&pa_snd_mic)) helper_sendf(&pa_snd_mic, sent ? "sent" : "stop");
	if (pa_vg_app == a) vglyph_reset(&pa_vg, 0);
}
void pa_snd_record_abort(PyApp *a) {
	if (mic_app == a && helper_running(&pa_snd_mic)) helper_sendf(&pa_snd_mic, "abort");
	if (pa_vg_app == a) vglyph_reset(&pa_vg, 0);
}
void pa_snd_record_pause(PyApp *a) {
	if (mic_app == a && helper_running(&pa_snd_mic)) mic_paused = 1, os_mic_sync(), helper_sendf(&pa_snd_mic, "pause");
	if (pa_vg_app == a) vglyph_reset(&pa_vg, 0);
}
void pa_snd_record_resume(PyApp *a) {
	if (mic_app == a && helper_running(&pa_snd_mic)) mic_paused = 0, os_mic_sync(), helper_sendf(&pa_snd_mic, "resume");
	if (pa_vg_app == a) vglyph_reset(&pa_vg, 400);
}
void pa_snd_record_play(PyApp *a, const char *l, const jtok *t) {
	if (mic_app != a || !helper_running(&pa_snd_mic)) return;
	int at = json_get(l, t, 0, "at"), end = json_get(l, t, 0, "end");
	long ms = at >= 0 ? (long)json_int(l, t, at) : 0;
	long end_ms = end >= 0 ? (long)json_int(l, t, end) : 0;
	if (ms < 0) ms = 0;
	if (end_ms > ms) helper_sendf(&pa_snd_mic, "play %ld %ld", ms, end_ms);
	else helper_sendf(&pa_snd_mic, "play %ld", ms);
}
void pa_snd_record_onrecord(PyApp *a) {   /* (off the record ends, by a tap) */
	if (mic_app == a && helper_running(&pa_snd_mic)) helper_sendf(&pa_snd_mic, "onrecord");
}
void pa_snd_record_play_stop(PyApp *a) {
	if (mic_app == a && helper_running(&pa_snd_mic)) helper_sendf(&pa_snd_mic, "play_stop");
}
void pyapp_mic_vol_pip(int vol127) {
	if (!helper_running(&pa_snd_mic)) return;
	if (vol127 < 0) vol127 = 0;
	if (vol127 > 127) vol127 = 127;
	helper_sendf(&pa_snd_mic, "pip %d", vol127);
}
void pa_snd_play_stop(PyApp *a) { if (ply_app == a || (ply_pend.waiting && ply_pend.app == a)) pa_ply_stop(); }
void pa_snd_speak_stop(PyApp *a) { if (spk_app == a) spk_app = NULL, speak_stop(), pa_out_clear(PA_OUT_SPEAK); }
void pa_media_tick(void) {
	if (early.on && now_ms() - early.t0 > EARLY_MS) pa_early_clear("no app asked for it in 10 s", 1);
	pa_out_check();
}
int pa_mic_is(const PyApp *a) { return mic_app == a; }
static int spk_first, spk_at;   /* (parts: the first one's speak.c id; the one last said to have started) */
static int other_audio(void) { return media_program_running(&player_pyapp); }   /* (another player has the headphones) */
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
/* Extended speak options (used by kit.ArticleScreen for Books-style sentence tracking):
 *   "parts": [P0, P1, …] queues each plain-text string as one sentence and emits {"what":"at","v":K} as part K begins.
 *   "voice": "chosen" uses the system read-aloud voice and speed (ignoring RATE).
 *   "append": 1 appends parts to the active queue without restarting the voice helper (keeps page turns seamless).
 *   "marks": [[K, BYTE], …] emits {"what":"mark","v":K} when speech reaches BYTE of part K (mid-sentence page turns).
 *   "buttons": 1 routes headphone Play button presses to this app while it remains the last speaker (pyapp_speak_button). */
void pa_snd_speak(PyApp *a, const char *l, const jtok *t) {	int ti = json_get(l, t, 0, "text"), rt = json_get(l, t, 0, "rate"), pi = json_get(l, t, 0, "parts"), vi = json_get(l, t, 0, "voice"),
	    ai = json_get(l, t, 0, "append"), mi = json_get(l, t, 0, "marks"), bi = json_get(l, t, 0, "buttons"), toi = json_get(l, t, 0, "to");
	char *s = ti >= 0 && t[ti].type == J_STR ? json_strdup(l, t, ti) : NULL, vv[32] = "", to[16] = "";
	if (vi >= 0 && t[vi].type == J_STR) json_str(l, t, vi, vv, sizeof(vv));
	if (toi >= 0) json_str(l, t, toi, to, sizeof(to));
	int parts = pi >= 0 && t[pi].type == J_ARR && t[pi].size > 0;
	if (parts && (!s || !*s)) free(s), s = strdup(" ");
	const char *why = NULL;
	if (!speak_available()) why = "No voice on this slate";
	else if (mic_app || dictate_state() > 0) why = "A recording is on: stop it first";
	else if (call_busy()) why = "A call is on";
	else if (!a->visible) why = "Only the app in front can speak";
	else if (!s || !*s) why = "Nothing to say";
	if (why) { pa_log(a, "speak: refused: %s", why); snd_say(a, "speak", "err", why, 1); free(s); return; }
	if (other_audio()) pa_spk_owner = NULL;   /* (a player started since: it is quieted first, as for any new sound) */
	int append = ai >= 0 && json_int(l, t, ai) && pa_spk_owner == a && spk_first > 0 && parts;
	if (pa_spk_owner == a) { if (!append && speak_busy()) speak_stop(); }   /* (its own: the new text instead, or after it) */
	else audio_claim(a->id, NULL);                       /* (another app's speaking hears "end": pyapp_sound_quiet) */
	pa_spk_owner = a;
	if (bi >= 0) pa_spk_btn = (int)json_int(l, t, bi);
	double r = rt >= 0 ? strtod(l + t[rt].start, NULL) : 1;
	if (!strcmp(vv, "chosen")) readaloud_apply();
	else {
		const char *kv = !strncmp(vv, "kindle:", 7) ? vv
			       : !strcmp(readaloud_voice(), "kindle:salli") ? "kindle:salli" : "kindle:joanna";
		speak_voice(kv, NULL, NULL, NULL);   /* (the Agent sets its own again at its next answer) */
		speak_rate(r >= 0.5 && r <= 3 ? r : 1);
	}
	speak_route(to);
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
/* (cyberslate.h) the headphones' Play (cyberslate.c's headphones): the app's, if it spoke last, still asks for it ("buttons")
 * and is in front: {"what":"button"}; 1 if so */
int pyapp_speak_button(int b) {
	PyApp *a = pa_spk_owner;
	if ((b != 0 && !(b == 1 && speak_busy())) || !a || !pa_spk_btn || !pa_alive(a) || !a->visible || other_audio()) return 0;
	pa_log(a, "speak: the headphones' Play");
	snd_say(a, "speak", "button", "0", 0);
	return 1;
}
static PyApp *pa_ext_play_app;
void pa_ext_play_set(PyApp *a, int st) {
	a->ext_play_state = st;
	if (st == 1) {
		pa_ext_play_app = a;
		audio_claim(a->id, &player_pyapp);
	} else if (st == 2) {
		pa_ext_play_app = a;
	} else if (pa_ext_play_app == a) {
		pa_ext_play_app = NULL;
	}
}
void pa_snd_gone(PyApp *a) {   /* the app's process ended: its recording (not kept) and its playing end */	if (mic_app == a) {
		mic_app = NULL, mic_paused = 0;
		if (helper_running(&pa_snd_mic)) helper_stop(&pa_snd_mic);   /* (its SIGTERM: what it has is kept, whole) */
		os_mic_sync();
		pa_log(a, "record: ended with the app (what was said is kept)");
	}
	if (ply_app == a || (ply_pend.waiting && ply_pend.app == a)) pa_ply_stop();
	if (pa_tone_app == a) pa_tone_stop();
	if (pa_noise_app == a) pa_noise_stop();
	if (pa_bc_app == a) pa_bc_stop();
	if (pa_tts_active_for(a)) pa_tts_stop_any();
	if (pa_ab_play_active_for(a)) pa_ab_play_leave(a);
	if (pa_ext_play_app == a) pa_ext_play_app = NULL, a->ext_play_state = 0;
	if (spk_app == a) spk_app = NULL, speak_stop(), pa_out_clear(PA_OUT_SPEAK);
	if (pa_spk_owner == a) pa_spk_owner = NULL, pa_spk_btn = 0;
	if (vp_app == a) vp_app = NULL;
	if (call_app == a) call_app = NULL, call_end(), pa_log(a, "call: ended with the app");
}
int pyapp_sound_busy(void) {
	return (mic_app ? 1 : 0) | ((ply_app && !ply_paused) || (pa_noise_app && pa_noise_playing) ||
				    (pa_ext_play_app && pa_ext_play_app->ext_play_state == 1) ? 2 : 0);
}   /* (cyberslate.h; paused: nothing heard, the slate may sleep) */
const char *pyapp_mic_owner(void) { return mic_app ? mic_app->id : early.on ? early.app : NULL; }
void pyapp_record_stop_active(void) {
	if (mic_app) pa_snd_record_stop(mic_app, 0);
	else if (early.on) pa_early_clear("stopped", 1);
}
int pyapp_play_hears_buttons(void) {
	return (ply_app && helper_running(&snd_ply)) || (pa_noise_app && helper_running(&snd_noise)) ||
	       (pa_ext_play_app && pa_alive(pa_ext_play_app) && pa_ext_play_app->ext_play_state > 0);
}   /* (pyapp.h: cyberslate-play, cyberslate-noise or Python player hears the headphones' buttons) */
int pyapp_play_media_button(int b) {
	if (pa_ext_play_app && pa_alive(pa_ext_play_app) && pa_ext_play_app->ext_play_state > 0) {
		char bs[16];
		if (b == 6) b = 3;
		else if (b == 7) b = 4;
		snprintf(bs, sizeof(bs), "%d", b);
		snd_say(pa_ext_play_app, "play", "button", bs, 0);
		return 1;
	}
	if (pa_noise_app && helper_running(&snd_noise)) {
		PyApp *a = pa_noise_app;
		if (b == 0) {
			audio_claim(a->id, &player_pyapp);
			helper_sendf(&snd_noise, "play");
			pa_noise_playing = 1;
			snd_say(a, "noise", "playing", "1", 0);
			return 1;
		}
		if (b == 1 || b == 2) {
			helper_sendf(&snd_noise, "pause");
			pa_noise_playing = 0;
			snd_say(a, "noise", "playing", "0", 0);
			return 1;
		}
		return 0;
	}
	if (!(ply_app && helper_running(&snd_ply))) return 0;
	if (b == 6) b = 3;
	else if (b == 7) b = 4;
	ply_handle_button(ply_app, b);
	return 1;
}
int pa_ply_holds(const PyApp *a) {   /* no app plays audio in the background after exiting to Apps */
	(void)a;
	return 0;
}
void pa_media_leave(PyApp *a) {   /* (pa_leave) every audio app stops immediately when exiting to Apps home */
	if (pa_tone_app == a) pa_tone_stop(), pa_log(a, "tone: stopped (the app left the front)");
	if (pa_noise_app == a) pa_noise_stop(), pa_log(a, "noise: stopped (the app left the front)");
	if (pa_bc_app == a) pa_bc_stop(), pa_log(a, "bitchat: stopped (the app left the front)");
	if (pa_tts_active_for(a)) pa_tts_stop_any(), pa_log(a, "tts: stopped (the app left the front)");
	if (pa_ab_play_active_for(a)) pa_ab_play_leave(a), pa_log(a, "ab_play: stopped (the app left the front)");
	pa_ab_serve_stop_any();
	if (pa_ext_play_app == a) pa_ext_play_app = NULL, a->ext_play_state = 0;
	if (ply_app == a || (ply_pend.waiting && ply_pend.app == a)) pa_ply_stop(), pa_log(a, "play: stopped (the app left the front)");
	if (spk_app == a) spk_app = NULL, speak_stop(), pa_out_clear(PA_OUT_SPEAK), pa_log(a, "speak: stopped (the app left the front)");
	if (pa_spk_owner == a) pa_spk_owner = NULL, pa_spk_btn = 0;
	if (vp_app == a) vp_app = NULL;
}
void pyapp_sound_quiet(void) {   /* (cyberslate.h: audio_quiet) the player lets go; its app hears "end" */
	PyApp *a = spk_app;
	pa_spk_owner = NULL, pa_spk_btn = 0;   /* (another sound has the headphones: their Play is that one's) */
	if (a) spk_app = NULL, speak_stop(), pa_out_clear(PA_OUT_SPEAK), snd_say(a, "speak", "end", "1", 0);   /* (an app's speaking, "end" 1: taken; speak.c's program is closed by audio_quiet) */
	if ((a = pa_tone_app)) pa_tone_stop(), pa_log(a, "tone: stopped (another sound took the headphones)"), snd_say(a, "tone", "err", "Another sound took the headphones", 1);
	if ((a = pa_noise_app) && pa_noise_playing) {
		helper_sendf(&snd_noise, "pause");
		pa_noise_playing = 0;
		snd_say(a, "noise", "playing", "0", 0);
	}
	if ((a = pa_ext_play_app)) {
		pa_ext_play_app = NULL, a->ext_play_state = 0;
		if (pa_tts_active_for(a)) pa_tts_stop_any();
		if (pa_ab_play_active_for(a)) pa_ab_play_leave(a);
		snd_say(a, "play", "end", "1", 0);
	}
	a = ply_app ? ply_app : (ply_pend.waiting ? ply_pend.app : NULL);
	if (!a) { pa_out_clear(0); return; }
	pa_ply_stop();
	snd_say(a, "play", "end", "1", 0);   /* (1: taken, not over) */
}

