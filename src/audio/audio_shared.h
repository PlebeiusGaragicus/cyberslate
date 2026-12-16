/*
 * audio_shared.h — shared code for the libaudioClient helpers (cyberslate-tts, cyberslate-play, cyberslate-noise, cyberslate-tone),
 * each with its own static state under `mu`. Included up to four times with AUDIO_SHARED_PART set:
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
 *   AUDIO_HOLD_SHIFT(d)   what else moves on by D seconds when a hold ends (the player's segments; others: nothing)
 *   AUDIO_STREAM_OPEN     a stream is open to pause or resume
 *   AUDIO_GOING           audio is going out now (out_main looks for the headphones every second then, else every 3 s)
 * Rebuild all audio helpers (tools/build.sh) after changing this file.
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
/* ---- Bluetooth's idle disconnect -------------------------------------------------------------------------------
 * acsbtfd disconnects the headphones 20 minutes after they connect (dynconfig btfd.btpowersave.timeout = 1200,
 * "BtService:PowerSaveTimeout:Disconnecting idle BT") unless a player is active, and it counts only Amazon's playermgr
 * (Audible), not our libaudioClient streams. playermgr's LIPC events are D-Bus signals (path /default, interface
 * com.lab126.playermgr) and acsbtfd's subscription doesn't check the sender: dbus-send's playermgrPlaybackStarted sets
 * its playerActive=1 (the timer is off), Stopped sets it back (20 minutes from then). Announced as playing when audio
 * is handed over, stopped on a pause, after 60 s with nothing to play (a stop, the end of the book), and on exit
 * (quit, EOF, SIGTERM). */
