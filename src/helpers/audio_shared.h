/*
 * audio_shared.h — what rossini-tts (the voice) and rossini-play (the player) have in common, as text (2026-11-12, the
 * cleanup's step 3): each is one file with its own state under `mu`, and these ~200 lines were in both, word for word
 * but for three places (the hooks below). Included three times, where the code stood, with AUDIO_SHARED_PART set:
 *
 *   1  say_line (a line to the app, one writer at a time), now_s
 *   2  the lines sent when the audio reaches them (pend_add, pend_flush), wait_until, hold_change; needs mu, cv, HELD,
 *      Pend pend[MAXPEND], npend, tl_end, pause_t
 *   3  Bluetooth's idle disconnect (bt_send, bt_playing, bt_stopped), the end by a signal (term_init, cmd_read), the
 *      headphones' buttons (buttons_main), the headphones themselves (out_main, out_looked), volume_nudge; needs part 2, a_pause,
 *      a_resume, ahandle, noout, quitting, debug
 *   4  the clicks (their own stream), and the end: every stream closed (streams_end); needs a_init, a_samples, a_drain,
 *      a_destroy, gain, and part 3
 *
 * The hooks, defined by the program before part 2:
 *   AUDIO_HOLD_SHIFT(d)   what else moves on by D seconds when a hold ends (the player's segments; the voice: nothing)
 *   AUDIO_STREAM_OPEN     a stream is open to pause or resume (the player: arate; the voice: always)
 *   AUDIO_GOING           audio is going out now (out_main looks for the headphones every second then, else every 3 s)
 * A fix here is a fix in both; build both (tools/build-rossini.sh) and have someone listen: nothing on the Mac hears.
 */
#if AUDIO_SHARED_PART == 1
static pthread_mutex_t out_mu = PTHREAD_MUTEX_INITIALIZER;
static void say_line(const char *fmt, ...) {
	char b[1200];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof(b) - 1, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
	b[n++] = '\n';
	pthread_mutex_lock(&out_mu);
	if (write(1, b, (size_t)n) < 0) {}
	pthread_mutex_unlock(&out_mu);
}
static double now_s(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}
#elif AUDIO_SHARED_PART == 2
static volatile sig_atomic_t bt_on;   /* (Bluetooth's idle disconnect: see bt_send) */
static void bt_playing(void);
static void bt_stopped(void);
static void volume_nudge(void);
static void pend_add(double t, const char *fmt, ...) {   /* (under mu) */
	if (npend == MAXPEND) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(pend[npend].line, sizeof(pend[0].line), fmt, ap);
	va_end(ap);
	pend[npend++].t = t;
}
static void pend_flush(void) {   /* send what's due (under mu; say_line has its own lock) */
	if (HELD) return;
	double now = now_s();
	int k = 0;
	while (k < npend && pend[k].t <= now) say_line("%s", pend[k++].line);
	memmove(pend, pend + k, sizeof(Pend) * (size_t)(npend - k));
	npend -= k;
}
static void wait_until(double t) {   /* (under mu) the condition, or T at the latest */
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	double d = t - now_s();
	if (d <= 0) return;
	if (d > 1) d = 1;
	long ns = ts.tv_nsec + (long)(d * 1e9);
	ts.tv_sec += ns / 1000000000L, ts.tv_nsec = ns % 1000000000L;
	pthread_cond_timedwait(&cv, &mu, &ts);
}
/* a pause or the headphones gone (under mu): FLAG := V. 1 = the audio is held now (it wasn't), -1 = it goes on (the
 * clock and every line still to come move on by the hold), 0 = no change. The caller pauses/resumes the stream */
