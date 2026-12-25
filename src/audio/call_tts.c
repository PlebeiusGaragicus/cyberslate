/* call_tts.c — 24 kHz->8/16 kHz resampler, ABVStudio TTS HTTP stream & tts_main */
#include "call_int.h"

/* ---- speaking: sentences to ABVStudio's voice, its 24 kHz PCM down to the link's rate (8 or 16 kHz) --------------------- */
void sent_push(const char *s, unsigned for_turn, unsigned for_round)
{
	pthread_mutex_lock(&mu);
	if (for_turn == turn && !quitting) {
		preview_active = 0;
		SentNode *n = malloc(sizeof *n);
		char *cp = n ? strdup(s) : NULL;
		if (n && cp) {
			n->text = cp, n->turn = for_turn, n->round = for_round, n->pgen = 0, n->preview = 0, n->next = NULL;
			if (sq_tail)
				sq_tail->next = n;
			else sq_head = n;
			sq_tail = n, sq_len++;
			pthread_cond_broadcast(&cv);
		} else {
			free(n), free(cp);
		}
	}
	pthread_mutex_unlock(&mu);
}
static float lp24[63];
/* 24 → 16 kHz is 2/3: the samples as if at 48 kHz (a zero between each two), low-passed at 7 kHz, every third kept.
 * lp48's even taps make the outputs that fall on an input sample, its odd taps the ones that fall between two */
static float lp48[126];
void lp_init(void)   /* 3.4 kHz at 24 kHz and 7 kHz at 48 kHz, Hamming, unity at DC */
{
	double g = 0;
	for (int n = 0; n < 63; n++) {
		double t = n - 31, fc = 3400.0 / 24000.0;
		double s = t ? sin(2 * M_PI * fc * t) / (M_PI * t) : 2 * fc;
		lp24[n] = (float)(s * (0.54 - 0.46 * cos(2 * M_PI * n / 62)));
		g += lp24[n];
	}
	for (int n = 0; n < 63; n++)
		lp24[n] = (float)(lp24[n] / g);
	g = 0;
	for (int n = 0; n < 126; n++) {
		double t = n - 62.5, fc = 7000.0 / 48000.0;
		double s = sin(2 * M_PI * fc * t) / (M_PI * t);
		lp48[n] = (float)(s * (0.54 - 0.46 * cos(2 * M_PI * n / 125)));
		g += lp48[n];
	}
	for (int n = 0; n < 126; n++)
		lp48[n] = (float)(lp48[n] / g * 2);   /* (×2: half the 48 kHz samples are the zeros) */
}
/* 24 kHz samples → the link's rate, pushed to the headset (the state carried from one piece of a reply to the next) */
typedef struct { float hist24[63]; int hp, phase, wide; } Down;
static void down_push(Down *d, const int16_t *x, size_t nx, unsigned for_turn, int preview, unsigned for_pgen)
{
	int16_t out[4096 / 3 + 8];
	size_t m = 0;
	for (size_t i = 0; i < nx; i++) {   /* s16 24 kHz → low-passed → every third: 8 kHz */
		d->hist24[d->hp] = x[i], d->hp = (d->hp + 1) % 63;
		if (d->wide) {   /* … or 16 kHz: of each three input samples' six 48 kHz places, the first and the fourth */
			if (d->phase != 2) {
				float acc = 0;
				const float *h = lp48 + (d->phase == 1);   /* (the fourth place is the one after the second sample) */
				for (int t = 0; t < 63; t++)
					acc += h[2 * t] * d->hist24[(d->hp + 62 - t) % 63];
				acc *= 0.45f;
				out[m++] = (int16_t)fmaxf(-32767.f, fminf(32767.f, acc));
			}
			d->phase = (d->phase + 1) % 3;
		} else if (++d->phase == 3) {
			float acc = 0;
			d->phase = 0;
			for (int t = 0; t < 63; t++)
				acc += lp24[t] * d->hist24[(d->hp + t) % 63];
			acc *= 0.45f;   /* (CVSD's slope limit, and the ear: a calm level) */
			out[m++] = (int16_t)fmaxf(-32767.f, fminf(32767.f, acc));
		}
		if (m >= sizeof out / sizeof out[0] - 2)
			tx_push(out, m, for_turn, preview, for_pgen), m = 0;
	}
	if (m)
		tx_push(out, m, for_turn, preview, for_pgen);
}
/* Kokoro voices (bm_george: language letter, f/m, _name) honor the request's "speed" field; cloned Studio voices
 * (mine:…) ignore it, so their speed is applied locally with Sonic (preserving pitch). */