#include <sys/socket.h>
#include <sys/un.h>
#define AUDIO_BTD_SOCK "/var/run/cyberslate/btd.sock"
static int audio_btd_present(void) { return access(AUDIO_BTD_SOCK, R_OK | W_OK) == 0; }
static int audio_btd_connect(void) {
	int s = socket(AF_UNIX, SOCK_STREAM, 0);
	if (s < 0) return -1;
	struct sockaddr_un sa;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", AUDIO_BTD_SOCK);
	if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) { close(s); return -1; }
	return s;
}
static pthread_mutex_t bm = PTHREAD_MUTEX_INITIALIZER;   /* (one announcement at a time; never taken under mu) */
static void bt_send(int on) {   /* async-signal-safe: fork + execv, a grandchild so nothing is left to reap */
	if (audio_btd_present()) { bt_on = on; return; }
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
/* ---- shutdown ---------------------------------------------------------------------------------------------------
 * audiomgrd keeps the stream of a program that exits without audio_destroyStream, mapped and mixed, for as long as
 * audiomgrd runs: each leaked stream costs ~0.35% of a core at real-time priority while anything plays, so accumulated
 * leaks starve playback. Every exit path closes the streams (streams_end, part 4): `quit`, EOF, and SIGTERM/SIGINT,
 * which wake the command loop (cmd_read returns 0) rather than calling the mixer from the signal handler. If the main
 * loop doesn't exit within 1 s, SIGALRM forces an immediate exit. */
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
	if (audio_btd_present()) {
		char buf[1024];
		while (!quitting) {
			int s = audio_btd_connect();
			if (s < 0) { sleep(1); continue; }
			if (write(s, "subscribe\n", 10) < 0) { close(s); sleep(1); continue; }
			size_t len = 0;
			for (;;) {
				ssize_t n = read(s, buf + len, sizeof(buf) - 1 - len);
				if (n <= 0) break;
				len += (size_t)n;
				buf[len] = 0;
				char *nl;
				while ((nl = strchr(buf, '\n')) != NULL) {
					*nl = 0;
					int sid = 0;
					char op[24] = "";
					if (sscanf(buf, "event media %d %23s", &sid, op) == 2) {
						int code = !strcmp(op, "play") ? 0 : !strcmp(op, "pause") ? 1
							 : !strcmp(op, "stop") ? 2 : !strcmp(op, "next") ? 3
							 : !strcmp(op, "prev") ? 4 : -1;
						if (code >= 0) say_line("button %d", code);
					}
					size_t rem = len - (size_t)(nl - buf + 1);
					memmove(buf, nl + 1, rem);
					len = rem;
					buf[len] = 0;
				}
				if (len >= sizeof(buf) - 1) len = 0;
			}
			close(s);
			if (!quitting) sleep(1);
		}
		return NULL;
	}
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

/* ---- the headphones -------------------------------------------------------------------------------------------
 * The Kindle Basic has no speaker: audiomgrd → acsbtfd → Bluetooth headphones only. With none connected the mixer
 * still consumes audio at real-time pace and drops it, so without monitoring the app would advance silently. We poll
 * acsbtfd's BTstate (0 off, 1 on, 2 connected) through liblipc (a D-Bus call, no fork) every second while audio is
 * going out and every 3 s otherwise. When disconnected, audio is held (noout, which `stop`/`resume` cannot clear) and
 * "out 0" is sent to the app; when connected again, "out 1 NAME" is sent and the hold clears (the app pauses on
 * disconnect, so playback stays paused until it sends resume). Without liblipc, nothing is reported or held. */
/* BTstate can read 1 even when a headset is connected on A2DP (if acsbtfd restarted after the headset reconnected,
 * it misses the state). Before emitting "out 0", btstack.sh's `step` (next to our bin/) checks btmanagerd and
 * resyncs an already-connected audio device (~5 s, audio held meanwhile; ~0.2 s when nothing is connected). If the
 * headphones are back after `step`, no "out 0" is emitted. Rate-limited to once per 20 s; skipped if absent. */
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
/* out_looked: set (under mu, cv broadcast) once out_main has made its first check or found no liblipc. Running
 * liblipc's initial glib/D-Bus setup concurrently with audio_initializeStream on another thread crashes inside libc
 * (SIGSEGV), so stream opening waits until out_looked is set. */
static int out_looked;
static void out_looked_now(void) {
	pthread_mutex_lock(&mu);
	out_looked = 1;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
}
static void out_apply_btd(int on, const char *name, int *last, char *last_name, size_t lnsz) {
	const char *nm = name ? name : "";
	if (on == *last) {
		if (on && last_name && strcmp(last_name, nm) != 0) {
			snprintf(last_name, lnsz, "%s", nm);
			say_line("out 1 %s", nm);
		}
		return;
	}
	pthread_mutex_lock(&mu);
	int r = hold_change(&noout, !on);
	pthread_mutex_unlock(&mu);
	if (r > 0 && AUDIO_STREAM_OPEN) a_pause(ahandle), bt_stopped();
	else if (r < 0 && AUDIO_STREAM_OPEN) a_resume(ahandle);
	if (last_name) snprintf(last_name, lnsz, "%s", on ? nm : "");
	if (on) say_line("out 1 %s", nm);
	else say_line("out 0");
	*last = on;
}
static void out_btd_emit_slots(int sc[2], char sn[2][64], int *last, char *last_name, size_t lnsz) {
	int on = (sc[0] || sc[1]) ? 1 : 0;
	char nm[140] = "";
	if (sc[0] && sc[1]) snprintf(nm, sizeof(nm), "%s + %s", sn[0][0] ? sn[0] : "Headset 1", sn[1][0] ? sn[1] : "Headset 2");
	else if (sc[0]) snprintf(nm, sizeof(nm), "%s", sn[0]);
	else if (sc[1]) snprintf(nm, sizeof(nm), "%s", sn[1]);
	out_apply_btd(on, nm, last, last_name, lnsz);
}
static void *out_main(void *arg) {
	(void)arg;
	if (audio_btd_present()) {
		int last = -1, sc[2] = {0, 0};
		char sn[2][64] = {{0}, {0}};
		char last_name[140] = "";
		char buf[2048];
		while (!quitting) {
			int s = audio_btd_connect();
			if (s < 0) {
				if (!out_looked) { out_apply_btd(0, "", &last, last_name, sizeof(last_name)); out_looked_now(); }
				sleep(1);
				continue;
			}
			if (write(s, "subscribe\ndump\n", 15) < 0) { close(s); sleep(1); continue; }
			size_t len = 0;
			for (;;) {
				ssize_t n = read(s, buf + len, sizeof(buf) - 1 - len);
				if (n <= 0) break;
				len += (size_t)n;
				buf[len] = 0;
				char *nl;
				while ((nl = strchr(buf, '\n')) != NULL) {
					*nl = 0;
					int sid = 0, conn = 0, a2dp = 0, hfp = 0, vol = 0, batt = 0, chg = 0, off = 0;
					char addr[32] = "", pin[32] = "";
					if (buf[0] == 'L' && buf[1] == ' ' &&
					    sscanf(buf + 2, "%d %31s %d %d %d %d %d %d %31s %n",
						   &sid, addr, &conn, &a2dp, &hfp, &vol, &batt, &chg, pin, &off) >= 9 &&
					    (sid == 1 || sid == 2)) {
						sc[sid - 1] = (a2dp > 0);
						const char *nm = (off > 0 && strcmp(buf + 2 + off, "-") != 0) ? buf + 2 + off : "";
						snprintf(sn[sid - 1], sizeof(sn[sid - 1]), "%s", nm);
					} else if (!strcmp(buf, "END")) {
						out_btd_emit_slots(sc, sn, &last, last_name, sizeof(last_name));
						if (!out_looked) out_looked_now();
					} else if (!strncmp(buf, "event slot ", 11) &&
						   sscanf(buf + 11, "%d %31s conn=%d a2dp=%d hfp=%d vol=%d batt=%d chg=%d %n",
							  &sid, addr, &conn, &a2dp, &hfp, &vol, &batt, &chg, &off) >= 8 &&
						   (sid == 1 || sid == 2)) {
						sc[sid - 1] = (a2dp > 0);
						const char *nm = (off > 0 && strcmp(buf + 11 + off, "-") != 0) ? buf + 11 + off : "";
						snprintf(sn[sid - 1], sizeof(sn[sid - 1]), "%s", nm);
						out_btd_emit_slots(sc, sn, &last, last_name, sizeof(last_name));
						if (!out_looked) out_looked_now();
					} else if (!strncmp(buf, "event state OFF", 15)) {
						sc[0] = sc[1] = 0;
						out_btd_emit_slots(sc, sn, &last, last_name, sizeof(last_name));
						if (!out_looked) out_looked_now();
					}
					size_t rem = len - (size_t)(nl - buf + 1);
					memmove(buf, nl + 1, rem);
					len = rem;
					buf[len] = 0;
				}
				if (len >= sizeof(buf) - 1) len = 0;
			}
			close(s);
			if (!quitting) sleep(1);
		}
		return NULL;
	}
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
/* After audio_flushStream, audiomgrd takes ~0.8 s more and then refuses writes (audio_playWaveSamples blocks 3 s,
 * rc 3), so callers close and reopen the stream on stop instead of flushing. */
/* Bluetooth headphones can stay silent on a new stream when absolute volume is out of step until volume is nudged.
 * audiomgrd has an asymmetric LIPC scale (audiomgrd @ 0x2646e): get returns 10..80, while set takes 1..8 and
 * multiplies by 10 (clamping any input > 7 to 80, which maps to AlgoRampGain table[155] = 5.0119x / +14.0 dB and
 * hard-clips >40% of samples on full-scale music). Setting 5 gives OutputStreamVolume=50 -> table[125] = 0.8912x
 * (-1.00 dB): 0% clipping with 1 dB headroom before Speex resampling + SBC. Nudge 4 -> 5 (-i int) whenever a stream
 * opens (in the background: never holds up audio). */
static void volume_nudge(void) {
	if (audio_btd_present()) return;
	if (system("( v=$(lipc-get-prop com.lab126.audiomgrd speakerVolume 2>/dev/null); case \"$v\" in ''|*[!0-9]*) exit 0;; esac; "
		   "lipc-set-prop -i com.lab126.audiomgrd speakerVolume 4; "
		   "lipc-set-prop -i com.lab126.audiomgrd speakerVolume 5 ) >/dev/null 2>&1 &") != 0) {}
}
#elif AUDIO_SHARED_PART == 4
/* ---- the clicks: short audio feedback for play/pause/skip taps on a second stream of its own (the main stream
 * buffers ~0.7 s, which would delay clicks), opened on first use and closed after CLICK_IDLE_S idle; scaled by `gain`.
 * Used by cyberslate-play, cyberslate-tts and cyberslate-noise (`click play|pause|back|fwd`). --------------------------------- */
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
#ifdef BTD_PCM_H
			if (a_init_click(&h, cfg) != 0 || !h) { say_line("err -1 the click's stream failed"); continue; }
#else
			if (a_init(&h, cfg) != 0 || !h) { say_line("err -1 the click's stream failed"); continue; }
#endif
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
/* ---- shutdown: close all streams (see part 3). The command loop's last act before _exit: closes the clicks' stream
 * and the main stream. The play thread may still be blocked inside audio_playWaveSamples; audio_destroyStream tears
 * down the stream in audiomgrd anyway (~1 ms), after which the blocked thread faults on the unmapped buffer (SIGSEGV
 * within ~0.7 s), so SIGSEGV/SIGBUS are routed to end_now to exit cleanly without dumping core. */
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
