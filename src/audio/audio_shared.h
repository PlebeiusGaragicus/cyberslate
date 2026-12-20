/*
 * audio_shared.h — shared code for the audio helpers (cyberslate-tts, cyberslate-play, cyberslate-noise, cyberslate-tone),
 * streaming PCM directly to cyberslate-btd (/var/run/cyberslate/a2dp.pcm) and tracking headset presence via btd.sock.
 *
 * Included up to four times with AUDIO_SHARED_PART set:
 *   1  say_line, now_s
 *   2  pend_add, pend_flush, wait_until, hold_change
 *   3  bt_playing, bt_stopped, term_init, cmd_read, out_main (btd.sock)
 *   4  click_main, click_ask, click_start, streams_end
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
static volatile sig_atomic_t bt_on;
static void bt_playing(void);
static void bt_stopped(void);
static void pend_add(double t, const char *fmt, ...) {
	if (npend == MAXPEND) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(pend[npend].line, sizeof(pend[0].line), fmt, ap);
	va_end(ap);
	pend[npend++].t = t;
}
static void pend_flush(void) {
	if (HELD) return;
	double now = now_s();
	int k = 0;
	while (k < npend && pend[k].t <= now) say_line("%s", pend[k++].line);
	memmove(pend, pend + k, sizeof(Pend) * (size_t)(npend - k));
	npend -= k;
}
static void wait_until(double t) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	double d = t - now_s();
	if (d <= 0) return;
	if (d > 1) d = 1;
	long ns = ts.tv_nsec + (long)(d * 1e9);
	ts.tv_sec += ns / 1000000000L, ts.tv_nsec = ns % 1000000000L;
	pthread_cond_timedwait(&cv, &mu, &ts);
}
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
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#define AUDIO_BTD_SOCK "/var/run/cyberslate/btd.sock"
static const char *audio_btd_sock(void) {
	const char *p = getenv("CYBERSLATE_BTD_SOCK");
	return (p && *p) ? p : AUDIO_BTD_SOCK;
}
static int audio_btd_connect(void) {
	int s = socket(AF_UNIX, SOCK_STREAM, 0);
	if (s < 0) return -1;
	struct sockaddr_un sa;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", audio_btd_sock());
	if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) { close(s); return -1; }
	return s;
}
static void bt_playing(void) { bt_on = 1; }
static void bt_stopped(void) { bt_on = 0; }

static int term_fd[2] = {-1, -1};
static void end_now(int sig) { (void)sig; bt_on = 0; _exit(0); }
static void on_term(int sig) {
	if (term_fd[1] < 0 || write(term_fd[1], "x", 1) < 0) end_now(sig);
	alarm(1);
}
static void term_init(void) {
	if (pipe(term_fd) < 0) term_fd[0] = term_fd[1] = -1;
	for (int k = 0; k < 2 && term_fd[k] >= 0; k++)
		fcntl(term_fd[k], F_SETFD, FD_CLOEXEC), fcntl(term_fd[k], F_SETFL, O_NONBLOCK);
	signal(SIGALRM, end_now);
	signal(SIGTERM, on_term), signal(SIGINT, on_term);
}
static ssize_t cmd_read(char *b, size_t n) {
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
#elif AUDIO_SHARED_PART == 4
#define CLICK_RATE 44100
#define CLICK_IDLE_S 10
static pthread_mutex_t ck_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ck_cv = PTHREAD_COND_INITIALIZER;
static char ck_want[16];
static int16_t ck_buf[2 * CLICK_RATE / 4];
static int click_make(const char *k) {
	static const struct { const char *k; float f[2]; int ms; } S[] = {
		{"play", {660, 990}, 45}, {"pause", {990, 660}, 45}, {"fwd", {1320, 0}, 30}, {"back", {880, 0}, 30}};
	int i = 0;
	while (i < 3 && strcmp(S[i].k, k)) i++;
	float amp = 9000 * (gain < 0.15f ? 0.15f : gain);
	int per = CLICK_RATE * S[i].ms / 1000, n = 0;
	for (int t = 0; t < 2 && S[i].f[t] > 0; t++)
		for (int j = 0; j < per && n < CLICK_RATE / 4; j++, n++) {
			float e = j < per / 8 ? (float)j / (per / 8) : j > per * 3 / 4 ? (float)(per - j) / (per / 4) : 1;
			int16_t v = (int16_t)(amp * e * sinf(2 * (float)M_PI * S[i].f[t] * j / CLICK_RATE));
			ck_buf[2 * n] = ck_buf[2 * n + 1] = v;
		}
	for (int j = 0; j < CLICK_RATE / 50 && n < CLICK_RATE / 4; j++, n++) ck_buf[2 * n] = ck_buf[2 * n + 1] = 0;
	return n;
}
static int ck_h, ck_quit;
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
				a_drain(h), a_destroy(&h, NULL, NULL, NULL);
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
			if (ck_quit) {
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
static void click_ask(const char *k) {
	pthread_mutex_lock(&ck_mu);
	snprintf(ck_want, sizeof(ck_want), "%s", k);
	pthread_cond_signal(&ck_cv);
	pthread_mutex_unlock(&ck_mu);
}
static void click_start(void) {
	pthread_t tc;
	pthread_create(&tc, NULL, click_main, NULL);
}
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