static int hold_change(int *flag, int v) {
	int was = HELD;
	*flag = v;
	if (!was && HELD) { pause_t = now_s(); return 1; }
	if (was && !HELD) {
		double d = now_s() - pause_t;
		for (int k = 0; k < npend; k++) pend[k].t += d;
		AUDIO_HOLD_SHIFT(d);
		if (tl_end > pause_t) tl_end += d;
		pthread_cond_broadcast(&cv);
		return -1;
	}
	return 0;
}
#elif AUDIO_SHARED_PART == 3
/* ---- Bluetooth's idle disconnect (2026-11-06) ------------------------------------------------------------------
 * acsbtfd disconnects the headphones 20 minutes after they connect (dynconfig btfd.btpowersave.timeout = 1200,
 * "BtService:PowerSaveTimeout:Disconnecting idle BT") unless a player is active, and it counts only Amazon's playermgr
 * (Audible): our stream didn't count, so Listen went silent mid-book on a walk until a headphone press reconnected.
 * playermgr's LIPC events are D-Bus signals (path /default, interface com.lab126.playermgr) and acsbtfd's
 * subscription doesn't check the sender: dbus-send's playermgrPlaybackStarted sets its playerActive=1 (the timer is
 * off), Stopped sets it back (20 minutes from then). Announced as playing when audio is handed over, stopped on a pause,
 * after 60 s with nothing to play (a stop, the end of the book), and when we exit (quit, EOF, SIGTERM). */
static pthread_mutex_t bm = PTHREAD_MUTEX_INITIALIZER;   /* (one announcement at a time; never taken under mu) */
static void bt_send(int on) {   /* async-signal-safe: fork + execv, a grandchild so nothing is left to reap */
	pid_t p = fork();
	if (p == 0) {
		if (fork() == 0) {
			int dn = open("/dev/null", O_RDWR);
			if (dn >= 0) dup2(dn, 0), dup2(dn, 1), dup2(dn, 2);
			char *const av[] = {"dbus-send", "--system", "--type=signal", "/default",
					    on ? "com.lab126.playermgr.playermgrPlaybackStarted"
					       : "com.lab126.playermgr.playermgrPlaybackStopped", NULL};
			execv("/usr/bin/dbus-send", av);
		}
		_exit(0);
	}
	if (p > 0) waitpid(p, NULL, 0);
	bt_on = on;
}
static void bt_playing(void) {   /* (the play thread, about to hand audio over, mu not held) */
	pthread_mutex_lock(&bm);
	pthread_mutex_lock(&mu);
	int want = !HELD && !quitting;   /* (a pause since the caller looked: stays off) */
	pthread_mutex_unlock(&mu);
	if (want && !bt_on) bt_send(1);
	pthread_mutex_unlock(&bm);
}
static void bt_stopped(void) {   /* (mu not held) */
	pthread_mutex_lock(&bm);
	if (bt_on) bt_send(0);
	pthread_mutex_unlock(&bm);
}
/* ---- the end (2026-12-01) ---------------------------------------------------------------------------------------
 * audiomgrd keeps the stream of a program that exits without audio_destroyStream, mapped and mixed, for as long as
 * audiomgrd runs: 2026-12-01 it held 143 (one a start of a player or a voice since 11-29), each ~0.35% of a core at
 * real-time priority while anything plays: half a core, and the user's podcast was choppy. So every end closes the
 * streams (streams_end, part 4): the command loop's (`quit`, EOF), and a SIGTERM's or SIGINT's too, which is handed to
 * that loop (cmd_read returns 0) and not acted on in the handler, where the mixer can't be called. A loop that
 * doesn't come round in a second (the main thread busy elsewhere): ended as before, the stream left. */
