/*
 * call.c — system voice-call manager (one active call at a time; pauses/restores other audio).
 * Drives either the turn-based LLM call helper (call_cmd) or ABVStudio's full-duplex helper
 * (talk_cmd, when CallOpts.contact is set). Prompt and tools pass via 0600 /var/tmp files.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "apps.h"
#include "call.h"
#include "os.h"
#include "cfg.h"
#include "helper.h"
#include "json.h"
#include "llm_core.h"
#include "cyberslate.h"

const char *call_cmd, *talk_cmd;
static const char *call_tmp_dir(void) {
#ifdef __linux__
	if (access("/var/tmp", W_OK) == 0) return "/var/tmp";
#endif
	return "/tmp";
}
static char prompt_f[64], tools_f[64], hist_f[64];
static unsigned msg_seq;
static void tmp_paths(void) {
	if (!prompt_f[0]) {
		const char *d = call_tmp_dir();
		snprintf(prompt_f, sizeof(prompt_f), "%s/call-prompt-%ld.txt", d, (long)getpid());
		snprintf(tools_f, sizeof(tools_f), "%s/call-tools-%ld.json", d, (long)getpid());
		snprintf(hist_f, sizeof(hist_f), "%s/call-hist-%ld.jsonl", d, (long)getpid());
	}
}
static Helper h = HELPER_INIT;
static CallLine cb;
static CallDictLine dict_cb;
static void *cb_ctx;
static char owner[48];
static int on, duplex, muted;   /* a call is on; … with one of the Studio's voices (cyberslate-duplex); muted */
static double ending_at;   /* (now_ms() when `end` was sent; 0: not ending) */

int call_busy(void) { return on; }
int call_mic_hot(void) { return on && !ending_at && ((duplex && !muted) || dict_cb != NULL); }

int call_model_ok(const char *m) { return llm_model_id_ok(m); }
/* Reading ahead (Settings › Providers): a model of the Studio's is given the words of a turn as they are said, so that
 * it has read all but the last of them when the turn is sent (cyberslate_call.c, --prefill). Off unless switched on. */
static void ahead_conf(char *p, size_t n) { cfg_path(p, n, "butler.conf"); }
int call_reads_ahead(void) {
	char p[700];
	ahead_conf(p, sizeof(p));
	return cfg_int(p, "prefill", 0) != 0;
}
void call_read_ahead(int on) {
	char p[700];
	ahead_conf(p, sizeof(p));
	cfg_seti(p, "prefill", on ? 1 : 0);
	logm("call: reading ahead %s", on ? "on" : "off");
}
void call_defaults(char *model, size_t mn, char *voice, size_t vn, double *speed) {
	char p[700], v[64];
	cfg_path(p, sizeof(p), "butler.conf");
	if (model) {
		char def[200] = "", cur[200];
		llm_models(def, sizeof(def), cur, sizeof(cur));
		snprintf(model, mn, "%s", call_model_ok(def) ? def : "default");
	}
	if (voice) {
		const char *rv = readaloud_voice();
		if (rv && rv[0] && strncmp(rv, "kindle:", 7)) snprintf(voice, vn, "%s", rv);
		else if (cfg_get(p, "voice", v, sizeof(v)) && v[0] && strncmp(v, "kindle:", 7)) snprintf(voice, vn, "%s", v);
		else snprintf(voice, vn, "bm_george");
	}
	if (speed) {
		char bp[700];
		cfg_path(bp, sizeof(bp), "bot-voice.conf");
		double f = cfg_get(bp, "rate", v, sizeof(v)) ? readaloud_rate_x(readaloud_rate()) :
			   cfg_get(p, "speed", v, sizeof(v)) ? atof(v) : 1.0;
		*speed = f < 0.6 ? 0.6 : f > 2.0 ? 2.0 : f;
	}
}

