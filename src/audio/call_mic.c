/* call_mic.c — RNNoise VAD, barge-in state machine, PTT/Continuous capture & rx_main */
#include "call_int.h"

/* ---- hearing: the mic, cleaned, and the VAD's state machine ---------------------------------------------------------- */
#define FRAMES_START 5      /* 50 ms of voice: a phrase begins (listening) */
#define VAD_BARGE_THR 0.75f /* RNNoise speech probability per 10 ms frame for barge-in */
#define VAD_BARGE_WIN 25    /* 250 ms sliding window (tolerates brief consonant dips) */
#define VAD_BARGE_NEED 15   /* >= 150 ms of voice in the 250 ms window triggers barge-in */
#define FRAMES_END 85       /* 0.85 s under the VAD: the phrase is over */
/* Wait 1.2 s (instead of 0.85 s) when under 1 s of the utterance was sure voice, so brief fillers ("I mean", "Well,")
 * while thinking don't trigger a turn prematurely. */
#define FRAMES_END_SHORT 120
#define FRAMES_SHORT 100
/* Require at least 0.25 s of sure voice before sending to STT; shorter noise blips followed by silence otherwise
 * reach the transcriber as near-silence and trigger hallucinated short phrases ("Yeah", "Okay"). */
#define VAD_SURE 0.7f
#define BG_RESUME_FRAMES 150   /* 1.5 s quiet after an automatic barge-in with no words: resume paused TTS */
#define BG_MAX_FRAMES 300      /* 3.0 s total cap without STT words (room noise must never stall or drop a reply) */
int waves;   /* --wave */
int ptt;     /* (mu) push to talk: `talk` begins a phrase and `send` ends it; the voice alone starts nothing */
int continuous_mode;   /* (mu) Continuous: On in UI (explicit-send mode with immediate VAD barge-in) */
int cont_armed;        /* (mu) Continuous has played its C5->G5 start chime (stays 1 across replies/barge-in) */
int send_req;   /* (mu) `send` asked: flush all held chunks and send */
char save_dir[512];   /* --save-dir DIR: durable storage for offline/untranscribed WAVs (never unlinked on exit) */
HoldChunk *hq_head, *hq_tail;   /* (mu) the chunks in the order they were said, until their words are kept for `send` */
HoldChunk *hq_busy;             /* (mu) the one stt_main is writing out: a `reset` marks it (`drop`) and leaves it */
int hold_pending, hold_chunked; /* (mu) chunks queued + transcribing; 1 if an earlier segment already flushed in this hold */
int last_saved_cnt, last_saved_secs;   /* (mu) last emitted `saved N SECS` state */
char *held;                     /* (mu) dynamically-grown accumulated PTT words for `send` */
size_t held_len, held_cap;
/* Reading ahead (--prefill): while a turn is being said, the model is given what has been said of it so far, so that
 * the turn's own request finds all but its last words already read (ahead_note, read_ahead). */