#include <poll.h>
static int term_fd[2] = {-1, -1};
static void end_now(int sig) {   /* (async-signal-safe) */
	(void)sig;
	if (bt_on) bt_send(0);
	_exit(0);
}
static void on_term(int sig) {   /* (async-signal-safe) */
	if (term_fd[1] < 0 || write(term_fd[1], "x", 1) < 0) end_now(sig);
	alarm(1);
}
static void term_init(void) {   /* (main, before its threads) */
	if (pipe(term_fd) < 0) term_fd[0] = term_fd[1] = -1;
	for (int k = 0; k < 2 && term_fd[k] >= 0; k++)   /* (not the children's: dbus-send, receive-broadcast) */
		fcntl(term_fd[k], F_SETFD, FD_CLOEXEC), fcntl(term_fd[k], F_SETFL, O_NONBLOCK);
	signal(SIGALRM, end_now);
	signal(SIGTERM, on_term), signal(SIGINT, on_term);
}
static ssize_t cmd_read(char *b, size_t n) {   /* the app's next bytes; 0: it is gone (EOF), or we were told to end */
	for (;;) {
		struct pollfd p[2] = {{0, POLLIN, 0}, {term_fd[0], POLLIN, 0}};
		if (poll(p, 2, -1) < 0) {
			if (errno == EINTR) continue;
			return 0;
		}
		if (p[1].revents) return 0;
		if (!p[0].revents) continue;
		ssize_t r = read(0, b, n);
		if (r < 0 && errno == EINTR) continue;
		return r;
	}
}

/* ---- headphone buttons: receive-broadcast (it exits after one event, so in a loop; it dies with us) ------------ */
static void *buttons_main(void *arg) {
	(void)arg;
	for (;;) {
		int pfd[2];
		if (pipe(pfd) < 0) return NULL;
		pid_t p = fork();
		if (p == 0) {
			prctl(PR_SET_PDEATHSIG, SIGTERM);
			dup2(pfd[1], 1);
			int dn = open("/dev/null", O_WRONLY);
			if (dn >= 0) dup2(dn, 2);
			close(pfd[0]), close(pfd[1]);
			execlp("receive-broadcast", "receive-broadcast", "com.lab126.btfd.media:BTavrcpCommand", "120000", (char *)NULL);
			_exit(127);
		}
		close(pfd[1]);
		if (p < 0) { close(pfd[0]); return NULL; }
		char b[256];
		ssize_t n, k = 0;
		while (k < (ssize_t)sizeof(b) - 1 && (n = read(pfd[0], b + k, sizeof(b) - 1 - (size_t)k)) > 0) k += n;
		b[k] = 0;
		close(pfd[0]);
		int st = 0;
		waitpid(p, &st, 0);
		char *nl = strchr(b, '\n');   /* "EVENT\nPAYLOAD\n" */
		if (nl && nl[1] >= '0' && nl[1] <= '9') say_line("button %d", atoi(nl + 1));
		else if (WIFEXITED(st) && WEXITSTATUS(st) == 127) return NULL;   /* (no receive-broadcast here) */
		else if (!k) sleep(1);   /* (a timeout: again) */
	}
}

/* ---- the headphones (2026-11-07) ------------------------------------------------------------------------------
 * The Kindle Basic has no speaker: audiomgrd → acsbtfd → Bluetooth headphones only. With none connected the mixer
 * still takes the audio at its own pace and throws it away, so the Reader underlined sentence after sentence in
 * silence (the user, 2026-11-07: the headphones' battery ran out mid-story). acsbtfd's BTstate (0 off, 1 on, 2
 * connected), read through liblipc (no process a time: a D-Bus call), every second while audio is going out, every 3 s
 * otherwise. None: the audio is held (noout, like a pause that `stop`/`resume` can't undo) and "out 0" goes to the
 * Reader; connected again: "out 1 NAME" and the hold is let go (the Reader has paused by then, so nothing plays until it
 * says resume). Without liblipc nothing is said and nothing is held (as before). */
/* "Nothing connected" can be wrong (2026-11-30: acsbtfd restarted after the headset was back never hears of it, and
 * BTstate stays 1 with the headset on A2DP; the user: "it says 'No headphones connected' but the bluetooth area of the
 * control center shows connected … It should just work"). So before "out 0" is said, btstack.sh's `step` (next to
 * our bin/) looks: an audio device btmanagerd has connected with BTstate not 2 is put in step (~5 s, the audio held
 * meanwhile), and nothing is said if the headphones are there after it. With nothing connected it takes ~0.2 s. Not
 * more than once in 20 s; without the script, as before. */