static int put_file(const char *path, const char *text) {
	unlink(path);
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
	if (fd < 0) return 0;
	size_t n = strlen(text);
	int ok = write(fd, text, n) == (ssize_t)n;
	close(fd);
	return ok;
}
static void one_line(char *o, size_t n, const char *s) {   /* S on a line of the helper's stdin */
	snprintf(o, n, "%s", s);
	size_t l = strlen(o);
	while (l && l == n - 1 && ((unsigned char)o[l - 1] & 0xC0) == 0x80) o[--l] = 0;   /* (cut: at a whole character) */
	if (l && l == n - 1 && (unsigned char)o[l - 1] >= 0xC0) o[--l] = 0;
	for (char *p = o; *p; p++)
		if (*p == '\n' || *p == '\r') *p = ' ';
}
/* Long text (> 4 KB) passes through a 0600 temp file so helper_sendf's 8 KB line buffer never cuts a seed or tool result. */
static void send_long(const char *cmd, const char *fcmd, const char *text) {
	static char one[4200];
	if (strlen(text) > 4000) {
		char p[96];
		snprintf(p, sizeof(p), "%s/call-msg-%ld-%u.txt", call_tmp_dir(), (long)getpid(), ++msg_seq);
		if (put_file(p, text)) { helper_sendf(&h, "%s %s", fcmd, p); return; }
	}
	one_line(one, sizeof(one), text);
	helper_sendf(&h, "%s %s", cmd, one);
}
static void line_in(char *l) {
	static const char *const W[] = {"state", "you", "agent", "typed", "tool", "err", "wave", "voiced", "heard+", "heard", "holding", "partial", "saved_wav", "saved_ok", "saved_giveup", "saved", "hist", "turn_seg", "tool_round"};
	if (!strncmp(l, "dict ", 5)) {   /* keyboard dictation borrowing this call's SCO mic (dictate.c) */
		CallDictLine dc = dict_cb;
		if (!strncmp(l + 5, "done ", 5) || !strncmp(l + 5, "err ", 4)) dict_cb = NULL;
		if (dc) dc(l + 5);
		return;
	}
	if (!cb) return;
	if (!strcmp(l, "unheard")) { cb("unheard", "", cb_ctx); return; }
	if (!strcmp(l, "wav_done")) { cb("wav_done", "", cb_ctx); return; }
	for (size_t i = 0; i < sizeof(W) / sizeof(W[0]); i++) {
		size_t k = strlen(W[i]);
		if (!strncmp(l, W[i], k) && l[k] == ' ') {
			if (i == 5) logm("call: %s", l);
			cb(W[i], l + k + 1, cb_ctx);
			return;
		}
	}
	if (!strncmp(l, "note ", 5)) logm("call: %s", l + 5);   /* (the helper's own account, for the log) */
	else if (!strcmp(l, "cut")) cb("cut", "", cb_ctx);
	else if (!strcmp(l, "ended") || !strcmp(l, "hangup")) cb("ending", "", cb_ctx);
}
static void finish(void) {
	CallLine c = cb;
	CallDictLine dc = dict_cb;
	ending_at = 0;
	void *x = cb_ctx;
	logm("call: ended (%s)", owner);
	on = 0, cb = NULL, dict_cb = NULL;
	if (prompt_f[0]) unlink(prompt_f);
	if (tools_f[0]) unlink(tools_f);
	if (hist_f[0]) unlink(hist_f);
	audio_back("call");
	if (dc) dc("err the call ended");
	if (c) c("ended", "", x);
}
static void poll(void) { if (helper_poll(&h, line_in) < 0 && on) finish(); }
int call_start(const CallOpts *o, CallLine line, void *ctx, char *why, size_t n) {
	char model[64], voice[64], sp[16], effort[16] = "";
	double speed = 1;
	int studio = o->contact && o->contact[0];
#define NO(...) do { snprintf(why, n, __VA_ARGS__); return 0; } while (0)
	if (studio ? !talk_cmd : !call_cmd) NO("Calls aren't on this slate");
	if (on) NO("A call is on in %s", owner);
	if (lock_showing()) NO("The slate is locked");
	if (studio && !wifi_online()) NO("Calls need Wi-Fi");
	if ((pyapp_sound_busy() & 1) || pyapp_record_early_on() || dictate_state() > 0) NO("A recording is on");
	call_defaults(model, sizeof(model), voice, sizeof(voice), &speed);
	if (o->model && call_model_ok(o->model)) snprintf(model, sizeof(model), "%s", o->model);
	int studio_model = !llm_is_claude(model);
	if (studio_model) {
		LlmModel lm;
		llm_model_meta(model, &lm);
		snprintf(effort, sizeof(effort), "%s", llm_effort_for(&lm, "medium"));
	}
	if (o->voice && o->voice[0] && strlen(o->voice) < sizeof(voice)) snprintf(voice, sizeof(voice), "%s", o->voice);
	if (o->speed >= 0.5 && o->speed <= 2) speed = o->speed;
	snprintf(sp, sizeof(sp), "%.2f", speed);
	char *av[28];
	int k = 0;
	if (studio) {   /* (the contact's id and the model's go on the command line: the helper checks them again) */
		av[k++] = (char *)talk_cmd, av[k++] = "call", av[k++] = (char *)o->contact;
		if (o->engine && o->engine[0]) av[k++] = "--engine", av[k++] = (char *)o->engine;
	} else {
		tmp_paths();
		av[k++] = (char *)call_cmd, av[k++] = model, av[k++] = voice, av[k++] = sp;
		if (self_exe[0]) av[k++] = "--cyberslate", av[k++] = self_exe;
		if (o->prompt && o->prompt[0]) {
			if (!put_file(prompt_f, o->prompt)) NO("The call couldn't be set up");
			av[k++] = "--prompt", av[k++] = prompt_f;
		}
		if (o->history && o->history[0]) {
			if (!put_file(hist_f, o->history)) NO("The call couldn't be set up");
			av[k++] = "--history", av[k++] = hist_f;
		}
		if (o->tools && o->tools[0]) {
			if (!put_file(tools_f, o->tools)) NO("The call couldn't be set up");
			av[k++] = "--tools", av[k++] = tools_f;
		}
		if (o->can_end) av[k++] = "--end-tool";
		if (o->wave) av[k++] = "--wave";
		if (o->ptt) av[k++] = "--ptt";
		if (o->long_replies) av[k++] = "--long";
		if (effort[0]) av[k++] = "--effort", av[k++] = effort;
		if (studio_model && call_reads_ahead()) av[k++] = "--prefill";
		if (o->save_dir && o->save_dir[0]) av[k++] = "--save-dir", av[k++] = (char *)o->save_dir;
	}
	av[k] = NULL;
	h.line_max = 1u << 20;
	audio_quiet("call");
	if (!helper_start(&h, av, NULL)) {
		audio_back("call");
		NO("The call didn't start");
	}
#undef NO
	helper_watch(&h, poll);
	on = 1, duplex = studio, cb = line, cb_ctx = ctx;
	snprintf(owner, sizeof(owner), "%s", o->owner && o->owner[0] ? o->owner : "an app");
	if (studio) {
		logm("call: %s (the Studio's %s%s%s)", owner, o->contact, o->engine && o->engine[0] ? ", answered by " : "", o->engine && o->engine[0] ? o->engine : "");
		return 1;
	}
	logm("call: %s (%s, %s at %s×%s%s%s%s)", owner, model, voice, sp, o->prompt && o->prompt[0] ? ", its prompt" : "",
	     o->tools && o->tools[0] ? ", tools" : "", o->can_end ? ", may hang up" : "", o->ptt ? ", push to talk" : "");
	if (o->first && o->first[0]) send_long("first", "first_file", o->first);
	else if (o->open && o->open[0]) send_long("open", "open_file", o->open);
	return 1;
}
static void call_end_(int sent) {
	if (!on) return;
	if (!helper_running(&h)) { finish(); return; }
	helper_sendf(&h, (sent && !duplex) ? "end sent" : "end");
	if (!ending_at) ending_at = now_ms();
	if (cb) cb("ending", "", cb_ctx);
}
void call_end(void) { call_end_(0); }
void call_end_sent(void) { call_end_(1); }
/* (cyberslate.h; prog_tick, once a second) force-stop a helper that has not exited 6 s after `end` (SIGTERM, then
 * SIGKILL) and finish the call, so a wedged helper thread cannot leave Voice mode stuck at "Ending…" blocking calls */
