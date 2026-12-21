/*
 * llm_stream.c — single-turn streaming LLM transport shared across apps.
 * Pure transport: no prompts, conversations, or tools live here. The app (py/agentkit.py) owns the request, tool loop,
 * and chat log; this translates the request to the provider's API and normalizes the stream into uniform JSON events.
 *
 *   cyberslate llm-stream REQ.json [ROOT [local]]   a child of cyberslate (pyapp.c's `{"c":"llm_turn"}`); as root: the keys are
 *                                           llm.env's and claude.env's, never in the app's reach. REQ is the app's
 *                                           word: read beneath ROOT (its data folder), no symlink followed.
 *
 * REQ: {"model": ID ("": llm.env's), "system": TEXT, "messages": […], "tools": [{"name","description","input_schema"}],
 *       "effort": "none|low|medium|high|xhigh|max", "max_tokens": N, "think": true, "cache": true, "private": true}
 *       (private: llm.env's endpoint alone, never Claude, for automatic background tasks on voice transcripts)
 * The messages are in Anthropic's Messages shape, the neutral one: {"role": "user"|"assistant", "content": TEXT or
 * blocks ({"type":"text","text"}, {"type":"tool_use","id","name","input"}, {"type":"tool_result","tool_use_id",
 * "content","is_error"}, a model's "thinking" blocks as they came)}.
 *   - Claude (a model id "claude-…"): POST ANTHROPIC_URL (claude.env; api.anthropic.com/v1/messages), the messages
 *     and the tools sent AS THEY ARE, byte for byte: a thinking block is valid only while everything before it is
 *     unchanged, so the app keeps its history append-only and this never rewrites it. Adaptive thinking (summarised
 *     for "think"), output_config.effort, a cache breakpoint on the system text and the request ("cache"),
 *     fallbacks "default" (not Haiku: it has none).
 *   - anything else: llm.env's OpenAI-compatible endpoint (…/chat/completions): the messages turned into its shape
 *     (tool_use → tool_calls, tool_result → role "tool", thinking blocks left out; a result's or a user's
 *     pictures, {"type":"image","source":{base64}}, as image_url parts of a user message), the tools into functions,
 *     reasoning_effort as the model takes it (cache/models.txt), llama.cpp's prompt progress asked for. What an
 *     endpoint refuses (return_progress, reasoning_effort, stream_options, pictures for a model that can't see) is
 *     left out and the request sent again.
 *
 * Out, a line of JSON each ({"e": WHAT, "v": VALUE}), as it comes:
 *   text DELTA · think DELTA · status PERCENT (a long prompt being read: llama.cpp) · tool {"id","name","input"} (a
 *   tool call, whole) · usage {"in","out","cached","context"} · message {"role":"assistant","content":[…]} (the whole
 *   answer in the neutral shape: what the app appends and sends back next time, unchanged) · done REASON (end_turn,
 *   tool_use, max_tokens, refusal, …) · err SENTENCE.
 * Exit 0 after `done`, 1 after `err`. Stopped (SIGTERM) it just ends: the app has what came.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "apps.h"
#include "cfg.h"
#include "jail.h"
#include "json.h"
#include "llm_core.h"
#include "net.h"
#include "ui.h"

typedef struct { char *s; size_t n, cap; } Buf;
static void bput(Buf *b, const char *s, size_t n) { json_put(&b->s, &b->n, &b->cap, s, n); }
static void bputs(Buf *b, const char *s) { bput(b, s, strlen(s)); }
/* S as a JSON string, every control character escaped (a signature or a tool's input goes back exactly) */
static void bq(Buf *b, const char *s, size_t n) {
	bput(b, "\"", 1);
	size_t from = 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c >= 0x20 && c != '"' && c != '\\') continue;
		char e[8];
		if (c == '"' || c == '\\') snprintf(e, sizeof(e), "\\%c", c);
		else if (c == '\n') snprintf(e, sizeof(e), "\\n");
		else if (c == '\t') snprintf(e, sizeof(e), "\\t");
		else if (c == '\r') snprintf(e, sizeof(e), "\\r");
		else snprintf(e, sizeof(e), "\\u%04x", c);
		bput(b, s + from, i - from), bputs(b, e), from = i + 1;
	}
	bput(b, s + from, n - from), bput(b, "\"", 1);
}
static void bqs(Buf *b, const char *s) { bq(b, s, strlen(s)); }
static void braw(Buf *b, const char *d, const jtok *t, int i) {   /* a value as it stands in D */
	if (t[i].type == J_STR) bput(b, d + t[i].start - 1, (size_t)(t[i].end - t[i].start) + 2);
	else bput(b, d + t[i].start, (size_t)(t[i].end - t[i].start));
}

/* ---- the events out ------------------------------------------------------------------------------------------- */
static void emit(const char *e, const char *vjson) {
	printf("{\"e\":\"%s\",\"v\":%s}\n", e, vjson);
	fflush(stdout);
}
static void emit_str(const char *e, const char *s, size_t n) {
	Buf b = {0};
	bq(&b, s, n);
	emit(e, b.s);
	free(b.s);
}
static int fail(const char *fmt, const char *a) {
	char m[900];
	snprintf(m, sizeof(m), fmt, a);
	emit_str("err", m, strlen(m));
	return 1;
}