static void out_step(int wake) {
	static double last_step, last_wake;
	double *lastp = wake ? &last_wake : &last_step;
	char exe[600], *sl;
	ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 20);
	if (n <= 0 || (*lastp && now_s() - *lastp < 20)) return;
	*lastp = now_s();
	exe[n] = 0;
	if (!(sl = strrchr(exe, '/'))) return;
	*sl = 0;
	if (!(sl = strrchr(exe, '/'))) return;
	strcpy(sl, "/btstack.sh");
	if (access(exe, R_OK)) return;
	pid_t p = fork();
	if (p == 0) {
		int dn = open("/dev/null", O_RDWR);
		if (dn >= 0) dup2(dn, 0), dup2(dn, 1), dup2(dn, 2);
		char *const av[] = {"sh", exe, "step", wake ? "wake" : NULL, NULL};
		execv("/bin/sh", av);
		_exit(127);
	}
	if (p > 0) waitpid(p, NULL, 0);
}
/* out_looked: set (under mu, cv told) once out_main has made its first look, or found no liblipc. liblipc's set-up
 * (glib, D-Bus) beside audio_initializeStream in another thread crashed rossini-tone inside libc (2026-12-03: "warm"
 * at its start, nothing connected: SIGSEGV every time; never with out_main left out). A program that opens a stream
 * the moment it starts waits for it; one that waits for "play" (the player, the voice, the noise) never met it. */
