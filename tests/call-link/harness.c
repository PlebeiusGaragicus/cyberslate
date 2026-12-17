/*
 * tests/call-link/harness.c — cyberslate-call's transcription thread (stt_main) on the Kindle with no headset and no
 * call: phrases of made-up sound are fed into the phrase buffer as the microphone's thread would, and the helper's own
 * lines come out on stdout. Built and run by tests/call-link-device.py, which includes the helper's source as
 * call_copy.c (its files in /var/tmp renamed, so a call going on at the same time is not disturbed).
 *
 * Usage: call-link WS_URL HTTP_URL SAVE_DIR < SCRIPT
 * Script, a line a step: talk | say SECONDS | silent SECONDS | pause | chunk | retry | reset | wait SECONDS | sh COMMAND | held
 */
#define main call_main
#include "call_copy.c"
#undef main
#include <sys/time.h>

static void feed(double secs, int voiced_on)   /* as rx_main: 20 ms of sound (or silence) into the phrase being heard */
{
	static double ph;
	for (int i = 0; i < (int)(secs * 50) && !quitting; i++) {
		pthread_mutex_lock(&mu);
		if (state == HEARING || bg_listen) {
			for (int k = 0; k < 320; k++) {
				int16_t s = 0;
				if (voiced_on) {
					ph += 2 * M_PI * 220 / 16000;
					s = (int16_t)(6000 * sin(ph));
				}
				if (ptt_n < PTT_MAX && !ptt_grow(ptt_n + 1))
					ptt_pcm[ptt_n++] = s;
			}
			if (voiced_on)
				sure += 2;
			pthread_cond_broadcast(&cv);
		}
		pthread_mutex_unlock(&mu);
		usleep(20000);
	}
}
int main(int argc, char **argv)
{
	if (argc < 4)
		return 2;
	snprintf(stt_ws_url, sizeof stt_ws_url, "%s", argv[1]);
	snprintf(stt_url, sizeof stt_url, "%s", argv[2]);
	snprintf(save_dir, sizeof save_dir, "%s", argv[3]);
	snprintf(abv_key, sizeof abv_key, "test-key-not-real");
	write_hdr(HDR_ABV, "Authorization: Bearer test-key-not-real\n");
	signal(SIGPIPE, SIG_IGN);
	ptt = 1;
	state = LISTENING;
	pthread_t stt;
	pthread_create(&stt, NULL, stt_main, NULL);
	char l[400];
	while (fgets(l, sizeof l, stdin)) {
		l[strcspn(l, "\n")] = 0;
		if (!l[0] || l[0] == '#')
			continue;
		say("-- %s", l);
		if (!strcmp(l, "talk")) {
			pthread_mutex_lock(&mu);
			if (state != HEARING)
				phrase_begin();
			pthread_mutex_unlock(&mu);
		} else if (!strncmp(l, "say ", 4))
			feed(atof(l + 4), 1);
		else if (!strncmp(l, "silent ", 7))
			feed(atof(l + 7), 0);
		else if (!strcmp(l, "pause")) {
			pthread_mutex_lock(&mu);
			if (state == HEARING)
				phrase_hold(0);
			pthread_mutex_unlock(&mu);
		} else if (!strcmp(l, "chunk")) {
			pthread_mutex_lock(&mu);
			if (state == HEARING)
				phrase_chunk();
			pthread_mutex_unlock(&mu);
		} else if (!strcmp(l, "retry")) {
			pthread_mutex_lock(&mu);
			retry_req = 1;
			pthread_cond_broadcast(&cv);
			pthread_mutex_unlock(&mu);
		} else if (!strcmp(l, "reset")) {
			pthread_mutex_lock(&mu);
			reset_gen++;
			held_len = 0;
			while (hq_head) {
				HoldChunk *hc = hq_head;
				hq_head = hc->next;
				if (hc == hq_busy)
					hc->drop = 1;
				else {
					int keep = hc->persisted && hc->reported && !hc->done;
					if (hc->wav[0] && !keep)
						unlink(hc->wav);
					chunk_free(hc);
				}
			}
			hq_tail = NULL, hold_pending = 0;
			saved_report(0, 0);
			pthread_cond_broadcast(&cv);
			pthread_mutex_unlock(&mu);
		} else if (!strncmp(l, "wait ", 5))
			usleep((useconds_t)(atof(l + 5) * 1e6));
		else if (!strncmp(l, "sh ", 3)) {
			if (system(l + 3)) {
			}
		} else if (!strcmp(l, "held")) {
			pthread_mutex_lock(&mu);
			say("== held[%zu]: %s | pending %d | queued %s", held_len, held ? held : "", hold_pending, hq_head ? "yes" : "no");
			pthread_mutex_unlock(&mu);
		}
	}
	quitting = 1;
	pthread_mutex_lock(&mu);
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
	pthread_join(stt, NULL);
	pthread_mutex_lock(&mu);
	say("== end held[%zu]: %s | pending %d", held_len, held ? held : "", hold_pending);
	for (HoldChunk *h = hq_head; h; h = h->next)
		say("== left seq %u done %d offline %d reported %d", h->seq, h->done, h->offline, h->reported);
	pthread_mutex_unlock(&mu);
	unlink(HDR_ABV);
	return 0;
}