/* ---- which API, whose key ------------------------------------------------------------------------------------ */
typedef struct { int claude; char url[512], key[512], model[200]; long context; LlmModel meta; } Conf;
static Conf conf;
static int conf_for(const char *model, char *err, size_t errn) {
	LlmEndpoint ep;
	memset(&conf, 0, sizeof(conf));
	if (llm_resolve_endpoint(model, &ep, err, errn) != 0) return -1;
	conf.claude = ep.claude, conf.context = ep.context;
	snprintf(conf.url, sizeof(conf.url), "%s", ep.url);
	snprintf(conf.key, sizeof(conf.key), "%s", ep.key);
	snprintf(conf.model, sizeof(conf.model), "%s", ep.model);
	if (!conf.claude && llm_model_meta(conf.model, &conf.meta) && conf.meta.context > 0) conf.context = conf.meta.context;
	return 0;
}

/* ---- the answer, block by block (the neutral shape) ----------------------------------------------------------- */
#define MAX_BLOCKS 64
typedef struct {
	char type[32], id[160], name[160];
	Buf text, sig, json;   /* a text's or a thinking's words; a thinking's signature; a tool call's input as it came */
	char *raw;             /* any other kind of block: as the API sent it, kept so it can go back unchanged */
} Block;
static Block blk[MAX_BLOCKS];
static int nblk;
static long tok_in, tok_out, tok_cached;
static char stop_reason[40];
static int cut;   /* the connection ended before the answer did: a block may be half-made */

static int json_object(const char *s, size_t n) {   /* S is one JSON object */
	int max = (int)(n / 2) + 16;
	jtok *t = malloc((size_t)max * sizeof(jtok));
	int ok = t && json_parse(s, n, t, max) >= 1 && t[0].type == J_OBJ;
	free(t);
	return ok;
}
/* collapse a tool call's JSON input onto one line so models that emit multi-line arguments cannot split our
 * line-delimited stdout protocol: whitespace between tokens becomes a space, control chars inside strings are escaped */
static void put_oneline(Buf *b, const char *s, size_t n) {
	int in = 0, esc = 0;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (in) {
			if (esc) esc = 0;
			else if (c == '\\') esc = 1;
			else if (c == '"') in = 0;
			if (c == '\n') { bputs(b, "\\n"); continue; }
			if (c == '\r') { bputs(b, "\\r"); continue; }
			if (c == '\t') { bputs(b, "\\t"); continue; }
		} else if (c == '"') in = 1;
		else if (c == '\n' || c == '\r' || c == '\t') c = ' ';
		bput(b, &c, 1);
	}
}
static void tool_json(Buf *b, const Block *k) {
	bputs(b, "{\"type\":\"tool_use\",\"id\":"), bqs(b, k->id), bputs(b, ",\"name\":"), bqs(b, k->name), bputs(b, ",\"input\":");
	if (k->json.n && json_object(k->json.s, k->json.n)) put_oneline(b, k->json.s, k->json.n);
	else bputs(b, "{}");
	bputs(b, "}");
}
static void emit_tool(const Block *k) {
	Buf b = {0};
	bputs(&b, "{\"id\":"), bqs(&b, k->id), bputs(&b, ",\"name\":"), bqs(&b, k->name), bputs(&b, ",\"input\":");
	if (k->json.n && json_object(k->json.s, k->json.n)) put_oneline(&b, k->json.s, k->json.n);
	else bputs(&b, "{}");
	bputs(&b, "}");
	emit("tool", b.s);
	free(b.s);
}
static void emit_message(void) {
	Buf b = {0};
	int n = 0;
	bputs(&b, "{\"role\":\"assistant\",\"content\":[");
	for (int i = 0; i < nblk; i++) {
		const Block *k = &blk[i];
		if (!strcmp(k->type, "text")) {
			if (!k->text.n) continue;   /* (an empty text block is refused when it comes back) */
			bputs(&b, n++ ? "," : ""), bputs(&b, "{\"type\":\"text\",\"text\":"), bq(&b, k->text.s, k->text.n), bputs(&b, "}");
		} else if (!strcmp(k->type, "thinking")) {
			if (!k->sig.n) continue;   /* (cut while it thought: sent back with no signature, the whole chat is refused) */
			bputs(&b, n++ ? "," : ""), bputs(&b, "{\"type\":\"thinking\",\"thinking\":"), bq(&b, k->text.s ? k->text.s : "", k->text.n);
			bputs(&b, ",\"signature\":"), bq(&b, k->sig.s ? k->sig.s : "", k->sig.n), bputs(&b, "}");
		} else if (!strcmp(k->type, "tool_use")) {
			if (cut && !(k->json.n && json_object(k->json.s, k->json.n))) continue;   /* (cut inside its input: no call) */
			bputs(&b, n++ ? "," : ""), tool_json(&b, k);
		} else if (k->raw) bputs(&b, n++ ? "," : ""), bputs(&b, k->raw);
	}
	bputs(&b, "]}");
	emit("message", b.s);
	free(b.s);
}
static void emit_usage(void) {
	char u[200];
	snprintf(u, sizeof(u), "{\"in\":%ld,\"out\":%ld,\"cached\":%ld,\"context\":%ld}", tok_in, tok_out, tok_cached, conf.context);
	emit("usage", u);
}