int prefill;                    /* --prefill, and a model of the Studio's */
char *pf_want;                  /* (mu) the words so far, for the worker to have read (NULL: nothing new) */
int pf_asked;                   /* (mu) how many words the last asking had */
int voiced, quiet, sure;   /* (mu) the VAD's run of voice, of quiet, and the sure voice in the phrase */
int voice_reported;        /* (mu) 1 once `voiced 1` was emitted for the current HEARING phrase */
void voiced_set(int on)    /* (under mu) tell the UI whether the active HEARING phrase has sure speech */
{
	on = on ? 1 : 0;
	if (voice_reported != on) {
		voice_reported = on;
		say("voiced %d", on);
	}
}
void saved_report(int extra_cnt, int extra_secs)   /* (under mu) report offline saved audio to UI */
{
	int cnt = extra_cnt;
	size_t samps = 0;
	for (HoldChunk *h = hq_head; h; h = h->next)
		if (h->offline && !h->done)
			cnt++, samps += h->n;
	int secs = extra_secs + (int)((samps + 8000) / 16000);
	if (cnt > 0 && secs < 1)
		secs = 1;
	if (cnt != last_saved_cnt || secs != last_saved_secs) {
		last_saved_cnt = cnt, last_saved_secs = secs;
		say("saved %d %d", cnt, secs);
	}
}
int ptt_grow(size_t need)   /* (under mu) ensure ptt_pcm holds at least NEED samples */
{
	if (need <= ptt_cap)
		return 0;
	if (need > PTT_MAX)
		return -1;
	size_t c = ptt_cap ? ptt_cap * 2 : (16000 * 16);
	while (c < need)
		c *= 2;
	if (c > PTT_MAX)
		c = PTT_MAX;
	int16_t *x = realloc(ptt_pcm, c * sizeof *x);
	if (!x)
		return -1;
	ptt_pcm = x, ptt_cap = c;
	return 0;
}
void held_append(const char *s)   /* (under mu) */
{
	size_t sl = strlen(s), need = held_len + sl + (held_len ? 2 : 1);
	if (need > held_cap) {
		size_t c = held_cap ? held_cap * 2 : 4096;
		while (c < need)
			c *= 2;
		char *x = realloc(held, c);
		if (!x)
			return;
		held = x, held_cap = c;
	}
	if (held_len)
		held[held_len++] = ' ';
	memcpy(held + held_len, s, sl + 1);
	held_len += sl;
}
int count_words(const char *s);
/* (under mu) The words of the turn so far: what is kept for `send`, and LOCKED, the words of the phrase being said
 * that the transcriber will not change. Asked of the worker at the first word (the instructions, the tools and the
 * conversation are read then, while the rest is said) and again every PF_STEP words. */
void ahead_note(const char *locked)
{
	size_t ll = locked ? strlen(locked) : 0;
	if (!prefill || (!held_len && !ll))
		return;
	char *d = malloc(held_len + ll + 2);
	if (!d)
		return;
	snprintf(d, held_len + ll + 2, "%s%s%s", held_len ? held : "", held_len && ll ? " " : "", ll ? locked : "");
	int w = count_words(d);
	if (w < 1 || (pf_asked && w < pf_asked + PF_STEP)) {
		free(d);
		return;
	}
	free(pf_want);
	pf_want = d, pf_asked = w;
	pthread_cond_broadcast(&cv);
}
void ahead_drop(void)   /* (under mu) the turn is sent, or the conversation begun again: nothing more of it to read */
{
	free(pf_want);
	pf_want = NULL, pf_asked = 0;
}
int undone_chunks(void)   /* (under mu) chunks still waiting to be transcribed */
{
	int n = 0;
	for (HoldChunk *h = hq_head; h; h = h->next)
		if (!h->done)
			n++;
	return n;
}
void hold_enqueue_owned(int16_t *pcm, size_t n, int cont, unsigned seq, int offline)   /* (under mu) takes ownership of PCM */
{
	HoldChunk *hc = calloc(1, sizeof *hc);
	if (!hc) {
		free(pcm);
		return;
	}
	hc->seq = seq, hc->pcm = pcm, hc->n = n, hc->cont = cont, hc->offline = offline;
	if (hq_tail)
		hq_tail->next = hc;
	else hq_head = hc;
	hq_tail = hc;
	hold_pending++;
	say("holding %d", undone_chunks());
	if (offline)
		saved_report(0, 0);
	pthread_cond_broadcast(&cv);
}
void hold_enqueue(const int16_t *pcm, size_t n, int cont, int offline)   /* (under mu) copies PCM */
{
	int16_t *cp = malloc(n * sizeof *cp);
	if (!cp)
		return;
	memcpy(cp, pcm, n * sizeof *cp);
	unsigned seq = live_seq++;
	if (!live_seq)
		live_seq = 1;
	hold_enqueue_owned(cp, n, cont, seq, offline);
}
void sent_clear(void)   /* (under mu) drop queued sentences on cut-in or exit */
{
	while (sq_head) {
		SentNode *n = sq_head;
		sq_head = n->next;
		free(n->text), free(n);
	}
	sq_tail = NULL, sq_len = 0;
}
/* A barge-in pauses playback rather than cutting immediately: output to the headset stops and no next sentence starts,
 * while generation and TTS keep buffering behind the pause. Once STT returns actual words, the answer is cut (`cut`)
 * and the new turn runs; if STT returns empty or too little sure voice was heard, playback resumes where it paused. */