void call_tick(void) {
	if (!on || !ending_at || now_ms() - ending_at < 6000) return;
	logm("call: the helper didn't end 6 s after `end` (%s): stopped", owner);
	helper_stop(&h);
	finish();
}
void call_ptt(int p) {
	if (on && !duplex) helper_sendf(&h, "ptt %d", p ? 1 : 0);
}
void call_continuous(int c) {
	if (on && !duplex) helper_sendf(&h, "continuous %d", c ? 1 : 0);
}
void call_talk(void) {
	if (on && !duplex) helper_sendf(&h, "talk");
}
void call_cut(void) {
	if (on && !duplex) helper_sendf(&h, "cut");
}
void call_pause(void) {
	if (on && !duplex) helper_sendf(&h, "pause");
}
void call_send(void) {
	if (on && !duplex) helper_sendf(&h, "send");
}
void call_retry(void) {
	if (on && !duplex) helper_sendf(&h, "retry");
}
void call_play_wav(const char *path) {
	if (on && !duplex && path && path[0]) helper_sendf(&h, "play_wav %s", path);
}
void call_play_wav_stop(void) {
	if (on && !duplex) helper_sendf(&h, "play_wav_stop");
}
void call_context(const char *text) {
	char one[512];
	if (!on || duplex || !text || !text[0]) return;
	one_line(one, sizeof(one), text);
	helper_sendf(&h, "context %s", one);
}
void call_reset(const char *prompt) {
	if (!on || duplex) return;
	if (prompt && prompt[0] && prompt_f[0]) put_file(prompt_f, prompt);
	helper_sendf(&h, "reset");
}
void call_mute(int m) {
	muted = m ? 1 : 0;
	if (on && duplex) helper_sendf(&h, "mute %d", muted);
	os_mic_sync();
}
void call_say(const char *text) {
	if (!on || duplex || !text || !text[0]) return;
	send_long("say", "say_file", text);
}
void call_speed(double f) {
	if (on && !duplex && f >= 0.5 && f <= 2) helper_sendf(&h, "speed %.2f", f);
}
int call_voice(const char *id) {
	if (!on || duplex || ending_at || !helper_running(&h) || !id || !id[0]) return 0;
	if (!strncmp(id, "kindle:", 7)) return 0;   /* voice calls speak through Studio TTS, not offline Kindle voices */
	helper_sendf(&h, "voice %s", id);
	return 1;
}
int call_sample(const char *text) {
	char one[512];
	if (!on || duplex || ending_at || !helper_running(&h) || !text || !text[0]) return 0;
	one_line(one, sizeof(one), text);
	helper_sendf(&h, "sample %s", one);
	return 1;
}
void call_vol_pip(int vol127) {
	if (!on || ending_at || !helper_running(&h)) return;
	if (vol127 < 0) vol127 = 0;
	if (vol127 > 127) vol127 = 127;
	helper_sendf(&h, "pip %d", vol127);
}
void call_tool_result(const char *id, const char *text) {
	/* Short tool results pass inline (\n encoded as \v); longer ones (> 4 KB) pass via a 0600 file (result_file). */
	static char one[4200];
	if (!on || duplex || !id || !id[0]) return;
	const char *s = text ? text : "";
	if (strlen(s) > 4000) {
		char p[96];
		snprintf(p, sizeof(p), "%s/call-res-%ld-%u.txt", call_tmp_dir(), (long)getpid(), ++msg_seq);
		if (put_file(p, s)) { helper_sendf(&h, "result_file %s %s", id, p); return; }
	}
	snprintf(one, sizeof(one), "%s", s);
	for (char *p = one; *p; p++)
		if (*p == '\n') *p = '\v';
		else if (*p == '\r') *p = ' ';
	helper_sendf(&h, "result %s %s", id, one);
}
int call_dictate_start(const char *wav, int max_s, CallDictLine dcb) {
	if (!on || ending_at || !helper_running(&h) || !wav || !wav[0] || !dcb) return 0;
	dict_cb = dcb;
	helper_sendf(&h, "dictate %s %d", wav, max_s > 0 ? max_s : 120);
	os_mic_sync();
	return 1;
}
void call_dictate_stop(void) {
	if (on && helper_running(&h) && dict_cb) helper_sendf(&h, "dictate_stop");
}
void call_dictate_cancel(void) {
	int had = dict_cb != NULL;
	dict_cb = NULL;
	if (on && helper_running(&h) && had) helper_sendf(&h, "dictate_cancel");
	os_mic_sync();
}
