/*
 * Turn-based LLM voice call helper (driven by system/call.c over stdin/stdout lines).
 *
 * Pipeline: headset SCO mic (mSBC 16 kHz or CVSD 8 kHz via sco_session.c) -> RNNoise VAD
 * -> ABVStudio STT (/v1/audio/transcriptions) -> Claude (/v1/messages) or OpenAI-compatible
 * Studio model (llm.env) streamed -> ABVStudio TTS (/v1/audio/speech) -> headset SCO speaker.
 * Supports barge-in, push-to-talk (ptt/talk/pause/send), tool call round-trips, and --wave output.
 *
 * Usage:
 *   <helper> [MODEL [VOICE [SPEED]]] [--prompt FILE] [--tools FILE] [--end-tool] [--effort E]
 *            [--wave] [--ptt] [--long] [--body]
 * Stdin:  ptt 1|0 | talk | pause | send | retry | context TEXT | speed F | first/open/say TEXT |
 *         result ID TEXT | dictate PATH [MAX_S] | dictate_stop | dictate_cancel | end
 * Stdout: state listening|hearing|thinking|speaking | you/typed/heard/heard+/partial/agent TEXT |
 *         holding N | saved N SECS | saved_wav FILE SECS | saved_ok FILE TEXT | saved_giveup FILE | cut | tool ID NAME JSON | hangup |
 *         err TEXT | ended |
 *         wave L B0..B19 | unheard | dict rec|wave …|done S|err TEXT
 * Secrets: CYBERSLATE_SECRETS (claude.env, llm.env, voice.env); passed to curl via 0600 /var/tmp headers.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "cvsd.h"
#include "memo_clean.h"
#include "mic_wave.h"
#include "sco_dict.h"
#include "sco_session.h"
#include "stt_ws.h"
#include "third_party/sonic.h"
#include "toolkit/json.h"
#define CYBERSLATE_HELPER_ONLY
#include "runtime/llm_core.h"

#define CLAUDE_URL LLM_CLAUDE_URL
#define HDR_CLAUDE "/var/tmp/butler-claude.hdr"
#define HDR_ABV "/var/tmp/butler-abv.hdr"
#define HDR_LLM "/var/tmp/butler-llm.hdr"
#define UTT_WAV "/var/tmp/butler-utt.wav"
#define REQ_JSON "/var/tmp/butler-req.json"
#define TTS_JSON "/var/tmp/butler-tts.json"

static char model[64] = "default", stt_url[300], stt_ws_url[320], tts_url[300], voice[64] = "bm_george", llm_url[600], abv_key[300];
static int oai;   /* MODEL is the endpoint's (llm.env), not Claude: chat completions */
static int model_ok(const char *m) { return llm_model_id_ok(m); }
static int voice_given;      /* (VOICE on the command line: voice.env's BUTLER_VOICE not read) */
static double speed = 1;     /* (mu) the voice's speed, Kokoro's: the request's "speed" */
static int voice_ok(const char *v)   /* a voice id: letters, digits and _ . : - (cyberslate-tts's rule) */
{
	if (!*v || strlen(v) >= sizeof voice)
		return 0;
	for (; *v; v++)
		if (!((*v >= 'a' && *v <= 'z') || (*v >= 'A' && *v <= 'Z') || (*v >= '0' && *v <= '9') || strchr("_.:-", *v)))
			return 0;
	return 1;
}
static double speed_ok(double f) { return f != f ? 1 : f < 0.5 ? 0.5 : f > 2 ? 2 : f; }
static volatile sig_atomic_t quitting;

/* ---- lines out (write() only: the glibc helpers' rule) ------------------------------------------------------------ */
static pthread_mutex_t out_mu = PTHREAD_MUTEX_INITIALIZER;
static void write_all_fd1(const char *buf, size_t n)
{
	size_t off = 0;
	while (off < n) {
		ssize_t w = write(1, buf + off, n - off);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return;
		off += (size_t)w;
	}
}

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
	char b[2048];
	va_list ap;

	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof b - 1, fmt, ap);
	va_end(ap);
	if (n < 0)
		return;
	if (n > (int)sizeof b - 2)
		n = sizeof b - 2;
	for (int i = 0; i < n; i++)
		if (b[i] == '\n' || b[i] == '\r')
			b[i] = ' ';
	b[n++] = '\n';
	pthread_mutex_lock(&out_mu);
	write_all_fd1(b, (size_t)n);
	pthread_mutex_unlock(&out_mu);
}

static void say_prefixed(const char *prefix, const char *s)
{
	if (!s)
		return;
	size_t pl = strlen(prefix), sl = strlen(s);
	char *buf = malloc(pl + sl + 2);
	if (!buf)
		return;
	memcpy(buf, prefix, pl);
	for (size_t i = 0; i < sl; i++)
		buf[pl + i] = (s[i] == '\n' || s[i] == '\r') ? ' ' : s[i];
	buf[pl + sl] = '\n';
	pthread_mutex_lock(&out_mu);
	write_all_fd1(buf, pl + sl + 1);
	pthread_mutex_unlock(&out_mu);
	free(buf);
}

/* ---- secrets ------------------------------------------------------------------------------------------------------- */
#include "secret_env.h"
static int write_hdr(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0)
		return -1;
	ssize_t n = (ssize_t)strlen(text), w = write(fd, text, (size_t)n);
	close(fd);
	return w == n ? 0 : -1;
}
static int keys(void)
{
	char ck[300] = "", ak[300] = "", h[700];
	if (oai) {
		char lk[300] = "";
		if (!secret_env_get("llm.env", "LLM_URL", llm_url, sizeof llm_url) && !secret_env_get("llm.env", "URL", llm_url, sizeof llm_url)) {
			say("err No Studio set up: LLM_URL in llm.env");
			return -1;
		}
		llm_oai_completions_url(llm_url, llm_url, sizeof llm_url);
		if (!secret_env_get("llm.env", "API_KEY", lk, sizeof lk))
			secret_env_get("llm.env", "KEY", lk, sizeof lk);
		snprintf(h, sizeof h, "%s%s%scontent-type: application/json\n", lk[0] ? "Authorization: Bearer " : "", lk, lk[0] ? "\n" : "");
		if (write_hdr(HDR_LLM, h))
			return -1;
	} else if (!secret_env_get("claude.env", "ANTHROPIC_API_KEY", ck, sizeof ck)) {
		say("err No Claude key: ANTHROPIC_API_KEY in claude.env");
		return -1;
	}
	secret_abv_key(ak, sizeof ak);
	if (!ak[0]) {
		say("err No ABVStudio key (llm.env): it hears and speaks for Claude");
		return -1;
	}
	if (!secret_env_get("voice.env", "TRANSCRIBE_URL", stt_url, sizeof stt_url))
		snprintf(stt_url, sizeof stt_url, "https://api.abvstudio.net/v1/audio/transcriptions");
	if (!secret_env_get("voice.env", "TRANSCRIBE_WS_URL", stt_ws_url, sizeof stt_ws_url)) {
		if (!strncmp(stt_url, "https://", 8))
			snprintf(stt_ws_url, sizeof stt_ws_url, "wss://%s/stream", stt_url + 8);
		else if (!strncmp(stt_url, "http://", 7))
			snprintf(stt_ws_url, sizeof stt_ws_url, "ws://%s/stream", stt_url + 7);
		else
			snprintf(stt_ws_url, sizeof stt_ws_url, "wss://api.abvstudio.net/v1/audio/transcriptions/stream");
	}
	snprintf(abv_key, sizeof abv_key, "%s", ak);
	if (!secret_env_get("voice.env", "VOICE_URL", tts_url, sizeof tts_url))
		snprintf(tts_url, sizeof tts_url, "https://api.abvstudio.net/v1/audio/speech");
	if (!voice_given)
		secret_env_get("voice.env", "BUTLER_VOICE", voice, sizeof voice);
	snprintf(h, sizeof h, "x-api-key: %s\nanthropic-version: " LLM_ANTHROPIC_VERSION "\nanthropic-beta: " LLM_ANTHROPIC_BETA "\n"
			      "content-type: application/json\n", ck);
	if (!oai && write_hdr(HDR_CLAUDE, h))
		return -1;
	snprintf(h, sizeof h, "Authorization: Bearer %s\n", ak);
	return write_hdr(HDR_ABV, h);
}