static int popcnt32(uint32_t x)
{
	int n = 0;
	for (; x; x &= x - 1)
		n++;
	return n;
}
void cut_in(void)   /* (under mu) what it is saying or about to say stops, and whatever it was doing for the turn */
{
	if (!preview_active && (state == THINKING || state == SPEAKING || (barge_held && (barge_state == THINKING || barge_state == SPEAKING))))
		say("cut");
	barge_held = 0;
	barge_auto = 0;
	barge_auto_frames = 0;
	barge_hangup = 0;
	hangup = 0;
	vad_win = 0;
	preview_active = 0;
	pip_only_tx = 0;
	turn++, tx_len = 0;
	sent_clear();
	if (ptt && state == HEARING && sure >= FRAMES_PTT)
		voiced_set(1);
	pthread_cond_broadcast(&cv);
	kill_kids();
}
void barge_hold(void)   /* (under mu) a barge-in: what it says pauses (a second one before the first's words: a cut unless PTT) */
{
	if (barge_held) {
		if (ptt)
			return;
		cut_in();
		say("note barge-in again: cut");
		return;
	}
	barge_held = 1, barge_state = state, barge_hangup = hangup;
	say("note barge-in: the answer paused");
}
void barge_resume(void)   /* (under mu) no words in it: the answer goes on from where it paused */
{
	barge_held = 0, barge_auto = 0, barge_auto_frames = 0, vad_win = 0, hangup = barge_hangup;
	set_state(barge_state == SPEAKING || tx_len || sq_len ? SPEAKING : !answer_done ? THINKING : LISTENING);
	say("note barge-in without words: the answer goes on");
	pthread_cond_broadcast(&cv);
}
void barge_auto_cancel(void)   /* (under mu) drop an unconfirmed Continuous auto-barge and resume paused TTS */
{
	barge_auto = 0;
	barge_auto_frames = 0;
	ptt_n = 0, voiced = 0, quiet = 0, sure = 0, hold_chunked = 0, vad_win = 0;
	voiced_set(0);
	live_seq++;
	if (!live_seq)
		live_seq = 1;
	barge_resume();
	say("holding %d", undone_chunks());
}
int count_words(const char *s)
{
	int n = 0, in_w = 0, has_alnum = 0;
	for (const unsigned char *p = (const unsigned char *)s; p && *p; p++) {
		unsigned char c = *p;
		if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
			if (in_w && has_alnum)
				n++;
			in_w = 0, has_alnum = 0;
		} else {
			in_w = 1;
			if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c >= 0x80)
				has_alnum = 1;
		}
	}
	if (in_w && has_alnum)
		n++;
	return n;
}
void phrase_begin(void)   /* (under mu) a phrase from here, the 0.5 s before it in front */
{
	nutt = 0;
	ptt_n = 0;
	if (ptt) {
		if (!ptt_grow(PRE))
			for (size_t i = 0; i < PRE; i++)
				ptt_pcm[ptt_n++] = pre[(pre_pos + i) % PRE];
		live_seq++;
		if (!live_seq)
			live_seq = 1;
	} else {
		for (size_t i = 0; i < PRE; i++)
			utt[nutt++] = pre[(pre_pos + i) % PRE];
	}
	hangup = 0;   /* (you went on: the call doesn't end under you) */
	quiet = 0, sure = voiced, hold_chunked = 0;
	voiced_set(ptt && !(barge_auto && barge_held) && sure >= FRAMES_PTT);
	set_state(HEARING);
	pthread_cond_broadcast(&cv);
}
void phrase_end(int need)   /* (under mu) handed over when there is enough of it and NEED frames were sure voice */
{
	if (nutt > PRE + 16000 / 3 && sure >= need) {
		memcpy(utt_copy, utt, nutt * sizeof utt[0]), ncopy = nutt;
		utt_ready = 1, utt_barge = barge_held;
		if (!barge_held)
			turn++, preview_active = 0;   /* (a barge-in's: the answer's turn is ended only once its words have come) */
		set_state(THINKING);
		pthread_cond_broadcast(&cv);
	} else if (barge_held)
		barge_resume();
	else {
		set_state(LISTENING);
		if (ptt)
			say("unheard");
	}
	nutt = 0, voiced = 0;
	voiced_set(0);
}
void phrase_chunk(void)   /* (under mu) PTT silence boundary (or safety cap): hand off cleanly and keep hearing */
{
	if (ptt_pcm && ptt_n > 0 && sure >= FRAMES_PTT) {
		int16_t *owned = ptt_pcm;
		size_t n = ptt_n;
		unsigned seq = live_seq;
		ptt_pcm = NULL, ptt_n = 0, ptt_cap = 0;
		live_seq++;
		if (!live_seq)
			live_seq = 1;
		hold_enqueue_owned(owned, n, hold_chunked, seq, 0);
		hold_chunked = 1;
	} else {   /* (no sure voice in it: dropped, and the live stream begun again: what it was sent is not in ptt_pcm now) */
		ptt_n = 0;
		live_seq++;
		if (!live_seq)
			live_seq = 1;
	}
	nutt = 0, sure = 0, voiced = 0, quiet = 0;
	voiced_set(0);
}
int phrase_hold(int with_cue)   /* (under mu) a held phrase ends (`pause`, `send`): written out and kept; returns 1 if speech was queued */
{
	int got = 0;
	barge_auto = 0;
	barge_auto_frames = 0;
	if (with_cue)
		cue(0);
	if (hold_chunked) {
		if (ptt_pcm && ptt_n > 16000 / 5 && sure >= FRAMES_PTT / 2) {
			int16_t *owned = ptt_pcm;
			size_t n = ptt_n;
			unsigned seq = live_seq;
			ptt_pcm = NULL, ptt_n = 0, ptt_cap = 0;
			live_seq++;
			if (!live_seq)
				live_seq = 1;
			hold_enqueue_owned(owned, n, 1, seq, 0);
		} else {
			ptt_n = 0;
		}
		got = 1;
	} else if (ptt_pcm && ptt_n > PRE + 16000 / 5 && sure >= FRAMES_PTT) {
		int16_t *owned = ptt_pcm;
		size_t n = ptt_n;
		unsigned seq = live_seq;
		ptt_pcm = NULL, ptt_n = 0, ptt_cap = 0;
		live_seq++;
		if (!live_seq)
			live_seq = 1;
		hold_enqueue_owned(owned, n, 0, seq, 0);
		got = 1;
	} else {
		ptt_n = 0;
		if (barge_held && !held_len && !hq_head && !hold_pending) {
			/* Accidental hold-to-talk with no words spoken: resume paused generation/TTS seamlessly */
			nutt = 0, voiced = 0, hold_chunked = 0;
			voiced_set(0);
			barge_resume();
			return 0;
		}
		say("unheard");
	}
	voiced_set(0);
	set_state(LISTENING);
	nutt = 0, voiced = 0, hold_chunked = 0;
	return got;
}
/* End an active in-call dictation session (called with neither mu nor dict_mu held). KEEP=1 finalizes the WAV and
 * plays end beeps; KEEP=0 cancels quietly (or emits ERR_MSG if non-NULL). */
