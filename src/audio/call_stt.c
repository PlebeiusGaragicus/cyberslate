/* call_stt.c — live WebSocket STT, offline hold chunks, stt_main & worker_main */
#include "call_int.h"

/* ---- live streaming STT over WebSocket (shared stt_ws.{c,h}), and the chunks a failing link leaves ------------------
 * A phrase's audio goes to the server as it is said (partials come back); its end makes it a chunk on the hold queue:
 * the commit, then its final. A chunk the link didn't take is a saved clip (`saved_wav`, its file in --save-dir) and is
 * tried again after 2, 4, 8, then every 15 s, and at once after another chunk has gone through or on `retry`. Every
 * chunk's words are told the moment they come (`heard`; a saved clip's into its bubble first, `saved_ok`) and kept for
 * `send` in the order they were said. tests/call-link-device.py runs this on the slate over a link it cuts. */
#define WS_TEXT   STT_WS_TEXT
#define WS_BINARY STT_WS_BINARY
static void ws_close(SttWs *w) { stt_ws_close(w); }
static int ws_open(SttWs *w) { return stt_ws_open_ex(w, stt_ws_url, abv_key, "cyberslate-call", &quitting); }
static int ws_send_all(SttWs *w, const void *b, size_t n, unsigned flags) { return stt_ws_send(w, b, n, flags, &quitting); }
static int ws_recv_text(SttWs *w, int timeout_ms, char *out, size_t on) { return stt_ws_recv(w, timeout_ms, out, on, &quitting); }
static void ws_parse_msg(const char *msg, char *typ, size_t tn, char *txt, size_t xn, unsigned *seq_out) {
	stt_ws_parse(msg, typ, tn, txt, xn, seq_out);
}
void persist_chunk_wav(HoldChunk *hc)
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
	const char *tmp = call_tmp_dir();
	snprintf(hc->wav, sizeof hc->wav, "%s/butler-saved-%ld-%u.wav", tmp, (long)getpid(), hc->seq);
	write_utt_path(hc->wav, hc->pcm, hc->n);
}
void chunk_free(HoldChunk *hc)
{
	free(hc->said);
	free(hc->pcm);
	free(hc);
}
void chunks_dispose(HoldChunk *list)   /* chunks taken off the queue: their backup files and their memory (mu not held) */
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
HoldChunk *chunks_settle(void)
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
			held_append(hc->said), ahead_note(NULL);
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
void *stt_main(void *arg)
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
						if (emit)   /* (the words that will not change: all of them, from a server that marks none as open) */
							ahead_note(has_split ? lk : txt);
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

void hist_fresh(void)   /* (under mu, the worker's alone, as hist[] and the prompt are) after a `reset`: the history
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
void *worker_main(void *arg)
{
	(void)arg;
	for (;;) {
		pthread_mutex_lock(&mu);
		while (!quitting && !utt_ready && !first_msg && !(send_req && !hq_head && !hold_pending) && !pf_want)
			pthread_cond_wait(&cv, &mu);
		if (quitting) {
			pthread_mutex_unlock(&mu);
			return NULL;
		}
		hist_fresh();
		if (!utt_ready && !first_msg && !(send_req && !hq_head && !hold_pending)) {   /* (no turn: the words so far, read) */
			char *d = pf_want;
			pf_want = NULL;
			pthread_mutex_unlock(&mu);
			read_ahead(d);
			free(d);
			continue;
		}
		ahead_drop();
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
				llm_turn(st);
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
			llm_turn(t);
			free(fm);
			continue;
		}
		converse(t, n, barge);
	}
}