/* ---- curl children (killed at a barge-in; TTS children tracked apart so voice preview switches never cut LLM/STT) ------ */
static pthread_mutex_t kid_mu = PTHREAD_MUTEX_INITIALIZER;
static pid_t kids[4];
static int kid_tts[4];
static pid_t curl_start_(char *const argv[], int *rfd, int is_tts)   /* its stdout on *RFD */
{
	int p[2];
	if (pipe(p))
		return -1;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(p[1], 1);
		int dn = open("/dev/null", O_WRONLY);
		if (dn >= 0)
			dup2(dn, 2);
		close(p[0]), close(p[1]);
		execvp("curl", argv);
		_exit(127);
	}
	close(p[1]);
	if (pid < 0) {
		close(p[0]);
		return -1;
	}
	*rfd = p[0];
	pthread_mutex_lock(&kid_mu);
	for (int i = 0; i < 4; i++)
		if (!kids[i]) {
			kids[i] = pid;
			kid_tts[i] = is_tts;
			break;
		}
	pthread_mutex_unlock(&kid_mu);
	return pid;
}
static pid_t curl_start(char *const argv[], int *rfd) { return curl_start_(argv, rfd, 0); }
static int curl_end(pid_t pid, int rfd)   /* its exit status (-1: killed) */
{
	int st = 0;
	close(rfd);
	waitpid(pid, &st, 0);
	pthread_mutex_lock(&kid_mu);
	for (int i = 0; i < 4; i++)
		if (kids[i] == pid)
			kids[i] = 0, kid_tts[i] = 0;
	pthread_mutex_unlock(&kid_mu);
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
static void kill_kids(void)
{
	pthread_mutex_lock(&kid_mu);
	for (int i = 0; i < 4; i++)
		if (kids[i])
			kill(kids[i], SIGTERM);
	pthread_mutex_unlock(&kid_mu);
}
static void kill_tts(void)
{
	pthread_mutex_lock(&kid_mu);
	for (int i = 0; i < 4; i++)
		if (kids[i] && kid_tts[i])
			kill(kids[i], SIGTERM);
	pthread_mutex_unlock(&kid_mu);
}

/* ---- the call's state ------------------------------------------------------------------------------------------------- */
enum { LISTENING, HEARING, THINKING, SPEAKING };
static const char *const STATE[] = {"listening", "hearing", "thinking", "speaking"};
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int state = LISTENING;
static unsigned turn;              /* a new turn (a phrase heard, a barge-in): work for an older one is dropped */
static int hangup;                 /* (mu) Claude called end_call: the call ends once its last sentence is said */
static void set_state(int s)       /* (under mu) */
{
	if (s == state)
		return;
	state = s;
	say("state %s", STATE[s]);
}

/* the phrase being heard (16 kHz, cleaned), handed to the worker when it ends */
#define UTT_MAX (16000 * 30)
#define PTT_MAX (16000 * 600)    /* 10 min safety cap per continuous PTT segment (never hard-cut at 30 s) */
#define PTT_SILENCE_MIN (16000 * 12)  /* chunk cleanly on a natural breath pause after >= 12 s */
#define PTT_SILENCE_FRAMES 55         /* 0.55 s quiet pause triggers a clean sentence chunk */
#define PTT_HARD_CAP (16000 * 60)     /* safety flush only after 60 s of zero pauses */
static int16_t utt[UTT_MAX], utt_copy[UTT_MAX];   /* hands-free VAD phrase buffers */
static size_t nutt, ncopy;
static int16_t *ptt_pcm;         /* (mu) dynamically grown PTT recording buffer */
static size_t ptt_n, ptt_cap;
static unsigned live_seq = 1;    /* (mu) monotonic id for each PTT recording segment */
static int retry_req;            /* (mu) user tapped Retry on saved offline audio */
static char pending_ctx[512];    /* (mu) silent UI note folded into the next user turn */
static int utt_ready, answer_done = 1;
typedef struct SentNode { char *text; unsigned turn; unsigned round; unsigned pgen; int preview; struct SentNode *next; } SentNode;
static SentNode *sq_head, *sq_tail;   /* (mu) the sentences waiting to be said (unbounded list: long replies never drop) */
static int sq_len;                    /* (mu) */
static unsigned cur_round;            /* monotonic LLM round id across tool iterations (matches tool_round / turn_seg) */
static unsigned last_emitted_round;   /* last round id announced via turn_seg before tts_main's `agent` line */
static unsigned reset_gen;            /* (mu) bumped by `reset`: the worker empties hist[] before its next turn (hist_fresh),
					 and a turn begun before it tells the app nothing more for the history */
static int tts_busy;                  /* (mu) 1 while tts_main is actively synthesizing a sentence */
static int preview_active;            /* (mu) 1 while only a voice-picker audition sample is queued or speaking */
static unsigned preview_gen;          /* (mu) bumped per audition sample so a new sample replaces an old one cleanly */
static int pip_only_tx;               /* (mu) 1 while txq holds only a software-volume feedback pip */
static int barge_held, barge_auto, barge_auto_frames, barge_state, barge_hangup, utt_barge;   /* (mu) paused by a
		barge-in (barge_hold, below); barge_auto: Continuous VAD pause awaiting first STT words (auto-resumes after
		quiet or BG_MAX_FRAMES); the state and the hang-up it paused; the phrase handed is the barge-in's */
static uint32_t vad_win;           /* (mu) 25-frame (250 ms) sliding window of VAD hits during active playback */
static char *first_msg;
static int first_kind;   /* 0 `first` (shown as yours), 1 `open` (not shown), 2 `say` (typed) */
   /* (under mu) the app's `first TEXT`: the call's first turn, as if said (Journal's "Send to Agent") */      /* answer_done: Claude's stream for the turn has ended */
#define PRE (16000 / 2)            /* 0.5 s before the VAD was sure: keeps the interrupting word's full onset */
static int16_t pre[PRE];
static size_t pre_pos;

/* ---- what is said: samples to the headset, at the link's rate (8 kHz on CVSD, 16 kHz on mSBC) ------------------------- */
#define TXQ (16000 * 60)
static int16_t txq[TXQ];
static size_t tx_head, tx_len;     /* (under mu) */
static int tx_waiting;             /* (under mu) threads waiting for room / lookahead drain in txq */
static double tx_busy_until;       /* sco_now() when the last queued sample will have been heard */
#define DTXQ (16000 * 2)
static int16_t dict_txq[DTXQ];
static size_t dtx_head, dtx_len;   /* (under mu) dictation start/end beeps (drained ahead of txq, even while dictating) */
#define CTXQ (16000 * 2)
static int16_t cue_txq[CTXQ];
static size_t ctx_head, ctx_len;   /* (under mu) PTT start/pause/send chimes (drained ahead of txq, even during barge_hold) */
static char prompt_path[700];      /* path passed to --prompt so `reset` can reload updated system prompt in-session */
static int dictating;              /* (under mu) keyboard dictation is borrowing this call's SCO link */
static pthread_mutex_t dict_mu = PTHREAD_MUTEX_INITIALIZER;
static ScoDict dict_rec;           /* (under dict_mu) live 16 kHz WAV recorder while dictating */
static int tx_stale(unsigned for_turn, int preview, unsigned for_pgen)   /* (under mu) */
{
	return for_turn != turn || (preview && for_pgen != preview_gen) || quitting;
}
static void tx_push(const int16_t *s, size_t n, unsigned for_turn, int preview, unsigned for_pgen)
{
	size_t off = 0;
	pthread_mutex_lock(&mu);
	while (off < n && !tx_stale(for_turn, preview, for_pgen)) {
		while (tx_len >= TXQ && !tx_stale(for_turn, preview, for_pgen)) {
			tx_waiting++;
			pthread_cond_wait(&cv, &mu);
			tx_waiting--;
		}
		if (tx_stale(for_turn, preview, for_pgen))
			break;
		pip_only_tx = 0;
		size_t room = TXQ - tx_len;
		size_t take = n - off < room ? n - off : room;
		for (size_t i = 0; i < take; i++)
			txq[(tx_head + tx_len++) % TXQ] = s[off + i];
		off += take;
		pthread_cond_broadcast(&cv);
	}
	pthread_mutex_unlock(&mu);
}
/* the mute switch's sound (push to talk): two short notes, rising at `talk` (unmuted), falling when the phrase ends
 * (muted); and a three-note rising chime at `send` (dispatched). In the call's audio after anything still queued. Under mu */
static double cue_until;   /* (mu) the cue's own sound back through the microphone until then: it is no sure voice */
static void cue(int up)
{
	static const double HZ[2] = {523.25, 783.99}, MS[2] = {70, 90};
	int rate = sco_tx_rate();
	pip_only_tx = 0;
	for (int k = 0; k < 2; k++) {
		sco_tone_push(cue_txq, CTXQ, ctx_head, &ctx_len, rate, HZ[up ? k : 1 - k], (int)MS[k], 7000.0);
		sco_tone_push(cue_txq, CTXQ, ctx_head, &ctx_len, rate, 0.0, 20, 0.0);
	}
	sco_tone_pad(cue_txq, CTXQ, ctx_head, &ctx_len, (size_t)sco_tx_samples());
	cue_until = sco_now() + (double)ctx_len / (double)rate + 0.45;
	pthread_cond_broadcast(&cv);
}
static void cue_send(void)
{
	static const double HZ[3] = {659.25, 783.99, 1046.50};   /* E5 -> G5 -> C6: crisp "sent" chime */
	static const int MS[3] = {55, 55, 95};
	int rate = sco_tx_rate();
	pip_only_tx = 0;
	for (int k = 0; k < 3; k++) {
		sco_tone_push(cue_txq, CTXQ, ctx_head, &ctx_len, rate, HZ[k], MS[k], 7000.0);
		if (k < 2)
			sco_tone_push(cue_txq, CTXQ, ctx_head, &ctx_len, rate, 0.0, 15, 0.0);
	}
	sco_tone_pad(cue_txq, CTXQ, ctx_head, &ctx_len, (size_t)sco_tx_samples());
	cue_until = sco_now() + (double)ctx_len / (double)rate + 0.45;
	pthread_cond_broadcast(&cv);
}
static void cue_vol_pip(int vol127)   /* (under mu) gentle volume-feedback pop over SCO when the call is silent */
{
	if (state != LISTENING || (tx_len && !pip_only_tx) || sq_len || tts_busy || dictating || !answer_done)
		return;
	if (pip_only_tx)
		tx_len = 0;
	int rate = sco_tx_rate();
	sco_vol_pip_push(txq, TXQ, tx_head, &tx_len, rate, (size_t)sco_tx_samples(), vol127);
	pip_only_tx = 1;
	cue_until = sco_now() + (double)tx_len / (double)rate + 0.35;
	pthread_cond_broadcast(&cv);
}
static int sco_fd = -1;
static int wav_play_fd = -1;       /* (mu) inline saved-audio WAV playback over active SCO link */
static int wav_play_tail;          /* (mu) silence packets after WAV playback stops so connsys doesn't buzz */
static void wav_play_stop_locked(int emit)
{
	if (wav_play_fd >= 0) {
		close(wav_play_fd);
		wav_play_fd = -1;
		wav_play_tail = 8;
		if (emit)
			say("wav_done");
	}
}
static void *tx_main(void *arg)
{
	(void)arg;
	ScoTx tx;
	size_t per = (size_t)sco_tx_samples();
	sco_tx_init(&tx);
	for (;;) {
		int16_t pcm[SCO_RX_MAX];
		uint8_t air[60];
		pthread_mutex_lock(&mu);
		while (!quitting && dtx_len < per && ctx_len < per &&
		       ((tx_len < per && wav_play_fd < 0 && wav_play_tail <= 0) || barge_held || dictating))
			pthread_cond_wait(&cv, &mu);
		if (quitting) {
			pthread_mutex_unlock(&mu);
			return NULL;
		}
		if (dtx_len >= per) {
			for (size_t i = 0; i < per; i++)
				pcm[i] = dict_txq[dtx_head], dtx_head = (dtx_head + 1) % DTXQ, dtx_len--;
		} else if (ctx_len >= per) {
			for (size_t i = 0; i < per; i++)
				pcm[i] = cue_txq[ctx_head], ctx_head = (ctx_head + 1) % CTXQ, ctx_len--;
		} else if (tx_len >= per) {
			for (size_t i = 0; i < per; i++)
				pcm[i] = txq[tx_head], tx_head = (tx_head + 1) % TXQ, tx_len--;
			if (!tx_len)
				pip_only_tx = 0;
			tx_busy_until = sco_now() + (double)tx_len / sco_tx_rate() + 0.15;
			if (tx_waiting > 0 && tx_len < TXQ - per * 4)
				pthread_cond_broadcast(&cv);
		} else if (wav_play_fd >= 0) {
			int step = sco_tx_rate() == 16000 ? 1 : 2;
			size_t need = per * (size_t)step;
			int16_t src[SCO_RX_MAX * 2];
			memset(src, 0, sizeof src);
			ssize_t got = read(wav_play_fd, src, need * 2);
			size_t n = got > 0 ? (size_t)(got / 2) : 0;
			sco_wav_scale_tx(src, step, pcm, per);
			if (n < need) {
				close(wav_play_fd);
				wav_play_fd = -1;
				wav_play_tail = 8;
				say("wav_done");
			}
		} else {
			memset(pcm, 0, per * sizeof pcm[0]);
			if (wav_play_tail > 0)
				wav_play_tail--;
		}
		pthread_mutex_unlock(&mu);
		sco_tx_packet(&tx, pcm, air);
		if (write(sco_fd, air, 60) != 60 && errno != EINTR)
			usleep(7500);
	}
}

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
#define FRAMES_SURE 25
#define VAD_SURE 0.7f
#define FRAMES_PTT 10   /* (push to talk: you meant to speak, so a tenth of a second of sure voice is enough) */
#define BG_RESUME_FRAMES 150   /* 1.5 s quiet after an automatic barge-in with no words: resume paused TTS */
#define BG_MAX_FRAMES 300      /* 3.0 s total cap without STT words (room noise must never stall or drop a reply) */
static int waves;   /* --wave */
static int ptt;     /* (mu) push to talk: `talk` begins a phrase and `send` ends it; the voice alone starts nothing */
static int continuous_mode;   /* (mu) Continuous: On in UI (explicit-send mode with immediate VAD barge-in) */
static int cont_armed;        /* (mu) Continuous has played its C5->G5 start chime (stays 1 across replies/barge-in) */
static int send_req;   /* (mu) `send` asked: flush all held chunks and send */
static char save_dir[512];   /* --save-dir DIR: durable storage for offline/untranscribed WAVs (never unlinked on exit) */
typedef struct HoldChunk {
	unsigned seq;
	int16_t *pcm;
	size_t n;
	int cont;
	int offline;     /* the link didn't take it (or there was none): saved, and tried again when a retry is due */
	int done;        /* its words have come (`said`) and been told; it stays queued while an earlier chunk isn't done */
	char *said;
	int persisted;
	int reported;
	int drop;
	int server_fails; /* consecutive server refusals for this chunk (after CHUNK_MAX_REFUSALS, left to app sync) */
	int gave_up;      /* server refused repeatedly: kept on disk for app sync, no longer blocks `send` */
	char base[96];
	char wav[640];
	struct HoldChunk *next;
} HoldChunk;
static HoldChunk *hq_head, *hq_tail;   /* (mu) the chunks in the order they were said, until their words are kept for `send` */
static HoldChunk *hq_busy;             /* (mu) the one stt_main is writing out: a `reset` marks it (`drop`) and leaves it */
static int hold_pending, hold_chunked; /* (mu) chunks queued + transcribing; 1 if an earlier segment already flushed in this hold */
static int last_saved_cnt, last_saved_secs;   /* (mu) last emitted `saved N SECS` state */
static char *held;                     /* (mu) dynamically-grown accumulated PTT words for `send` */
static size_t held_len, held_cap;
static int voiced, quiet, sure;   /* (mu) the VAD's run of voice, of quiet, and the sure voice in the phrase */
static void saved_report(int extra_cnt, int extra_secs)   /* (under mu) report offline saved audio to UI */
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
static int ptt_grow(size_t need)   /* (under mu) ensure ptt_pcm holds at least NEED samples */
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
static void held_append(const char *s)   /* (under mu) */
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
static int undone_chunks(void)   /* (under mu) chunks still waiting to be transcribed */
{
	int n = 0;
	for (HoldChunk *h = hq_head; h; h = h->next)
		if (!h->done)
			n++;
	return n;
}
static void hold_enqueue_owned(int16_t *pcm, size_t n, int cont, unsigned seq, int offline)   /* (under mu) takes ownership of PCM */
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
static void hold_enqueue(const int16_t *pcm, size_t n, int cont, int offline)   /* (under mu) copies PCM */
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
static void sent_clear(void)   /* (under mu) drop queued sentences on cut-in or exit */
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
static void cut_in(void)   /* (under mu) what it is saying or about to say stops, and whatever it was doing for the turn */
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
	pthread_cond_broadcast(&cv);
	kill_kids();
}
static void barge_hold(void)   /* (under mu) a barge-in: what it says pauses (a second one before the first's words: a cut unless PTT) */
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
static void barge_resume(void)   /* (under mu) no words in it: the answer goes on from where it paused */
{
	barge_held = 0, barge_auto = 0, barge_auto_frames = 0, vad_win = 0, hangup = barge_hangup;
	set_state(barge_state == SPEAKING || tx_len || sq_len ? SPEAKING : !answer_done ? THINKING : LISTENING);
	say("note barge-in without words: the answer goes on");
	pthread_cond_broadcast(&cv);
}
static void barge_auto_cancel(void)   /* (under mu) drop an unconfirmed Continuous auto-barge and resume paused TTS */
{
	barge_auto = 0;
	barge_auto_frames = 0;
	ptt_n = 0, voiced = 0, quiet = 0, sure = 0, hold_chunked = 0, vad_win = 0;
	live_seq++;
	if (!live_seq)
		live_seq = 1;
	barge_resume();
	say("holding %d", undone_chunks());
}
static int count_words(const char *s)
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
static void phrase_begin(void)   /* (under mu) a phrase from here, the 0.5 s before it in front */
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
	set_state(HEARING);
	pthread_cond_broadcast(&cv);
}
static void phrase_end(int need)   /* (under mu) handed over when there is enough of it and NEED frames were sure voice */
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
}
static void phrase_chunk(void)   /* (under mu) PTT silence boundary (or safety cap): hand off cleanly and keep hearing */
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
}
static int phrase_hold(int with_cue)   /* (under mu) a held phrase ends (`pause`, `send`): written out and kept; returns 1 if speech was queued */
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
			barge_resume();
			return 0;
		}
		say("unheard");
	}
	set_state(LISTENING);
	nutt = 0, voiced = 0, hold_chunked = 0;
	return got;
}
/* End an active in-call dictation session (called with neither mu nor dict_mu held). KEEP=1 finalizes the WAV and
 * plays end beeps; KEEP=0 cancels quietly (or emits ERR_MSG if non-NULL). */
static void dict_end(int keep, const char *err_msg)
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
		sco_dict_cue_end(dict_txq, DTXQ, dtx_head, &dtx_len, sco_tx_rate(), (size_t)sco_tx_samples());
		cue_until = sco_now() + 0.9;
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
static void *rx_main(void *arg)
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
			if (state == HEARING && v >= VAD_SURE && past_cue)
				sure++;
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

