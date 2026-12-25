/*
 * call_int.h — private shared state and prototypes across cyberslate-call modules:
 *   cyberslate_call.c  core state, line I/O, secrets, child manager, SCO tx, stdin loop & main
 *   call_mic.c         RNNoise VAD, barge-in state machine, PTT/Continuous capture & rx_main
 *   call_tts.c         24 kHz->8/16 kHz resampler, ABVStudio TTS HTTP stream & tts_main
 *   call_llm.c         conversation history, JSON request builder, tools, read_ahead & llm_turn
 *   call_stt.c         live WebSocket STT, offline hold chunks, stt_main & worker_main
 */
#ifndef CYBERSLATE_CALL_INT_H
#define CYBERSLATE_CALL_INT_H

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
#include "sco_cue.h"
#include "stt_ws.h"
#include "third_party/sonic.h"
#include "toolkit/json.h"
#define CYBERSLATE_HELPER_ONLY
#include "runtime/llm_core.h"

#define HDR_ABV hdr_abv
#define UTT_WAV utt_wav
#define REQ_JSON req_json
#define TTS_JSON tts_json

enum { LISTENING, HEARING, THINKING, SPEAKING };

#define UTT_MAX (16000 * 30)
#define PTT_MAX (16000 * 600)
#define PTT_SILENCE_MIN (16000 * 12)
#define PTT_SILENCE_FRAMES 55
#define PTT_HARD_CAP (16000 * 60)
#define PRE (16000 / 2)
#define TXQ (16000 * 60)
#define DTXQ (16000 * 2)
#define CTXQ (16000 * 2)
#define MAXMSG 200
#define NTOOL 16
#define MAX_TOOL_ROUNDS 20
#define PF_STEP 6
#define PF_GRACE 1.5
#define FRAMES_SURE 25
#define FRAMES_PTT 10

typedef struct SentNode { char *text; unsigned turn; unsigned round; unsigned pgen; int preview; struct SentNode *next; } SentNode;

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

typedef struct { char role[12]; char *text; int raw; } Msg;
typedef struct { char *s; size_t n, cap; } Buf;
typedef struct { char id[64], name[64]; Buf in; char *result; } CallTool;

/* ---- core (cyberslate_call.c) ---- */
extern char hdr_abv[256], utt_wav[256], req_json[256], pf_json[256], tts_json[256];
const char *call_tmp_dir(void);
extern char model[64], stt_url[300], stt_ws_url[320], tts_url[300], voice[64], abv_key[300];
extern double speed;
extern volatile sig_atomic_t quitting;
extern pthread_mutex_t out_mu;
void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void say_prefixed(const char *prefix, const char *s);
pid_t curl_start_(char *const argv[], int *rfd, int is_tts);
pid_t curl_start(char *const argv[], int *rfd);
pid_t llm_stream_start(const char *path, int *rfd);
int curl_end(pid_t pid, int rfd);
void kill_kids(void);
void kill_tts(void);

extern pthread_mutex_t mu;
extern pthread_cond_t cv;
extern int state;
extern unsigned turn;
extern int hangup;
void set_state(int s);