/* ---- Claude's events ------------------------------------------------------------------------------------------ */
static char *sdup(const char *d, const jtok *t, int obj, const char *key, size_t *n) {   /* a string there, unescaped; NULL */
	int k = obj >= 0 ? json_get(d, t, obj, key) : -1;
	if (k < 0 || t[k].type != J_STR) return NULL;
	char *s = json_strdup(d, t, k);
	if (s && n) *n = strlen(s);
	return s;
}
static long num(const char *d, const jtok *t, int obj, const char *key) {
	int k = obj >= 0 ? json_get(d, t, obj, key) : -1;
	return k >= 0 && t[k].type == J_PRIM ? (long)json_int(d, t, k) : 0;
}
/* one "data:" payload; 1 = the message is whole, -1 = an error event (ERR) */
static int claude_event(const char *d, size_t n, char *err, size_t errn) {
	int max = (int)(n / 2) + 16;
	jtok *t = malloc((size_t)max * sizeof(jtok));
	int r = 0;
	if (!t || json_parse(d, n, t, max) < 1 || t[0].type != J_OBJ) { free(t); return 0; }
	char type[40] = "";
	int ty = json_get(d, t, 0, "type");
	if (ty >= 0) json_str(d, t, ty, type, sizeof(type));
	int ix = json_get(d, t, 0, "index"), i = ix >= 0 ? (int)json_int(d, t, ix) : -1;
	if (!strcmp(type, "error")) {
		int e = json_get(d, t, 0, "error"), m = e >= 0 ? json_get(d, t, e, "message") : -1;
		if (m >= 0 && t[m].type == J_STR) json_str(d, t, m, err, errn);
		else snprintf(err, errn, "Claude reported an error");
		r = -1;
	} else if (!strcmp(type, "message_stop")) r = 1;
	else if (!strcmp(type, "message_start")) {   /* the prompt's tokens: new, written to the cache, read from it */
		int m = json_get(d, t, 0, "message"), u = m >= 0 ? json_get(d, t, m, "usage") : -1;
		tok_cached = num(d, t, u, "cache_read_input_tokens");
		tok_in = num(d, t, u, "input_tokens") + num(d, t, u, "cache_creation_input_tokens") + tok_cached;
	} else if (!strcmp(type, "message_delta")) {
		int de = json_get(d, t, 0, "delta"), sr = de >= 0 ? json_get(d, t, de, "stop_reason") : -1;
		if (sr >= 0 && t[sr].type == J_STR) json_str(d, t, sr, stop_reason, sizeof(stop_reason));
		int u = json_get(d, t, 0, "usage");
		if (u >= 0 && json_get(d, t, u, "output_tokens") >= 0) tok_out = num(d, t, u, "output_tokens");
	} else if (!strcmp(type, "content_block_start") && i >= 0 && i < MAX_BLOCKS) {
		int cb = json_get(d, t, 0, "content_block");
		Block *k = &blk[i];
		if (i >= nblk) nblk = i + 1;
		if (cb >= 0) {
			int kt = json_get(d, t, cb, "type");
			if (kt >= 0) json_str(d, t, kt, k->type, sizeof(k->type));
			if (!strcmp(k->type, "tool_use")) {
				int id = json_get(d, t, cb, "id"), nm = json_get(d, t, cb, "name");
				if (id >= 0) json_str(d, t, id, k->id, sizeof(k->id));
				if (nm >= 0) json_str(d, t, nm, k->name, sizeof(k->name));
			} else if (!strcmp(k->type, "text") || !strcmp(k->type, "thinking")) {
				size_t l = 0;
				char *s = sdup(d, t, cb, !strcmp(k->type, "text") ? "text" : "thinking", &l);
				if (s && l) bput(&k->text, s, l);
				free(s);
				if ((s = sdup(d, t, cb, "signature", &l)) && l) bput(&k->sig, s, l);
				free(s);
			} else {   /* (redacted thinking, a server tool's blocks, …: whole in this event) */
				Buf b = {0};
				braw(&b, d, t, cb);
				k->raw = b.s;
			}
		}
	} else if (!strcmp(type, "content_block_delta") && i >= 0 && i < nblk) {
		int de = json_get(d, t, 0, "delta");
		Block *k = &blk[i];
		char dt[32] = "";
		int kt = de >= 0 ? json_get(d, t, de, "type") : -1;
		if (kt >= 0) json_str(d, t, kt, dt, sizeof(dt));
		size_t l = 0;
		char *s = NULL;
		if (!strcmp(dt, "text_delta") && (s = sdup(d, t, de, "text", &l))) { bput(&k->text, s, l); if (l) emit_str("text", s, l); }
		else if (!strcmp(dt, "thinking_delta") && (s = sdup(d, t, de, "thinking", &l))) { bput(&k->text, s, l); if (l) emit_str("think", s, l); }
		else if (!strcmp(dt, "signature_delta") && (s = sdup(d, t, de, "signature", &l))) bput(&k->sig, s, l);
		else if (!strcmp(dt, "input_json_delta") && (s = sdup(d, t, de, "partial_json", &l))) bput(&k->json, s, l);
		free(s);
	} else if (!strcmp(type, "content_block_stop") && i >= 0 && i < nblk && !strcmp(blk[i].type, "tool_use")) emit_tool(&blk[i]);
	free(t);
	return r;
}