/* ---- the conversation (text) --------------------------------------------------------------------------------------- */
typedef struct { char role[12]; char *text; int raw; } Msg;   /* raw: TEXT is the content's JSON (tool use, its results);
	a Studio model's: whole messages, comma-joined (the assistant's with its tool_calls, then a "tool" one a result) */
#define MAXMSG 200
static Msg hist[MAXMSG];
static int nhist;
static void hist_add_(const char *role, const char *text);
static void emit_hist_plain(const char *role, const char *text);
static void hist_room(void)   /* room for one more: the oldest go, until the first is something you said (never a
				 tool's result whose call has gone) */
{
	if (nhist < MAXMSG - 1)
		return;
	do {
		free(hist[0].text);
		memmove(hist, hist + 1, sizeof(Msg) * (size_t)(nhist - 1));
		nhist--;
	} while (nhist && (hist[0].raw || strcmp(hist[0].role, "user")));
}
/* Stamp each user turn with the local time on insertion: turns that invoke tools follow up with a tool_result message,
 * so the timestamp must live in the user message rather than only on the request tail. Stamping once in history keeps
 * prior bytes stable for prompt caching. */
static void hist_add(const char *role, const char *said)
{
	char *stamped = NULL;
	const char *text = said;
	if (role[0] == 'u') {
		char when[80], ctx[512] = "";
		time_t t = time(NULL);
		strftime(when, sizeof when, "%A %d %B %Y, %H:%M", localtime(&t));
		pthread_mutex_lock(&mu);
		if (pending_ctx[0]) {
			snprintf(ctx, sizeof ctx, "%s", pending_ctx);
			pending_ctx[0] = 0;
		}
		pthread_mutex_unlock(&mu);
		if (ctx[0]) {
			if (asprintf(&stamped, "%s\n\n(Local time: %s | Screen note: %s)", said, when, ctx) > 0)
				text = stamped;
		} else if (asprintf(&stamped, "%s\n\n(Local time: %s)", said, when) > 0)
			text = stamped;
	}
	hist_add_(role, text);
	emit_hist_plain(role, text);
	free(stamped);
}
static void hist_add_(const char *role, const char *text)
{
	if (nhist && !strcmp(hist[nhist - 1].role, role) && !hist[nhist - 1].raw) {   /* (two in a row: joined) */
		size_t a = strlen(hist[nhist - 1].text), b = strlen(text);
		char *s = realloc(hist[nhist - 1].text, a + b + 2);
		if (!s)
			return;
		s[a] = ' ', memcpy(s + a + 1, text, b + 1);
		hist[nhist - 1].text = s;
		return;
	}
	hist_room();
	snprintf(hist[nhist].role, sizeof hist[nhist].role, "%s", role);
	hist[nhist].raw = 0;
	hist[nhist++].text = strdup(text);
}
static void hist_add_raw(const char *role, const char *json)   /* a message whose content is JSON blocks (tools) */
{
	hist_room();
	snprintf(hist[nhist].role, sizeof hist[nhist].role, "%s", role);
	hist[nhist].raw = 1;
	hist[nhist++].text = strdup(json);
}

/* JSON */
typedef struct { char *s; size_t n, cap; } Buf;
/* the tools' calls in a turn and their results (the app's `result ID TEXT`, under mu) */
#define NTOOL 4
static struct { char id[64], name[32]; Buf in; char *result; } tc[NTOOL];
static int ntc;
static void bput(Buf *b, const char *s, size_t n)
{
	if (b->n + n + 1 > b->cap) {
		size_t c = (b->cap ? b->cap * 2 : 4096) + n;
		char *x = realloc(b->s, c);
		if (!x)
			return;
		b->s = x, b->cap = c;
	}
	memcpy(b->s + b->n, s, n);
	b->n += n;
	b->s[b->n] = 0;
}
static void bputs(Buf *b, const char *s) { bput(b, s, strlen(s)); }
static void bquote(Buf *b, const char *s)
{
	bputs(b, "\"");
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;
		char e[8];
		if (c == '"' || c == '\\')
			e[0] = '\\', e[1] = (char)c, bput(b, e, 2);
		else if (c == '\n')
			bputs(b, "\\n");
		else if (c < 0x20)
			snprintf(e, sizeof e, "\\u%04x", c), bputs(b, e);
		else
			bput(b, (const char *)&c, 1);
	}
	bputs(b, "\"");
}
static void emit_hist_plain(const char *role, const char *text)
{
	if (!oai || !role || !text)
		return;
	Buf b = {0};
	bputs(&b, "{\"role\":");
	bquote(&b, role);
	bputs(&b, ",\"content\":");
	bquote(&b, text);
	bputs(&b, "}");
	if (b.s)
		say_prefixed("hist ", b.s);
	free(b.s);
}
static size_t json_unstr_(const char *p, char *out, size_t on, int keep_nl);
static size_t json_unstr(const char *p, char *out, size_t on) { return json_unstr_(p, out, on, 0); }   /* (\n as a space) */
static size_t json_unstr_(const char *p, char *out, size_t on, int keep_nl)   /* the string value starting after its opening quote */
{
	size_t k = 0;
	while (*p && *p != '"' && k + 4 < on) {
		if (*p != '\\') {
			out[k++] = *p++;
			continue;
		}
		p++;
		char c = *p ? *p++ : 0;
		if (c == 'n')
			out[k++] = keep_nl ? '\n' : ' ';
		else if (c == 't')
			out[k++] = ' ';
		else if (c == 'u' && strlen(p) >= 4) {
			unsigned u = (unsigned)strtoul((char[5]){p[0], p[1], p[2], p[3], 0}, NULL, 16);
			p += 4;
			if (u < 0x80)
				out[k++] = (char)u;
			else if (u < 0x800)
				out[k++] = (char)(0xC0 | u >> 6), out[k++] = (char)(0x80 | (u & 63));
			else
				out[k++] = (char)(0xE0 | u >> 12), out[k++] = (char)(0x80 | ((u >> 6) & 63)), out[k++] = (char)(0x80 | (u & 63));
		} else if (c)
			out[k++] = c;
	}
	out[k] = 0;
	return k;
}

/* Caller-supplied configuration: extra system instructions (--prompt), tool definitions (--tools, inner JSON array
 * elements), whether the model may call end_call (--end-tool), and reasoning effort (--effort). */
static char *prompt_extra, *tools_inner;
static int end_tool;
static char effort[12] = "low";
#define END_DESC "Hang up, after the sentence you are saying in this reply. For when what the user asked for is done and nothing is left to ask them."
static const char *END_TOOL =
	"{\"name\":\"end_call\",\"description\":\"" END_DESC "\",\"input_schema\":{\"type\":\"object\",\"properties\":{}}}";
static const char *END_TOOL_OAI =
	"{\"type\":\"function\",\"function\":{\"name\":\"end_call\",\"description\":\"" END_DESC "\",\"parameters\":{\"type\":\"object\",\"properties\":{}}}}";
static char *file_text(const char *path, size_t max)   /* a file's text, MAX bytes at most; NULL: none */
{
	FILE *f = fopen(path, "r");
	char *b = f ? malloc(max + 1) : NULL;
	if (!b) {
		if (f)
			fclose(f);
		return NULL;
	}
	size_t n = fread(b, 1, max, f);
	fclose(f);
	while (n && (b[n - 1] == '\n' || b[n - 1] == ' '))
		n--;
	b[n] = 0;
	return b;
}
static void hist_load(const char *path)   /* seed prior conversation (including exact tool_calls / tool messages) from JSONL */
{
	char *all = file_text(path, 512 << 10);
	if (!all)
		return;
	jtok *t = malloc(4096 * sizeof(jtok));
	if (!t) {
		free(all);
		return;
	}
	for (char *l = all; l && *l;) {
		char *e = strchr(l, '\n');
		if (e)
			*e = 0;
		while (*l == ' ' || *l == '\t' || *l == '\r')
			l++;
		size_t ll = strlen(l);
		while (ll && (l[ll - 1] == ' ' || l[ll - 1] == '\t' || l[ll - 1] == '\r'))
			l[--ll] = 0;
		if (!ll) {
			l = e ? e + 1 : NULL;
			continue;
		}
		int nt = json_parse(l, ll, t, 4096);
		int r = nt > 0 && t[0].type == J_OBJ ? json_get(l, t, 0, "role") : -1;
		int c = nt > 0 && t[0].type == J_OBJ ? json_get(l, t, 0, "content") : -1;
		int tcs = nt > 0 && t[0].type == J_OBJ ? json_get(l, t, 0, "tool_calls") : -1;
		if (r >= 0) {
			if (oai && json_eq(l, t, r, "tool")) {
				hist_add_raw("user", l);
			} else if (oai && json_eq(l, t, r, "assistant") && tcs >= 0 && t[tcs].type == J_ARR) {
				hist_add_raw("assistant", l);
			} else if (c >= 0 && t[c].type == J_STR) {
				const char *role = json_eq(l, t, r, "user") ? "user" : json_eq(l, t, r, "assistant") ? "assistant" : NULL;
				if (role) {
					char *txt = json_strdup(l, t, c);
					if (txt && *txt)
						hist_add_(role, txt);
					free(txt);
				}
			}
		}
		l = e ? e + 1 : NULL;
	}
	/* Never start a resumed history on an orphaned tool result or assistant message */
	while (nhist && (hist[0].raw || strcmp(hist[0].role, "user"))) {
		free(hist[0].text);
		memmove(hist, hist + 1, sizeof(Msg) * (size_t)(nhist - 1));
		nhist--;
	}
	free(t);
	free(all);
}

/* Spoken-call delivery rules shared by all callers (persona/task come from --prompt). --long selects LONG_TURNS
 * instead of SHORT_TURNS for detailed spoken answers. */
static int long_replies;
static const char *SHORT_TURNS = "Usually one to three short sentences; go longer only when they ask for it.";
static const char *LONG_TURNS = "They asked for full answers: give a complete, considered assessment, as long as the "
	"question deserves, in clear spoken paragraphs; it is said aloud and shown to them as text too.";
static const char *MEDIUM =
	"You are talking with the user through their headphones in a live spoken conversation, on their Kindle. Everything "
	"you write is spoken aloud by a voice, sentence by sentence, as you write it. "
	"Latency-sensitive: begin your answer immediately.\n\n"
	"- Talk the way a thoughtful person talks on a phone call: natural, warm, direct. %s\n"
	"- Plain spoken words only: no Markdown, lists, headings, emoji, or symbols a voice would read out. Write numbers, "
	"units and abbreviations the way they are said.\n"
	"- What they say comes from speech recognition over a phone-quality line, so a word may be misheard: go by the "
	"sense, and ask when it really matters.\n"
	"- They can talk over you at any time. When a reply of yours ends with \"…\" in the history, they cut in there and "
	"didn't hear the rest.\n"
	"- Each thing they say ends with the local time it was said at, in brackets: use it for dates and times, and "
	"don't read it out.\n"
	"- Speak only your direct answer to the user: never narrate your thinking or plan aloud. Whenever a request requires a "
	"tool (saving a note, filing a ticket, checking or proposing a calendar/to-do item), always call the tool first — never "
	"claim you did it without calling the tool.\n"
	"- Ask a short follow-up question when it helps the conversation along; don't end every reply with one.";

static void system_text(Buf *sy)   /* medium rules, then caller's --prompt, then repeat the plain-speech rule at the end
					   so models still obey it after a long attached book or paper */
{
	char *med = malloc(strlen(MEDIUM) + strlen(LONG_TURNS) + 1);
	if (med) sprintf(med, MEDIUM, long_replies ? LONG_TURNS : SHORT_TURNS), bputs(sy, med), free(med);
	if (prompt_extra)
		bputs(sy, "\n\n"), bputs(sy, prompt_extra);
	bputs(sy, "\n\nRemember: this is a spoken conversation and every word you write is read aloud as it is. Write plain "
		  "spoken sentences only: never Markdown (no #, *, **, bullet points, numbered lists, tables or code), never "
		  "emoji. Say a list as a sentence (\"first…, then…, and last…\").");
}
/* a Studio model's request (chat completions): the same instructions as a system message, thinking as low as the model
 * goes (--effort, call.c's), no prompt cache to mark (llama-server keeps the prefix by itself) */
static char *openai_body(void)
{
	Buf b = {0}, sy = {0};
	bputs(&b, "{\"model\":");
	bquote(&b, model);
	bputs(&b, ",\"max_tokens\":2000,\"stream\":true");
	if (effort[0])
		bputs(&b, ",\"reasoning_effort\":"), bquote(&b, effort);
	if (tools_inner || end_tool) {
		bputs(&b, ",\"tools\":[");
		if (tools_inner)
			bputs(&b, tools_inner);
		if (end_tool)
			bputs(&b, tools_inner ? "," : ""), bputs(&b, END_TOOL_OAI);
		bputs(&b, "]");
	}
	bputs(&b, ",\"messages\":[{\"role\":\"system\",\"content\":");
	system_text(&sy);
	bquote(&b, sy.s);
	free(sy.s);
	bputs(&b, "}");
	for (int i = 0; i < nhist; i++) {
		bputs(&b, ",");
		if (hist[i].raw) {
			bputs(&b, hist[i].text);
			continue;
		}
		bputs(&b, "{\"role\":");
		bquote(&b, hist[i].role);
		bputs(&b, ",\"content\":");
		bquote(&b, hist[i].text);
		bputs(&b, "}");
	}
	bputs(&b, "]}");
	return b.s;
}
static char *claude_body(void)
{
	if (oai)
		return openai_body();
	Buf b = {0};
	char head[200];
	snprintf(head, sizeof head, "{\"model\":\"%s\",\"max_tokens\":2000,\"stream\":true,\"output_config\":{\"effort\":\"%s\"}", model, effort);
	bputs(&b, head);
	if (strncmp(model, "claude-haiku", 12))
		bputs(&b, ",\"fallbacks\":\"default\"");
	if (tools_inner || end_tool) {
		bputs(&b, ",\"tools\":[");
		if (tools_inner)
			bputs(&b, tools_inner);
		if (end_tool)
			bputs(&b, tools_inner ? "," : ""), bputs(&b, END_TOOL);
		bputs(&b, "]");
	}
	bputs(&b, ",\"cache_control\":{\"type\":\"ephemeral\"},\"system\":[{\"type\":\"text\",\"text\":");
	{
		Buf sy = {0};
		system_text(&sy);
		bquote(&b, sy.s);
		free(sy.s);
	}
	bputs(&b, ",\"cache_control\":{\"type\":\"ephemeral\"}}],\"messages\":[");
	for (int i = 0; i < nhist; i++) {
		bputs(&b, i ? ",{\"role\":" : "{\"role\":");
		bquote(&b, hist[i].role);
		bputs(&b, ",\"content\":");
		if (hist[i].raw)
			bputs(&b, hist[i].text);
		else bquote(&b, hist[i].text);   /* (yours end with the local time they were said at: hist_add) */
		bputs(&b, "}");
	}
	bputs(&b, "]}");
	return b.s;
}

