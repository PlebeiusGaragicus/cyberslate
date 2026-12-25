/*
 * Turn-based LLM voice call helper (driven by runtime/call.c over stdin/stdout lines).
 *
 * Pipeline: headset SCO mic (mSBC 16 kHz or CVSD 8 kHz via sco_session.c) -> RNNoise VAD
 * -> ABVStudio STT (/v1/audio/transcriptions) -> `cyberslate llm-stream` (Claude or Studio model)
 * -> ABVStudio TTS (/v1/audio/speech) -> headset SCO speaker.
 * Supports barge-in, push-to-talk (ptt/talk/pause/send), tool call round-trips, and --wave output.
 *
 * Usage:
 *   <helper> [MODEL [VOICE [SPEED]]] [--cyberslate PATH] [--prompt FILE] [--history FILE] [--tools FILE]
 *            [--end-tool] [--effort E] [--wave] [--ptt] [--long] [--prefill] [--save-dir DIR] [--body]
 * Stdin:  ptt 1|0 | talk | pause | send | retry | context TEXT | speed F | first/open/say TEXT |
 *         first_file/open_file/say_file PATH | result ID TEXT | result_file ID PATH |
 *         dictate PATH [MAX_S] | dictate_stop | dictate_cancel | end
 * Stdout: state listening|hearing|thinking|speaking | you/typed/heard/heard+/partial/agent TEXT |
 *         holding N | saved N SECS | saved_wav FILE SECS | saved_ok FILE TEXT | saved_giveup FILE | cut | tool ID NAME JSON | hangup |
 *         err TEXT | ended |
 *         wave L B0..B19 | unheard | dict rec|wave …|done S|err TEXT
 * Secrets: CYBERSLATE_SECRETS (voice.env, llm.env for ABVStudio STT/TTS key); LLM keys live in `cyberslate llm-stream`.
 */
#include "call_int.h"

char hdr_abv[256] = "/var/tmp/butler-abv.hdr";
char utt_wav[256] = "/var/tmp/butler-utt.wav";
char req_json[256] = "/var/tmp/butler-req.json";
char pf_json[256] = "/var/tmp/butler-ahead.json";
char tts_json[256] = "/var/tmp/butler-tts.json";

const char *call_tmp_dir(void)
{
	const char *dir = getenv("CYBERSLATE_RUN_DIR");
	if (dir && dir[0]) return dir;
#ifdef __linux__
	if (access("/var/tmp", W_OK) == 0) return "/var/tmp";
#endif
	return "/tmp";
}
static void init_tmp_paths(void)
{
	const char *dir = call_tmp_dir();
	long pid = (long)getpid();
	snprintf(hdr_abv, sizeof hdr_abv, "%s/butler-%ld-abv.hdr", dir, pid);
	snprintf(utt_wav, sizeof utt_wav, "%s/butler-%ld-utt.wav", dir, pid);
	snprintf(req_json, sizeof req_json, "%s/butler-%ld-req.json", dir, pid);
	snprintf(pf_json, sizeof pf_json, "%s/butler-%ld-ahead.json", dir, pid);
	snprintf(tts_json, sizeof tts_json, "%s/butler-%ld-tts.json", dir, pid);
}

char model[64] = "default", stt_url[300], stt_ws_url[320], tts_url[300], voice[64] = "bm_george", abv_key[300], cyberslate_bin[512];
static int model_ok(const char *m) { return llm_model_id_ok(m); }
static int voice_given;      /* (VOICE on the command line: voice.env's BUTLER_VOICE not read) */
double speed = 1;     /* (mu) the voice's speed, Kokoro's: the request's "speed" */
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
volatile sig_atomic_t quitting;
static int exit_sent;   /* `end sent`: hand-over to another program (sent chime + keep SCO link) */

/* ---- lines out (write() only: the glibc helpers' rule) ------------------------------------------------------------ */
pthread_mutex_t out_mu = PTHREAD_MUTEX_INITIALIZER;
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

void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void say(const char *fmt, ...)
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

void say_prefixed(const char *prefix, const char *s)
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
	char ak[300] = "", h[700];
	secret_abv_key(ak, sizeof ak);
	if (!ak[0]) {
		say("err No ABVStudio key (llm.env): it hears and speaks for calls");
		return -1;
	}
	char orig[220];
	secret_abv_origin(orig, sizeof orig);
	if (!secret_env_get("voice.env", "TRANSCRIBE_URL", stt_url, sizeof stt_url))
		snprintf(stt_url, sizeof stt_url, "%s/v1/audio/transcriptions", orig);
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
		snprintf(tts_url, sizeof tts_url, "%s/v1/audio/speech", orig);
	if (!voice_given)
		secret_env_get("voice.env", "BUTLER_VOICE", voice, sizeof voice);
	snprintf(h, sizeof h, "Authorization: Bearer %s\n", ak);
	return write_hdr(HDR_ABV, h);
}