/* ---- the endpoint's events (OpenAI's chat completions) ---------------------------------------------------------- */
#define MAX_CALLS 16
static Buf oa_text;
static Block oa_call[MAX_CALLS];
static int oa_ncall, oa_pct = -1;
#define PROGRESS_MIN 1500   /* (llama.cpp's prompt_progress: said for a long read only; a cached prompt is quick) */
static int oa_event(const char *d, size_t n, char *err, size_t errn) {   /* 1 = [DONE], -1 = an error event (ERR) */
	if (n >= 6 && !memcmp(d, "[DONE]", 6)) return 1;
	int max = (int)(n / 2) + 16;
	jtok *t = malloc((size_t)max * sizeof(jtok));
	if (!t || json_parse(d, n, t, max) < 1 || t[0].type != J_OBJ) { free(t); return 0; }
	int e = json_get(d, t, 0, "error");
	if (e >= 0) {
		int m = t[e].type == J_OBJ ? json_get(d, t, e, "message") : e;
		if (m >= 0 && t[m].type == J_STR) json_str(d, t, m, err, errn);
		else snprintf(err, errn, "the endpoint reported an error");
		free(t);
		return -1;
	}
	int u = json_get(d, t, 0, "usage");
	if (u >= 0 && t[u].type == J_OBJ) {
		if (json_get(d, t, u, "prompt_tokens") >= 0) tok_in = num(d, t, u, "prompt_tokens");
		if (json_get(d, t, u, "completion_tokens") >= 0) tok_out = num(d, t, u, "completion_tokens");
		int pd = json_get(d, t, u, "prompt_tokens_details");
		if (pd >= 0 && t[pd].type == J_OBJ) tok_cached = num(d, t, pd, "cached_tokens");
	}
	int pp = json_get(d, t, 0, "prompt_progress");
	if (pp >= 0 && t[pp].type == J_OBJ && json_get(d, t, pp, "total") >= 0 && json_get(d, t, pp, "processed") >= 0) {
		long total = num(d, t, pp, "total"), cache = num(d, t, pp, "cache"), done = num(d, t, pp, "processed");
		if (total - cache >= PROGRESS_MIN) {
			long pct = (done - cache) * 100 / (total - cache);
			pct = pct < 0 ? 0 : pct > 99 ? 99 : pct;
			if (pct != oa_pct) {
				char v[16];
				snprintf(v, sizeof(v), "%ld", pct);
				emit("status", v), oa_pct = (int)pct;
			}
		}
	}
	int ch = json_get(d, t, 0, "choices"), c0 = ch >= 0 ? json_at(t, ch, 0) : -1;
	int fin = c0 >= 0 ? json_get(d, t, c0, "finish_reason") : -1;
	if (fin >= 0 && t[fin].type == J_STR) {
		char fr[24];
		json_str(d, t, fin, fr, sizeof(fr));
		snprintf(stop_reason, sizeof(stop_reason), "%s", !strcmp(fr, "length") ? "max_tokens" : !strcmp(fr, "tool_calls") ? "tool_use" : "end_turn");
	}
	int delta = c0 >= 0 ? json_get(d, t, c0, "delta") : -1;
	if (delta >= 0) {
		size_t l = 0;
		char *s = sdup(d, t, delta, "content", &l);
		if (s && l) bput(&oa_text, s, l), emit_str("text", s, l);
		free(s);
		if (!(s = sdup(d, t, delta, "reasoning_content", &l))) s = sdup(d, t, delta, "reasoning", &l);
		if (s && l) emit_str("think", s, l);
		free(s);
		int tc = json_get(d, t, delta, "tool_calls");
		for (int i = 0; tc >= 0 && t[tc].type == J_ARR && i < t[tc].size; i++) {
			int c = json_at(t, tc, i);
			if (c < 0 || t[c].type != J_OBJ) continue;
			int ix = json_get(d, t, c, "index"), id = json_get(d, t, c, "id"), fn = json_get(d, t, c, "function");
			int idx = ix >= 0 ? (int)json_int(d, t, ix) : oa_ncall - 1;
			if (ix < 0 && (oa_ncall == 0 || (id >= 0 && t[id].type == J_STR && oa_call[oa_ncall - 1].id[0] && !json_eq(d, t, id, oa_call[oa_ncall - 1].id))))
				idx = oa_ncall;   /* (a server that sends no index: an id not seen yet begins the next call) */
			if (idx < 0 || idx >= MAX_CALLS) continue;
			if (oa_ncall <= idx) oa_ncall = idx + 1;
			Block *k = &oa_call[idx];
			if (id >= 0 && t[id].type == J_STR) json_str(d, t, id, k->id, sizeof(k->id));
			if (fn < 0) continue;
			int nm = json_get(d, t, fn, "name");
			if (nm >= 0 && t[nm].type == J_STR) json_str(d, t, nm, k->name, sizeof(k->name));
			if ((s = sdup(d, t, fn, "arguments", &l)) && l) bput(&k->json, s, l);
			free(s);
		}
	}
	free(t);
	return 0;
}
static void oa_finish(void) {   /* its answer as blocks: the text, then the calls */
	int emitted = 0;
	if (oa_text.n) snprintf(blk[nblk].type, sizeof(blk[nblk].type), "text"), blk[nblk].text = oa_text, nblk++;
	for (int i = 0; i < oa_ncall && nblk < MAX_BLOCKS; i++) {
		Block *k = &oa_call[i];
		if (!k->name[0]) continue;
		if (cut && !(k->json.n && json_object(k->json.s, k->json.n))) continue;
		if (!k->id[0]) snprintf(k->id, sizeof(k->id), "call_%d", i + 1);
		snprintf(k->type, sizeof(k->type), "tool_use");
		blk[nblk++] = *k;
		emit_tool(k);
		emitted++;
	}
	if (emitted && !strcmp(stop_reason, "end_turn")) snprintf(stop_reason, sizeof(stop_reason), "tool_use");   /* (some servers say "stop") */
}