static int out_looked;
static void out_looked_now(void) {
	pthread_mutex_lock(&mu);
	out_looked = 1;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
}
static void *out_main(void *arg) {
	(void)arg;
	void *h = dlopen("liblipc.so.1", RTLD_LAZY);
	if (!h) h = dlopen("/usr/lib/liblipc.so", RTLD_LAZY);
	void *(*l_open)(void) = NULL;
	int (*l_int)(void *, const char *, const char *, int *) = NULL;
	int (*l_str)(void *, const char *, const char *, char **) = NULL;
	void (*l_free)(char *) = NULL;
	if (h) {
		*(void **)&l_open = dlsym(h, "LipcOpenNoName");
		*(void **)&l_int = dlsym(h, "LipcGetIntProperty");
		*(void **)&l_str = dlsym(h, "LipcGetStringProperty");
		*(void **)&l_free = dlsym(h, "LipcFreeString");
	}
	void *L = l_open && l_int ? l_open() : NULL;
	if (!L) { if (debug) say_line("dbg no liblipc: the headphones aren't watched"); out_looked_now(); return NULL; }
	int last = -1;
	for (;;) {
		int s = -1;
		if (l_int(L, "com.lab126.btfd", "BTstate", &s) != 0) s = -1;   /* (no answer: as we were) */
		if (s >= 0 && s != 2 && last != 0) {   /* about to say "out 0": held first, then is it true? (out_step) */
			pthread_mutex_lock(&mu);
			int want_wake = (last == -1) || AUDIO_GOING;
			int r = hold_change(&noout, 1);
			pthread_mutex_unlock(&mu);
			if (r > 0 && AUDIO_STREAM_OPEN) a_pause(ahandle), bt_stopped();
			out_step(want_wake);
			if (l_int(L, "com.lab126.btfd", "BTstate", &s) != 0) s = 1;
			if (s == 2 && last == 1) {   /* (there after all, and "out 1" was said before: only the hold let go) */
				pthread_mutex_lock(&mu);
				r = hold_change(&noout, 0);
				pthread_mutex_unlock(&mu);
				if (r < 0 && AUDIO_STREAM_OPEN) a_resume(ahandle);
				if (debug) say_line("dbg the headphones were connected: Bluetooth's service put in step");
				continue;
			}
		}
		if (s >= 0 && (s == 2) != last) {
			int on = s == 2;
			char name[64] = "";
			char *n = NULL;
			if (on && l_str && l_str(L, "com.lab126.btfd", "BTconnectedDevName", &n) == 0 && n) {
				snprintf(name, sizeof(name), "%s", n);
				for (char *c = name; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
				if (l_free) l_free(n);
			}
			pthread_mutex_lock(&mu);
			int r = hold_change(&noout, !on);
			pthread_mutex_unlock(&mu);
			if (r > 0 && AUDIO_STREAM_OPEN) a_pause(ahandle), bt_stopped();
			else if (r < 0 && AUDIO_STREAM_OPEN) a_resume(ahandle);
			if (on) say_line("out 1 %s", name);
			else say_line("out 0");
			last = on;
		}
		if (!out_looked) out_looked_now();
		pthread_mutex_lock(&mu);
		int going = AUDIO_GOING, q = quitting;
		pthread_mutex_unlock(&mu);
		if (q) return NULL;
		usleep(going ? 1000000 : 3000000);
	}
}

/* ---- set-up ----------------------------------------------------------------------------------------------- */
/* the mixer stream, 16-bit mono at the voice's rate. After audio_flushStream it takes ~0.8 s more and then refuses
 * (audio_playWaveSamples blocks 3 s, rc 3: tts-bench, 2026-11-04), so a stop closes it and opens a new one */
/* Bluetooth headphones sometimes stayed silent until their volume was changed (the user, 2026-11-04): a new stream
 * with the headphones' absolute volume out of step. Note audiomgrd's asymmetric LIPC scale (verified 2026-12-10 in
 * audiomgrd @ 0x2646e): get returns 10..80, while set takes 1..8 and multiplies by 10 (clamping any input > 7 to 80,
 * which maps to AlgoRampGain table[155] = 5.0119x / +14.0 dB and hard-clips >40% of samples on full-scale music!).
 * Setting 5 gives OutputStreamVolume=50 -> table[125] = 0.8912x (-1.00 dB): 0% clipping with 1 dB headroom before
 * Speex resampling + SBC. Nudge 4 -> 5 (-i int) whenever a stream opens (in the background: never holds up audio). */
static void volume_nudge(void) {
	if (system("( v=$(lipc-get-prop com.lab126.audiomgrd speakerVolume 2>/dev/null); case \"$v\" in ''|*[!0-9]*) exit 0;; esac; "
		   "lipc-set-prop -i com.lab126.audiomgrd speakerVolume 4; "
		   "lipc-set-prop -i com.lab126.audiomgrd speakerVolume 5 ) >/dev/null 2>&1 &") != 0) {}
}
#elif AUDIO_SHARED_PART == 4
/* ---- the clicks (2026-11-13): a short sound for a tap on the screen's play/pause/skip (the user: "when I tap the screen
 * I don't get any audio feedback"), on a second stream of its own (the player's holds ~0.7 s: a click in it comes
 * late), opened at the first and closed after CLICK_IDLE_S without one; at the volume's level (`gain`). Used by
 * rossini-play and rossini-tts (`click play|pause|back|fwd`). ---------------------------------------------------------- */
#define CLICK_RATE 44100
#define CLICK_IDLE_S 10
static pthread_mutex_t ck_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ck_cv = PTHREAD_COND_INITIALIZER;
static char ck_want[16];   /* the click asked for ("" none) */
static int16_t ck_buf[2 * CLICK_RATE / 4];
static int click_make(const char *k) {   /* KIND's sound into ck_buf (stereo frames): a note or two, soft edges */
	static const struct { const char *k; float f[2]; int ms; } S[] = {
		{"play", {660, 990}, 45}, {"pause", {990, 660}, 45}, {"fwd", {1320, 0}, 30}, {"back", {880, 0}, 30}};
	int i = 0;
	while (i < 3 && strcmp(S[i].k, k)) i++;
	float amp = 9000 * (gain < 0.15f ? 0.15f : gain);   /* (follows the volume, never silent) */
	int per = CLICK_RATE * S[i].ms / 1000, n = 0;
	for (int t = 0; t < 2 && S[i].f[t] > 0; t++)
		for (int j = 0; j < per && n < CLICK_RATE / 4; j++, n++) {
			float e = j < per / 8 ? (float)j / (per / 8) : j > per * 3 / 4 ? (float)(per - j) / (per / 4) : 1;
			int16_t v = (int16_t)(amp * e * sinf(2 * (float)M_PI * S[i].f[t] * j / CLICK_RATE));
			ck_buf[2 * n] = ck_buf[2 * n + 1] = v;
		}
	for (int j = 0; j < CLICK_RATE / 50 && n < CLICK_RATE / 4; j++, n++) ck_buf[2 * n] = ck_buf[2 * n + 1] = 0;   /* (20 ms quiet after) */
	return n;
}
static int ck_h, ck_quit;   /* (under ck_mu) the clicks' stream (0: none open); the program is ending: no new one */
static void *click_main(void *arg) {
	(void)arg;
	for (;;) {
		char k[16];
		pthread_mutex_lock(&ck_mu);
		while (!ck_want[0]) {
			struct timespec ts;
			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_sec += CLICK_IDLE_S;
			if (pthread_cond_timedwait(&ck_cv, &ck_mu, &ts) == ETIMEDOUT && !ck_want[0] && ck_h) {
				int h = ck_h;
				ck_h = 0;
				pthread_mutex_unlock(&ck_mu);
				a_drain(h), a_destroy(&h, NULL, NULL, NULL);   /* (quiet a while: the stream goes) */
				pthread_mutex_lock(&ck_mu);
			}
		}
		snprintf(k, sizeof(k), "%s", ck_want), ck_want[0] = 0;
		int h = ck_h, quit = ck_quit;
		pthread_mutex_unlock(&ck_mu);
		if (quit) return NULL;
		if (!h) {
			int cfg[4] = {2, 16, CLICK_RATE, 0};
			if (a_init(&h, cfg) != 0 || !h) { say_line("err -1 the click's stream failed"); continue; }
			pthread_mutex_lock(&ck_mu);
			if (ck_quit) {   /* (the end came while it opened: not left behind) */
				pthread_mutex_unlock(&ck_mu);
				a_destroy(&h, NULL, NULL, NULL);
				return NULL;
			}
			ck_h = h;
			pthread_mutex_unlock(&ck_mu);
		}
		int n = click_make(k);
		a_samples(h, ck_buf, 2 * n, NULL);
	}
	return NULL;
}
static void click_ask(const char *k) {   /* (the command loop: `click KIND`) */
	pthread_mutex_lock(&ck_mu);
	snprintf(ck_want, sizeof(ck_want), "%s", k);
	pthread_cond_signal(&ck_cv);
	pthread_mutex_unlock(&ck_mu);
}
static void click_start(void) {
	pthread_t tc;
	pthread_create(&tc, NULL, click_main, NULL);
}
/* ---- the end: the streams closed (2026-12-01; why: part 3's "the end"). The command loop's last act, before _exit:
 * the clicks' stream and the program's own. The play thread may be inside the mixer with it (audio_playWaveSamples
 * waits there for room): audio_destroyStream takes the stream from audiomgrd all the same (1 ms), and the thread in
 * the mixer then faults on the unmapped buffer (tried on the Kindle: SIGSEGV within 0.7 s), so a fault from here on is
 * the end it would have had anyway, without the core file. */
static void streams_end(void) {
	signal(SIGSEGV, end_now), signal(SIGBUS, end_now);
	pthread_mutex_lock(&ck_mu);
	int ch = ck_h;
	ck_h = 0, ck_quit = 1;
	pthread_mutex_unlock(&ck_mu);
	if (ch) a_destroy(&ch, NULL, NULL, NULL);
	int h = ahandle;
	if ((AUDIO_STREAM_OPEN) && h) a_destroy(&h, NULL, NULL, NULL);
}
#endif
#undef AUDIO_SHARED_PART