void dict_end(int keep, const char *err_msg)
{
	double secs = 0;
	pthread_mutex_lock(&dict_mu);
	int was = dict_rec.on;
	int ok = was ? sco_dict_finish(&dict_rec, keep, &secs) : 0;
	pthread_mutex_unlock(&dict_mu);
	if (!was)
		return;
	pthread_mutex_lock(&mu);
	dictating = 0;
	voiced = 0, quiet = 0, vad_win = 0;
	if (keep && ok) {
		/* Dictation borrowed this call's link, which stays open: play falling "paused" cue, not "ended". */
		sco_cue_push(dict_txq, DTXQ, dtx_head, &dtx_len, sco_tx_rate(), (size_t)sco_tx_samples(), CUE_PAUSE);
		cue_until = sco_now() + 0.7;
	} else if (!keep) {
		dtx_len = 0;
	}
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
	if (keep) {
		if (ok)
			say("dict done %.1f", secs);
		else
			say("dict err %s", err_msg ? err_msg : "nothing came from the headset");
	} else if (err_msg) {
		say("dict err %s", err_msg);
	}
}
void *rx_main(void *arg)
{
	(void)arg;
	ScoRx rx;
	MemoClean *mc = memo_clean_new();
	size_t got_frames = 0;
	float hp_x = 0, hp_y = 0;   /* (the high-pass's state) */
	const float HP_A = expf(-2 * (float)M_PI * 150.f / 16000.f);
	MicWave wave;
	double last_wave = 0;
	mic_wave_init(&wave);
	sco_rx_init(&rx);
	while (!quitting) {
		uint8_t b[32 * 8];
		int16_t raw[SCO_RX_MAX * 8], cl[SCO_RX_MAX * 8 + 480];
		/* Poll with a 100 ms timeout so shutdown exits cleanly without pthread_cancel (cancelling mid-write can leave
		 * out_mu or mu locked and deadlock shutdown). */
		struct pollfd pf = {sco_fd, POLLIN, 0};
		if (poll(&pf, 1, 100) == 0)
			continue;
		ssize_t r = read(sco_fd, b, sizeof b);
		if (r <= 0) {
			if (r < 0 && (errno == EINTR || errno == EAGAIN))
				continue;
			dict_end(0, "the headset stopped sending");
			say("err the headset stopped sending (%s)", r ? strerror(errno) : "end");
			quitting = 1;
			break;
		}
		size_t m = 0;
		for (ssize_t i = 0; i + 32 <= r; i += 32)
			m += sco_rx(&rx, b + i, raw + m);
		pthread_mutex_lock(&mu);
		int is_dict = dictating;
		pthread_mutex_unlock(&mu);
		if (is_dict) {   /* keyboard dictation owns the mic: feed WAV + dict wave, skip call VAD/PTT/wave */
			char wl[160] = "";
			pthread_mutex_lock(&dict_mu);
			int rc = sco_dict_feed(&dict_rec, raw, m, wl, sizeof wl);
			pthread_mutex_unlock(&dict_mu);
			if (wl[0])
				say("dict %s", wl);
			if (rc > 0)
				dict_end(1, NULL);
			else if (rc < 0)
				dict_end(0, "the recording couldn't be written");
			continue;
		}
		if (waves) {   /* (what the mic hears, as cyberslate-mic's `record` tells it: the screen's glyph) */
			mic_wave_feed(&wave, raw, m);
			if (sco_now() - last_wave >= WAVE_S) {
				char wl[160];
				wl[mic_wave_line(&wave, wl, sizeof wl - 1)] = 0;
				say("%s", wl);
				last_wave = sco_now();
			}
		}
		size_t k = memo_clean(mc, raw, m, cl);
		got_frames += k;
		/* one VAD look per 10 ms frame (160 samples out) */
		int frames = (int)(got_frames / 160);
		got_frames %= 160;
		float v = memo_clean_vad(mc);
		pthread_mutex_lock(&mu);
		/* Feed STT the raw mic samples with only a 150 Hz high-pass, not RNNoise output (RNNoise degrades STT in noise:
		 * 27.9% WER vs 19.7% uncleaned); RNNoise is used only for VAD. */
		for (size_t i = 0; i < m; i++) {
			hp_y = HP_A * (hp_y + raw[i] - hp_x), hp_x = raw[i];
			int16_t sv = (int16_t)fmaxf(-32767.f, fminf(32767.f, hp_y));
			pre[pre_pos] = sv, pre_pos = (pre_pos + 1) % PRE;
			if (state == HEARING) {
				if (ptt) {
					if (ptt_n < PTT_MAX && !ptt_grow(ptt_n + 1))
						ptt_pcm[ptt_n++] = sv;
				} else if (nutt < UTT_MAX)
					utt[nutt++] = sv;
			}
		}
		if (state == HEARING && ptt)
			pthread_cond_broadcast(&cv);
		double now = sco_now();
		for (int f = 0; f < frames; f++) {
			/* Under Continuous/PTT, voice barge-in arms only once the assistant is actually SPEAKING (never
			 * during THINKING right after Send, where a Send-chime echo or post-Send breath would stall the reply). */
			int talking_back = (ptt ? state == SPEAKING : (state == THINKING || state == SPEAKING)) && !preview_active;
			int past_cue = now >= cue_until;
			if (talking_back) {
				int hit = (v >= VAD_BARGE_THR && past_cue) ? 1 : 0;
				vad_win = ((vad_win << 1) | (uint32_t)hit) & ((1u << VAD_BARGE_WIN) - 1u);
			} else {
				vad_win = 0;
			}
			int win_hits = talking_back ? popcnt32(vad_win) : 0;
			int barge_hit = talking_back && !barge_held && v >= VAD_BARGE_THR && past_cue && win_hits >= VAD_BARGE_NEED;
			voiced = v >= 0.6f ? voiced + 1 : 0;
			quiet = v < 0.35f ? quiet + 1 : 0;
			if (state == HEARING && v >= VAD_SURE && past_cue) {
				sure++;
				if (ptt && !(barge_auto && barge_held) && sure >= FRAMES_PTT)
					voiced_set(1);
			}
			/* Push-to-talk / explicit-send mode: chunk cleanly at natural breath pauses after >= 12 s (60 s safety cap).
			 * In Continuous mode during SPEAKING, a consonant-tolerant sliding-window VAD pauses TTS right away
			 * (barge_hold) and enters HEARING so live partials stream immediately. Once STT confirms any real word,
			 * cut_in() finalizes the interrupt; if 1.5 s of quiet or 3.0 s total pass with no words (cough/room noise),
			 * barge_auto_cancel() unconditionally resumes TTS where it paused. */
			if (ptt) {
				if (state == HEARING && barge_auto && barge_held) {
					barge_auto_frames++;
					if (quiet >= BG_RESUME_FRAMES || barge_auto_frames >= BG_MAX_FRAMES) {
						barge_auto_cancel();
						continue;
					}
				}
				if (state == HEARING && ((ptt_n >= PTT_SILENCE_MIN && quiet >= PTT_SILENCE_FRAMES) || ptt_n >= PTT_HARD_CAP)) {
					if (barge_auto && barge_held) {
						barge_auto_cancel();
						continue;
					}
					phrase_chunk();
				} else if (continuous_mode && barge_hit) {
					barge_hold();
					barge_auto = 1;
					barge_auto_frames = 0;
					vad_win = 0;
					voiced = win_hits;
					phrase_begin();
				}
			} else if ((state == LISTENING && voiced >= FRAMES_START) || barge_hit) {
				if (talking_back) {   /* barge-in: the answer pauses (it goes once your words come) */
					barge_hold();
					voiced = win_hits;
				}
				vad_win = 0;
				phrase_begin();
			} else if (state == HEARING && (nutt >= UTT_MAX || quiet >= (sure < FRAMES_SHORT ? FRAMES_END_SHORT : FRAMES_END)))
				phrase_end(FRAMES_SURE);   /* (a phrase: enough of it, and sure enough) */
		}
		pthread_mutex_unlock(&mu);
	}
	memo_clean_free(mc);
	pthread_mutex_lock(&mu);
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
	return NULL;
}