/* ---- the request: REQ's messages for the endpoint ------------------------------------------------------------- */
static void join_text(Buf *o, const char *d, const jtok *t, int content) {   /* a content's text: TEXT, or its text blocks */
	if (content < 0) return;
	if (t[content].type == J_STR) {
		char *s = json_strdup(d, t, content);
		if (s) bputs(o, s);
		free(s);
		return;
	}
	for (int i = 0; t[content].type == J_ARR && i < t[content].size; i++) {
		int b = json_at(t, content, i), ty = b >= 0 && t[b].type == J_OBJ ? json_get(d, t, b, "type") : -1;
		if (ty < 0 || !json_eq(d, t, ty, "text")) continue;
		char *s = sdup(d, t, b, "text", NULL);
		if (s && s[0]) bputs(o, o->n ? "\n\n" : ""), bputs(o, s);
		free(s);
	}
}
/* translate content images ({"type":"image","source":{"type":"base64","media_type","data"}}, top-level or inside
 * tool results) into OpenAI image_url parts. Because OpenAI tool messages carry text only, images from tool results
 * (such as Vibe code screen captures) are appended in a follow-up user message */
static int no_images;   /* the endpoint refused pictures for this model once: left out */
static void oa_images(Buf *o, const char *d, const jtok *t, int content) {
	for (int i = 0; content >= 0 && t[content].type == J_ARR && i < t[content].size; i++) {
		int b = json_at(t, content, i), ty = b >= 0 && t[b].type == J_OBJ ? json_get(d, t, b, "type") : -1;
		if (ty < 0) continue;
		if (json_eq(d, t, ty, "tool_result")) { oa_images(o, d, t, json_get(d, t, b, "content")); continue; }
		if (!json_eq(d, t, ty, "image")) continue;
		int src = json_get(d, t, b, "source");
		char *mt = src >= 0 && t[src].type == J_OBJ ? sdup(d, t, src, "media_type", NULL) : NULL;
		char *data = mt ? sdup(d, t, src, "data", NULL) : NULL;
		int ok = mt && data && data[0] && !strncmp(mt, "image/", 6) && strlen(mt) < 40 && !mt[strspn(mt, "abcdefghijklmnopqrstuvwxyz/+.-")]
			 && !data[strspn(data, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=")];
		if (ok) bputs(o, ",{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:"), bputs(o, mt), bputs(o, ";base64,"), bputs(o, data), bputs(o, "\"}}");
		free(mt), free(data);
	}
}
static void oa_messages(Buf *b, const char *d, const jtok *t, int msgs) {
	for (int i = 0; msgs >= 0 && t[msgs].type == J_ARR && i < t[msgs].size; i++) {
		int m = json_at(t, msgs, i);
		if (m < 0 || t[m].type != J_OBJ) continue;
		int ro = json_get(d, t, m, "role"), co = json_get(d, t, m, "content");
		if (ro < 0 || co < 0) continue;
		int asst = json_eq(d, t, ro, "assistant");
		Buf text = {0}, calls = {0}, pics = {0};
		join_text(&text, d, t, co);
		if (!asst && !no_images) oa_images(&pics, d, t, co);
		for (int j = 0; t[co].type == J_ARR && j < t[co].size; j++) {
			int k = json_at(t, co, j), ty = k >= 0 && t[k].type == J_OBJ ? json_get(d, t, k, "type") : -1;
			if (ty < 0) continue;
			if (asst && json_eq(d, t, ty, "tool_use")) {
				int id = json_get(d, t, k, "id"), nm = json_get(d, t, k, "name"), in = json_get(d, t, k, "input");
				if (id < 0 || nm < 0) continue;
				bputs(&calls, calls.n ? ",{\"id\":" : "{\"id\":"), braw(&calls, d, t, id);
				bputs(&calls, ",\"type\":\"function\",\"function\":{\"name\":"), braw(&calls, d, t, nm), bputs(&calls, ",\"arguments\":");
				if (in >= 0) bq(&calls, d + t[in].start, (size_t)(t[in].end - t[in].start));   /* (its JSON, as a string) */
				else bputs(&calls, "\"{}\"");
				bputs(&calls, "}}");
			} else if (!asst && json_eq(d, t, ty, "tool_result")) {   /* (each its own message, straight after the calls) */
				int id = json_get(d, t, k, "tool_use_id");
				Buf res = {0};
				join_text(&res, d, t, json_get(d, t, k, "content"));
				if (id < 0) { free(res.s); continue; }
				bputs(b, ",{\"role\":\"tool\",\"tool_call_id\":"), braw(b, d, t, id), bputs(b, ",\"content\":");
				bq(b, res.s ? res.s : "", res.n), bputs(b, "}");
				free(res.s);
			}
		}
		if (asst && (text.n || calls.n)) {
			bputs(b, ",{\"role\":\"assistant\",\"content\":"), bq(b, text.s ? text.s : "", text.n);
			if (calls.n) bputs(b, ",\"tool_calls\":["), bput(b, calls.s, calls.n), bputs(b, "]");
			bputs(b, "}");
		} else if (!asst && pics.n) {
			static const char said[] = "The pictures that go with the result above.";
			bputs(b, ",{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":");
			bq(b, text.n ? text.s : said, text.n ? text.n : sizeof(said) - 1);
			bputs(b, "}"), bput(b, pics.s, pics.n), bputs(b, "]}");
		} else if (!asst && text.n) bputs(b, ",{\"role\":\"user\",\"content\":"), bq(b, text.s, text.n), bputs(b, "}");
		free(text.s), free(calls.s), free(pics.s);
	}
}

static int no_effort, no_usage, no_progress;   /* the endpoint refused it once: not sent again */
static const char *on_trial;   /* the field left out last after a 400 that named none: refused, if the request then answers */
/* …nor by the next request (each is a new process): CYBERSLATE_HOME/cache/llm-refused.txt, "URL<TAB>FIELD" lines, forgotten
 * after a day (a server learns new fields) */
static void refused_path(char *p, size_t n) { snprintf(p, n, "%s/cache/llm-refused.txt", cs_home); }
static void refused_load(void) {
	char p[700];
	static char all[8192];
	struct stat st;
	refused_path(p, sizeof(p));
	if (stat(p, &st) || time(NULL) - st.st_mtime > 86400) { unlink(p); return; }
	if (read_file(p, all, sizeof(all)) <= 0) return;
	size_t ul = strlen(conf.url);
	for (char *l = all; *l; l += strcspn(l, "\n"), l += *l == '\n') {
		if (strncmp(l, conf.url, ul) || l[ul] != '\t') continue;
		const char *f = l + ul + 1;
		if (!strncmp(f, "return_progress", 15)) no_progress = 1;
		else if (!strncmp(f, "reasoning_effort", 16)) no_effort = 1;
		else if (!strncmp(f, "stream_options", 14)) no_usage = 1;
		else if (!strncmp(f, "images:", 7) && !strncmp(f + 7, conf.model, strlen(conf.model)) && strchr("\n", f[7 + strlen(conf.model)])) no_images = 1;   /* (a model's own: another may see) */
	}
}
static void refused_keep(const char *field) {
	char p[700];
	refused_path(p, sizeof(p));
	FILE *f = fopen(p, "a");
	if (!f) return;
	fprintf(f, "%s\t%s\n", conf.url, field);
	fclose(f);
}
static char *oa_body(const char *d, const jtok *t) {
	int sy = json_get(d, t, 0, "system"), ms = json_get(d, t, 0, "messages"), tl = json_get(d, t, 0, "tools");
	int ef = json_get(d, t, 0, "effort"), mt = json_get(d, t, 0, "max_tokens");
	Buf b = {0};
	bputs(&b, "{\"model\":"), bqs(&b, conf.model);
	bputs(&b, no_usage ? ",\"stream\":true" : ",\"stream\":true,\"stream_options\":{\"include_usage\":true}");
	if (!no_progress) bputs(&b, ",\"return_progress\":true");
	if (ef >= 0 && t[ef].type == J_STR && !no_effort && conf.meta.thinks != 0) {
		char e[32];
		json_str(d, t, ef, e, sizeof(e));
		const char *as = llm_effort_rank(e) >= 0 ? llm_effort_for(&conf.meta, e) : "";
		if (as[0]) bputs(&b, ",\"reasoning_effort\":"), bqs(&b, as);
	}
	if (mt >= 0 && t[mt].type == J_PRIM && json_int(d, t, mt) > 0) {
		char v[48];
		snprintf(v, sizeof(v), ",\"max_tokens\":%ld", (long)json_int(d, t, mt));
		bputs(&b, v);
	}
	if (tl >= 0 && t[tl].type == J_ARR && t[tl].size) {
		bputs(&b, ",\"tools\":[");
		for (int i = 0; i < t[tl].size; i++) {
			int k = json_at(t, tl, i), nm = k >= 0 ? json_get(d, t, k, "name") : -1;
			if (nm < 0) continue;
			int ds = json_get(d, t, k, "description"), sc = json_get(d, t, k, "input_schema");
			bputs(&b, i ? ",{\"type\":\"function\",\"function\":{\"name\":" : "{\"type\":\"function\",\"function\":{\"name\":"), braw(&b, d, t, nm);
			if (ds >= 0) bputs(&b, ",\"description\":"), braw(&b, d, t, ds);
			bputs(&b, ",\"parameters\":");
			if (sc >= 0) braw(&b, d, t, sc);
			else bputs(&b, "{\"type\":\"object\",\"properties\":{}}");
			bputs(&b, "}}");
		}
		bputs(&b, "]");
	}
	bputs(&b, ",\"messages\":[{\"role\":\"system\",\"content\":");
	if (sy >= 0 && t[sy].type == J_STR) braw(&b, d, t, sy);
	else bputs(&b, "\"\"");
	bputs(&b, "}");
	oa_messages(&b, d, t, ms);
	bputs(&b, "]}");
	return b.s;
}
static char *claude_body(const char *d, const jtok *t) {
	int sy = json_get(d, t, 0, "system"), ms = json_get(d, t, 0, "messages"), tl = json_get(d, t, 0, "tools");
	int ef = json_get(d, t, 0, "effort"), mt = json_get(d, t, 0, "max_tokens"), th = json_get(d, t, 0, "think"), ca = json_get(d, t, 0, "cache");
	int cache = !(ca >= 0 && (json_eq(d, t, ca, "false") || json_eq(d, t, ca, "0")));
	Buf b = {0};
	char v[64];
	bputs(&b, "{\"model\":"), bqs(&b, conf.model);
	snprintf(v, sizeof(v), ",\"max_tokens\":%ld", mt >= 0 && t[mt].type == J_PRIM && json_int(d, t, mt) > 0 ? (long)json_int(d, t, mt) : 32000L);
	bputs(&b, v);
	bputs(&b, ",\"stream\":true,\"thinking\":{\"type\":\"adaptive\"");
	if (th >= 0 && !json_eq(d, t, th, "false") && !json_eq(d, t, th, "0")) bputs(&b, ",\"display\":\"summarized\"");
	bputs(&b, "}");
	if (ef >= 0 && t[ef].type == J_STR) {   /* (none, minimal: low; thinking can't be off on every model) */
		char e[32];
		json_str(d, t, ef, e, sizeof(e));
		int r = llm_effort_rank(e);
		if (r >= 0 || !strcmp(e, "max"))
			bputs(&b, ",\"output_config\":{\"effort\":"), bqs(&b, r >= 0 && r <= 2 ? "low" : e), bputs(&b, "}");
	}
	if (strncmp(conf.model, "claude-haiku", 12)) bputs(&b, ",\"fallbacks\":\"default\"");
	if (cache) bputs(&b, ",\"cache_control\":{\"type\":\"ephemeral\"}");
	if (sy >= 0 && t[sy].type == J_STR && t[sy].end > t[sy].start) {
		bputs(&b, ",\"system\":[{\"type\":\"text\",\"text\":"), braw(&b, d, t, sy);
		bputs(&b, cache ? ",\"cache_control\":{\"type\":\"ephemeral\"}}]" : "}]");
	}
	if (tl >= 0 && t[tl].type == J_ARR && t[tl].size) bputs(&b, ",\"tools\":"), braw(&b, d, t, tl);
	bputs(&b, ",\"messages\":");
	if (ms >= 0 && t[ms].type == J_ARR) braw(&b, d, t, ms);   /* (as they are: see the top) */
	else bputs(&b, "[]");
	bputs(&b, "}");
	return b.s;
}

/* ---- the call ------------------------------------------------------------------------------------------------- */
/* 0 = answered, -1 = failed (ERR), -2 = refused an optional part: send again without it */
static int call(const char *body, char *err, size_t errn) {
	char hdr[1200] = "Accept: text/event-stream\r\n";
	if (conf.claude)
		snprintf(hdr + strlen(hdr), sizeof(hdr) - strlen(hdr),
			 "x-api-key: %s\r\nanthropic-version: " LLM_ANTHROPIC_VERSION "\r\nanthropic-beta: " LLM_ANTHROPIC_BETA "\r\n", conf.key);
	else if (conf.key[0]) snprintf(hdr + strlen(hdr), sizeof(hdr) - strlen(hdr), "Authorization: Bearer %s\r\n", conf.key);
	int status = 0, r;
	/* 10 minutes for each read: a long prompt can take minutes to be read before the first word (Stop ends us) */
	Http *h = http_post(conf.url, hdr, body, strlen(body), 600000, &status, err, errn);
	if (!h) {
		char e[300];
		snprintf(e, sizeof(e), "%s", err);
		snprintf(err, errn, "Can't reach %s: %s", conf.claude ? "Claude" : "the endpoint", e);
		return -1;
	}
	static char buf[16384];
	if (status != 200) {   /* the error's body: {"error":{"message":…}} or text */
		Buf eb = {0};
		while (eb.n < 8192 && (r = http_read(h, buf, sizeof(buf))) > 0) bput(&eb, buf, (size_t)r);
		http_close(h);
		static jtok t[256];
		int nt = eb.s ? json_parse(eb.s, eb.n, t, 256) : -1, e = nt > 0 ? json_get(eb.s, t, 0, "error") : -1;
		int m = e >= 0 && t[e].type == J_OBJ ? json_get(eb.s, t, e, "message") : e;
		char msg[500];
		if (m >= 0 && t[m].type == J_STR) json_str(eb.s, t, m, msg, sizeof(msg));
		else snprintf(msg, sizeof(msg), "%.300s", eb.s ? eb.s : "");
		snprintf(err, errn, "%s answered HTTP %d: %s", conf.claude ? "Claude" : "The endpoint", status, msg);
		free(eb.s);
		if (conf.claude) return -1;
		int names_think = strstr(msg, "easoning") || strstr(msg, "thinking");   /* (a chat template that raises on a thinking setting is a 500 that names it) */
		/* a model with no eyes (llama.cpp: "image input is not supported … mmproj"): the pictures left out, for a day */
		if (!no_images && strstr(body, "\"image_url\"") && (strstr(msg, "mage") || strstr(msg, "mmproj") || strstr(msg, "ision") || strstr(msg, "ultimodal"))) {
			char f[260];
			snprintf(f, sizeof(f), "images:%s", conf.model);
			no_images = 1, refused_keep(f);
			return -2;
		}
		/* An optional field the endpoint doesn't take. The error names it: left out, and kept as refused. It names
		 * none (any 400: a prompt past the context is one too): each is left out in turn ON TRIAL, and only the one
		 * whose absence makes the request answer is kept (llm_stream_main); if none does, the 400 is the request's own. */
		int has_p = !no_progress && strstr(body, "\"return_progress\""), has_e = !no_effort && strstr(body, "\"reasoning_effort\"");
		int has_u = !no_usage && strstr(body, "\"stream_options\"");
		on_trial = NULL;
		if (has_p && strstr(msg, "return_progress")) { no_progress = 1, refused_keep("return_progress"); return -2; }
		if (has_e && (status == 400 || status == 500) && names_think) { no_effort = 1, refused_keep("reasoning_effort"); return -2; }
		if (has_u && (strstr(msg, "stream_options") || strstr(msg, "include_usage"))) { no_usage = 1, refused_keep("stream_options"); return -2; }
		if (status == 400 && has_p) { no_progress = 1, on_trial = "return_progress"; return -2; }
		if (status == 400 && has_e) { no_effort = 1, on_trial = "reasoning_effort"; return -2; }
		if (status == 400 && has_u) { no_usage = 1, on_trial = "stream_options"; return -2; }
		return -1;
	}
	Buf line = {0};
	int done = 0, failed = 0;
	while (!done && !failed && (r = http_read(h, buf, sizeof(buf))) > 0) {
		for (int i = 0; i < r && !done && !failed; i++) {
			if (buf[i] != '\n') { bput(&line, buf + i, 1); continue; }
			if (line.n && line.s[line.n - 1] == '\r') line.s[--line.n] = 0;
			if (line.n > 5 && !memcmp(line.s, "data:", 5)) {
				const char *d = line.s + 5;
				while (*d == ' ') d++;
				size_t dn = line.n - (size_t)(d - line.s);
				int s = conf.claude ? claude_event(d, dn, err, errn) : oa_event(d, dn, err, errn);
				if (s == 1) done = 1;
				if (s < 0) failed = 1;
			}
			line.n = 0;
			if (line.s) line.s[0] = 0;
		}
	}
	int timed_out = http_timed_out(h);
	http_close(h);
	free(line.s);
	if (failed) {
		char e[400];
		snprintf(e, sizeof(e), "%s", err);
		snprintf(err, errn, "%s reported an error: %s", conf.claude ? "Claude" : "The model", e);
		return -1;
	}
	if (!done && !stop_reason[0]) snprintf(stop_reason, sizeof(stop_reason), "cut"), cut = 1;   /* (the connection ended mid-answer) */
	if (!conf.claude) oa_finish();
	if (!nblk && !done) {
		snprintf(err, errn, timed_out ? "No answer (timed out)" : "No answer (the connection ended)");
		return -1;
	}
	return 0;
}

int llm_stream_main(int argc, char **argv) {
	if (argc < 3) { fprintf(stderr, "usage: cyberslate llm-stream REQ.json [ROOT]\n"); return 2; }
	const char *root = argc > 3 && argv[3][0] ? argv[3] : NULL;
	size_t cap = 16u << 20;   /* (a book whole is ~1 MB of text) */
	char *req = malloc(cap);
	long n = !req ? -1 : root ? read_beneath(root, argv[2], req, cap) : read_file(argv[2], req, cap);
	if (n <= 0) return fail("No request (%s)", argv[2]);
	int max = (int)(n / 16) + 1024, nt;
	jtok *t = NULL;
	for (;;) {
		free(t);
		if (!(t = malloc((size_t)max * sizeof(jtok)))) return fail("%s", "Out of memory");
		if ((nt = json_parse(req, (size_t)n, t, max)) != -2 || max > n) break;
		max *= 4;
	}
	if (nt < 1 || t[0].type != J_OBJ) return fail("%s", "The request isn't JSON");
	char model[200] = "", err[700] = "";
	int mo = json_get(req, t, 0, "model");
	if (mo >= 0 && t[mo].type == J_STR) json_str(req, t, mo, model, sizeof(model));
	/* "private": true (e.g. automatic summaries of voice transcriptions): route only to the Studio endpoint, never
	 * Claude or an external provider */
	int pv = json_get(req, t, 0, "private");
	if (pv >= 0 && t[pv].type == J_PRIM && req[t[pv].start] == 't' && llm_is_claude(model))
		return fail("%s", "A private request goes to the Studio's own model only");
	if (argc > 4 && !strcmp(argv[4], "local") && llm_is_claude(model))   /* (the app's grant, local=1: pyapp_net.c) */
		return fail("%s", "This app runs on your local Studio only");
	if (conf_for(model, err, sizeof(err))) return fail("%s", err);
	if (!conf.claude) refused_load();
	for (int attempt = 0; attempt < 5; attempt++) {
		char *body = conf.claude ? claude_body(req, t) : oa_body(req, t);
		if (!body) return fail("%s", "Out of memory");
		if (getenv("LLM_STREAM_BODY")) { puts(body); return 0; }   /* (tests: the request, nothing sent) */
		int rc = call(body, err, sizeof(err));
		free(body);
		if (rc == -2) continue;
		if (rc) return fail("%s", err);
		if (on_trial) refused_keep(on_trial);   /* (without it the request answered) */
		emit_message();
		emit_usage();
		emit_str("done", stop_reason[0] ? stop_reason : "end_turn", strlen(stop_reason[0] ? stop_reason : "end_turn"));
		return 0;
	}
	return fail("%s", "The endpoint refused every form of the request");
}