/* ---- child processes (killed at a barge-in; TTS children tracked apart so voice preview switches never cut LLM/STT) -- */
static pthread_mutex_t kid_mu = PTHREAD_MUTEX_INITIALIZER;
#define NKIDS 6
static pid_t kids[NKIDS];
static int kid_tts[NKIDS];
static pid_t child_start_(const char *prog, char *const argv[], int *rfd, int is_tts)   /* its stdout on *RFD */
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
		execvp(prog, argv);
		_exit(127);
	}
	close(p[1]);
	if (pid < 0) {
		close(p[0]);
		return -1;
	}
	*rfd = p[0];
	pthread_mutex_lock(&kid_mu);
	for (int i = 0; i < NKIDS; i++)
		if (!kids[i]) {
			kids[i] = pid;
			kid_tts[i] = is_tts;
			break;
		}
	pthread_mutex_unlock(&kid_mu);
	return pid;
}
pid_t curl_start_(char *const argv[], int *rfd, int is_tts) { return child_start_("curl", argv, rfd, is_tts); }
pid_t curl_start(char *const argv[], int *rfd) { return child_start_("curl", argv, rfd, 0); }
pid_t llm_stream_start(const char *path, int *rfd)
{
	const char *via = getuid() ? getenv("CYBERSLATE_LLM_STREAM_CMD") : NULL;
	if (via && via[0]) {
		char *av[] = {(char *)via, (char *)path, NULL};
		return child_start_(via, av, rfd, 0);
	}
	char bin[512];
	if (cyberslate_bin[0])
		snprintf(bin, sizeof bin, "%s", cyberslate_bin);
	else {
		const char *d = getenv("CYBERSLATE_DIR");
		snprintf(bin, sizeof bin, "%s/bin/cyberslate", d && d[0] ? d : "/opt/cyberslate");
	}
	char *av[] = {bin, "llm-stream", (char *)path, NULL};
	return child_start_(bin, av, rfd, 0);
}
int curl_end(pid_t pid, int rfd)   /* its exit status (-1: killed) */
{
	int st = 0;
	close(rfd);
	waitpid(pid, &st, 0);
	pthread_mutex_lock(&kid_mu);
	for (int i = 0; i < NKIDS; i++)
		if (kids[i] == pid)
			kids[i] = 0, kid_tts[i] = 0;
	pthread_mutex_unlock(&kid_mu);
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
void kill_kids(void)
{
	pthread_mutex_lock(&kid_mu);
	for (int i = 0; i < NKIDS; i++)
		if (kids[i])
			kill(kids[i], SIGTERM);
	pthread_mutex_unlock(&kid_mu);
}
void kill_tts(void)
{
	pthread_mutex_lock(&kid_mu);
	for (int i = 0; i < NKIDS; i++)
		if (kids[i] && kid_tts[i])
			kill(kids[i], SIGTERM);
	pthread_mutex_unlock(&kid_mu);
}

/* ---- the call's state ------------------------------------------------------------------------------------------------- */
static const char *const STATE[] = {"listening", "hearing", "thinking", "speaking"};
pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
int state = LISTENING;
unsigned turn;              /* a new turn (a phrase heard, a barge-in): work for an older one is dropped */
int hangup;                 /* (mu) Claude called end_call: the call ends once its last sentence is said */
void set_state(int s)       /* (under mu) */
{
	if (s == state)
		return;
	state = s;
	say("state %s", STATE[s]);
}

/* the phrase being heard (16 kHz, cleaned), handed to the worker when it ends */
int16_t utt[UTT_MAX], utt_copy[UTT_MAX];   /* hands-free VAD phrase buffers */
size_t nutt, ncopy;
int16_t *ptt_pcm;         /* (mu) dynamically grown PTT recording buffer */
size_t ptt_n, ptt_cap;
unsigned live_seq = 1;    /* (mu) monotonic id for each PTT recording segment */
int retry_req;            /* (mu) user tapped Retry on saved offline audio */
char pending_ctx[512];    /* (mu) silent UI note folded into the next user turn */
int utt_ready, answer_done = 1;
SentNode *sq_head, *sq_tail;   /* (mu) the sentences waiting to be said (unbounded list: long replies never drop) */
int sq_len;                    /* (mu) */
unsigned cur_round;            /* monotonic LLM round id across tool iterations (matches tool_round / turn_seg) */
unsigned last_emitted_round;   /* last round id announced via turn_seg before tts_main's `agent` line */
unsigned reset_gen;            /* (mu) bumped by `reset`: the worker empties hist[] before its next turn (hist_fresh),
					 and a turn begun before it tells the app nothing more for the history */
int tts_busy;                  /* (mu) 1 while tts_main is actively synthesizing a sentence */
int preview_active;            /* (mu) 1 while only a voice-picker audition sample is queued or speaking */
unsigned preview_gen;          /* (mu) bumped per audition sample so a new sample replaces an old one cleanly */
int pip_only_tx;               /* (mu) 1 while txq holds only a software-volume feedback pip */
int barge_held, barge_auto, barge_auto_frames, barge_state, barge_hangup, utt_barge;   /* (mu) paused by a
		barge-in (barge_hold, below); barge_auto: Continuous VAD pause awaiting first STT words (auto-resumes after
		quiet or BG_MAX_FRAMES); the state and the hang-up it paused; the phrase handed is the barge-in's */
uint32_t vad_win;           /* (mu) 25-frame (250 ms) sliding window of VAD hits during active playback */
char *first_msg;
int first_kind;   /* 0 `first` (shown as yours), 1 `open` (not shown), 2 `say` (typed) */
   /* (under mu) the app's `first TEXT`: the call's first turn, as if said (Journal's "Send to Agent") */      /* answer_done: Claude's stream for the turn has ended */
int16_t pre[PRE];
size_t pre_pos;

/* ---- what is said: samples to the headset, at the link's rate (8 kHz on CVSD, 16 kHz on mSBC) ------------------------- */
int16_t txq[TXQ];
size_t tx_head, tx_len;     /* (under mu) */
int tx_waiting;             /* (under mu) threads waiting for room / lookahead drain in txq */
double tx_busy_until;       /* sco_now() when the last queued sample will have been heard */
int16_t dict_txq[DTXQ];
size_t dtx_head, dtx_len;   /* (under mu) dictation start/end beeps (drained ahead of txq, even while dictating) */
int16_t cue_txq[CTXQ];
size_t ctx_head, ctx_len;   /* (under mu) PTT start/pause/send chimes (drained ahead of txq, even during barge_hold) */
char prompt_path[700];      /* path passed to --prompt so `reset` can reload updated system prompt in-session */
int dictating;              /* (under mu) keyboard dictation is borrowing this call's SCO link */
pthread_mutex_t dict_mu = PTHREAD_MUTEX_INITIALIZER;
ScoDict dict_rec;           /* (under dict_mu) live 16 kHz WAV recorder while dictating */
int tx_stale(unsigned for_turn, int preview, unsigned for_pgen)   /* (under mu) */
{
	return for_turn != turn || (preview && for_pgen != preview_gen) || quitting;
}
void tx_push(const int16_t *s, size_t n, unsigned for_turn, int preview, unsigned for_pgen)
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
double cue_until;   /* (mu) the cue's own sound back through the microphone until then: it is no sure voice */
void cue_put(int which)   /* (under mu) a cue of sco_cue.h, in the call's audio after what is queued */
{
	int rate = sco_tx_rate();

	pip_only_tx = 0;
	sco_cue_push(cue_txq, CTXQ, ctx_head, &ctx_len, rate, (size_t)sco_tx_samples(), which);
	cue_until = sco_now() + (double)ctx_len / (double)rate + 0.45;
	pthread_cond_broadcast(&cv);
}
void cue(int up) { cue_put(up ? CUE_START : CUE_PAUSE); }
void cue_send(void) { cue_put(CUE_SENT); }
void cue_vol_pip(int vol127)   /* (under mu) gentle volume-feedback pop over SCO when the call is silent */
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
int sco_fd = -1;
int wav_play_fd = -1;       /* (mu) inline saved-audio WAV playback over active SCO link */
int wav_play_tail;          /* (mu) silence packets after WAV playback stops so connsys doesn't buzz */
void wav_play_stop_locked(int emit)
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


/* ---- the call ------------------------------------------------------------------------------------------------------ */
static void on_term(int s) { (void)s; quitting = 1; sco_abort = 1; }

int main(int argc, char **argv)
{
	char addr[18];
	int effort_given = 0;
	init_tmp_paths();
	if (argc > 1 && argv[1][0] != '-' && model_ok(argv[1]))
		snprintf(model, sizeof model, "%s", argv[1]);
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
		else if (!strcmp(argv[i], "--prefill"))
			prefill = 1;
		else if (i + 1 < argc && !strcmp(argv[i], "--cyberslate"))
			snprintf(cyberslate_bin, sizeof cyberslate_bin, "%s", argv[++i]);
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
			if (argv[i][0] && strlen(argv[i]) < sizeof effort && strspn(argv[i], "abcdefghijklmnopqrstuvwxyz") == strlen(argv[i]))
				snprintf(effort, sizeof effort, "%s", argv[i]), effort_given = 1;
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
	if (!llm_is_claude(model) && !effort_given)
		effort[0] = 0;   /* (a Studio model: the server's own default unless --effort was passed) */
	if (llm_is_claude(model))
		prefill = 0;   /* (Claude's cache is by marked blocks and paid for by the write: nothing is read ahead) */
	if (argc > 1 && !strcmp(argv[argc - 1], "--body")) {   /* (by hand: the request a first "Hello" would make, and out) */
		hist_add("user", "Hello");
		char *b = req_body(NULL);
		if (b) {
			write_all_fd1(b, strlen(b));
			write_all_fd1("\n", 1);
			free(b);
		}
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
					} else if (!strcmp(l, "end sent")) {
						say("note exit: end sent");
						exit_sent = 1;
						quitting = 1;
					} else if (!strncmp(l, "result_file ", 12)) {   /* `result_file ID PATH`: a long tool result via file */
						char *sp = strchr(l + 12, ' ');
						char *txt = sp && sp[1] ? file_raw(sp + 1, 512 << 10) : NULL;
						if (sp && sp[1])
							unlink(sp + 1);
						pthread_mutex_lock(&mu);
						for (int i = 0; sp && i < ntc; i++)
							if (!tc[i].result && (size_t)(sp - (l + 12)) == strlen(tc[i].id) && !strncmp(l + 12, tc[i].id, strlen(tc[i].id))) {
								tc[i].result = txt ? txt : strdup("");
								txt = NULL;
							}
						pthread_cond_broadcast(&cv);
						pthread_mutex_unlock(&mu);
						free(txt);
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
						   (!strncmp(l, "say ", 4) && l[4]) || (!strncmp(l, "first_file ", 11) && l[11]) ||
						   (!strncmp(l, "open_file ", 10) && l[10]) || (!strncmp(l, "say_file ", 9) && l[9])) {
						/* a turn in text: inline or from a 0600 file when > 4 KB (call.c) */
						int k = l[0] == 'f' ? 0 : l[0] == 'o' ? 1 : 2;
						int is_file = !strncmp(l, "first_file ", 11) || !strncmp(l, "open_file ", 10) || !strncmp(l, "say_file ", 9);
						const char *arg = strchr(l, ' ') + 1;
						char *txt = is_file ? file_raw(arg, 512 << 10) : strdup(arg);
						if (is_file)
							unlink(arg);
						if (txt && txt[0]) {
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
							first_msg = txt, first_kind = k;
							pthread_cond_broadcast(&cv);
							pthread_mutex_unlock(&mu);
						} else {
							free(txt);
						}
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
					} else if (!strcmp(l, "cut")) {   /* stop an active reply cleanly back to LISTENING (without opening mic) */
						pthread_mutex_lock(&mu);
						wav_play_stop_locked(1);
						if (!dictating && (state == THINKING || state == SPEAKING || barge_held)) {
							if (barge_auto && barge_held) {
								ptt_n = 0, voiced = 0, quiet = 0, sure = 0, hold_chunked = 0;
								voiced_set(0);
								live_seq++;
								if (!live_seq)
									live_seq = 1;
							}
							cut_in();
							voiced_set(0);
							answer_done = 1;
							set_state(LISTENING);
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
						ahead_drop();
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
						voiced_set(0);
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
								sco_cue_push(dict_txq, DTXQ, dtx_head, &dtx_len, sco_tx_rate(), (size_t)sco_tx_samples(), CUE_START);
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
	if (exit_sent)
		sco_close_sent(sco_fd, addr);
	else
		sco_close(sco_fd, addr);
	unlink(HDR_ABV), unlink(UTT_WAV), unlink(REQ_JSON), unlink(TTS_JSON);
	say("ended");
	return 0;
}
