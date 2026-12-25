/* call_llm.c — conversation history, JSON request builder, tools, read_ahead & llm_turn */
#include "call_int.h"

/* ---- the conversation (text) --------------------------------------------------------------------------------------- */
Msg hist[MAXMSG];
int nhist;
void hist_add_(const char *role, const char *text);
void emit_hist_plain(const char *role, const char *text);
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
void hist_add(const char *role, const char *said)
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
void hist_add_(const char *role, const char *text)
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
void hist_add_raw(const char *role, const char *json)   /* a message whose content is JSON blocks (tools) */
{
	hist_room();
	snprintf(hist[nhist].role, sizeof hist[nhist].role, "%s", role);
	hist[nhist].raw = 1;
	hist[nhist++].text = strdup(json);
}

/* JSON */
/* the tools' calls in a turn and their results (the app's `result ID TEXT`, under mu) */
CallTool tc[NTOOL];
int ntc;
void bput(Buf *b, const char *s, size_t n)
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
void bputs(Buf *b, const char *s) { bput(b, s, strlen(s)); }
void bquote(Buf *b, const char *s)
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
void emit_hist_plain(const char *role, const char *text)
{
	if (!role || !text)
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
int parse_json_obj(const char *s, size_t n, jtok **out)
{
	int max = (int)(n / 4) + 64, nt;
	jtok *t = NULL;
	for (;;) {
		free(t);
		if (!(t = malloc((size_t)max * sizeof(jtok))))
			return -1;
		if ((nt = json_parse(s, n, t, max)) != -2 || max > (int)n + 1024)
			break;
		max *= 4;
	}
	if (nt < 1 || t[0].type != J_OBJ) {
		free(t);
		return -1;
	}
	*out = t;
	return nt;
}

/* Caller-supplied configuration: extra system instructions (--prompt), tool definitions (--tools, inner JSON array
 * elements), whether the model may call end_call (--end-tool), and reasoning effort (--effort). */
char *prompt_extra, *tools_inner;
int end_tool;
char effort[16] = "low";
#define END_DESC "Hang up, after the sentence you are saying in this reply. For when what the user asked for is done and nothing is left to ask them."
static const char *END_TOOL =
	"{\"name\":\"end_call\",\"description\":\"" END_DESC "\",\"input_schema\":{\"type\":\"object\",\"properties\":{}}}";
char *file_raw(const char *path, size_t max)   /* a file's raw text, MAX bytes at most; NULL: none */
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
	b[n] = 0;
	return b;
}
char *file_text(const char *path, size_t max)   /* a file's text, trailing spaces/newlines trimmed; NULL: none */
{
	char *b = file_raw(path, max);
	if (!b)
		return NULL;
	size_t n = strlen(b);
	while (n && (b[n - 1] == '\n' || b[n - 1] == ' '))
		n--;
	b[n] = 0;
	return b;
}
static void hist_flush_tr(Buf *tr)
{
	if (!tr->n)
		return;
	bputs(tr, "]}");
	hist_add_raw("user", tr->s);
	free(tr->s);
	tr->s = NULL, tr->n = tr->cap = 0;
}
void hist_load(const char *path)   /* seed prior conversation (OpenAI or neutral JSONL) as neutral messages */
{
	char *all = file_text(path, 512 << 10);
	if (!all)
		return;
	Buf tr = {0};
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
		jtok *t = NULL;
		int nt = parse_json_obj(l, ll, &t);
		int r = nt > 0 ? json_get(l, t, 0, "role") : -1;
		int c = nt > 0 ? json_get(l, t, 0, "content") : -1;
		int tcs = nt > 0 ? json_get(l, t, 0, "tool_calls") : -1;
		if (r >= 0) {
			if (json_eq(l, t, r, "tool")) {
				int tid = json_get(l, t, 0, "tool_call_id");
				char id[128] = "";
				if (tid >= 0 && t[tid].type == J_STR)
					json_str(l, t, tid, id, sizeof id);
				char *txt = c >= 0 && t[c].type == J_STR ? json_strdup(l, t, c) : NULL;
				if (id[0]) {
					bputs(&tr, tr.n ? ",{\"type\":\"tool_result\",\"tool_use_id\":" : "{\"role\":\"user\",\"content\":[{\"type\":\"tool_result\",\"tool_use_id\":");
					bquote(&tr, id);
					bputs(&tr, ",\"content\":");
					bquote(&tr, txt ? txt : "");
					bputs(&tr, "}");
				}
				free(txt);
			} else {
				hist_flush_tr(&tr);
				if (json_eq(l, t, r, "assistant") && tcs >= 0 && t[tcs].type == J_ARR) {
					Buf b = {0};
					int nb = 0;
					bputs(&b, "{\"role\":\"assistant\",\"content\":[");
					char *txt = c >= 0 && t[c].type == J_STR ? json_strdup(l, t, c) : NULL;
					if (txt && txt[0]) {
						bputs(&b, "{\"type\":\"text\",\"text\":");
						bquote(&b, txt);
						bputs(&b, "}");
						nb++;
					}
					free(txt);
					for (int j = 0; j < t[tcs].size; j++) {
						int k = json_at(t, tcs, j);
						if (k < 0 || t[k].type != J_OBJ)
							continue;
						int id = json_get(l, t, k, "id"), fn = json_get(l, t, k, "function");
						int nm = fn >= 0 && t[fn].type == J_OBJ ? json_get(l, t, fn, "name") : -1;
						int ag = fn >= 0 && t[fn].type == J_OBJ ? json_get(l, t, fn, "arguments") : -1;
						if (nm < 0 || t[nm].type != J_STR)
							continue;
						char cid[128] = "", cname[128] = "";
						if (id >= 0 && t[id].type == J_STR)
							json_str(l, t, id, cid, sizeof cid);
						json_str(l, t, nm, cname, sizeof cname);
						char *args = ag >= 0 && t[ag].type == J_STR ? json_strdup(l, t, ag) : NULL;
						jtok *at = NULL;
						int ok_obj = args && parse_json_obj(args, strlen(args), &at) > 0;
						free(at);
						bputs(&b, nb++ ? ",{\"type\":\"tool_use\",\"id\":" : "{\"type\":\"tool_use\",\"id\":");
						bquote(&b, cid[0] ? cid : "call_hist");
						bputs(&b, ",\"name\":");
						bquote(&b, cname);
						bputs(&b, ",\"input\":");
						bputs(&b, ok_obj ? args : "{}");
						bputs(&b, "}");
						free(args);
					}
					bputs(&b, "]}");
					if (nb && b.s)
						hist_add_raw("assistant", b.s);
					free(b.s);
				} else if (c >= 0 && t[c].type == J_ARR) {
					const char *role = json_eq(l, t, r, "user") ? "user" : json_eq(l, t, r, "assistant") ? "assistant" : NULL;
					if (role)
						hist_add_raw(role, l);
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
		}
		free(t);
		l = e ? e + 1 : NULL;
	}
	hist_flush_tr(&tr);
	/* Never start a resumed history on an orphaned tool result or assistant message */
	while (nhist && (hist[0].raw || strcmp(hist[0].role, "user"))) {
		free(hist[0].text);
		memmove(hist, hist + 1, sizeof(Msg) * (size_t)(nhist - 1));
		nhist--;
	}
	free(all);
}

/* Spoken-call delivery rules shared by all callers (persona/task come from --prompt). --long selects LONG_TURNS
 * instead of SHORT_TURNS for detailed spoken answers. */
int long_replies;
static const char *SHORT_TURNS = "Usually one to three short sentences; go longer only when they ask for it.";
static const char *LONG_TURNS = "They asked for full answers: give a complete, considered assessment, as long as the "
	"question deserves, in clear spoken paragraphs; it is said aloud and shown to them as text too.";
static const char *MEDIUM =
	"You are talking with the user through their headphones in a live spoken conversation, on their e-reader. Everything "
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
/* One neutral request for `cyberslate llm-stream` (llm_stream.c translates to Claude or Studio OpenAI endpoints).
 * DRAFT: not a turn but a reading ahead of one: the same request, byte for byte, up to the words said so far (as the
 * last thing you said, where the turn's own request will have them with the rest after), and one token asked for. */
char *req_body(const char *draft)
{
	Buf b = {0}, sy = {0};
	bputs(&b, "{\"model\":");
	bquote(&b, strcmp(model, "default") ? model : "");
	/* 2000 tokens bound a spoken answer. On the Studio's endpoint a model's thinking is counted in the same number, and
	 * at medium effort it takes 1700 to 2500 of them before the first word (measured on the slate with a long
	 * question): with 2000 for both, the thinking took them all and nothing was said. So a model that thinks has room
	 * for it over the answer's. */
	int thinks = !llm_is_claude(model) && effort[0] && strcmp(effort, "none");
	bputs(&b, draft ? ",\"max_tokens\":1,\"think\":false,\"cache\":true"
		  : thinks ? ",\"max_tokens\":6000,\"think\":false,\"cache\":true" : ",\"max_tokens\":2000,\"think\":false,\"cache\":true");
	if (effort[0])
		bputs(&b, ",\"effort\":"), bquote(&b, effort);
	bputs(&b, ",\"system\":");
	system_text(&sy);
	bquote(&b, sy.s ? sy.s : "");
	free(sy.s);
	if (tools_inner || end_tool) {
		bputs(&b, ",\"tools\":[");
		if (tools_inner)
			bputs(&b, tools_inner);
		if (end_tool)
			bputs(&b, tools_inner ? "," : ""), bputs(&b, END_TOOL);
		bputs(&b, "]");
	}
	bputs(&b, ",\"messages\":[");
	/* (the draft joins what you last said, if that is the last message, as hist_add_ would join the turn) */
	int join = draft && nhist && !hist[nhist - 1].raw && !strcmp(hist[nhist - 1].role, "user");
	for (int i = 0; i < nhist; i++) {
		if (i)
			bputs(&b, ",");
		if (hist[i].raw) {
			bputs(&b, hist[i].text);
			continue;
		}
		bputs(&b, "{\"role\":");
		bquote(&b, hist[i].role);
		bputs(&b, ",\"content\":");
		char *both = NULL;
		if (join && i == nhist - 1 && asprintf(&both, "%s %s", hist[i].text, draft) < 0)
			both = NULL;
		bquote(&b, both ? both : hist[i].text);
		free(both);
		bputs(&b, "}");
	}
	if (draft && !join) {
		bputs(&b, nhist ? ",{\"role\":\"user\",\"content\":" : "{\"role\":\"user\",\"content\":");
		bquote(&b, draft);
		bputs(&b, "}");
	}
	bputs(&b, "]}");
	return b.s;
}
/* The worker's, between turns: DRAFT read by the model and its one token thrown away. What it cost is said for the log
 * (`note`: the words, the tokens that were new to the model of all it was given, the time). A turn that comes to wait
 * meanwhile waits PF_GRACE for it, so the two never run side by side in the server (the turn would be given another
 * of its slots, with nothing read in it), and then it is cut. */
void read_ahead(const char *draft)
{
	double t0 = sco_now(), waited = 0;
	char *body = req_body(draft);
	int fd = body ? open(pf_json, O_WRONLY | O_CREAT | O_TRUNC, 0600) : -1;
	size_t blen = body ? strlen(body) : 0;
	int ok = fd >= 0 && write(fd, body, blen) == (ssize_t)blen;
	if (fd >= 0)
		close(fd);
	free(body);
	int rfd;
	pid_t pid = ok ? llm_stream_start(pf_json, &rfd) : -1;
	if (pid < 0)
		return;
	Buf line = {0};
	long in = -1, cached = 0;
	int cut = 0;
	char buf[4096], err[200] = "";
	for (;;) {
		struct pollfd p = {rfd, POLLIN, 0};
		int pr = poll(&p, 1, 100);
		pthread_mutex_lock(&mu);
		int turn_waits = quitting || first_msg || utt_ready || send_req;
		pthread_mutex_unlock(&mu);
		if (turn_waits && !cut) {
			if (!waited)
				waited = sco_now();
			else if (quitting || sco_now() - waited > PF_GRACE)
				cut = 1, kill(pid, SIGTERM);
		}
		if (pr <= 0)
			continue;
		ssize_t n = read(rfd, buf, sizeof buf);
		if (n <= 0)
			break;
		for (ssize_t i = 0; i < n; i++) {
			if (buf[i] != '\n') {
				bput(&line, buf + i, 1);
				continue;
			}
			jtok *t = NULL;
			if (line.n && parse_json_obj(line.s, line.n, &t) > 0) {
				int ei = json_get(line.s, t, 0, "e"), vi = json_get(line.s, t, 0, "v");
				if (ei >= 0 && vi >= 0 && json_eq(line.s, t, ei, "usage") && t[vi].type == J_OBJ) {
					int a = json_get(line.s, t, vi, "in"), c = json_get(line.s, t, vi, "cached");
					if (a >= 0)
						in = (long)json_int(line.s, t, a);
					if (c >= 0)
						cached = (long)json_int(line.s, t, c);
				} else if (ei >= 0 && vi >= 0 && json_eq(line.s, t, ei, "err") && t[vi].type == J_STR)
					json_str(line.s, t, vi, err, sizeof err);
				free(t);
			}
			line.n = 0;
			if (line.s)
				line.s[0] = 0;
		}
	}
	curl_end(pid, rfd);
	free(line.s);
	unlink(pf_json);
	int w = count_words(draft);
	if (cut)
		say("note read ahead: %d words: cut after %.0f ms, a turn was waiting", w, (sco_now() - t0) * 1000);
	else if (err[0] || in < 0)
		say("note read ahead: %d words: not read (%s)", w, err[0] ? err : "no answer");
	else
		say("note read ahead: %d words, %ld of %ld tokens new to the model, %.0f ms", w, in - cached, in, (sco_now() - t0) * 1000);
}


/* ---- a turn: what you said → text → Claude → sentences ------------------------------------------------------------- */
int write_utt_path(const char *path, const int16_t *s, size_t n)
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
int transcribe_wav(const char *path, char *out, size_t on)
{
	char farg[700], harg[280];
	snprintf(farg, sizeof farg, "file=@%s", path);
	snprintf(harg, sizeof harg, "@%s", HDR_ABV);
	char *const av[] = {"curl", "-sS", "-f", "--connect-timeout", "8", "-m", "30", "-H", harg, "-F", farg,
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
void llm_turn(unsigned my_turn);
/* Streaming stripper for inline <think>...</think> and <thought>...</thought> blocks in streamed text */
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
void converse(unsigned my_turn, size_t n, int barge)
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
	llm_turn(my_turn);
}
static int json_whole(const char *s)   /* S is one JSON object, and nothing after it */
{
	jtok *t = NULL;
	size_t n = strlen(s);
	int nt = parse_json_obj(s, n, &t);
	if (nt < 1)
		return 0;
	int ok = 1;
	for (size_t i = (size_t)t[0].end; i < n; i++)
		if (s[i] != ' ' && s[i] != '\n' && s[i] != '\r' && s[i] != '\t')
			ok = 0;
	free(t);
	return ok;
}
/* Run the model's requested tool calls (`tool ID NAME JSON` -> `result ID TEXT`, 30 s max), append the neutral
 * assistant+tool_result pair to hist[], and emit OpenAI-shape `hist` lines for sessionkit. Returns 1 to continue. */
static int tools_step(unsigned my_turn, unsigned my_round, const char *said, const char *msg_raw, int end_asked)
{
	Buf neu = {0}, oa = {0}, r = {0};
	for (int i = 0; i < ntc; i++)
		if (!tc[i].id[0])
			snprintf(tc[i].id, sizeof tc[i].id, "call_%u_%d", my_turn, i);
	bputs(&oa, "{\"role\":\"assistant\",\"content\":");
	if (*said)
		bquote(&oa, said);
	else bputs(&oa, "null");
	bputs(&oa, ",\"tool_calls\":[");
	bputs(&neu, "{\"role\":\"assistant\",\"content\":[");
	int nb = 0;
	if (*said) {
		bputs(&neu, "{\"type\":\"text\",\"text\":");
		bquote(&neu, said);
		bputs(&neu, "}");
		nb++;
	}
	if (my_round)
		say("tool_round %u", my_round);
	for (int i = 0; i < ntc; i++) {
		const char *in = tc[i].in.n ? tc[i].in.s : "{}";
		int whole = json_whole(in);
		if (!whole)
			in = "{}";
		bputs(&oa, i ? ",{\"id\":" : "{\"id\":");
		bquote(&oa, tc[i].id);
		bputs(&oa, ",\"type\":\"function\",\"function\":{\"name\":");
		bquote(&oa, tc[i].name);
		bputs(&oa, ",\"arguments\":");
		bquote(&oa, in);
		bputs(&oa, "}}");
		bputs(&neu, nb++ ? ",{\"type\":\"tool_use\",\"id\":" : "{\"type\":\"tool_use\",\"id\":");
		bquote(&neu, tc[i].id);
		bputs(&neu, ",\"name\":");
		bquote(&neu, tc[i].name);
		bputs(&neu, ",\"input\":");
		bputs(&neu, in);
		bputs(&neu, "}");
		for (char *p = tc[i].in.s; p && *p; p++)
			if (*p == '\n' || *p == '\r')
				*p = ' ';
		if (!whole) {
			tc[i].result = strdup("Not run: this call's arguments did not arrive whole. Call it again.");
			continue;
		}
		char head[160];
		snprintf(head, sizeof head, "tool %s %s ", tc[i].id, tc[i].name);
		say_prefixed(head, in);
	}
	bputs(&oa, "]}");
	bputs(&neu, "]}");
	if (oa.s)
		say_prefixed("hist ", oa.s);
	pthread_mutex_lock(&mu);
	unsigned my_reset = reset_gen;
	hist_add_raw("assistant", msg_raw && !end_asked ? msg_raw : neu.s);
	struct timespec dl;
	clock_gettime(CLOCK_REALTIME, &dl);
	dl.tv_sec += 45;
	for (;;) {
		int all = 1;
		for (int i = 0; i < ntc; i++)
			if (!tc[i].result)
				all = 0;
		if (all || quitting || my_reset != reset_gen || my_turn != turn || pthread_cond_timedwait(&cv, &mu, &dl))
			break;
	}
	int was_reset = my_reset != reset_gen;
	int was_cut = my_turn != turn;
	bputs(&r, "{\"role\":\"user\",\"content\":[");
	for (int i = 0; i < ntc; i++) {
		const char *res_txt = tc[i].result ? tc[i].result : was_cut ? "Interrupted by the user." : "It didn't answer in time: it may not have been done.";
		bputs(&r, i ? ",{\"type\":\"tool_result\",\"tool_use_id\":" : "{\"type\":\"tool_result\",\"tool_use_id\":");
		bquote(&r, tc[i].id);
		bputs(&r, ",\"content\":");
		bquote(&r, res_txt);
		bputs(&r, "}");
		Buf one = {0};
		bputs(&one, "{\"role\":\"tool\",\"tool_call_id\":");
		bquote(&one, tc[i].id);
		bputs(&one, ",\"content\":");
		bquote(&one, res_txt);
		bputs(&one, "}");
		if (one.s && !was_reset)
			say_prefixed("hist ", one.s);
		free(one.s);
		free(tc[i].result), free(tc[i].in.s);
		memset(&tc[i], 0, sizeof tc[i]);
	}
	bputs(&r, "]}");
	ntc = 0;
	if (!was_reset)
		hist_add_raw("user", r.s);
	int cont = my_turn == turn && !quitting && !was_reset;
	pthread_mutex_unlock(&mu);
	free(neu.s), free(oa.s), free(r.s);
	return cont;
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
void llm_turn(unsigned my_turn)
{
	for (int rounds = 0; ; rounds++) {
		int stale;
		pthread_mutex_lock(&mu);
		answer_done = 0;
		preview_active = 0;
		unsigned my_round = ++cur_round;
		unsigned my_reset = reset_gen;
		pthread_mutex_unlock(&mu);
		char *body = req_body(NULL);
		int fd = body ? open(REQ_JSON, O_WRONLY | O_CREAT | O_TRUNC, 0600) : -1;
		size_t blen = body ? strlen(body) : 0;
		if (fd < 0 || write(fd, body, blen) != (ssize_t)blen) {
			if (fd >= 0)
				close(fd);
			free(body);
			pthread_mutex_lock(&mu);
			answer_done = 1;
			if (my_turn == turn)
				set_state(LISTENING);
			pthread_mutex_unlock(&mu);
			return;
		}
		close(fd);
		free(body);
		int rfd;
		pid_t pid = llm_stream_start(REQ_JSON, &rfd);
		if (pid < 0) {
			say("err The model helper couldn't be started");
			pthread_mutex_lock(&mu);
			answer_done = 1;
			if (my_turn == turn)
				set_state(LISTENING);
			pthread_mutex_unlock(&mu);
			return;
		}
		Buf line = {0}, pend = {0}, all = {0}, clean = {0};
		ThinkFilter tf = {0};
		char buf[8192], err[400] = "";
		char *msg_raw = NULL;
		int first = 1, end_asked = 0, done = 0;
		ssize_t r;
		while ((r = read(rfd, buf, sizeof buf)) > 0) {
			for (ssize_t i = 0; i < r; i++) {
				if (buf[i] != '\n') {
					bput(&line, buf + i, 1);
					continue;
				}
				if (line.n && line.s[line.n - 1] == '\r')
					line.s[--line.n] = 0;
				jtok *t = NULL;
				int nt = line.n ? parse_json_obj(line.s, line.n, &t) : -1;
				if (nt > 0) {
					int ei = json_get(line.s, t, 0, "e"), vi = json_get(line.s, t, 0, "v");
					char ev[24] = "";
					if (ei >= 0 && t[ei].type == J_STR)
						json_str(line.s, t, ei, ev, sizeof ev);
					if (!strcmp(ev, "text") && vi >= 0 && t[vi].type == J_STR) {
						char *s = json_strdup(line.s, t, vi);
						if (s && s[0]) {
							clean.n = 0;
							if (clean.s)
								clean.s[0] = 0;
							think_feed(&tf, s, &clean);
							if (clean.n)
								words(&pend, &all, clean.s, &first, my_turn, my_round);
						}
						free(s);
					} else if (!strcmp(ev, "tool") && vi >= 0 && t[vi].type == J_OBJ) {
						int idi = json_get(line.s, t, vi, "id"), nmi = json_get(line.s, t, vi, "name");
						int ini = json_get(line.s, t, vi, "input");
						char nm[64] = "";
						if (nmi >= 0 && t[nmi].type == J_STR)
							json_str(line.s, t, nmi, nm, sizeof nm);
						if (!strcmp(nm, "end_call")) {
							end_asked = 1;
						} else if (nm[0] && ntc < NTOOL) {
							memset(&tc[ntc], 0, sizeof tc[ntc]);
							if (idi >= 0 && t[idi].type == J_STR)
								json_str(line.s, t, idi, tc[ntc].id, sizeof tc[ntc].id);
							snprintf(tc[ntc].name, sizeof tc[ntc].name, "%s", nm);
							if (ini >= 0 && t[ini].type == J_OBJ)
								bput(&tc[ntc].in, line.s + t[ini].start, (size_t)(t[ini].end - t[ini].start));
							else bputs(&tc[ntc].in, "{}");
							ntc++;
						}
					} else if (!strcmp(ev, "message") && vi >= 0 && t[vi].type == J_OBJ) {
						size_t ml = (size_t)(t[vi].end - t[vi].start);
						char *cp = malloc(ml + 1);
						if (cp) {
							memcpy(cp, line.s + t[vi].start, ml), cp[ml] = 0;
							free(msg_raw), msg_raw = cp;
						}
					} else if (!strcmp(ev, "done") && vi >= 0 && t[vi].type == J_STR) {
						done = 1;
						if (json_eq(line.s, t, vi, "refusal"))
							snprintf(err, sizeof err, "The model declined to answer that");
						else if (json_eq(line.s, t, vi, "max_tokens") && !all.n && !ntc)
							snprintf(err, sizeof err, "The model thought for too long and said nothing: ask again");
					} else if (!strcmp(ev, "err") && vi >= 0 && t[vi].type == J_STR) {
						json_str(line.s, t, vi, err, sizeof err);
					}
					free(t);
				}
				line.n = 0;
				if (line.s)
					line.s[0] = 0;
			}
		}
		int cst = curl_end(pid, rfd);
		clean.n = 0;
		if (clean.s)
			clean.s[0] = 0;
		think_flush(&tf, &clean);
		if (clean.n)
			words(&pend, &all, clean.s, &first, my_turn, my_round);
		free(clean.s);
		if (pend.n && pend.s[0]) {
			char plain[8192];
			speakable(pend.s, plain, sizeof plain);
			if (plain[0])
				sent_push(plain, my_turn, my_round);
		}
		if (!all.n && !ntc && !end_asked && !err[0] && cst >= 0)
			snprintf(err, sizeof err, cst ? "The model didn't answer" : "The model said nothing");
		if (ntc && (err[0] || !done)) {
			for (int i = 0; i < ntc; i++)
				free(tc[i].result), free(tc[i].in.s), memset(&tc[i], 0, sizeof tc[i]);
			ntc = 0;
			if (!err[0])
				snprintf(err, sizeof err, "The answer was cut off");
		}
		if (ntc && rounds + 1 >= MAX_TOOL_ROUNDS) {
			for (int i = 0; i < ntc; i++)
				free(tc[i].result), free(tc[i].in.s), memset(&tc[i], 0, sizeof tc[i]);
			ntc = 0;
			snprintf(err, sizeof err, "Too many tool calls in one turn");
		}
		pthread_mutex_lock(&mu);
		stale = my_turn != turn;
		int was_reset = my_reset != reset_gen;
		answer_done = !(ntc && !stale);
		if (end_asked && !stale && !err[0]) {
			if (barge_held)
				barge_hangup = 1;
			else
				hangup = 1;
			say("note end_call requested");
		}
		pthread_mutex_unlock(&mu);
		if (err[0] && !stale)
			say("err %s", err);
		if (ntc && !stale) {
			int cont = tools_step(my_turn, my_round, all.s ? all.s : "", msg_raw, end_asked);
			free(line.s), free(pend.s), free(all.s), free(msg_raw);
			if (!cont)
				return;
			continue;
		}
		ntc = 0;
		if (all.n && !was_reset) {
			if (stale) {
				bputs(&all, " …");
				hist_add("assistant", all.s);
			} else if (msg_raw && !end_asked) {
				hist_add_raw("assistant", msg_raw);
				emit_hist_plain("assistant", all.s);
			} else {
				hist_add("assistant", all.s);
			}
		} else if (!stale) {
			pthread_mutex_lock(&mu);
			if (barge_held)
				barge_state = LISTENING;
			else
				set_state(LISTENING);
			pthread_mutex_unlock(&mu);
		}
		free(line.s), free(pend.s), free(all.s), free(msg_raw);
		return;
	}
}