/* ---- speaking: sentences to ABVStudio's voice, its 24 kHz PCM down to the link's rate (8 or 16 kHz) --------------------- */
static void sent_push(const char *s, unsigned for_turn, unsigned for_round)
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
static void lp_init(void)   /* 3.4 kHz at 24 kHz and 7 kHz at 48 kHz, Hamming, unity at DC */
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
static void speak(const char *text, unsigned for_turn, int preview, unsigned for_pgen)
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
	char *const av[] = {"curl", "-sS", "-f", "-N", "-m", "120", "-H", "@" HDR_ABV, "-H", "content-type: application/json",
			    "--data-binary", "@" TTS_JSON, tts_url, NULL};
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
static void *tts_main(void *arg)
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

/* ---- a turn: what you said → text → Claude → sentences ------------------------------------------------------------- */
static int write_utt_path(const char *path, const int16_t *s, size_t n)
{
	uint8_t h[44];
	char tmp[700];
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return -1;
	/* the level up for the transcriber (the OpenMove's mic is ~40 dB down): the peak to -3 dBFS, ×30 at most */
	int16_t *v = malloc(n * sizeof *v);
	int peak = 1;
	for (size_t i = 0; i < n; i++)
		if (abs(s[i]) > peak)
			peak = abs(s[i]);
	float g = fminf(23000.f / (float)peak, 30.f);
	for (size_t i = 0; v && i < n; i++)
		v[i] = (int16_t)fmaxf(-32767.f, fminf(32767.f, s[i] * g));
	sco_wav_header(h, 16000, (uint32_t)n);
	int ok = v && write(fd, h, 44) == 44 && write(fd, v, n * 2) == (ssize_t)(n * 2);
	free(v);
	if (close(fd) != 0)
		ok = 0;
	if (!ok) {
		unlink(tmp);
		return -1;
	}
	if (rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}
static int transcribe_wav(const char *path, char *out, size_t on)
{
	char farg[700];
	snprintf(farg, sizeof farg, "file=@%s", path);
	char *const av[] = {"curl", "-sS", "-f", "--connect-timeout", "8", "-m", "30", "-H", "@" HDR_ABV, "-F", farg,
			    "-F", "response_format=text", stt_url, NULL};
	int rfd;
	pid_t pid = curl_start(av, &rfd);
	size_t k = 0;
	ssize_t r;
	if (pid < 0)
		return -1;
	while (k + 1 < on && (r = read(rfd, out + k, on - 1 - k)) > 0)
		k += (size_t)r;
	out[k] = 0;
	int st = curl_end(pid, rfd);
	while (k && (out[k - 1] == '\n' || out[k - 1] == ' '))
		out[--k] = 0;
	return st == 0 ? 0 : -1;
}
/* the end of a sentence in S (a spoken unit: . ! ? then a space; or a clause long enough to start speaking): its length */
static size_t sentence_end(const char *s, size_t n, int first)
{
	for (size_t i = 0; i + 1 < n; i++) {
		if ((s[i] == '.' || s[i] == '!' || s[i] == '?' || s[i] == ':' || s[i] == ';') && (s[i + 1] == ' ' || s[i + 1] == '\n') &&
		    i >= 2)
			return i + 1;
		if (s[i] == '\n')   /* (a line's end: a heading, a list's item, a paragraph: said apart, its markup taken off) */
			return i + 1;
	}
	if (n > (first ? 70u : 160u))   /* (the first words out soon: a long opening clause is spoken at its comma) */
		for (size_t i = n - 1; i > 30; i--)
			if (s[i] == ',' && s[i + 1] == ' ')
				return i + 1;
	return 0;
}
static void claude_turn(unsigned my_turn);
static void tools_run(unsigned my_turn, unsigned my_round, const char *said);
/* Streaming stripper for inline <think>...</think> and <thought>...</thought> blocks in delta.content */
typedef struct { int in_think, skip_ws; char tag[16]; size_t tn; } ThinkFilter;
static int tag_prefix(const char *s, size_t n, const char *lit) { return n <= strlen(lit) && strncasecmp(s, lit, n) == 0; }
static void think_feed(ThinkFilter *tf, const char *in, Buf *out)
{
	for (const char *p = in; *p; p++) {
		char c = *p;
		if (tf->tn) {
			if (tf->tn < sizeof tf->tag - 1)
				tf->tag[tf->tn++] = c, tf->tag[tf->tn] = 0;
			int open_m = !tf->in_think && (tag_prefix(tf->tag, tf->tn, "<think>") || tag_prefix(tf->tag, tf->tn, "<thought>"));
			int close_m = tf->in_think && (tag_prefix(tf->tag, tf->tn, "</think>") || tag_prefix(tf->tag, tf->tn, "</thought>"));
			if (open_m) {
				if (!strcasecmp(tf->tag, "<think>") || !strcasecmp(tf->tag, "<thought>"))
					tf->in_think = 1, tf->tn = 0;
				continue;
			}
			if (close_m) {
				if (!strcasecmp(tf->tag, "</think>") || !strcasecmp(tf->tag, "</thought>"))
					tf->in_think = 0, tf->skip_ws = 1, tf->tn = 0;
				continue;
			}
			if (!tf->in_think)
				bput(out, tf->tag, tf->tn - (c == '<' ? 1 : 0));
			if (c == '<')
				tf->tag[0] = '<', tf->tn = 1, tf->tag[1] = 0;
			else tf->tn = 0;
			continue;
		}
		if (c == '<') {
			tf->tag[0] = '<', tf->tn = 1, tf->tag[1] = 0;
			continue;
		}
		if (tf->in_think)
			continue;
		if (tf->skip_ws) {
			if (c == ' ' || c == '\n' || c == '\r' || c == '\t')
				continue;
			tf->skip_ws = 0;
		}
		bput(out, &c, 1);
	}
}
static void think_flush(ThinkFilter *tf, Buf *out)
{
	if (!tf->in_think && tf->tn)
		bput(out, tf->tag, tf->tn);
	tf->tn = 0;
}
/* a Studio model's SSE line parsed with json_parse: reads only choices[0].delta.content and delta.tool_calls
 * (never delta.reasoning_content / delta.reasoning), plus strips inline <think> blocks */
static int oai_sse_line(const char *l, Buf *clean, char *piece, size_t pn, char *err, size_t errn, ThinkFilter *tf)
{
	const char *d = l;
	if (!strncmp(d, "data:", 5)) {
		d += 5;
		while (*d == ' ')
			d++;
		if (!strcmp(d, "[DONE]"))
			return 0;
	} else if (d[0] != '{')
		return 0;
	static jtok t[512];
	int nt = json_parse(d, strlen(d), t, 512);
	if (nt < 1 || t[0].type != J_OBJ)
		return 0;
	int er = json_get(d, t, 0, "error");
	if (er >= 0) {
		int em = t[er].type == J_OBJ ? json_get(d, t, er, "message") : er;
		if (em >= 0 && t[em].type == J_STR)
			json_str(d, t, em, err, errn);
		else snprintf(err, errn, "Your Studio refused it");
		return 0;
	}
	int ch = json_get(d, t, 0, "choices");
	int c0 = ch >= 0 && t[ch].type == J_ARR ? json_at(t, ch, 0) : -1;
	int delta = c0 >= 0 && t[c0].type == J_OBJ ? json_get(d, t, c0, "delta") : -1;
	if (delta < 0 || t[delta].type != J_OBJ)
		return 0;
	int tcs = json_get(d, t, delta, "tool_calls");
	for (int j = 0; tcs >= 0 && t[tcs].type == J_ARR && j < t[tcs].size; j++) {
		int c = json_at(t, tcs, j);
		if (c < 0 || t[c].type != J_OBJ)
			continue;
		int ix = json_get(d, t, c, "index");
		int i = ix >= 0 ? (int)json_int(d, t, ix) : 0;
		if (i < 0 || i >= NTOOL)
			continue;
		for (; ntc <= i; ntc++)
			memset(&tc[ntc], 0, sizeof tc[ntc]);
		int id = json_get(d, t, c, "id");
		if (id >= 0 && t[id].type == J_STR)
			json_str(d, t, id, tc[i].id, sizeof tc[i].id);
		int fn = json_get(d, t, c, "function");
		if (fn >= 0 && t[fn].type == J_OBJ) {
			int nm = json_get(d, t, fn, "name");
			int ag = json_get(d, t, fn, "arguments");
			if (nm >= 0 && t[nm].type == J_STR)
				json_str(d, t, nm, tc[i].name, sizeof tc[i].name);
			if (ag >= 0 && t[ag].type == J_STR) {
				json_str(d, t, ag, piece, pn);
				bputs(&tc[i].in, piece);
			}
		}
	}
	int ct = json_get(d, t, delta, "content");
	if (ct >= 0 && t[ct].type == J_STR) {
		json_str(d, t, ct, piece, pn);
		if (piece[0]) {
			think_feed(tf, piece, clean);
			return clean->n > 0;
		}
	}
	return 0;
}
static void converse(unsigned my_turn, size_t n, int barge)
{
	char said[4000];
	write_utt_path(UTT_WAV, utt_copy, n);
	int rc = transcribe_wav(UTT_WAV, said, sizeof said);
	if (rc != 0) {   /* network/Wi-Fi drop: save audio for automatic retry instead of discarding */
		pthread_mutex_lock(&mu);
		if (barge && barge_held)
			cut_in();
		hold_enqueue(utt_copy, n, 0, 1);
		send_req = 1;
		set_state(LISTENING);
		pthread_cond_broadcast(&cv);
		pthread_mutex_unlock(&mu);
		return;
	}
	if (!said[0]) {
		pthread_mutex_lock(&mu);
		if (barge && barge_held)   /* (a barge-in with no words: the answer goes on) */
			barge_resume();
		else if (my_turn == turn)
			set_state(LISTENING);
		pthread_mutex_unlock(&mu);
		return;
	}
	if (barge) {   /* (words: the answer it paused is cut now, and this is the turn) */
		pthread_mutex_lock(&mu);
		if (barge_held)
			cut_in();
		my_turn = turn;
		pthread_mutex_unlock(&mu);
	}
	say_prefixed("you ", said);
	pthread_mutex_lock(&mu);
	int stale = my_turn != turn;
	pthread_mutex_unlock(&mu);
	if (stale) {   /* (you went on talking: this phrase joins the next) */
		hist_add("user", said);
		return;
	}
	hist_add("user", said);
	claude_turn(my_turn);
}
static int json_whole(const char *s)   /* S is one JSON object, and nothing after it */
{
	static jtok t[1024];
	size_t n = strlen(s);
	int nt = json_parse(s, n, t, 1024);

	if (nt == -2)   /* (more tokens than we hold: an object that big is taken as it is if it closes) */
		return s[0] == '{' && n && s[n - 1] == '}';
	if (nt < 1 || t[0].type != J_OBJ)
		return 0;
	for (size_t i = (size_t)t[0].end; i < n; i++)
		if (s[i] != ' ' && s[i] != '\n' && s[i] != '\r' && s[i] != '\t')
			return 0;
	return 1;
}
/* the turn asked for tools: the call and what it said kept as one message, each call told to the app (`tool ID NAME
 * JSON`: it does it and answers `result ID TEXT`, 30 s at most), the results as the next message, and Claude asked
 * again (it then says what it did) */
static void tools_run(unsigned my_turn, unsigned my_round, const char *said)
{
	Buf c = {0}, r = {0};
	for (int i = 0; i < ntc; i++)   /* (a server that gave a call no id: one of ours) */
		if (!tc[i].id[0])
			snprintf(tc[i].id, sizeof tc[i].id, "call_%u_%d", my_turn, i);
	if (oai) {   /* a Studio model's: the assistant's message with its tool_calls (the arguments as a string) */
		bputs(&c, "{\"role\":\"assistant\",\"content\":");
		if (*said)
			bquote(&c, said);
		else bputs(&c, "null");
		bputs(&c, ",\"tool_calls\":[");
		for (int i = 0; i < ntc; i++) {
			bputs(&c, i ? ",{\"id\":" : "{\"id\":");
			bquote(&c, tc[i].id);
			bputs(&c, ",\"type\":\"function\",\"function\":{\"name\":");
			bquote(&c, tc[i].name);
			bputs(&c, ",\"arguments\":");
			bquote(&c, tc[i].in.n && json_whole(tc[i].in.s) ? tc[i].in.s : "{}");
			bputs(&c, "}}");
		}
		bputs(&c, "]}");
	} else bputs(&c, "[");
	if (!oai && *said) {
		bputs(&c, "{\"type\":\"text\",\"text\":");
		bquote(&c, said);
		bputs(&c, "},");
	}
	if (my_round)
		say("tool_round %u", my_round);
	for (int i = 0; i < ntc; i++) {
		const char *in = tc[i].in.n ? tc[i].in.s : "{}";
		int whole = json_whole(in);   /* (not whole: the history gets {}, and the model is told, the app isn't asked) */
		if (!whole)
			in = "{}";
		if (!oai) {
			bputs(&c, i ? ",{\"type\":\"tool_use\",\"id\":" : "{\"type\":\"tool_use\",\"id\":");
			bquote(&c, tc[i].id);
			bputs(&c, ",\"name\":");
			bquote(&c, tc[i].name);
			bputs(&c, ",\"input\":");
			bputs(&c, in);
			bputs(&c, "}");
		}
		for (char *p = tc[i].in.s; p && *p; p++)
			if (*p == '\n' || *p == '\r')
				*p = ' ';
		if (!whole) {
			tc[i].result = strdup("Not run: this call's arguments did not arrive whole. Call it again.");
			continue;
		}
		char head[128];   /* (a tool's input may be long, a note's whole text: the line isn't cut) */
		snprintf(head, sizeof head, "tool %s %s ", tc[i].id, tc[i].name);
		say_prefixed(head, in);
	}
	if (!oai)
		bputs(&c, "]");
	if (oai && c.s)
		say_prefixed("hist ", c.s);
	pthread_mutex_lock(&mu);
	unsigned my_reset = reset_gen;
	hist_add_raw("assistant", c.s);
	struct timespec dl;
	clock_gettime(CLOCK_REALTIME, &dl);
	dl.tv_sec += 30;
	for (;;) {
		int all = 1;
		for (int i = 0; i < ntc; i++)
			if (!tc[i].result)
				all = 0;
		if (all || quitting || my_reset != reset_gen || pthread_cond_timedwait(&cv, &mu, &dl))
			break;
	}
	int was_reset = my_reset != reset_gen;   /* (a fresh thread since: the results are not its history) */
	if (!oai)
		bputs(&r, "[");
	for (int i = 0; i < ntc; i++) {
		const char *res_txt = tc[i].result ? tc[i].result : "It didn't answer in time: it may not have been done.";
		if (oai) {   /* (a "tool" message a result) */
			Buf one = {0};
			bputs(&one, "{\"role\":\"tool\",\"tool_call_id\":");
			bquote(&one, tc[i].id);
			bputs(&one, ",\"content\":");
			bquote(&one, res_txt);
			bputs(&one, "}");
			if (one.s) {
				bputs(&r, i ? "," : "");
				bputs(&r, one.s);
				if (!was_reset)
					say_prefixed("hist ", one.s);
			}
			free(one.s);
		} else {
			bputs(&r, i ? ",{\"type\":\"tool_result\",\"tool_use_id\":" : "{\"type\":\"tool_result\",\"tool_use_id\":");
			bquote(&r, tc[i].id);
			bputs(&r, ",\"content\":");
			bquote(&r, res_txt);
			bputs(&r, "}");
		}
		free(tc[i].result), free(tc[i].in.s);
		memset(&tc[i], 0, sizeof tc[i]);
	}
	if (!oai)
		bputs(&r, "]");
	ntc = 0;
	hist_add_raw("user", r.s);
	int stale = my_turn != turn || quitting;
	pthread_mutex_unlock(&mu);
	free(c.s), free(r.s);
	if (!stale)
		claude_turn(my_turn);
}
/* Strip Markdown syntax before TTS and display (headings #, quotes >, list markers, ** __ ` ~~ and lone *, links
 * [text](url) -> text, table | -> comma, horizontal rules ---), collapsing spaces. Writes "" if nothing remains. */
static void speakable(const char *in, char *o, size_t on)
{
	size_t k = 0;
	int bol = 1;
	for (const char *p = in; *p && k + 4 < on;) {
		if (bol) {   /* (a line's start: its block marks) */
			while (*p == ' ' || *p == '\t')
				p++;
			if (*p == '#') { while (*p == '#') p++; }
			else if (*p == '>') p++;
			else if ((*p == '-' || *p == '*' || *p == '+') && p[1] == ' ') p += 2;
			else if (*p >= '0' && *p <= '9') {
				const char *q = p;
				while (*q >= '0' && *q <= '9') q++;
				if ((*q == '.' || *q == ')') && q[1] == ' ') p = q + 2;
			}
			if ((*p == '-' || *p == '=' || *p == '_' || *p == '*') && strspn(p, "-=_* ") >= 3 && (!p[strspn(p, "-=_* ")] || p[strspn(p, "-=_* ")] == '\n'))
				p += strspn(p, "-=_* ");   /* (a rule) */
			bol = 0;
			continue;
		}
		if (*p == '\n') { o[k++] = ' ', p++, bol = 1; continue; }
		if (*p == '*' || *p == '`' || (*p == '_' && p[1] == '_') || (*p == '~' && p[1] == '~')) {
			p += *p == '_' || *p == '~' ? 2 : 1;
			continue;
		}
		if (*p == '|') {   /* (a table's cell: a comma after it) */
			while (k && o[k - 1] == ' ')
				k--;
			if (k && o[k - 1] != ',')
				o[k++] = ',', o[k++] = ' ';
			p++;
			continue;
		}
		if (*p == '[') {   /* [words](address): the words */
			const char *cb = strchr(p, ']');
			if (cb && cb[1] == '(' && strchr(cb, ')')) {
				for (const char *q = p + 1; q < cb && k + 4 < on; q++) o[k++] = *q;
				p = strchr(cb, ')') + 1;
				continue;
			}
		}
		o[k++] = *p++;
	}
	o[k] = 0;
	size_t w = 0;   /* (spaces made single, none at the ends; a comma before a space only once) */
	for (size_t i = 0; i < k; i++) {
		if (o[i] == ' ' && (!w || o[w - 1] == ' ')) continue;
		o[w++] = o[i];
	}
	while (w && (o[w - 1] == ' ' || o[w - 1] == ','))
		w--;
	o[w] = 0;
}
/* a piece of the answer's words: kept (ALL), and each sentence it completes (PEND) queued to be said, plain */
static void words(Buf *pend, Buf *all, const char *piece, int *first, unsigned my_turn, unsigned my_round)
{
	size_t e;
	bputs(pend, piece), bputs(all, piece);
	while (pend->n && (e = sentence_end(pend->s, pend->n, *first))) {
		char s[2048], plain[2048];
		size_t sl = e < sizeof s - 1 ? e : sizeof s - 1;
		memcpy(s, pend->s, sl), s[sl] = 0;
		memmove(pend->s, pend->s + e, pend->n - e + 1), pend->n -= e;
		while (pend->n && (pend->s[0] == ' ' || pend->s[0] == '\n'))
			memmove(pend->s, pend->s + 1, pend->n--);
		speakable(s, plain, sizeof plain);
		if (plain[0])
			sent_push(plain, my_turn, my_round), *first = 0;
	}
}
static void claude_turn(unsigned my_turn)
{
	int stale;
	pthread_mutex_lock(&mu);
	answer_done = 0;
	preview_active = 0;
	unsigned my_round = ++cur_round;
	unsigned my_reset = reset_gen;
	pthread_mutex_unlock(&mu);
	char *body = claude_body();
	int fd = open(REQ_JSON, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0 || write(fd, body, strlen(body)) != (ssize_t)strlen(body)) {
		if (fd >= 0)
			close(fd);
		free(body);
		pthread_mutex_lock(&mu);
		answer_done = 1;
		pthread_mutex_unlock(&mu);
		return;
	}
	close(fd);
	free(body);
	char *const av[] = {"curl", "-sS", "-N", "-m", "120", "-H", oai ? "@" HDR_LLM : "@" HDR_CLAUDE, "--data-binary", "@" REQ_JSON,
			    oai ? llm_url : CLAUDE_URL, NULL};
	int rfd;
	pid_t pid = curl_start(av, &rfd);
	if (pid < 0) {
		pthread_mutex_lock(&mu);
		answer_done = 1;
		pthread_mutex_unlock(&mu);
		return;
	}
	Buf line = {0}, pend = {0}, all = {0}, clean = {0};
	ThinkFilter tf = {0};
	char buf[8192], piece[8192], err[300] = "";
	int first = 1, end_asked = 0, in_end = 0;   /* end_call in this answer; its (empty) input is coming */
	int in_skip = 0, whole_msg = 0;   /* a tool call past NTOOL: its input is nobody's; Claude's message_stop came */
	ssize_t r;
	while ((r = read(rfd, buf, sizeof buf)) > 0) {
		for (ssize_t i = 0; i < r; i++) {
			if (buf[i] != '\n') {
				bput(&line, buf + i, 1);
				continue;
			}
			const char *l = line.s ? line.s : "";
			static const char TD[] = "\"type\":\"text_delta\",\"text\":\"";
			static const char PJ[] = "\"type\":\"input_json_delta\",\"partial_json\":\"";
			const char *tx = strstr(l, TD), *pj = strstr(l, PJ);
			if (oai) {   /* a Studio model's: delta.content (ignoring reasoning_content), delta.tool_calls, an error */
				clean.n = 0;
				if (clean.s)
					clean.s[0] = 0;
				if (oai_sse_line(l, &clean, piece, sizeof piece, err, sizeof err, &tf))
					words(&pend, &all, clean.s, &first, my_turn, my_round);
				line.n = 0;
				if (line.s)
					line.s[0] = 0;
				continue;
			}
			if (!strncmp(l, "data:", 5) && strstr(l, "\"content_block_start\""))
				in_end = 0, in_skip = strstr(l, "\"type\":\"tool_use\"") && !strstr(l, "\"name\":\"end_call\"") && ntc >= NTOOL;
			if (!strncmp(l, "data:", 5) && (strstr(l, "\"type\":\"message_stop\"") || strstr(l, "\"stop_reason\":\"tool_use\"")))
				whole_msg = 1;   /* (every block of the answer has closed) */
			if (!strncmp(l, "data:", 5) && strstr(l, "\"content_block_start\"") && strstr(l, "\"type\":\"tool_use\"") &&
			    strstr(l, "\"name\":\"end_call\"")) {
				/* the call's own tool: nothing asked of the app, nothing kept in the history (the call is over) */
				end_asked = in_end = 1;
			} else if (!strncmp(l, "data:", 5) && strstr(l, "\"content_block_start\"") && strstr(l, "\"type\":\"tool_use\"") && ntc < NTOOL) {
				const char *i = strstr(l, "\"id\":\""), *n = strstr(l, "\"name\":\"");
				memset(&tc[ntc], 0, sizeof tc[ntc]);
				if (i)
					json_unstr(i + 6, tc[ntc].id, sizeof tc[ntc].id);
				if (n)
					json_unstr(n + 8, tc[ntc].name, sizeof tc[ntc].name);
				ntc++;
			} else if (pj && (in_end || in_skip)) {
				;
			} else if (pj && ntc && !strncmp(l, "data:", 5)) {
				json_unstr(pj + sizeof PJ - 1, piece, sizeof piece);
				bputs(&tc[ntc - 1].in, piece);
			} else if (tx && !strncmp(l, "data:", 5)) {
				json_unstr_(tx + sizeof TD - 1, piece, sizeof piece, 1);
				words(&pend, &all, piece, &first, my_turn, my_round);
			} else if (strstr(l, "\"type\":\"error\"") || (l[0] == '{' && strstr(l, "\"error\""))) {
				const char *m = strstr(l, "\"message\":\"");
				if (m)
					json_unstr(m + 11, err, sizeof err);
			} else if (strstr(l, "\"stop_reason\":\"refusal\""))
				snprintf(err, sizeof err, "Claude declined to answer that");
			line.n = 0;
			if (line.s)
				line.s[0] = 0;
		}
	}
	int cst = curl_end(pid, rfd);
	if (line.n && !err[0]) {   /* (an HTTP error's body is one object with no line end) */
		const char *l = line.s;
		if (oai) {
			clean.n = 0;
			if (clean.s)
				clean.s[0] = 0;
			if (oai_sse_line(l, &clean, piece, sizeof piece, err, sizeof err, &tf))
				words(&pend, &all, clean.s, &first, my_turn, my_round);
		} else if (l[0] == '{' && strstr(l, "\"error\"")) {
			const char *m = strstr(l, "\"message\":\"");
			if (m)
				json_unstr(m + 11, err, sizeof err);
			else
				snprintf(err, sizeof err, "Claude refused the request");
		}
	}
	if (oai) {
		clean.n = 0;
		if (clean.s)
			clean.s[0] = 0;
		think_flush(&tf, &clean);
		if (clean.n)
			words(&pend, &all, clean.s, &first, my_turn, my_round);
	}
	free(clean.s);
	if (pend.n && pend.s[0]) {
		char plain[8192];
		speakable(pend.s, plain, sizeof plain);
		if (plain[0])
			sent_push(plain, my_turn, my_round);
	}
	if (oai) {   /* a Studio model's end_call: out of the calls (nothing asked of the app, nothing kept) */
		int k = 0;
		for (int i = 0; i < ntc; i++) {
			if (!strcmp(tc[i].name, "end_call")) {
				end_asked = 1;
				free(tc[i].in.s);
				continue;
			}
			if (k != i)
				tc[k] = tc[i];
			k++;
		}
		ntc = k;
		if (!all.n && !ntc && !end_asked && !err[0] && cst >= 0)   /* (nothing came: a busy or stopped server) */
			snprintf(err, sizeof err, cst ? "Your Studio didn't answer" : "Your Studio's model said nothing");
	}
	if (!oai && !all.n && !ntc && !end_asked && !err[0] && cst >= 0)   /* (nothing came: no route, a timeout) */
		snprintf(err, sizeof err, cst ? "Claude didn't answer" : "Claude said nothing");
	if (ntc && (err[0] || (!oai && !whole_msg))) {   /* (an error, or Claude's answer cut inside its calls: none is run; a Studio model's cut call is told so by tools_run) */
		for (int i = 0; i < ntc; i++)
			free(tc[i].result), free(tc[i].in.s), memset(&tc[i], 0, sizeof tc[i]);
		ntc = 0;
		if (!err[0])
			snprintf(err, sizeof err, "The answer was cut off");
	}
	pthread_mutex_lock(&mu);
	stale = my_turn != turn;
	int was_reset = my_reset != reset_gen;
	answer_done = !(ntc && !stale);   /* (tools to run: Claude is asked again, and the answer goes on) */
	if (end_asked && !stale && !err[0]) {
		if (barge_held)
			barge_hangup = 1;
		else
			hangup = 1;   /* (the main loop ends the call once all of it is said; a word from you first: not) */
		say("note end_call requested");
	}
	pthread_mutex_unlock(&mu);
	if (err[0] && !stale)
		say("err %s", err);
	/* the history: what it said, "…" where you cut in (what was queued and not heard is lost either way) */
	if (ntc && !stale) {
		tools_run(my_turn, my_round, all.s ? all.s : "");
		free(line.s), free(pend.s), free(all.s);
		return;
	}
	ntc = 0;
	if (all.n && !was_reset) {
		if (stale)
			bputs(&all, " …");
		hist_add("assistant", all.s);
	} else if (!stale) {
		pthread_mutex_lock(&mu);
		if (barge_held)   /* (you are being heard: the pause comes back to nothing to say) */
			barge_state = LISTENING;
		else
			set_state(LISTENING);
		pthread_mutex_unlock(&mu);
	}
	free(line.s), free(pend.s), free(all.s);
}
/* ---- live streaming STT over WebSocket (shared stt_ws.{c,h}), and the chunks a failing link leaves ------------------
 * A phrase's audio goes to the server as it is said (partials come back); its end makes it a chunk on the hold queue:
 * the commit, then its final. A chunk the link didn't take is a saved clip (`saved_wav`, its file in --save-dir) and is
 * tried again after 2, 4, 8, then every 15 s, and at once after another chunk has gone through or on `retry`. Every
 * chunk's words are told the moment they come (`heard`; a saved clip's into its bubble first, `saved_ok`) and kept for
 * `send` in the order they were said. tests/call-link-device.py runs this on the Kindle over a link it cuts. */
#define WS_TEXT   STT_WS_TEXT
#define WS_BINARY STT_WS_BINARY
static void ws_close(SttWs *w) { stt_ws_close(w); }
static int ws_open(SttWs *w) { return stt_ws_open_ex(w, stt_ws_url, abv_key, "cyberslate-call", &quitting); }
static int ws_send_all(SttWs *w, const void *b, size_t n, unsigned flags) { return stt_ws_send(w, b, n, flags, &quitting); }
static int ws_recv_text(SttWs *w, int timeout_ms, char *out, size_t on) { return stt_ws_recv(w, timeout_ms, out, on, &quitting); }
static void ws_parse_msg(const char *msg, char *typ, size_t tn, char *txt, size_t xn, unsigned *seq_out) {
	stt_ws_parse(msg, typ, tn, txt, xn, seq_out);
}
static void persist_chunk_wav(HoldChunk *hc)
{
	if (hc->wav[0])
		return;
	if (save_dir[0]) {
		mkdir(save_dir, 0755);
		time_t now = time(NULL);
		struct tm tm;
		localtime_r(&now, &tm);
		snprintf(hc->base, sizeof hc->base, "S-%04d%02d%02d-%02d%02d%02d-%u.wav",
			 tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, hc->seq);
		snprintf(hc->wav, sizeof hc->wav, "%s/%s", save_dir, hc->base);
		if (write_utt_path(hc->wav, hc->pcm, hc->n) == 0) {
			hc->persisted = 1;
			return;
		}
		hc->wav[0] = 0;
		hc->base[0] = 0;
	}
	snprintf(hc->wav, sizeof hc->wav, "/var/tmp/butler-saved-%ld-%u.wav", (long)getpid(), hc->seq);
	write_utt_path(hc->wav, hc->pcm, hc->n);
}
static void chunk_free(HoldChunk *hc)
{
	free(hc->said);
	free(hc->pcm);
	free(hc);
}
static void chunks_dispose(HoldChunk *list)   /* chunks taken off the queue: their backup files and their memory (mu not held) */
{
	while (list) {
		HoldChunk *hc = list;
		list = hc->next;
		/* Keep durable WAVs handed off to the app's sync (gave_up, or reset while already reported as a saved bubble). */
		int keep = hc->persisted && hc->reported && (hc->gave_up || (hc->drop && !hc->done));
		if (hc->wav[0] && !keep)
			unlink(hc->wav);
		chunk_free(hc);
	}
}
static void chunk_tell(HoldChunk *hc)   /* (under mu) a chunk's words to the screen, the moment they come: into its saved
					   clip's bubble (`saved_ok`), and as words heard */
{
	const char *said = hc->said ? hc->said : "";
	if (hc->persisted && hc->reported && hc->base[0]) {
		char pre[128];
		snprintf(pre, sizeof pre, "saved_ok %s ", hc->base);
		say_prefixed(pre, said);
	}
	if (said[0]) {
		if (barge_held)
			cut_in();
		say_prefixed(hc->cont ? "heard+ " : "heard ", said);
	}
}
/* (under mu) The chunks at the head of the queue whose words have come leave it, their words kept for `send` in the
 * order they were said: a chunk written out while an earlier one still waits for the link stays until that one is
 * done. Returns the chunks taken off, for chunks_dispose once mu is released. */
static HoldChunk *chunks_settle(void)
{
	HoldChunk *gone = NULL, **end = &gone;
	while (hq_head && hq_head->done) {
		HoldChunk *hc = hq_head;
		hq_head = hc->next;
		if (!hq_head)
			hq_tail = NULL;
		hc->next = NULL;
		*end = hc, end = &hc->next;
		if (hold_pending > 0)
			hold_pending--;
		say("holding %d", undone_chunks());
		if (hc->gave_up) {
			;   /* left saved on disk for app sync: do not emit unheard or resume barge-in */
		} else if (hc->said && hc->said[0])
			held_append(hc->said);
		else if (barge_held && !held_len && !hold_pending && state != HEARING)
			barge_resume();   /* (a push-to-talk barge-in with no words in it: the paused answer goes on) */
		else if (!held_len && !hold_pending)
			say("unheard");
	}
	saved_report(0, 0);
	pthread_cond_broadcast(&cv);
	return gone;
}
/* One chunk's words over the WebSocket: what the live stream has not sent of it (all of it, for a chunk the stream
 * never held), the commit, then the final. */
enum {
	CHUNK_OK = 0,
	CHUNK_LINK = -1,     /* the link: no socket opened, a send failed, it closed, or what was sent went unacknowledged
				for STT_WS_STALL_S. The socket is closed; the chunk waits for the link */
	CHUNK_SERVER = -2,   /* the server: it has the audio and answered with an error or not within STT_FINAL_S, or it
				answered the open and refused (ws->http). Plain transcription may still take it */
};
#define STT_FINAL_S 15.0
#define CHUNK_MAX_REFUSALS 5
static int chunk_over_ws(SttWs *ws, const HoldChunk *hc, char **said)   /* *SAID: the words, the caller's to free (NULL: none) */
{
	*said = NULL;
	if (!ws->curl && ws_open(ws) != 0)
		return ws->http ? CHUNK_SERVER : CHUNK_LINK;
	if (ws->seq != hc->seq) {
		char st[96];
		snprintf(st, sizeof st, "{\"type\":\"start\",\"rate\":16000,\"seq\":%u}", hc->seq);
		if (ws_send_all(ws, st, strlen(st), WS_TEXT) != 0) {
			ws_close(ws);
			return CHUNK_LINK;
		}
		ws->seq = hc->seq;
		ws->sent = 0;
	}
	while (ws->sent < hc->n) {
		size_t take = hc->n - ws->sent;
		if (take > 3200)
			take = 3200;
		if (ws_send_all(ws, hc->pcm + ws->sent, take * sizeof(int16_t), WS_BINARY) != 0) {
			ws_close(ws);
			return CHUNK_LINK;
		}
		ws->sent += take;
	}
	char cm[96];
	snprintf(cm, sizeof cm, "{\"type\":\"commit\",\"seq\":%u}", hc->seq);
	if (ws_send_all(ws, cm, strlen(cm), WS_TEXT) != 0) {
		ws_close(ws);
		return CHUNK_LINK;
	}
	double dl = sco_now() + STT_FINAL_S;
	while (sco_now() < dl && !quitting) {
		char typ[24];
		unsigned mseq = 0;
		int rr = stt_ws_recv_dyn(ws, 200, &quitting);
		if (rr < 0 || (rr == 0 && stt_ws_stalled(ws, STT_WS_STALL_S))) {
			ws_close(ws);
			return CHUNK_LINK;
		}
		if (rr == 0)
			continue;
		char *txt = stt_ws_parse_ex(ws->rbuf, typ, sizeof typ, &mseq, NULL);
		if (!strcmp(typ, "final") && (mseq == 0 || mseq == hc->seq)) {
			*said = txt;
			ws->seq = 0, ws->sent = 0;
			return CHUNK_OK;
		}
		free(txt);
		if (!strcmp(typ, "error") && (mseq == 0 || mseq == hc->seq)) {   /* (the server's own trouble with this one: the socket is as good as before) */
			ws->seq = 0, ws->sent = 0;
			return CHUNK_SERVER;
		}
	}
	ws_close(ws);
	return quitting ? CHUNK_LINK : CHUNK_SERVER;
}
static double retry_wait(int fails)   /* seconds before a saved chunk is tried again, by the failed tries in a row */
{
	return fails <= 1 ? 2 : fails == 2 ? 4 : fails == 3 ? 8 : 15;
}
static void live_lost(size_t n)   /* the live stream's socket is gone under a phrase being said: said once on the screen
				     (the phrase is still being recorded, and is sent whole when a socket opens) */
{
	pthread_mutex_lock(&mu);
	saved_report(1, (int)((n + 8000) / 16000));
	pthread_mutex_unlock(&mu);
}
static void *stt_main(void *arg)
{
	(void)arg;
	SttWs ws = {.fd = -1};
	int live_offline_notified = 0;
	int link_fails = 0;         /* chunks in a row the link didn't take */
	double link_retry_at = 0;   /* when a saved chunk is tried next */
	int ws_fails = 0;           /* live WebSocket open failures in a row (backs off when offline) */
	double ws_retry_at = 0;     /* earliest time to retry ws_open during hearing */
	unsigned seen_reset = 0;
	while (!quitting) {
		/* 1. A chunk to write out. One not tried yet comes first: the live stream holds most of it and its commit is all
		 *    that is left. Then the oldest saved one, when a retry is due and the socket isn't carrying the phrase being
		 *    said (a retry would begin that phrase's stream again): between phrases, after a commit, or at once when
		 *    asked (`retry`). A saved chunk that must wait holds up neither the chunks after it nor the live stream. */
		pthread_mutex_lock(&mu);
		if (seen_reset != reset_gen) {
			seen_reset = reset_gen;
			live_offline_notified = 0;
			link_fails = 0;
			link_retry_at = 0;
			ws_fails = 0;
			ws_retry_at = 0;
		}
		HoldChunk *hc = NULL;
		int asked = retry_req;
		if (asked)
			retry_req = 0, link_fails = 0, link_retry_at = 0, ws_fails = 0, ws_retry_at = 0;
		/* Only treat the live socket as carrying a phrase once sure voice was heard: silent waiting in Continuous
		 * mode must not hold up saved-clip retries for 12-60 s. */
		int carrying = ptt && state == HEARING && ws.curl && ws.seq == live_seq && sure > 0;
		for (HoldChunk *h = hq_head; h && !hc; h = h->next)
			if (!h->done && !h->offline)
				hc = h;
		if (!hc && sco_now() >= link_retry_at && (asked || !carrying))
			for (HoldChunk *h = hq_head; h && !hc; h = h->next)
				if (!h->done)
					hc = h;
		hq_busy = hc;
		pthread_mutex_unlock(&mu);

		if (hc) {
			char *said = NULL;
			/* Persist backup WAV to durable disk BEFORE attempting network commit so audio is never lost */
			persist_chunk_wav(hc);
			int r = chunk_over_ws(&ws, hc, &said);
			if (r == CHUNK_SERVER && !quitting && ws.http != 401 && ws.http != 403) {
				char *text = malloc(32768);
				if (text && transcribe_wav(hc->wav, text, 32768) == 0)
					said = strdup(text), r = CHUNK_OK;
				free(text);
			}
			HoldChunk *gone = NULL;
			pthread_mutex_lock(&mu);
			hq_busy = NULL;
			if (hc->drop) {   /* (a `reset` took it off the queue while it was here) */
				hc->next = NULL;
				gone = hc;
			} else if (r == CHUNK_OK) {
				hc->said = said, said = NULL;
				hc->done = 1, hc->offline = 0;
				link_fails = 0, link_retry_at = 0;
				ws_fails = 0, ws_retry_at = 0;
				live_offline_notified = 0;
				chunk_tell(hc);
				gone = chunks_settle();
				if (!gone)
					say("holding %d", undone_chunks());
			} else if (!quitting) {
				if (hc->persisted && !hc->reported && hc->base[0]) {
					hc->reported = 1;
					int secs = (int)((hc->n + 8000) / 16000);
					if (secs < 1)
						secs = 1;
					say("saved_wav %s %d", hc->base, secs);
				}
				/* A phrase the server itself refuses repeatedly is left saved on disk for the app's sync
				 * so it stops retrying for the rest of the call and lets `send` go through with the rest. */
				int server_refused = (r == CHUNK_SERVER && ws.http != 401 && ws.http != 403);
				if (server_refused && ++hc->server_fails >= CHUNK_MAX_REFUSALS) {
					hc->gave_up = 1;
					hc->done = 1;
					hc->offline = 0;
					link_fails = 0, link_retry_at = 0;
					if (hc->persisted && hc->reported && hc->base[0])
						say("saved_giveup %s", hc->base);
					gone = chunks_settle();
					if (!gone)
						say("holding %d", undone_chunks());
				} else {
					hc->offline = 1;
					link_fails++;
					link_retry_at = sco_now() + retry_wait(link_fails);
					saved_report(0, 0);
				}
			}
			pthread_mutex_unlock(&mu);
			free(said);
			chunks_dispose(gone);
			continue;
		}

		/* 2. Active PTT / Continuous recording: stream live PCM over WebSocket and emit live partials */
		pthread_mutex_lock(&mu);
		int hearing = ptt && state == HEARING;
		int auto_wait = barge_auto && barge_held;
		unsigned cur_seq = live_seq;
		size_t cur_n = ptt_n;
		int16_t snap[4800];
		size_t snap_n = 0;
		if (hearing) {
			if (ws.seq != cur_seq)
				ws.sent = 0;
			if (cur_n > ws.sent && ptt_pcm) {
				snap_n = cur_n - ws.sent;
				if (snap_n > 4800)
					snap_n = 4800;
				memcpy(snap, ptt_pcm + ws.sent, snap_n * sizeof(int16_t));
			}
		}
		pthread_mutex_unlock(&mu);

		if (hearing) {
			if (!ws.curl) {
				if (sco_now() >= ws_retry_at) {
					if (ws_open(&ws) == 0) {
						ws_fails = 0;
						ws_retry_at = 0;
					} else {
						ws_fails++;
						ws_retry_at = sco_now() + retry_wait(ws_fails);
					}
				}
				if (!ws.curl) {
					/* Offline while recording: keep recording into ptt_pcm and notify UI once (never on brief
					 * unconfirmed auto-barge, nor for a server that answered and has no streaming) */
					if (!(auto_wait && cur_n < 16000 * 3) && !live_offline_notified && cur_n >= 16000 && !ws.http) {
						live_offline_notified = 1;
						live_lost(cur_n);
					}
					usleep(120000);
					continue;
				}
			}
			if (ws.curl) {
				if (ws.seq != cur_seq) {
					char st[96];
					snprintf(st, sizeof st, "{\"type\":\"start\",\"rate\":16000,\"seq\":%u}", cur_seq);
					if (ws_send_all(&ws, st, strlen(st), WS_TEXT) != 0) {
						ws_close(&ws);
						continue;
					}
					ws.seq = cur_seq;
					ws.sent = 0;
					if (live_offline_notified) {   /* (the stream is back: the phrase goes out from its start) */
						live_offline_notified = 0;
						pthread_mutex_lock(&mu);
						saved_report(0, 0);
						pthread_mutex_unlock(&mu);
					}
					/* Re-read from offset 0 on next iteration */
					continue;
				}
				if (snap_n >= 1600 && ws_send_all(&ws, snap, snap_n * sizeof(int16_t), WS_BINARY) == 0)   /* 100 ms blocks */
					ws.sent += snap_n;
				else if (snap_n >= 1600)
					ws_close(&ws);
				/* The link gone quiet under an open socket: closed here, and a new one opened above. The phrase is in
				 * ptt_pcm whole, so nothing of it is lost: it goes out again from its start. */
				if (ws.curl && stt_ws_stalled(&ws, STT_WS_STALL_S))
					ws_close(&ws);
				if (!ws.curl) {
					if (!(auto_wait && cur_n < 16000 * 3) && !live_offline_notified) {
						live_offline_notified = 1;
						live_lost(cur_n);
					}
					continue;
				}
				/* Drain any incoming live partial updates without blocking audio streaming (skip the 40 ms poll
				 * wait while catching up on buffered pre-roll audio) */
				int wait_ms = (cur_n > ws.sent && cur_n - ws.sent >= 1600) ? 0 : 40;
				for (int k = 0; k < 4; k++) {
					char typ[24], txt[4000];
					unsigned mseq = 0;
					int rr = stt_ws_recv_dyn(&ws, k == 0 ? wait_ms : 0, &quitting);
					if (rr < 0) {
						ws_close(&ws);
						break;
					}
					if (rr == 0)
						break;
					ws_parse_msg(ws.rbuf, typ, sizeof typ, txt, sizeof txt, &mseq);
					if (!strcmp(typ, "partial") && (mseq == 0 || mseq == cur_seq) && txt[0]) {
						char *lk = NULL, *tl = NULL;
						int has_split = stt_ws_parse_split(ws.rbuf, &lk, &tl) && tl && tl[0];
						int wc = count_words(txt);
						int emit = 1;
						pthread_mutex_lock(&mu);
						if (cur_seq != live_seq) {
							emit = 0;
						} else if (barge_held) {
							if (wc >= 1) {
								say("note barge-in: words heard (%d): cut", wc);
								cut_in();
							} else {
								emit = 0;
							}
						}
						pthread_mutex_unlock(&mu);
						if (emit) {
							if (has_split)
								say("partial %s\t%s", lk ? lk : "", tl);
							else
								say("partial %s", txt);
						}
						free(lk);
						free(tl);
					}
				}
			}
			continue;
		}

		/* 3. Idle: keep WS warm with a 20 s ping (also keeps mobile hotspot active) and wait on cv. A ping the link
		 *    never acknowledges closes the socket, so the next phrase opens a new one and doesn't start on a dead one. */
		if (ws.curl) {
			if (sco_now() - ws.ping_at >= 20.0) {
				if (ws_send_all(&ws, "{\"type\":\"ping\"}", 15, WS_TEXT) != 0)
					ws_close(&ws);
				else
					ws.ping_at = sco_now();
			}
			if (ws.curl) {
				char msg[1024];
				if (ws_recv_text(&ws, 0, msg, sizeof msg) < 0 || stt_ws_stalled(&ws, STT_WS_STALL_S))
					ws_close(&ws);
			}
		}
		pthread_mutex_lock(&mu);
		if (live_offline_notified) {   /* (not hearing now: clear any live-only offline notice if phrase ended unheard) */
			live_offline_notified = 0;
			saved_report(0, 0);
		}
		int fresh = 0;
		for (HoldChunk *h = hq_head; h && !fresh; h = h->next)
			fresh = !h->done && !h->offline;
		if (!quitting && !fresh && !retry_req && !(ptt && state == HEARING)) {
			struct timespec ts;
			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_nsec += 200000000;
			if (ts.tv_nsec >= 1000000000)
				ts.tv_sec++, ts.tv_nsec -= 1000000000;
			pthread_cond_timedwait(&cv, &mu, &ts);
		}
		pthread_mutex_unlock(&mu);
	}
	if (ws.curl) {
		ws_send_all(&ws, "{\"type\":\"close\"}", 16, WS_TEXT);
		ws_close(&ws);
	}
	return NULL;
}

static void hist_fresh(void)   /* (under mu, the worker's alone, as hist[] and the prompt are) after a `reset`: the history
				  emptied, with whatever a turn cut by it still wrote, and the prompt read again */
{
	static unsigned hist_gen;
	if (hist_gen == reset_gen)
		return;
	hist_gen = reset_gen;
	for (int i = 0; i < nhist; i++)
		free(hist[i].text);
	nhist = 0;
	char *np = prompt_path[0] ? file_text(prompt_path, 4 << 20) : NULL;
	if (np)
		free(prompt_extra), prompt_extra = np;
}
static void *worker_main(void *arg)
{
	(void)arg;
	for (;;) {
		pthread_mutex_lock(&mu);
		while (!quitting && !utt_ready && !first_msg && !(send_req && !hq_head && !hold_pending))
			pthread_cond_wait(&cv, &mu);
		if (quitting) {
			pthread_mutex_unlock(&mu);
			return NULL;
		}
		hist_fresh();
		char *fm = first_msg;
		int fk = first_kind;
		first_msg = NULL;
		if (!fm && !utt_ready) {   /* `send`, with every held/saved phrase written out: what was kept is the turn */
			char *all = held && held_len ? strdup(held) : NULL;
			held_len = 0;
			if (held)
				held[0] = 0;
			send_req = 0;
			unsigned st = turn;
			if (all)
				set_state(THINKING);
			else if (state == LISTENING)   /* (nothing to answer: said again, so an app in Continuous hears on) */
				say("state listening");
			pthread_mutex_unlock(&mu);
			if (all) {
				hist_add("user", all);
				claude_turn(st);
				free(all);
			}
			continue;
		}
		int barge = !fm && utt_barge;
		if (!fm)
			utt_ready = 0;
		unsigned t = turn;
		size_t n = ncopy;
		if (fm)
			set_state(THINKING);
		pthread_mutex_unlock(&mu);
		if (fm) {   /* (what the app handed: the call's first turn, as if said) */
			if (fk != 1)
				say_prefixed(fk == 2 ? "typed " : "you ", fm);
			hist_add("user", fm);
			claude_turn(t);
			free(fm);
			continue;
		}
		converse(t, n, barge);
	}
}

/* ---- the call ------------------------------------------------------------------------------------------------------ */
static void on_term(int s) { (void)s; quitting = 1; sco_abort = 1; }

int main(int argc, char **argv)
{
	char addr[18];
	int effort_given = 0;
	if (argc > 1 && argv[1][0] != '-' && model_ok(argv[1]))
		snprintf(model, sizeof model, "%s", argv[1]);
	oai = !llm_is_claude(model);
	if (argc > 2 && voice_ok(argv[2]))
		snprintf(voice, sizeof voice, "%s", argv[2]), voice_given = 1;
	if (argc > 3)
		speed = speed_ok(atof(argv[3]));
	for (int i = 1; i < argc; i++) {   /* (the options, after the positional three) */
		if (!strcmp(argv[i], "--end-tool"))
			end_tool = 1;
		else if (!strcmp(argv[i], "--wave"))
			waves = 1;
		else if (!strcmp(argv[i], "--long"))
			long_replies = 1;
		else if (!strcmp(argv[i], "--ptt"))
			ptt = 1;
		else if (i + 1 < argc && !strcmp(argv[i], "--prompt")) {
			snprintf(prompt_path, sizeof prompt_path, "%s", argv[++i]);
			prompt_extra = file_text(prompt_path, 4 << 20);   /* up to 4 MB so attached books or papers fit */
		}
		else if (i + 1 < argc && !strcmp(argv[i], "--history"))
			hist_load(argv[++i]);
		else if (i + 1 < argc && !strcmp(argv[i], "--save-dir"))
			snprintf(save_dir, sizeof save_dir, "%s", argv[++i]);
		else if (i + 1 < argc && !strcmp(argv[i], "--effort")) {
			i++;
			int word = argv[i][0] && strlen(argv[i]) < sizeof effort && strspn(argv[i], "abcdefghijklmnopqrstuvwxyz") == strlen(argv[i]);
			if (oai ? word : !strcmp(argv[i], "low") || !strcmp(argv[i], "medium") || !strcmp(argv[i], "high"))
				snprintf(effort, sizeof effort, "%s", argv[i]), effort_given = 1;   /* (a Studio model's: its reasoning_effort) */
		} else if (i + 1 < argc && !strcmp(argv[i], "--tools")) {
			char *t = file_text(argv[++i], 256 << 10), *a = t ? strchr(t, '[') : NULL, *z = t ? strrchr(t, ']') : NULL;
			if (a && z && z > a) {   /* (the array's inside: the call's own tool may join it) */
				*z = 0;
				tools_inner = strdup(a + 1);
				for (char *q = tools_inner; *q; q++)
					if (*q != ' ' && *q != '\n' && *q != '\t')
						goto has;
				free(tools_inner), tools_inner = NULL;
			has:;
			}
			free(t);
		}
	}
	if (oai && !effort_given)
		effort[0] = 0;   /* (a Studio model: the server's own default) */
	if (argc > 1 && !strcmp(argv[argc - 1], "--body")) {   /* (by hand: the request a first "Hello" would make, and out) */
		hist_add("user", "Hello");
		puts(claude_body());
		return 0;
	}
	signal(SIGPIPE, SIG_IGN);
	signal(SIGTERM, on_term);
	lp_init();
	if (keys())
		return 1;
	/* Under --ptt (Assistant & Blank Slate), warm SCO silently so Paused stays quiet; active capture plays C5->G5. */
	sco_fd = ptt ? sco_open_warm(addr, NULL) : sco_open(addr, NULL);
	if (sco_fd < 0)
		return 1;
	pthread_t rx, tx, tts, wk, stt;
	pthread_create(&tx, NULL, tx_main, NULL);
	pthread_create(&tts, NULL, tts_main, NULL);
	pthread_create(&rx, NULL, rx_main, NULL);
	pthread_create(&stt, NULL, stt_main, NULL);
	pthread_create(&wk, NULL, worker_main, NULL);
	/* stdin: `end`, or EOF (the app gone), `speed F`; ten times a second: an answer all said → listening again */
	static char in[20000];   /* (a tool's result is a line of up to 8 kB) */
	size_t nin = 0;
	int announced = 0;
	while (!quitting) {
		struct pollfd p = {0, POLLIN, 0};
		if (poll(&p, 1, announced ? 100 : 0) > 0) {
			ssize_t r = read(0, in + nin, sizeof in - 1 - nin);
			if (r < 0 && (errno == EINTR || errno == EAGAIN))
				continue;
			if (r <= 0) {
				say("note exit: stdin %s", r == 0 ? "eof" : strerror(errno));
				quitting = 1;
			} else {
				nin += (size_t)r;
				in[nin] = 0;
				char *l = in, *nl;
				while ((nl = strchr(l, '\n'))) {
					*nl = 0;
					if (!strcmp(l, "end")) {
						say("note exit: end");
						quitting = 1;
					} else if (!strncmp(l, "result ", 7)) {   /* `result ID TEXT`: a tool's answer */
						char *sp = strchr(l + 7, ' ');
						pthread_mutex_lock(&mu);
						for (int i = 0; sp && i < ntc; i++)
							if (!tc[i].result && (size_t)(sp - (l + 7)) == strlen(tc[i].id) && !strncmp(l + 7, tc[i].id, strlen(tc[i].id))) {
								tc[i].result = strdup(sp + 1);
								for (char *c = tc[i].result; c && *c; c++)   /* (its line ends came as \v: one line a result) */
									if (*c == '\v') *c = '\n';
							}
						pthread_cond_broadcast(&cv);
						pthread_mutex_unlock(&mu);
					} else if ((!strncmp(l, "first ", 6) && l[6]) || (!strncmp(l, "open ", 5) && l[5]) ||
						   (!strncmp(l, "say ", 4) && l[4])) {
						/* a turn in text: the call's first (as if said), a stage direction (not shown: Claude
						 * opens), or typed at any time: that one cuts in as a voice would */
						int k = l[0] == 'f' ? 0 : l[0] == 'o' ? 1 : 2;
						pthread_mutex_lock(&mu);
						if (k == 2) {
							if (barge_auto && barge_held) {
								ptt_n = 0, voiced = 0, quiet = 0, sure = 0, hold_chunked = 0;
								live_seq++;
								if (!live_seq)
									live_seq = 1;
							}
							cut_in(), hangup = 0;
						}
						free(first_msg);
						first_msg = strdup(strchr(l, ' ') + 1), first_kind = k;
						pthread_cond_broadcast(&cv);
						pthread_mutex_unlock(&mu);
					} else if (!strncmp(l, "continuous ", 11)) {   /* Continuous: On/Off in UI (explicit-send mode) */
						pthread_mutex_lock(&mu);
						int want = l[11] == '1';
						if (want != continuous_mode)
							cont_armed = 0;
						continuous_mode = want;
						if (!continuous_mode && barge_auto && barge_held)
							barge_auto_cancel();
						pthread_cond_broadcast(&cv);
						pthread_mutex_unlock(&mu);
					} else if (!strncmp(l, "ptt ", 4)) {   /* push to talk on or off (a phrase being heard goes on) */
						pthread_mutex_lock(&mu);
						ptt = l[4] == '1';
						if (!ptt && barge_auto && barge_held)
							barge_auto_cancel();
						if (!ptt && (held_len || hq_head))   /* (words held and not sent: answered now, the voice's turns from here) */
							send_req = 1, pthread_cond_broadcast(&cv);
						say("note push to talk %s", ptt ? "on" : "off");
						pthread_mutex_unlock(&mu);
					} else if (!strcmp(l, "talk")) {   /* a phrase begins now: under PTT, pause TTS via barge_hold so empty taps resume */
						pthread_mutex_lock(&mu);
						wav_play_stop_locked(1);
						if (!dictating) {
							if (barge_auto && barge_held) {
								cut_in();
							} else {
								if (state == THINKING || state == SPEAKING) {
									if (ptt && !continuous_mode)
										barge_hold();
									else
										cut_in();
								}
								if (state != HEARING) {
									phrase_begin();
									if (ptt && (!continuous_mode || !cont_armed)) {
										cue(1);
										if (continuous_mode)
											cont_armed = 1;
									}
								}
							}
						}
						pthread_mutex_unlock(&mu);
					} else if (!strcmp(l, "pause")) {   /* … ends, written out and kept: more can be said */
						pthread_mutex_lock(&mu);
						if (!dictating && state == HEARING)
							phrase_hold(1);
						pthread_mutex_unlock(&mu);
					} else if (!strcmp(l, "send")) {   /* … and ends: answered (push to talk: with all that was kept) */
						pthread_mutex_lock(&mu);
						wav_play_stop_locked(1);
						if (dictating) {
							;
						} else if (ptt) {
							hangup = 0, barge_hangup = 0;
							int had = held_len > 0 || hq_head != NULL || hold_pending > 0;
							if (state == HEARING) {
								int got = phrase_hold(0);
								had = had || got;
								if (!had)
									cue(0);
							}
							if (had) {
								if (barge_held)
									cut_in();
								cue_send();
							}
							send_req = 1;
							pthread_cond_broadcast(&cv);
						} else if (state == HEARING)
							phrase_end(FRAMES_SURE);
						pthread_mutex_unlock(&mu);
					} else if (!strcmp(l, "reset")) {   /* fresh thread in-session: clear history & state, keep SCO warm */
						pthread_mutex_lock(&mu);
						reset_gen++;
						cut_in();
						hangup = 0;
						wav_play_stop_locked(1);
						held_len = 0;
						if (held)
							held[0] = 0;
						send_req = 0;
						utt_ready = 0;
						free(first_msg), first_msg = NULL;
						ptt_n = 0, nutt = 0, voiced = 0, quiet = 0, sure = 0, hold_chunked = 0;
						live_seq++;
						if (!live_seq)
							live_seq = 1;
						pending_ctx[0] = 0;
						cur_round = 0, last_emitted_round = 0;
						while (hq_head) {
							HoldChunk *hc = hq_head;
							hq_head = hc->next;
							if (hc == hq_busy) {
								hc->drop = 1;
							} else {
								int keep = hc->persisted && hc->reported && !hc->done;
								if (hc->wav[0] && !keep)
									unlink(hc->wav);
								chunk_free(hc);
							}
						}
						hq_tail = NULL;
						hold_pending = 0;
						saved_report(0, 0);
						set_state(LISTENING);
						pthread_cond_broadcast(&cv);
						pthread_mutex_unlock(&mu);
						say("note reset");
					} else if (!strncmp(l, "dictate ", 8)) {   /* keyboard dictation borrowing this call's SCO mic */
						char path[256] = "";
						double max_s = 120.0;
						dict_end(0, NULL);
						if (sscanf(l + 8, "%255s %lf", path, &max_s) < 1 || !path[0]) {
							say("dict err no output path");
						} else {
							pthread_mutex_lock(&dict_mu);
							int ok = sco_dict_start(&dict_rec, path, max_s, 0.38) == 0;
							pthread_mutex_unlock(&dict_mu);
							if (!ok) {
								say("dict err the recording couldn't be written (%s)", strerror(errno));
							} else {
								pthread_mutex_lock(&mu);
								if (state == HEARING) {
									if (barge_auto && barge_held)
										barge_auto_cancel();
									else if (barge_held)
										barge_resume();
									else nutt = 0, voiced = 0, set_state(LISTENING);
								}
								dictating = 1;
								dtx_len = 0;
								sco_dict_cue_start(dict_txq, DTXQ, dtx_head, &dtx_len, sco_tx_rate(), (size_t)sco_tx_samples());
								pthread_cond_broadcast(&cv);
								pthread_mutex_unlock(&mu);
								say("dict rec");
							}
						}
					} else if (!strcmp(l, "dictate_stop")) {
						dict_end(1, NULL);
					} else if (!strcmp(l, "dictate_cancel")) {
						dict_end(0, NULL);
					} else if (!strcmp(l, "retry")) {
						pthread_mutex_lock(&mu);
						retry_req = 1;
						pthread_cond_broadcast(&cv);
						pthread_mutex_unlock(&mu);
					} else if (!strncmp(l, "play_wav ", 9) && l[9]) {
						pthread_mutex_lock(&mu);
						wav_play_stop_locked(0);
						int wfd = open(l + 9, O_RDONLY);
						if (wfd >= 0) {
							uint8_t wh[44];
							if (read(wfd, wh, 44) == 44 && !memcmp(wh, "RIFF", 4)) {
								wav_play_fd = wfd;
								wav_play_tail = 0;
								pthread_cond_broadcast(&cv);
							} else {
								close(wfd);
								say("wav_done");
							}
						} else {
							say("wav_done");
						}
						pthread_mutex_unlock(&mu);
					} else if (!strcmp(l, "play_wav_stop")) {
						pthread_mutex_lock(&mu);
						wav_play_stop_locked(1);
						pthread_cond_broadcast(&cv);
						pthread_mutex_unlock(&mu);
					} else if (!strncmp(l, "context ", 8) && l[8]) {
						pthread_mutex_lock(&mu);
						snprintf(pending_ctx, sizeof pending_ctx, "%s", l + 8);
						pthread_mutex_unlock(&mu);
					} else if (!strncmp(l, "pip ", 4)) {
						pthread_mutex_lock(&mu);
						cue_vol_pip(atoi(l + 4));
						pthread_mutex_unlock(&mu);
					} else if (!strncmp(l, "speed ", 6)) {
						pthread_mutex_lock(&mu);
						speed = speed_ok(atof(l + 6));
						pthread_mutex_unlock(&mu);
					} else if (!strncmp(l, "voice ", 6)) {
						const char *nv = l + 6;
						if (voice_ok(nv)) {
							pthread_mutex_lock(&mu);
							snprintf(voice, sizeof voice, "%s", nv);
							pthread_mutex_unlock(&mu);
						}
					} else if (!strncmp(l, "sample ", 7) && l[7]) {
						pthread_mutex_lock(&mu);
						/* Only play a voice-picker audition sample when idle (or replacing an earlier
						 * audition sample): never interrupt an active LLM stream or agent reply, which
						 * will pick up the updated `voice` cleanly on the next sentence synthesized. */
						int can_preview = answer_done && !barge_held && !dictating &&
								  ((state == LISTENING && !tts_busy && (!sq_len || preview_active)) ||
								   (state == SPEAKING && preview_active));
						if (can_preview) {
							preview_gen++;
							preview_active = 1;
							tx_len = 0;
							pip_only_tx = 0;
							sent_clear();
							SentNode *node = malloc(sizeof *node);
							char *cp = node ? strdup(l + 7) : NULL;
							if (node && cp) {
								node->text = cp, node->turn = turn, node->round = 0, node->pgen = preview_gen,
								node->preview = 1, node->next = NULL;
								sq_head = sq_tail = node;
								sq_len = 1;
							} else {
								free(node);
								free(cp);
								preview_active = 0;
							}
							pthread_cond_broadcast(&cv);
							kill_tts();
						}
						pthread_mutex_unlock(&mu);
					}
					l = nl + 1;
				}
				nin = strlen(l);
				memmove(in, l, nin + 1);
				if (nin == sizeof in - 1)
					nin = 0;   /* (a line too long: dropped) */
			}
		}
		pthread_mutex_lock(&mu);
		if (!announced && !quitting) {
			/* Announce initial listening only after draining any already-buffered startup `first`/`open`
			 * command from stdin, so a Continuous-mode client never sees a spurious `listening` before it. */
			announced = 1;
			if (!first_msg && state == LISTENING)
				say("state listening");
		}
		/* Less than one SCO packet left counts as done: tx_main waits for a full packet, so checking !tx_len would
		 * leave state stuck in SPEAKING whenever a reply didn't end on a packet boundary. */
		if (state == SPEAKING && answer_done && !tts_busy && !sq_len && tx_len < (size_t)sco_tx_samples() && sco_now() > tx_busy_until) {
			tx_len = 0;
			preview_active = 0;
			pip_only_tx = 0;
			set_state(LISTENING);
		}
		if (hangup && state == LISTENING && answer_done && !dictating &&
		    !send_req && !hq_head && !hold_pending && !held_len && !utt_ready && !first_msg) {   /* (end_call: its last sentence has been said) */
			say("note end_call: hanging up");
			say("hangup");
			quitting = 1;
		}
		pthread_mutex_unlock(&mu);
	}
	pthread_mutex_lock(&mu);
	turn++, tx_len = 0;
	wav_play_stop_locked(0);
	sent_clear();
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
	kill_kids();
	pthread_join(stt, NULL);
	pthread_join(wk, NULL);
	pthread_join(tts, NULL);
	pthread_join(tx, NULL);
	pthread_join(rx, NULL);
	/* Flush any in-progress offline/held recording to durable save_dir BEFORE exit ONLY when real speech was detected
	 * (sure >= FRAMES_PTT), so opening a Continuous chat silently or exiting mid-cough never saves a ghost bubble. */
	if (save_dir[0] && ptt && state == HEARING && !(barge_auto && barge_held) && ptt_pcm && ptt_n > PRE + 16000 / 5 && sure >= FRAMES_PTT) {
		mkdir(save_dir, 0755);
		time_t now = time(NULL);
		struct tm tm;
		localtime_r(&now, &tm);
		char base[96], path[640];
		snprintf(base, sizeof base, "S-%04d%02d%02d-%02d%02d%02d-live.wav",
			 tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
		snprintf(path, sizeof path, "%s/%s", save_dir, base);
		if (write_utt_path(path, ptt_pcm, ptt_n) == 0) {
			int secs = (int)((ptt_n + 8000) / 16000);
			if (secs < 1)
				secs = 1;
			say("saved_wav %s %d", base, secs);
		}
	}
	while (hq_head) {
		HoldChunk *hc = hq_head;
		hq_head = hc->next;
		if (hc->done) {   /* (its words were told when they came: only an earlier chunk kept it here) */
			if (hc->wav[0])
				unlink(hc->wav);
			chunk_free(hc);
			continue;
		}
		if (save_dir[0]) {
			persist_chunk_wav(hc);
			if (hc->persisted && !hc->reported && hc->base[0]) {
				hc->reported = 1;
				int secs = (int)((hc->n + 8000) / 16000);
				if (secs < 1)
					secs = 1;
				say("saved_wav %s %d", hc->base, secs);
			}
		}
		if (hc->wav[0] && !hc->persisted)
			unlink(hc->wav);
		chunk_free(hc);
	}
	hq_tail = NULL;
	free(ptt_pcm), ptt_pcm = NULL, ptt_n = ptt_cap = 0;
	free(held), held = NULL, held_len = held_cap = 0;
	sco_dict_finish(&dict_rec, 0, NULL);
	sco_close(sco_fd, addr);
	unlink(HDR_CLAUDE), unlink(HDR_LLM), unlink(HDR_ABV), unlink(UTT_WAV), unlink(REQ_JSON), unlink(TTS_JSON);
	say("ended");
	return 0;
}