extern int16_t utt[UTT_MAX], utt_copy[UTT_MAX];
extern size_t nutt, ncopy;
extern int16_t *ptt_pcm;
extern size_t ptt_n, ptt_cap;
extern unsigned live_seq;
extern int retry_req;
extern char pending_ctx[512];
extern int utt_ready, answer_done;
extern SentNode *sq_head, *sq_tail;
extern int sq_len;
extern unsigned cur_round, last_emitted_round, reset_gen;
extern int tts_busy, preview_active;
extern unsigned preview_gen;
extern int pip_only_tx;
extern int barge_held, barge_auto, barge_auto_frames, barge_state, barge_hangup, utt_barge;
extern uint32_t vad_win;
extern char *first_msg;
extern int first_kind;
extern int16_t pre[PRE];
extern size_t pre_pos;
extern int16_t txq[TXQ];
extern size_t tx_head, tx_len;
extern int tx_waiting;
extern double tx_busy_until;
extern int16_t dict_txq[DTXQ];
extern size_t dtx_head, dtx_len;
extern int16_t cue_txq[CTXQ];
extern size_t ctx_head, ctx_len;
extern char prompt_path[700];
extern int dictating;
extern pthread_mutex_t dict_mu;
extern ScoDict dict_rec;
int tx_stale(unsigned for_turn, int preview, unsigned for_pgen);
void tx_push(const int16_t *s, size_t n, unsigned for_turn, int preview, unsigned for_pgen);
extern double cue_until;
void cue_put(int which);
void cue(int up);
void cue_send(void);
void cue_vol_pip(int vol127);
extern int sco_fd, wav_play_fd, wav_play_tail;
void wav_play_stop_locked(int emit);

/* ---- mic / VAD (call_mic.c) ---- */
extern int waves, ptt, continuous_mode, cont_armed, send_req;
extern char save_dir[512];
extern HoldChunk *hq_head, *hq_tail, *hq_busy;
extern int hold_pending, hold_chunked, last_saved_cnt, last_saved_secs;
extern char *held;
extern size_t held_len, held_cap;
extern int prefill;
extern char *pf_want;
extern int pf_asked;
extern int voiced, quiet, sure, voice_reported;
void voiced_set(int on);
void saved_report(int extra_cnt, int extra_secs);
int ptt_grow(size_t need);
void held_append(const char *s);
void ahead_note(const char *locked);
void ahead_drop(void);
int undone_chunks(void);
void hold_enqueue_owned(int16_t *pcm, size_t n, int cont, unsigned seq, int offline);
void hold_enqueue(const int16_t *pcm, size_t n, int cont, int offline);
void sent_clear(void);
void cut_in(void);
void barge_hold(void);
void barge_resume(void);
void barge_auto_cancel(void);
int count_words(const char *s);
void phrase_begin(void);
void phrase_end(int need);
void phrase_chunk(void);
int phrase_hold(int with_cue);
void dict_end(int keep, const char *err_msg);
void *rx_main(void *arg);

/* ---- LLM / history / tools (call_llm.c) ---- */
extern Msg hist[MAXMSG];
extern int nhist;
extern CallTool tc[NTOOL];
extern int ntc;
extern char *prompt_extra, *tools_inner;
extern int end_tool, long_replies;
extern char effort[16];
void hist_add(const char *role, const char *said);
void hist_add_(const char *role, const char *text);
void hist_add_raw(const char *role, const char *json);
void emit_hist_plain(const char *role, const char *text);
void bput(Buf *b, const char *s, size_t n);
void bputs(Buf *b, const char *s);
void bquote(Buf *b, const char *s);
int parse_json_obj(const char *s, size_t n, jtok **out);
char *file_raw(const char *path, size_t max);
char *file_text(const char *path, size_t max);
void hist_load(const char *path);
char *req_body(const char *draft);
void read_ahead(const char *draft);
int write_utt_path(const char *path, const int16_t *s, size_t n);
int transcribe_wav(const char *path, char *out, size_t on);
void converse(unsigned my_turn, size_t n, int barge);
void llm_turn(unsigned my_turn);

/* ---- TTS (call_tts.c) ---- */
void sent_push(const char *s, unsigned for_turn, unsigned for_round);
void lp_init(void);
void speak(const char *text, unsigned for_turn, int preview, unsigned for_pgen);
void *tts_main(void *arg);

/* ---- Live WS STT & worker (call_stt.c) ---- */
void persist_chunk_wav(HoldChunk *hc);
void chunk_free(HoldChunk *hc);
void chunks_dispose(HoldChunk *list);
HoldChunk *chunks_settle(void);
void *stt_main(void *arg);
void hist_fresh(void);
void *worker_main(void *arg);

#endif