static int kokoro(const char *v) { return v[0] >= 'a' && v[0] <= 'z' && (v[1] == 'f' || v[1] == 'm') && v[2] == '_' && v[3]; }
void speak(const char *text, unsigned for_turn, int preview, unsigned for_pgen)
{
	pthread_mutex_lock(&mu);
	double sp = speed;
	char vc[64];
	snprintf(vc, sizeof vc, "%s", voice);
	pthread_mutex_unlock(&mu);
	int ours = !kokoro(vc) && fabs(sp - 1) > 0.01;
	Buf j = {0};
	bputs(&j, "{\"input\":");
	bquote(&j, text);
	bputs(&j, ",\"voice\":");
	bquote(&j, vc);
	char spj[48];
	snprintf(spj, sizeof spj, ",\"speed\":%.2f", ours ? 1.0 : sp);
	bputs(&j, spj);
	bputs(&j, ",\"response_format\":\"pcm\"}");
	int fd = open(TTS_JSON, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0 || write(fd, j.s, j.n) != (ssize_t)j.n) {
		if (fd >= 0)
			close(fd);
		free(j.s);
		return;
	}
	close(fd);
	free(j.s);
	char harg[280], darg[280];
	snprintf(harg, sizeof harg, "@%s", HDR_ABV);
	snprintf(darg, sizeof darg, "@%s", TTS_JSON);
	char *const av[] = {"curl", "-sS", "-f", "-N", "-m", "120", "-H", harg, "-H", "content-type: application/json",
			    "--data-binary", darg, tts_url, NULL};
	int rfd;
	pid_t pid = curl_start_(av, &rfd, 1);
	if (pid < 0)
		return;
	Down d = {.wide = sco_tx_rate() == 16000};
	sonicStream so = ours ? sonicCreateStream(24000, 1) : NULL;
	if (so)
		sonicSetSpeed(so, (float)sp);
	unsigned char carry = 0;
	int have_carry = 0, stale = 0;
	uint8_t b[4096 + 1];
	int16_t x[4096 / 2 + 1], y[8192];
	ssize_t r;
	while ((r = read(rfd, b + have_carry, 4096)) > 0) {
		if (have_carry)
			b[0] = carry;
		size_t n = (size_t)r + (size_t)have_carry, nx = 0;
		have_carry = n & 1;
		if (have_carry)
			carry = b[n - 1];
		for (size_t i = 0; i + 1 < n; i += 2)
			x[nx++] = (int16_t)(b[i] | b[i + 1] << 8);
		pthread_mutex_lock(&mu);
		stale = tx_stale(for_turn, preview, for_pgen);
		pthread_mutex_unlock(&mu);
		if (stale)
			break;
		if (!so) {
			down_push(&d, x, nx, for_turn, preview, for_pgen);
			continue;
		}
		sonicWriteShortToStream(so, x, (int)nx);
		int got;
		while ((got = sonicReadShortFromStream(so, y, (int)(sizeof y / sizeof y[0]))) > 0)
			down_push(&d, y, (size_t)got, for_turn, preview, for_pgen);
	}
	if (so) {
		if (!stale) {
			int got;
			sonicFlushStream(so);
			while ((got = sonicReadShortFromStream(so, y, (int)(sizeof y / sizeof y[0]))) > 0)
				down_push(&d, y, (size_t)got, for_turn, preview, for_pgen);
		}
		sonicDestroyStream(so);
	}
	curl_end(pid, rfd);
}
void *tts_main(void *arg)
{
	(void)arg;
	size_t lookahead = (size_t)sco_tx_rate() * 5;   /* keep ~5 s buffered ahead so voice/speed changes take effect promptly */
	for (;;) {
		pthread_mutex_lock(&mu);
		while (!quitting && (!sq_head || barge_held || dictating || (sq_head->turn == turn && tx_len > lookahead))) {
			int waited = sq_head && sq_head->turn == turn && tx_len > lookahead;
			if (waited)
				tx_waiting++;
			pthread_cond_wait(&cv, &mu);
			if (waited)
				tx_waiting--;
		}
		if (quitting) {
			pthread_mutex_unlock(&mu);
			return NULL;
		}
		SentNode *node = sq_head;
		sq_head = node->next;
		if (!sq_head)
			sq_tail = NULL;
		sq_len--;
		char *s = node->text;
		unsigned t = node->turn;
		unsigned rd = node->round;
		unsigned pgen = node->pgen;
		int preview = node->preview;
		free(node);
		int live = t == turn && (!preview || pgen == preview_gen);
		if (live) {
			tts_busy = 1;
			if (!preview)
				preview_active = 0;
			if (state == THINKING || (preview && state == LISTENING))
				set_state(SPEAKING);
		}
		pthread_mutex_unlock(&mu);
		if (live) {
			if (!preview) {
				if (rd && rd != last_emitted_round) {
					say("turn_seg %u", rd);
					last_emitted_round = rd;
				}
				say("agent %s", s);
			}
			speak(s, t, preview, pgen);
			pthread_mutex_lock(&mu);
			tts_busy = 0;
			pthread_mutex_unlock(&mu);
		}
		free(s);
	}
}

