/*
 * Agent voice call screen — switches any Agent chat into a live spoken call over the headset mic
 * via call.c / cyberslate-butler, using the chat's model, mode, tool sets, and read-aloud voice/speed.
 * Transcript turns are saved back into the same chat file; ‹ End returns to typing in that chat.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "call.h"
#include "vglyph.h"
#include "cfg.h"
#include "json.h"
#include "llm_core.h"
#include <ctype.h>
#include "cyberslate.h"
#include "agenttools.h"
#include "agentopts.h"
#include "booktools.h"
#include "apps.h"
#include "ui.h"
#include "settings.h"
#include "speak.h"
#include "icons.h"

/* ---- call settings -------------------------------------------------------------------------------------------------
 * A call inherits the model, mode, tool sets, and short_replies of the chat it runs in (talk_set = CHAT.set, or "" for
 * a new chat's config/ settings), and uses the read-aloud voice and speed from bot-voice.conf (falling back to
 * bm_george when a Kindle voice is configured, since calls require a Kokoro voice). */
static char talk_set[720];
static void model_id(char *o, size_t n) {
	char def[200] = "", cur[200] = "";
	llm_chat_set(talk_set);
	llm_models(def, sizeof(def), cur, sizeof(cur));
	llm_chat_set("");
	snprintf(o, n, "%s", cur[0] ? cur : def[0] ? def : "default");   /* (the Studio's default: never a paid one by itself) */
}
static int model_studio(void) { char v[200]; model_id(v, sizeof(v)); return !llm_is_claude(v); }
static void chat_setting(const char *k, char *v, size_t n) { llm_chat_set(talk_set), llm_setting(k, v, n), llm_chat_set(""); }
static char call_mode[64];   /* (the call's mode's label, as it began) */
static char *mode_body(char *label, size_t ln) { llm_chat_set(talk_set); char *b = llm_mode_body(label, ln); llm_chat_set(""); return b; }   /* (the chat's mode) */
static int long_replies(void) { char v[8]; chat_setting("short_replies", v, sizeof(v)); return strcmp(v, "on") != 0; }
static int tool_sets(void) { llm_chat_set(talk_set); int m = llm_tool_sets(); llm_chat_set(""); return m; }
static void voice_get(char *v, size_t n) {
	const char *r = readaloud_voice();
	snprintf(v, n, "%s", r && r[0] && strncmp(r, "kindle:", 7) ? r : "bm_george");
}
static double speed_x(void) {   /* (Kokoro's range) */
	double f = readaloud_rate_x(readaloud_rate());
	return f < 0.6 ? 0.6 : f > 2.0 ? 2.0 : f;
}

/* ---- call content --------------------------------------------------------------------------------------------------
 * Up to four books, papers, or articles (at most one book) attached before the call starts. A book is queried via
 * `rossini book-tool DIR NAME ARGS` (ls, read, grep, search, one child per call); papers and articles are included
 * whole in the call's system prompt (llm_voice_context). */
#define VMAX 4
static char vdir[VMAX][700], vtitle[VMAX][256];
static int vkind[VMAX], nv;
static const char *voice_add(const char *dir, const char *title) {   /* (agent_pick callback: NULL on success, or error message) */
	int k = agent_item_kind(dir);
	if (k < 0) return "It isn't ready: open it again.";
	for (int i = 0; i < nv; i++) if (!strcmp(vdir[i], dir)) return NULL;
	if (nv >= VMAX) return "A call holds four at most: remove one first.";
	if (k == 0 && nv && vkind[0] == 0) return "A call holds one book: remove the other first.";
	int at = k == 0 ? 0 : nv;   /* (the book first) */
	for (int i = nv; i > at; i--) memcpy(vdir[i], vdir[i - 1], sizeof(vdir[0])), memcpy(vtitle[i], vtitle[i - 1], sizeof(vtitle[0])), vkind[i] = vkind[i - 1];
	snprintf(vdir[at], sizeof(vdir[0]), "%s", dir), snprintf(vtitle[at], sizeof(vtitle[0]), "%s", title), vkind[at] = k;
	nv++;
	logm("butler: the call is about %s too (%d)", title, nv);
	return NULL;
}
static const char *call_book(void) { return nv && vkind[0] == 0 ? vdir[0] : NULL; }   /* (the call's book: its tools' folder) */

/* ---- what was said: the last lines, newest last ------------------------------------------------------------------------ */
/* Call transcript saved incrementally as a History chat in chats/<date-time>.jsonl (agent_voice_save). Each fresh
 * call starts a new chat; a resumed call appends to its existing file. */
static char **lines, chat[64];
static int call_nv;   /* (the items the call in this chat began with) */
static int resumed;   /* (agent_call_resume: lines hold an earlier chat/call; the next call continues it) */
static int loading;   /* (… being read: not written back meanwhile) */
static int deleting_chat;   /* (1 while ending a call from the Delete confirmation card: skip back_to_chat) */
static int *who, nlines, cap;   /* who: 3 a view's picture (agenttools.c's address of it); 0 you, 1 the Agent, 2 a tool's card ("todo\tTITLE\tWHEN" | "event\tTITLE\tYYYY-MM-DD\tHH:MM") */
static char pin_view[120], last_pin_view[120];   /* active and last-viewed visual URLs */
static int pin_full;                             /* 1 = pinned visual expanded to full transcript area */
static double pin_off, pin_max_off, pin_top, pin_bot;
static int view_hot_idx[32], nview_hot;
static char live_partial[4000];                  /* live streaming STT preview while speaking */
static int saved_cnt, saved_secs;                /* offline saved audio chunks waiting for Wi-Fi / retry */
static int views_collect(int *idxs, int max) {
	int n = 0;
	for (int i = 0; i < nlines && n < max; i++)
		if (who[i] == 3 && agent_view_file(lines[i], &(int){0}, &(int){0})) idxs[n++] = i;
	return n;
}
static void pin_set(const char *url) {
	if (!url || !url[0]) { pin_view[0] = 0, pin_full = 0, pin_off = 0; return; }
	snprintf(pin_view, sizeof(pin_view), "%s", url);
	snprintf(last_pin_view, sizeof(last_pin_view), "%s", url);
	pin_full = 0, pin_off = 0;
}
static void card_text(const char *c, char *o, size_t n) {   /* a card as History keeps it: a line of the Agent's */
	char k[16] = "", t[300] = "", a[40] = "", b[16] = "";
	sscanf(c, "%15[^\t]\t%299[^\t]\t%39[^\t]\t%15[^\t]", k, t, a, b);
	snprintf(o, n, "(%s: %s%s%s%s%s)", !strcmp(k, "todo") ? "To-do" : "Event", t, a[0] ? ", " : "", a, b[0] ? " " : "", b);
}
static int has_pending_audio(void) {
	for (int i = 0; i < nlines; i++) if (who[i] == 4) return 1;
	return 0;
}
static int has_unsent_user(void) {
	for (int i = 0; i < nlines; i++) if (who[i] == 5 && lines[i][0]) return 1;
	return 0;
}
static void said_save(void) {
	if (!nlines || loading || getenv("CYBERSLATE_PREVIEW")) return;
	char **l = malloc(sizeof(char *) * (size_t)nlines);
	int *w = malloc(sizeof(int) * (size_t)nlines);
	int *own = calloc((size_t)nlines, sizeof(int));
	if (!l || !w || !own) { free(l), free(w), free(own); return; }
	int m = 0;
	for (int i = 0; i < nlines; i++) {
		if (who[i] == 6) continue;   /* ephemeral `(no words heard)` placeholder: never persisted to .jsonl */
		char *s = lines[i];
		int ag = who[i] == 4 ? 4 : who[i] == 5 ? 5 : who[i] ? 1 : 0, alloc = 0;
		if (who[i] == 2) { char b[400]; card_text(lines[i], b, sizeof(b)); s = strdup(b), alloc = 1; }
		else if (who[i] == 3) {
			char b[200];
			snprintf(b, sizeof(b), "![view](%s)", lines[i]);
			s = strdup(b), alloc = 1;
		}
		if (!s) continue;
		/* Merge consecutive normal user PTT bubbles into one alternating user message in the .jsonl file */
		if (m > 0 && ag == 0 && w[m - 1] == 0) {
			size_t a = strlen(l[m - 1]), b = strlen(s);
			char *cat = malloc(a + b + 2);
			if (cat) {
				memcpy(cat, l[m - 1], a), cat[a] = ' ', memcpy(cat + a + 1, s, b + 1);
				if (own[m - 1]) free(l[m - 1]);
				l[m - 1] = cat, own[m - 1] = 1;
			}
			if (alloc) free(s);
			continue;
		}
		l[m] = s, w[m] = ag, own[m] = alloc, m++;
	}
	if (m) agent_voice_save(chat, sizeof(chat), (const char *const *)l, w, m);
	if (call_nv && chat[0]) {   /* (what it was about: its .book beside it, as a chat's; History shows it) */
		char sc[800], b[VMAX * 1000 + 20];
		int n = 0;
		snprintf(sc, sizeof(sc), "%s/chats/%.*s.book", cs_home, (int)(strlen(chat) > 6 ? strlen(chat) - 6 : strlen(chat)), chat);
		b[0] = 0;
		for (int i = 0; i < call_nv && n < (int)sizeof(b); i++) n += snprintf(b + n, sizeof(b) - n, "%s\t%s\n", vdir[i], vtitle[i]);
		write_file(sc, b);
	}
	for (int i = 0; i < m; i++) if (own[i]) free(l[i]);
	free(l), free(w), free(own);
}
static char bt_playing[96];                   /* inline audio bubble currently playing over SCO */
static char *resolved_wav_txt;                /* suppress duplicate `heard` right after `saved_ok` (arbitrary length) */
static void resolved_wav_set(const char *s) {
	free(resolved_wav_txt);
	resolved_wav_txt = (s && s[0]) ? strdup(s) : NULL;
}
#define CALL_CLIPS_MAX 64
static char call_clips[CALL_CLIPS_MAX][96];   /* clips owned by the running helper: agent_sync_pending leaves them alone */
static int ncall_clips;
static void call_clips_clear(void) { ncall_clips = 0; }
static void call_clips_add(const char *base) {
	if (!base || !base[0]) return;
	for (int i = 0; i < ncall_clips; i++)
		if (!strcmp(call_clips[i], base)) return;
	if (ncall_clips < CALL_CLIPS_MAX)
		snprintf(call_clips[ncall_clips++], sizeof(call_clips[0]), "%s", base);
}
static void call_clips_drop(const char *base) {
	if (!base || !base[0]) return;
	for (int i = 0; i < ncall_clips; i++)
		if (!strcmp(call_clips[i], base)) {
			memmove(call_clips[i], call_clips[i + 1], (size_t)(ncall_clips - i - 1) * sizeof(call_clips[0]));
			ncall_clips--;
			return;
		}
}
static int aud_hot_idx[32], naud_hot;
static void said_clear(void) {
	for (int i = 0; i < nlines; i++) free(lines[i]);
	nlines = 0, chat[0] = 0, last_pin_view[0] = 0, live_partial[0] = 0, saved_cnt = saved_secs = 0;
	bt_playing[0] = 0;
	resolved_wav_set(NULL);
	call_clips_clear();
	pin_set(NULL);
}
static void drop_placeholder(void) {
	int dst = 0;
	for (int i = 0; i < nlines; i++) {
		if (who[i] == 6) {
			free(lines[i]);
			continue;
		}
		if (dst != i) lines[dst] = lines[i], who[dst] = who[i];
		dst++;
	}
	nlines = dst;
}
static void said_more(int i, const char *s) {   /* " S" after line I */
	size_t l = strlen(lines[i]);
	char *n = realloc(lines[i], l + strlen(s) + 2);
	if (n) sprintf(n + l, " %s", s), lines[i] = n;
}
static void line_add(int w, const char *s) {
	if (nlines && who[nlines - 1] == 1 && w == 1) said_more(nlines - 1, s);   /* (the Agent's sentences: one line, as said) */
	else {
		if (nlines == cap) {
			int c = cap ? cap * 2 : 32;
			char **l = realloc(lines, c * sizeof(char *));
			if (l) lines = l;
			int *h = realloc(who, c * sizeof(int));
			if (h) who = h;
			if (!l || !h) return;
			cap = c;
		}
		char *d = strdup(s);
		if (!d) return;
		lines[nlines] = d, who[nlines++] = w;
		if (w == 3) pin_set(s);
	}
	said_save();
}

/* ---- call state ---------------------------------------------------------------------------------------------------- */
enum { C_OFF, C_STARTING, C_LISTENING, C_HEARING, C_THINKING, C_SPEAKING, C_ENDING };
static int call = C_OFF;
int agent_call_owns_audio(const char *base) {
	if (call == C_OFF) return 0;
	if (!base) return ncall_clips > 0;
	if (!base[0]) return 0;
	for (int i = 0; i < ncall_clips; i++)
		if (!strcmp(call_clips[i], base)) return 1;
	return 0;
}
static VGlyph vg = {.rows = 3};
static int holding, pieces_out, draft_open, send_pending;   /* capture: finger on PTT; held phrases being written out; draft bubble open; Send tapped */
static int hold_rel_pending;
static double hold_last_x, hold_last_y;
static int continuous;                        /* 1 = State C (Continuous hands-free), 0 = State A/B (PTT) */
static double cap_acc_s, cap_start_ms;        /* active capture elapsed seconds for ~M:SS (5 s step) */
static int cap_shown_bucket = -1;             /* last drawn 5 s timer bucket (-1 = hidden) */
static int tool_pending;                      /* active async tool calls while thinking */
static char tool_icon[32], tool_chip[160];    /* current tool's icon name & short label shown under Thinking… */
static double bt_off, bt_max_off, bt_view_top, bt_view_bot;   /* transcript scroll state */
static int bt_follow = 1;
static Rect gbox;                             /* Push-to-talk button rect in State A */
static char note[200];
/* identity prompts and voice-call instructions passed to cyberslate-butler */
static const char *const WHO =
	"You are Claude, made by Anthropic, in the Voice mode of the Agent on the user's Kindle. You have no other name: "
	"never call yourself Butler.";
static const char *const WHO_STUDIO =   /* (one of the Studio's models: not Claude) */
	"You are the Agent, the assistant on the user's Kindle, in its Voice mode, running on the user's own server "
	"(ABVStudio).";
static const char *const ASSIST =
	"\n\nWhat the user says may be meant to be acted on. Work out dates and times from the local time each thing they "
	"say ends with (\"in two hours\" is a time today), and never say you don't know the time or date. Don't use a tool "
	"for an idea they are only thinking aloud about; ask when it isn't clear what they want. A chart or table you "
	"show is on their screen while you talk: say what it shows in a sentence, and never read its numbers out one by "
	"one. When what they asked for is done and you have nothing to ask them, call end_call in the same reply as your "
	"last sentence: the call hangs up once that sentence has been said. Keep the call open when you asked them "
	"something, when something waits for their “approved”, or when they are plainly not finished.";
/* Remembered Continuous / PTT preference (butler.conf continuous=1|0; defaults to 0 = PTT).
 * cyberslate-call always runs in explicit-send mode (`ptt=1`) so both PTT holds (State B) and hands-free Continuous
 * streaming (State C) buffer cleanly without accidental mid-thought VAD cutoffs until Send is tapped. */
static int continuous_cfg(void) {
	char p[700], v[8];
	cfg_path(p, sizeof(p), "butler.conf");
	return cfg_get(p, "continuous", v, sizeof(v)) && !strcmp(v, "1");
}
static void continuous_save(int on) {
	char p[700];
	cfg_path(p, sizeof(p), "butler.conf");
	cfg_set(p, "continuous", on ? "1" : "0");
	logm("butler: continuous %s", on ? "on" : "off");
}
static void cap_timer_start(void) {
	if (cap_start_ms <= 0) cap_start_ms = now_ms();
}
static void cap_timer_pause(void) {
	if (cap_start_ms > 0) {
		double dt = (now_ms() - cap_start_ms) / 1000.0;
		if (dt > 0) cap_acc_s += dt;
		cap_start_ms = 0;
	}
}
static void cap_timer_reset(void) {
	cap_acc_s = 0, cap_start_ms = 0, cap_shown_bucket = -1;
}
static double cap_elapsed_s(void) {
	double s = cap_acc_s;
	if (cap_start_ms > 0) {
		double dt = (now_ms() - cap_start_ms) / 1000.0;
		if (dt > 0) s += dt;
	}
	return s;
}
/* Tool calls from the model (`ID NAME JSON`), answered with call_tool_result (tools live in agenttools.c):
 *   web, views, read_calendar: run in a child (`rossini agent-tool`); rendered views are appended as inline pictures;
 *   add_todo, add_event, change_todo: not applied immediately — a card is shown and waits for verbal approval.
 *     heard() requires the explicit word "approved" (without negation) to apply it, or "cancel" to drop it; anything
 *     else leaves it pending, and a new call replaces it;
 *   answer_note: reports whether the pending action was approved, cancelled, or is still waiting. */
static AgentNote pend;
static int pn, pn_line = -1;   /* pn: 0 nothing waits, 1 it waits, 2 done on "approved", 3 cancelled */
static char pn_heard[200];
static void note_drop(void) {   /* its card off the screen */
	if (pn_line >= 0 && pn_line < nlines && who[pn_line] == 2) {
		free(lines[pn_line]);
		memmove(lines + pn_line, lines + pn_line + 1, (size_t)(nlines - pn_line - 1) * sizeof(char *));
		memmove(who + pn_line, who + pn_line + 1, (size_t)(nlines - pn_line - 1) * sizeof(int));
		nlines--;
	}
	pn_line = -1;
}
static void heard(const char *v) {
	if (pn != 1) return;
	char w[420] = " ";
	size_t n = 1;
	snprintf(pn_heard, sizeof(pn_heard), "%s", v);
	for (const char *c = v; *c && n < sizeof(w) - 2; c++) w[n++] = isalpha((unsigned char)*c) ? (char)tolower((unsigned char)*c) : ' ';
	w[n++] = ' ', w[n] = 0;
	int no = strstr(w, " not ") || strstr(w, " don ") || strstr(w, " dont ") || strstr(w, " never ") || strstr(w, " no ");
	if (!no && (strstr(w, " approved ") || strstr(w, " approve "))) {
		logm("butler: heard “approved”: %s", pend.what);
		agent_note_do(&pend);
		pn = 2, pn_line = -1;
	} else if (strstr(w, " cancel ")) {
		logm("butler: heard “cancel”: %s dropped", pend.what);
		free(pend.inbox), pend.inbox = NULL;
		note_drop();
		pn = 3;
	}
}
typedef struct { char id[64], name[32]; char *view; } ToolJob;
static void tool_done(int status, const char *out, void *ctx) {
	ToolJob *j = ctx;
	(void)status;
	if (tool_pending > 0 && --tool_pending == 0) tool_icon[0] = tool_chip[0] = 0;
	if (call != C_OFF && call != C_ENDING) {
		char url[80];
		if (j->view && out && !strncmp(out, "Shown", 5) && agent_view_url(j->view, url, sizeof(url))) line_add(3, url);
		if (out && strlen(out) > 7300) {   /* (a call's result line holds ~7.5 kB: a long one cut where it says so) */
			static char cut[7500];
			snprintf(cut, sizeof(cut), "%.7100s\n[Cut here: the rest didn't fit. Read less at once (offset and limit) or search.]", out);
			call_tool_result(j->id, cut);
		} else call_tool_result(j->id, out && *out ? out : "That couldn't be done.");
		if (top() == &agent_call_screen) redraw(RD_FAST);
	}
	free(j->view), free(j);
}
static void tool_do(const char *l) {
	char id[64] = "", name[32] = "", res[1100];
	int k = 0;
	if (sscanf(l, "%63s %31s %n", id, name, &k) < 2 || !k) return;
	const char *js = l + k;
	logm("butler: tool %s %.200s", name, js);
	if (!strcmp(name, "answer_note")) {
		if (pn == 2) snprintf(res, sizeof(res), "%s", pend.done), pn = 0;
		else if (pn == 3) snprintf(res, sizeof(res), "Cancelled: nothing of theirs was changed."), pn = 0;
		else if (pn == 1)
			snprintf(res, sizeof(res), "Not done. The user's last words were heard as “%.150s”: only the word “approved” does it, and "
				 "“cancel that” drops it. If they asked for a change, call the tool again with it changed; if they moved on, "
				 "carry on with the conversation.", pn_heard);
		else snprintf(res, sizeof(res), "Nothing is waiting for the user's word.");
		call_tool_result(id, res);
		return;
	}
	if (!strcmp(name, "add_todo") || !strcmp(name, "add_event") || !strcmp(name, "change_todo")) {
		AgentNote n;
		if (!agent_note(name, js, &n)) {
			snprintf(res, sizeof(res), "Not done: %s.", n.head);
			call_tool_result(id, res);
			return;
		}
		if (pn == 1) note_drop();   /* (written again, changed: the new one takes its place) */
		free(pend.inbox);
		pend = n, pn = 1, pn_heard[0] = 0;
		line_add(2, n.card);
		pn_line = nlines - 1;
		snprintf(res, sizeof(res), "NOT done yet: %s is on the user's screen. Ask them in one short sentence to say “approved” (only that word "
			 "does it). After they answer, call answer_note.", n.what);
		call_tool_result(id, res);
		return;
	}
	int book_tool = call_book() && (!strcmp(name, "ls") || !strcmp(name, "read") || !strcmp(name, "grep") || !strcmp(name, "search"));
	if (book_tool) {   /* book tools: run as `rossini book-tool DIR NAME ARGS` */
		ToolJob *j = calloc(1, sizeof(*j));
		size_t jl = strlen(js) * 4 + 16;
		char *qj = malloc(jl), *cmd = malloc(jl + 2400), qs[900], qd[1500];
		if (!j || !qj || !cmd) { free(j), free(qj), free(cmd); call_tool_result(id, "That couldn't be done."); return; }
		snprintf(j->id, sizeof(j->id), "%s", id), snprintf(j->name, sizeof(j->name), "%s", name);
		sh_quote(qs, sizeof(qs), self_exe), sh_quote(qd, sizeof(qd), call_book()), sh_quote(qj, jl, js);
		snprintf(cmd, jl + 2400, "exec %s book-tool %s %s %s 2>/dev/null", qs, qd, name, qj);
		tool_pending++;
		snprintf(tool_icon, sizeof(tool_icon), "%s", name);
		book_tool_chip(name, js, tool_chip, sizeof(tool_chip));
		if (top() == &agent_call_screen) redraw(RD_FAST);
		spawn(cmd, tool_done, j);
		free(qj), free(cmd);
		return;
	}
	if (!agent_tool_is(name)) {
		snprintf(res, sizeof(res), "There is no tool %s.", name);
		call_tool_result(id, res);
		return;
	}
	ToolJob *j = calloc(1, sizeof(*j));
	size_t jl = strlen(js) * 4 + 16;
	char *qj = malloc(jl), *cmd = malloc(jl + 2400), qs[900], qm[900], marks[700];
	if (!j || !qj || !cmd) { free(j), free(qj), free(cmd); call_tool_result(id, "That couldn't be done."); return; }
	snprintf(j->id, sizeof(j->id), "%s", id), snprintf(j->name, sizeof(j->name), "%s", name);
	if (!strcmp(name, "show")) {
		static jtok t[16];
		int vk = json_parse(js, strlen(js), t, 16) > 0 && t[0].type == J_OBJ ? json_get(js, t, 0, "view") : -1;
		if (vk >= 0) j->view = json_strdup(js, t, vk);
	}
	snprintf(marks, sizeof(marks), "%s/chats/.voice-skills", cs_home);
	sh_quote(qs, sizeof(qs), self_exe), sh_quote(qm, sizeof(qm), marks), sh_quote(qj, jl, js);
	snprintf(cmd, jl + 2400, "exec %s agent-tool %s %s %s 2>/dev/null", qs, name, qj, qm);
	tool_pending++;
	snprintf(tool_icon, sizeof(tool_icon), "%s", agent_tool_icon(name));
	agent_tool_chip(name, js, tool_chip, sizeof(tool_chip));
	if (top() == &agent_call_screen) redraw(RD_FAST);
	spawn(cmd, tool_done, j);   /* (tool_done comes even if it couldn't start) */
	free(qj), free(cmd);
}
static void back_to_chat(void);
static void on_call(const char *what, const char *v, void *ctx) {
	(void)ctx;
	if (!strcmp(what, "wave")) {   /* (what the mic hears: the glyph's row alone, nothing else drawn) */
		vglyph_wave(&vg, v);
		if (call != C_OFF && call != C_ENDING && (holding || continuous) && top() == &agent_call_screen) vglyph_frame(&vg, 1);
		return;
	}
	if (!strcmp(what, "state")) {
		call = !strcmp(v, "listening") ? C_LISTENING : !strcmp(v, "hearing") ? C_HEARING : !strcmp(v, "thinking") ? C_THINKING : C_SPEAKING;
		if (call == C_THINKING) {
			cap_timer_reset();
			send_pending = 0, draft_open = 0, pieces_out = 0, live_partial[0] = 0, bt_follow = 1;
		} else if (call == C_HEARING) {
			cap_timer_start();
			send_pending = 0, tool_icon[0] = tool_chip[0] = 0, bt_follow = 1;
		} else if (call == C_SPEAKING) {
			cap_timer_pause();
			send_pending = 0, tool_icon[0] = tool_chip[0] = 0, live_partial[0] = 0;
		} else if (call == C_LISTENING) {
			if (!pieces_out) tool_icon[0] = tool_chip[0] = 0;
			if (continuous && !holding && !send_pending) {
				/* Hands-free Continuous mode: immediately re-arm mic streaming without VAD pause cutoffs. */
				call_talk();
				cap_timer_start();
			} else if (!holding) {
				cap_timer_pause();
			}
		}
	} else if (!strcmp(what, "holding")) {
		pieces_out = atoi(v);
	} else if (!strcmp(what, "partial")) {
		drop_placeholder();
		snprintf(live_partial, sizeof(live_partial), "%s", v);
		bt_follow = 1;
	} else if (!strcmp(what, "wav_done")) {
		bt_playing[0] = 0;
	} else if (!strcmp(what, "saved_wav")) {
		char base[96] = "";
		int secs = 1;
		sscanf(v, "%95s %d", base, &secs);
		if (secs < 1) secs = 1;
		if (base[0]) {
			if (call != C_OFF && call != C_ENDING) call_clips_add(base);
			drop_placeholder();
			int dup = 0;
			size_t bl = strlen(base);
			for (int i = 0; i < nlines; i++)
				if (who[i] == 4 && !strncmp(lines[i], base, bl) && (lines[i][bl] == '\t' || !lines[i][bl])) { dup = 1; break; }
			if (!dup) {
				char entry[128];
				snprintf(entry, sizeof(entry), "%s\t%d", base, secs);
				line_add(4, entry);
			}
			send_pending = 0, live_partial[0] = 0, bt_follow = 1;
		}
	} else if (!strcmp(what, "saved_ok")) {
		char base[96] = "";
		const char *sp = strchr(v, ' ');
		if (sp) snprintf(base, sizeof(base), "%.*s", (int)(sp - v < 95 ? sp - v : 95), v);
		else snprintf(base, sizeof(base), "%s", v);
		const char *said = sp ? sp + 1 : "";
		if (base[0]) {
			call_clips_drop(base);
			if (!strcmp(bt_playing, base)) bt_playing[0] = 0;
			size_t bl = strlen(base);
			for (int i = 0; i < nlines; i++) {
				if (who[i] == 4 && !strncmp(lines[i], base, bl) && (lines[i][bl] == '\t' || !lines[i][bl])) {
					free(lines[i]);
					lines[i] = strdup(said[0] ? said : "(no words heard)");
					who[i] = said[0] ? 0 : 6;
					if (said[0]) {
						draft_open = 1;
						resolved_wav_set(said);
					}
					said_save();
					break;
				}
			}
			bt_follow = 1;
		}
	} else if (!strcmp(what, "saved_giveup")) {
		call_clips_drop(v);
		return;
	} else if (!strcmp(what, "saved")) {
		int c = 0, s = 0;
		sscanf(v, "%d %d", &c, &s);
		saved_cnt = c, saved_secs = s;
		if (saved_cnt > 0) send_pending = 0;
	} else if (!strcmp(what, "heard+") || !strcmp(what, "heard")) {   /* (written out phrase kept for Send) */
		drop_placeholder();
		if (pieces_out > 0) pieces_out--;
		live_partial[0] = 0;
		if (resolved_wav_txt && !strcmp(resolved_wav_txt, v)) {
			resolved_wav_set(NULL);
			heard(v);
		} else {
			resolved_wav_set(NULL);
			if (draft_open && nlines && who[nlines - 1] == 0) said_more(nlines - 1, v), said_save();
			else line_add(0, v), draft_open = 1;
			bt_follow = 1;
			logm("butler: %s: %.120s", !strcmp(what, "heard+") ? "held+" : "held", v);
			heard(v);
		}
	} else if (!strcmp(what, "you") || !strcmp(what, "typed")) {
		drop_placeholder();
		live_partial[0] = 0;
		draft_open = 0, bt_follow = 1;
		if (!strcmp(what, "typed") && nlines && who[nlines - 1] == 5 && !strcmp(lines[nlines - 1], v)) {
			who[nlines - 1] = 0;
			said_save();
		} else {
			line_add(0, v);
		}
		logm("butler: you: %.120s", v);
		heard(v);
	} else if (!strcmp(what, "agent")) {
		send_pending = 0, tool_icon[0] = tool_chip[0] = 0;
		line_add(1, v);   /* (a sentence as it starts to be said: shown then, not at the turn's end) */
	} else if (!strcmp(what, "cut")) {
		tool_icon[0] = tool_chip[0] = 0;
		if (nlines && who[nlines - 1] == 1) {
			size_t ln = strlen(lines[nlines - 1]);
			if (ln < 3 || memcmp(lines[nlines - 1] + ln - 3, "\xe2\x80\xa6", 3) != 0)
				said_more(nlines - 1, "…"), said_save();
		}
		return;
	} else if (!strcmp(what, "err")) snprintf(note, sizeof(note), "%s", v), send_pending = 0;
	else if (!strcmp(what, "unheard")) {
		if (pieces_out > 0) pieces_out--;
		if (!draft_open && pieces_out <= 0) {
			send_pending = 0;
			if (!live_partial[0]) {
				drop_placeholder();
				line_add(6, "(no words heard)");
				bt_follow = 1;
			}
		}
	}
	else if (!strcmp(what, "tool")) tool_do(v);
	else if (!strcmp(what, "ending")) { call = C_ENDING; cap_timer_pause(); return; }
	else if (!strcmp(what, "ended")) {   /* (the glyph's two-level frames leave their traces: one flash takes them) */
		cap_timer_reset();
		if (deleting_chat) {
			deleting_chat = 0;
			call = C_OFF, pn = 0, pn_line = -1, holding = pieces_out = draft_open = send_pending = tool_pending = 0, bt_follow = 1, bt_off = 0;
			live_partial[0] = 0, saved_cnt = saved_secs = 0, tool_icon[0] = tool_chip[0] = 0;
			call_clips_clear();
			resolved_wav_set(NULL);
			return;
		}
		if (live_partial[0] && note[0]) {
			char clean_p[4000];
			const char *tb = strchr(live_partial, '\t');
			if (tb) {
				size_t ll = (size_t)(tb - live_partial);
				if (ll > 0 && tb[1]) snprintf(clean_p, sizeof(clean_p), "%.*s %s", (int)ll, live_partial, tb + 1);
				else if (ll > 0) snprintf(clean_p, sizeof(clean_p), "%.*s", (int)ll, live_partial);
				else snprintf(clean_p, sizeof(clean_p), "%s", tb + 1);
			} else {
				snprintf(clean_p, sizeof(clean_p), "%s", live_partial);
			}
			if (clean_p[0]) {
				if (draft_open && nlines && who[nlines - 1] == 0) said_more(nlines - 1, clean_p), said_save();
				else line_add(0, clean_p);
			}
		}
		call = C_OFF, pn = 0, pn_line = -1, holding = pieces_out = draft_open = send_pending = tool_pending = 0, bt_follow = 1, bt_off = 0;
		live_partial[0] = 0, saved_cnt = saved_secs = 0;
		call_clips_clear();
		resolved_wav_set(NULL);
		tool_icon[0] = tool_chip[0] = 0;
		/* return to the chat screen with its input box under the transcript; stay here if an error ended the call */
		if (top() == &agent_call_screen && !note[0]) back_to_chat();
		if (top() == &agent_call_screen) redraw(RD_FLASH);
		return;
	}
	if (top() == &agent_call_screen) redraw(RD_FAST);
}
static void start_as(const char *first) {
	char v[64], why[160], marks[700];
	static char *prompt, *tools;
	char *mlabel = call_mode;
	int sets = tool_sets(), tl = sets != 0;
	char *mode = mode_body(call_mode, sizeof(call_mode));
	char *ab = tl ? agent_tools_prompt_for(1, sets) : NULL;   /* (the abilities, a line each: agenttools.c) */
	char *dirs[VMAX];
	for (int i = 0; i < nv; i++) dirs[i] = vdir[i];
	char *about = nv ? llm_voice_context(dirs, nv) : NULL;   /* (a book's chapters; papers' and articles' texts) */
	if (resumed && nlines) {   /* (picked up again: what was said before, its last 12 kB, after the rest) */
		size_t cap = 14000, k = 0;
		char *ear = malloc(cap);
		int from = nlines;
		for (size_t got = 0; from > 0 && got < 12000; from--) got += strlen(lines[from - 1]) + 8;
		if (ear) {
			k += (size_t)snprintf(ear, cap, "This call picks up an earlier conversation with the user (spoken, or typed). It went:\n");
			for (int i = from; i < nlines && k < cap - 16; i++)
				if (who[i] < 3) k += (size_t)snprintf(ear + k, cap - k, "%s: %s\n", who[i] ? "You" : "User", lines[i]);
			if (k < cap - 80) snprintf(ear + k, cap - k, "Carry on from there: don't repeat it back, and greet them only briefly.");
			size_t al = about ? strlen(about) : 0;
			char *both = malloc(al + strlen(ear) + 4);
			if (both) sprintf(both, "%s%s%s", about ? about : "", about ? "\n\n" : "", ear), free(about), about = both;
			free(ear);
		}
	}
	voice_get(v, sizeof(v));
	free(prompt), free(tools);
	const char *who = model_studio() ? WHO_STUDIO : WHO;
	char mid[64];
	model_id(mid, sizeof(mid));
	size_t pl = strlen(who) + strlen(ASSIST) + (ab ? strlen(ab) : 0) + (mode ? strlen(mode) : 0) + (about ? strlen(about) : 0) + 16;
	prompt = malloc(pl);
	if (prompt) snprintf(prompt, pl, "%s%s%s%s%s%s%s%s", who, ASSIST, ab ? "\n\n" : "", ab ? ab : "",
			     mode ? "\n\n" : "", mode ? mode : "", about ? "\n\n" : "", about ? about : "");
	free(mode);
	free(ab), free(about);
	/* the tools: the Agent's sets chosen and the book's (a book is there: always, they are how it is read) */
	char *bt = call_book() ? llm_book_tools_claude() : NULL;
	char *at = agent_tools_json(sets, 1, 1);   /* ("[…]": the sets chosen, a call's) */
	size_t tn = (at ? strlen(at) : 0) + (bt ? strlen(bt) : 0) + 8;
	tools = at || (bt && bt[0]) ? malloc(tn) : NULL;
	if (tools) {
		if (at && bt && bt[0]) snprintf(tools, tn, "%.*s,%s]", (int)strlen(at) - 1, at, bt);
		else if (at) snprintf(tools, tn, "%s", at);
		else snprintf(tools, tn, "[%s]", bt);
	}
	free(at);
	free(bt);
	snprintf(marks, sizeof(marks), "%s/chats/.voice-skills", cs_home);
	write_file(marks, "");   /* (the skills given in this call: none yet) */
	pn = 0, pn_line = -1;
	continuous = continuous_cfg();
	cap_timer_reset();
	char sdir[640];
	snprintf(sdir, sizeof(sdir), "%s/chats/audio", cs_home);
	mkdir(sdir, 0755);
	CallOpts o = {.owner = "Voice mode", .model = mid, .ptt = 1, .voice = v, .speed = speed_x(), .prompt = prompt,
		      .tools = tools, .can_end = 1, .first = first, .wave = 1, .long_replies = long_replies(), .save_dir = sdir};
	vglyph_reset(&vg, 0);
	if (!call_start(&o, on_call, NULL, why, sizeof(why))) { snprintf(note, sizeof(note), "%s", why); return; }
	call_continuous(continuous);
	call = C_STARTING, note[0] = 0, holding = pieces_out = draft_open = tool_pending = 0;
	send_pending = (first && first[0]) ? 1 : 0;   /* (a seeded first turn: don't cut in with Continuous `talk` on startup `listening`) */
	live_partial[0] = 0, saved_cnt = saved_secs = 0;
	call_clips_clear();
	resolved_wav_set(NULL);
	tool_icon[0] = tool_chip[0] = 0;
	if (!resumed) said_clear();   /* (a call: a new chat; one picked up again goes on in its own) */
	resumed = 0;
	call_nv = nv;
	if (nv || mlabel[0]) logm("butler: the call is about %d item%s%s%s", nv, nv == 1 ? "" : "s", mlabel[0] ? ", mode " : "", mlabel);
}
static void start(void) { start_as(NULL); }
static void hang_up(void) {
	if (call == C_OFF) return;
	call_end();   /* ("ending", then "ended": on_call) */
}
/* (agent.h) open the call screen and start a new call with no attached content */
void agent_call_open(void) {
	if (top() != &agent_call_screen) push(&agent_call_screen);
	if (call == C_OFF) talk_set[0] = 0, start();
	redraw(RD_FAST);
}
/* (agent.h; wired to agent_voice_resume) resume filed chat chats/NAME (with its .book and .set) as a live call,
 * loading its transcript and continuing in the same file */
void agent_call_resume(const char *name) {
	char p[700], b[VMAX * 1000 + 100];
	if (call != C_OFF) { if (top() != &agent_call_screen) push(&agent_call_screen); return; }
	if (top() != &agent_call_screen) push(&agent_call_screen);   /* (its enter: about nothing, nothing said) */
	snprintf(p, sizeof(p), "%s/chats/%s", cs_home, name);
	snprintf(chat, sizeof(chat), "%s", name);
	char *all = malloc(4 << 20);
	if (all && read_file(p, all, 4 << 20) <= 0) all[0] = 0;
	loading = 1;
	for (char *l = all; l && *l;) {   /* {"role":…,"content":…} a line */
		char *e = strchr(l, '\n');
		if (e) *e = 0;
		static jtok t[64];
		int nt = json_parse(l, strlen(l), t, 64), r = nt > 0 ? json_get(l, t, 0, "role") : -1, c = nt > 0 ? json_get(l, t, 0, "content") : -1;
		int pend = r >= 0 && json_eq(l, t, r, "user") ? json_get(l, t, 0, "pending") : -1;
		int aud = r >= 0 && json_eq(l, t, r, "user") ? json_get(l, t, 0, "audio") : -1;
		int uns = r >= 0 && json_eq(l, t, r, "user") ? json_get(l, t, 0, "unsent") : -1;
		if (pend >= 0 && json_int(l, t, pend) && aud >= 0 && t[aud].type == J_STR) {
			char base[96] = "", entry[128];
			json_str(l, t, aud, base, sizeof(base));
			int sc = json_get(l, t, 0, "secs"), secs = sc >= 0 ? (int)json_int(l, t, sc) : 1;
			if (secs < 1) secs = 1;
			if (base[0]) { snprintf(entry, sizeof(entry), "%s\t%d", base, secs); line_add(4, entry); }
		} else if (r >= 0 && c >= 0 && t[c].type == J_STR) {
			char *txt = json_strdup(l, t, c);
			if (txt && *txt) {
				if (json_eq(l, t, r, "assistant") && !strncmp(txt, "![view](https://view.slate/", 27)) {
					char u[120];
					size_t ul = strcspn(txt + 8, ")");
					if (ul > 0 && ul < sizeof(u)) {
						memcpy(u, txt + 8, ul), u[ul] = 0;
						line_add(3, u);
					}
				} else if (json_eq(l, t, r, "assistant") && !strncmp(txt, "https://view.slate/", 19)) {
					line_add(3, txt);
				} else if (json_eq(l, t, r, "user") && !strcmp(txt, "(no words heard)")) {
					;   /* skip legacy placeholder bubbles on resume */
				} else {
					line_add(json_eq(l, t, r, "assistant") ? 1 : (uns >= 0 && json_int(l, t, uns) ? 5 : 0), txt);
				}
			}
			free(txt);
		}
		l = e ? e + 1 : NULL;
	}
	free(all);
	loading = 0;
	snprintf(p, sizeof(p), "%s/chats/%.*s.book", cs_home, (int)(strlen(name) > 6 ? strlen(name) - 6 : strlen(name)), name);
	if (read_file(p, b, sizeof(b)) > 0)   /* (what it is about: "DIR TAB TITLE" a line) */
		for (char *l = b; *l;) {
			char *e = strchr(l, '\n'), *tb = strchr(l, '\t');
			if (e) *e = 0;
			if (tb && tb != l) { *tb = 0; voice_add(l, tb + 1); }
			l = e ? e + 1 : l + strlen(l);
		}
	snprintf(talk_set, sizeof(talk_set), "%s/chats/%.*s.set", cs_home, (int)(strlen(name) > 6 ? strlen(name) - 6 : strlen(name)), name);
	if (!exists(talk_set)) talk_set[0] = 0;   /* (a chat that began as a call: the settings of now) */
	resumed = nlines > 0;
	call_nv = nv;
	logm("butler: %s talked on (%d lines, about %d)", name, nlines, nv);
	start();
	redraw(RD_FAST);
}
/* (agent.h; wired to agent_voice_new) start a call for a new chat with its attached items (DIRS, TITLES) and current
 * config/ settings */
void agent_call_new(const char *const *dirs, const char *const *titles, int n) {
	if (call != C_OFF) { if (top() != &agent_call_screen) push(&agent_call_screen); return; }
	if (top() != &agent_call_screen) push(&agent_call_screen);
	for (int i = 0; i < n; i++) { const char *why = voice_add(dirs[i], titles[i]); if (why) logm("butler: %s: %s", titles[i], why); }
	talk_set[0] = 0;
	start();
	redraw(RD_FAST);
}
void agent_call_open_about(const char *dir, const char *title) {   /* (agent.h; e.g. Journal's Share with Agent › Voice: a new
	chat about the item, started as a call) */
	agent_article_new(dir, title);
	agent_call_new(&dir, &title, 1);
}
int agent_call_ptt_button(void) {   /* (agent.h) headset Play button during voice call: toggles between talk and send */
	if (call == C_OFF || call == C_ENDING || call == C_STARTING) return 0;
	if (call == C_HEARING) send_pending = 1, bt_follow = 1, call_send();
	else call_talk();
	logm("butler: the headset's Play: %s", call == C_HEARING ? "send" : "talk");
	if (top() == &agent_call_screen) redraw(RD_FAST);
	return 1;
}
int agent_call_capturing(void) {
	return top() == &agent_call_screen && call != C_OFF && call != C_ENDING && (holding || continuous);
}
void agent_call_power_stop(void) {
	if (top() != &agent_call_screen || call == C_OFF || call == C_ENDING) return;
	if (!holding && !continuous) return;
	holding = 0, hold_rel_pending = 0;
	continuous = 0;
	call_continuous(0);
	cap_timer_pause();
	if (call == C_HEARING) {
		call_pause();
		if (!pieces_out) pieces_out = 1;
	}
	vglyph_reset(&vg, 0);
	logm("butler: stopped capture via power button");
	redraw(RD_FAST);
}
/* (agent.h) open the call screen and start a call with TEXT as the first spoken turn; returns 0 if locked, busy,
 * offline, or no call-capable headset is connected */
int agent_call_with(const char *text) {
	if (lock_showing() || call_busy() || !call_cmd || !wifi_online() || !headset_stack()) return 0;
	if (top() != &agent_call_screen) push(&agent_call_screen);
	start_as(text);
	if (call == C_OFF) return 0;
	logm("butler: the call begins with what was handed (%zu characters)", strlen(text));
	redraw(RD_FAST);
	return 1;
}

void ag_call_audio_synced(const char *chat_name, const char *base, const char *text) {
	if (!base || !base[0]) return;
	if (chat[0] && chat_name && strcmp(chat, chat_name) && strcmp(chat_name, "current.jsonl")) return;
	size_t bl = strlen(base);
	int hit = 0;
	for (int i = 0; i < nlines; i++) {
		if (who[i] == 4 && !strncmp(lines[i], base, bl) && (lines[i][bl] == '\t' || !lines[i][bl])) {
			if (!strcmp(bt_playing, base)) bt_playing[0] = 0;
			free(lines[i]);
			lines[i] = strdup((text && text[0]) ? text : "(no words heard)");
			who[i] = (text && text[0]) ? 5 : 6;
			hit = 1;
		}
	}
	if (hit && top() == &agent_call_screen) redraw(RD_FAST);
}
void ag_call_online_changed(void) {
	if (wifi_online()) {
		if (call != C_OFF && call != C_ENDING) call_retry();
		agent_sync_pending();
	}
	if (top() == &agent_call_screen) redraw(RD_FAST);
}
/* ---- the screen ------------------------------------------------------------------------------------------------------------ */
enum { HOT_CALL = 1, HOT_VOICE, HOT_DELETE, HOT_VIEW_EXPAND, HOT_VIEW_CLOSE, HOT_VIEW_PREV, HOT_VIEW_NEXT, HOT_VIEW_SHOW_ALL, HOT_SAVED_RETRY, HOT_PTT = 50, HOT_SEND, HOT_GLYPH_INT, HOT_VIEW_ROW0 = 120, HOT_AUD_PLAY0 = 200, HOT_AUD_BODY0 = 260 };
static void icon_phone(double cx, double cy, double s, int g) {   /* a handset: the arc and its two ends */
	arc(cx, cy, s * 0.42, s * 0.16, 200, 340, g);
	disc(cx - s * 0.40, cy - s * 0.12, s * 0.13, g);
	disc(cx + s * 0.40, cy - s * 0.12, s * 0.13, g);
}
void icon_agent_call(double cx, double cy, double s, int g) {   /* (agent.h) its tile: a bow tie */
	double xy[] = {cx - s * 0.36, cy - s * 0.20, cx, cy, cx - s * 0.36, cy + s * 0.20};
	polygon(xy, 3, g);
	double xy2[] = {cx + s * 0.36, cy - s * 0.20, cx, cy, cx + s * 0.36, cy + s * 0.20};
	polygon(xy2, 3, g);
	disc(cx, cy, s * 0.08, g);
}
/* transcript layout metrics (user words in a dotted bubble on the right, agent words on the left) */
#define DOCK_BOT  (DH - 18.0)
#define DOCK_R2_H 112.0
#define DOCK_R2_Y (DOCK_BOT - DOCK_R2_H)
#define DOCK_GAP  10.0
#define DOCK_R1_H 46.0
#define DOCK_R1_Y (DOCK_R2_Y - DOCK_GAP - DOCK_R1_H)
#define DOCK_TOP  (DOCK_R1_Y - 8.0)
#define DOCK_A_L  464.0
#define DOCK_A_R  218.0
#define DOCK_C_L  524.0
#define DOCK_C_R  158.0
#define DOCK_BGAP 16.0
#define LINE_PT 9.0   /* matches the chat transcript size (T_PT) */
#define BUB_PX 16.0
#define BUB_PY 10.0
#define TAIL_H 16.0
#define CARD_H 190.0
static double said_h(int i, double w) {   /* line I's height as drawn (a bubble's with its tail), and the gap after it */
	if (who[i] == 2) return CARD_H + 24;
	if (who[i] == 3) return agent_view_file(lines[i], &(int){0}, &(int){0}) ? 64 : 0;
	if (who[i] == 4) return 84.0 + TAIL_H + 18;
	int is_user = who[i] == 0 || who[i] == 5 || who[i] == 6;
	double tw = is_user ? w * 0.92 - 2 * BUB_PX : w;
	double h = text_lines(SANS, LINE_PT, tw, lines[i]) * line_h(SANS, LINE_PT);
	return (is_user ? h + 2 * BUB_PY + TAIL_H : h) + 18;
}
/* Tool approval card: a to-do is drawn as a sticky note in marker font with a folded corner; a calendar event is drawn
 * as an invitation with a torn-off calendar leaf (month band and day) beside the script title and time. */
static void tool_card(const char *c, double y, double w) {
	char k[16] = "", t[300] = "", a[40] = "", b[16] = "";
	sscanf(c, "%15[^\t]\t%299[^\t]\t%39[^\t]\t%15[^\t]", k, t, a, b);
	if (!strcmp(k, "todo")) {
		double nw = w * 0.66, x = MARGIN + 6, f = 34;
		round_rect(x + 6, y + 8, nw, CARD_H, 6, LIGHT);   /* (its shadow) */
		double xy[] = {x, y, x + nw, y, x + nw, y + CARD_H - f, x + nw - f, y + CARD_H, x, y + CARD_H};
		polygon(xy, 5, PALE);
		double fx[] = {x + nw, y + CARD_H - f, x + nw - f, y + CARD_H - f, x + nw - f, y + CARD_H};
		polygon(fx, 3, LIGHT);   /* (the corner turned up) */
		line(x, y, x + nw, y, 2, GRAY), line(x, y, x, y + CARD_H, 2, GRAY), line(x, y + CARD_H, x + nw - f, y + CARD_H, 2, GRAY);
		line(x + nw, y, x + nw, y + CARD_H - f, 2, GRAY), line(x + nw, y + CARD_H - f, x + nw - f, y + CARD_H, 2, GRAY);
		text(SEMI, 8, x + 20, y + 12, DARK, "TO-DO");
		text_wrap(MARKER, 12, x + 20, y + 44, nw - 40, 2, 0, LEFT, BLACK, t);
		if (a[0]) {
			char when[64] = "";
			int yy, mo, dd, hh = -1, mm = 0;
			if (sscanf(a, "%d-%d-%d %d:%d", &yy, &mo, &dd, &hh, &mm) >= 3) {
				struct tm tmv = {.tm_year = yy - 1900, .tm_mon = mo - 1, .tm_mday = dd, .tm_hour = 12};
				mktime(&tmv);
				strftime(when, sizeof(when), "%a %b ", &tmv);
				snprintf(when + strlen(when), sizeof(when) - strlen(when), "%d", dd);
				if (hh >= 0) snprintf(when + strlen(when), sizeof(when) - strlen(when), ", %d:%02d %s", hh % 12 ? hh % 12 : 12, mm, hh < 12 ? "AM" : "PM");
			}
			text(MARKER, 9, x + 20, y + CARD_H - 50, DARK, when[0] ? when : a);
		}
		return;
	}
	double x = MARGIN + 6, cw = w - 12;
	round_rect(x + 6, y + 8, cw, CARD_H, 10, LIGHT);
	round_rect(x, y, cw, CARD_H, 10, WHITE);
	round_frame(x, y, cw, CARD_H, 10, 2.5, BLACK);
	round_frame(x + 8, y + 8, cw - 16, CARD_H - 16, 6, 1, GRAY);   /* (an invitation's inner rule) */
	int yy = 0, mo = 1, dd = 1;
	sscanf(a, "%d-%d-%d", &yy, &mo, &dd);
	static const char *const MON[12] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
	double lx = x + 26, lw = 120, ly = y + 26;
	round_rect(lx, ly, lw, CARD_H - 52, 8, WHITE);
	round_frame(lx, ly, lw, CARD_H - 52, 8, 2, BLACK);
	round_rect(lx, ly, lw, 40, 8, BLACK), fill_rect(lx, ly + 30, lw, 10, BLACK);
	text_box(BOLD, 9, lx, ly, lw, 40, CENTRE, WHITE, MON[mo >= 1 && mo <= 12 ? mo - 1 : 0]);
	char dn[8];
	snprintf(dn, sizeof(dn), "%d", dd);
	text_box(BOLD, 24, lx, ly + 40, lw, CARD_H - 52 - 40, CENTRE, BLACK, dn);
	double tx = lx + lw + 26, tw = x + cw - 26 - tx;
	text_wrap(SCRIPT, 15, tx, y + 26, tw, 2, 0, LEFT, BLACK, t);
	char when[64] = "";
	int hh, mm;
	if (sscanf(b, "%d:%d", &hh, &mm) == 2) snprintf(when, sizeof(when), "%d:%02d %s · tap Save to add", hh % 12 ? hh % 12 : 12, mm, hh < 12 ? "AM" : "PM");
	else snprintf(when, sizeof(when), "All day · tap Save to add");
	text(SANS, 9, tx, y + CARD_H - 56, DARK, when);
}
static int dpx(double v) { return px(v); }   /* (bt_draw has a px of its own) */
void agent_call_note_card(const char *card, double y, double w) { tool_card(card, y, w); }   /* (agenttools.h: the chat's approval card draws it too) */
/* Header voice & speed button (speaking head + ▾), opening agent_voice_card(); speed and voice changes apply live
 * from the next sentence (samples play over the active SCO link). */
#define VB_S 60.0
#define VB_CARET 44.0
static void voice_button(double x) {
	double y = (HEADER_H - VB_S) / 2 - 1, cx = x + VB_S + VB_CARET / 2 - 2, cy = y + VB_S / 2 + 3;
	round_rect(x, y, VB_S + VB_CARET, VB_S, 16, BLACK);
	line(x + VB_S, y + 14, x + VB_S, y + VB_S - 14, 1.5, GRAY);
	double tri[] = {cx - 9, cy - 5, cx + 9, cy - 5, cx, cy + 6};   /* (the chat's ▾) */
	polygon(tri, 3, WHITE);
	icon_speaking_head(x + VB_S / 2, y + VB_S / 2, VB_S * 0.66, WHITE);
	hot(HOT_VOICE, x, y, VB_S + VB_CARET, VB_S, 16);
}
static double vb_x;   /* (where it was drawn: the card points at it) */
static void voice_changed(void) {
	if (call != C_OFF && call != C_ENDING) call_speed(speed_x());
	logm("butler: the voice %s at %g\xc3\x97", readaloud_voice(), speed_x());
}
/* Call screen layout: header with ‹ End and voice ▾, scrollable transcript in the middle, and footer with status,
 * Push-to-talk toggle, and the voice glyph (which becomes a hold-to-talk button beside Send in PTT mode). When not in
 * a call (e.g. failed to start), shows the error note and a Call button to retry. */
/* Wrap and optionally draw confirmed LOCKED text (BLACK) flowing inline into provisional TAIL text (GRAY).
 * Returns exact line count. */
static int live_wrap_draw(double x, double y, double w, const char *locked, const char *tail, int do_draw)
{
	if (!tail || !tail[0]) {
		if (!locked || !locked[0]) return 0;
		if (do_draw) text_wrap(SANS, LINE_PT, x, y, w + 1, 0, 0, LEFT, BLACK, locked);
		return text_lines(SANS, LINE_PT, w, locked);
	}
	if (!locked || !locked[0]) {
		if (do_draw) text_wrap(SANS, LINE_PT, x, y, w + 1, 0, 0, LEFT, GRAY, tail);
		return text_lines(SANS, LINE_PT, w, tail);
	}
	double sp_w = text_w(SANS, LINE_PT, " "), lh = line_h(SANS, LINE_PT);
	double cx = x, cy = y;
	int nlines_out = 1, on_line = 0;
	const char *parts[2] = {locked, tail};
	int cols[2] = {BLACK, GRAY};
	for (int pi = 0; pi < 2; pi++) {
		const char *p = parts[pi];
		int col = cols[pi];
		while (*p) {
			while (*p == ' ' || *p == '\t' || *p == '\n') p++;
			if (!*p) break;
			const char *e = p;
			while (*e && *e != ' ' && *e != '\t' && *e != '\n') e++;
			char wd[256];
			size_t n = (size_t)(e - p);
			if (n >= sizeof(wd)) n = sizeof(wd) - 1;
			memcpy(wd, p, n), wd[n] = 0;
			double ww = text_w(SANS, LINE_PT, wd);
			double need = (on_line ? sp_w : 0.0) + ww;
			if (on_line && (cx - x) + need > w) {
				cx = x, cy += lh, nlines_out++, on_line = 0;
			}
			if (on_line) cx += sp_w;
			if (do_draw) text(SANS, LINE_PT, cx, cy, col, wd);
			cx += ww;
			on_line = 1;
			p = e;
		}
	}
	return nlines_out;
}

static void live_split_parts(const char *prefix, const char *raw, char *lk_out, size_t lk_sz, char *tl_out, size_t tl_sz,
			     char *full_out, size_t full_sz)
{
	const char *tb = strchr(raw, '\t');
	char raw_lk[4000] = "", raw_tl[1024] = "";
	if (tb) {
		size_t ll = (size_t)(tb - raw);
		if (ll >= sizeof(raw_lk)) ll = sizeof(raw_lk) - 1;
		memcpy(raw_lk, raw, ll), raw_lk[ll] = 0;
		snprintf(raw_tl, sizeof(raw_tl), "%s", tb + 1);
	} else {
		snprintf(raw_lk, sizeof(raw_lk), "%s", raw);
	}
	if (prefix && prefix[0] && raw_lk[0]) snprintf(lk_out, lk_sz, "%s %s", prefix, raw_lk);
	else if (prefix && prefix[0]) snprintf(lk_out, lk_sz, "%s", prefix);
	else snprintf(lk_out, lk_sz, "%s", raw_lk);
	if (raw_tl[0]) snprintf(tl_out, tl_sz, "%s…", raw_tl);
	else tl_out[0] = 0;
	if (lk_out[0] && tl_out[0]) snprintf(full_out, full_sz, "%s %s", lk_out, tl_out);
	else if (lk_out[0]) snprintf(full_out, full_sz, "%s", lk_out);
	else snprintf(full_out, full_sz, "%s", tl_out);
}

static void bt_draw(void) {
	clear_screen(WHITE);
	int in_call = call != C_OFF;
	double bottom = DH - 24, w = DW - 2 * MARGIN, y = HEADER_H + 16;
	if (in_call) header_end(call == C_ENDING ? "Ending…" : "End");   /* (‹ End hangs up) */
	header(in_call ? "" : "Talk", "trash", HOT_DELETE);
	/* place voice ▾ right after ‹ End (or "Talk"), matching its left-aligned spot in the chat header */
	const char *el = call == C_ENDING ? "Ending…" : "End";
	vb_x = in_call ? 12 + (30 + 18 + 12 + text_w(BOLD, 11.5, el) + 26) + 20 : 76 + text_w(SEMI, 15, "Talk") + 16;
	voice_button(vb_x);
	int on_net = wifi_online();
	if (!on_net && !getenv("CYBERSLATE_PREVIEW")) {
		fill_rect(0, HEADER_H, DW, 40.0, PALE);
		hline(0, DW, HEADER_H + 40.0, 1.0, LIGHT);
		text_box(SEMI, 8.5, MARGIN, HEADER_H, w, 40.0, CENTRE, DARK, "No Wi-Fi \xc2\xb7 Audio saves until connected");
		y = HEADER_H + 40.0 + 12.0;
	}
	const char *ml = call_mode;
	if (call_nv || ml[0]) {   /* (what it's about, and its mode: a grey line) */
		char a[400];
		int n = snprintf(a, sizeof(a), "%s%s", call_nv ? "About " : "", call_nv ? vtitle[0] : "");
		if (call_nv > 1 && n < (int)sizeof(a)) n += snprintf(a + n, sizeof(a) - n, " +%d", call_nv - 1);
		if (ml[0] && n < (int)sizeof(a)) snprintf(a + n, sizeof(a) - n, "%s%s", call_nv ? " \xc2\xb7 " : "", ml);
		text_box(SANS, 9, MARGIN, y - 6, w, 34, LEFT, GRAY, a);
		y += 32;
	}
	if (note[0]) y = text_wrap(SANS, 9, MARGIN, y, w, 2, 0, LEFT, DARK, note) + 8;
	double by = DOCK_R2_Y, bh2 = DOCK_R2_H, sy = DOCK_R1_Y;
	int show_think = call == C_THINKING || (send_pending && in_call && call != C_ENDING);
	if (in_call) {
		int state_b = !continuous && holding;
		int state_c = continuous && !holding;
		int can_send = on_net && (draft_open || pieces_out > 0 || live_partial[0] || has_unsent_user()) && !send_pending && call != C_ENDING && saved_cnt == 0;
		/* Row 1: Left [ Continuous: On/Off ] pill · Center ~M:SS (5 s step) · Right status */
		const char *pl = continuous ? "Continuous: On" : "Continuous: Off";
		double pw = text_w(SEMI, 8.5, pl) + 34, ph = 42, px = MARGIN, py = sy + 2;
		if (continuous) round_rect(px, py, pw, ph, ph / 2, BLACK);
		else round_rect(px, py, pw, ph, ph / 2, WHITE), round_frame(px, py, pw, ph, ph / 2, 2, BLACK);
		text_box(SEMI, 8.5, px, py, pw, ph, CENTRE, continuous ? WHITE : BLACK, pl);
		if (!state_b) hot_shape(HOT_PTT, px - 8, py - 10, pw + 16, ph + 20, px, py, pw, ph, ph / 2);

		double el = cap_elapsed_s();
		if (state_b || state_c || el >= 1.0) {
			int bkt = ((int)el / 5) * 5;
			cap_shown_bucket = bkt;
			char tb[24];
			snprintf(tb, sizeof(tb), "~%d:%02d", bkt / 60, bkt % 60);
			text_box(SEMI, 9.5, DW / 2 - 72, sy, 144, DOCK_R1_H, CENTRE, (state_b || state_c) ? BLACK : DARK, tb);
		} else {
			cap_shown_bucket = -1;
		}

		const char *s1 = call == C_STARTING ? "Connecting…"
			       : state_b || (state_c && call == C_HEARING) ? "Recording"
			       : show_think ? "Thinking…"
			       : pieces_out > 0 ? "Writing out…"
			       : call == C_SPEAKING ? "Speaking"
			       : call == C_ENDING ? "Ending…"
			       : state_c ? "Recording"
			       : "Paused";
		int muted_st = !strcmp(s1, "Paused");
		text_box(SEMI, 9.5, DW / 2 + 76, sy, DW - MARGIN - (DW / 2 + 76), DOCK_R1_H, RIGHT, muted_st ? GRAY : BLACK, s1);

		/* Row 2: State A (PTT + Send) | State B (full-width 52-col glyph) | State C (41-col glyph + Send) */
		if (state_b) {
			gbox = (Rect){0, 0, 0, 0};
			round_rect(MARGIN, by, w, bh2, 22, WHITE);
			round_frame(MARGIN, by, w, bh2, 22, 5.5, BLACK);
			vg.cols = VG_COLS;
			vg.x = MARGIN + (w - vglyph_w(&vg)) / 2.0;
			vg.y = by + (bh2 - vglyph_h(&vg)) / 2.0;
			vglyph_draw(&vg);
		} else if (state_c) {
			gbox = (Rect){0, 0, 0, 0};
			round_rect(MARGIN, by, DOCK_C_L, bh2, 22, WHITE);
			round_frame(MARGIN, by, DOCK_C_L, bh2, 22, 3.5, BLACK);
			vg.cols = 41;
			vg.x = MARGIN + (DOCK_C_L - vglyph_w(&vg)) / 2.0;
			vg.y = by + (bh2 - vglyph_h(&vg)) / 2.0;
			vglyph_draw(&vg);
			if (call == C_SPEAKING || call == C_THINKING) hot(HOT_GLYPH_INT, MARGIN, by, DOCK_C_L, bh2, 22);
			double sx = MARGIN + DOCK_C_L + DOCK_BGAP;
			if (!on_net) {
				if (call != C_STARTING && call != C_ENDING) button(HOT_SEND, sx, by, DOCK_C_R, bh2, "Done", 0);
				else {
					round_rect(sx, by, DOCK_C_R, bh2, 22, WHITE);
					round_frame(sx, by, DOCK_C_R, bh2, 22, 2, LIGHT);
					text_box(SEMI, 12.5, sx + 8, by, DOCK_C_R - 16, bh2, CENTRE, GRAY, "Done");
				}
			} else if (can_send) button(HOT_SEND, sx, by, DOCK_C_R, bh2, "Send", 1);
			else {
				round_rect(sx, by, DOCK_C_R, bh2, 22, WHITE);
				round_frame(sx, by, DOCK_C_R, bh2, 22, 2, LIGHT);
				text_box(SEMI, 12.5, sx + 8, by, DOCK_C_R - 16, bh2, CENTRE, GRAY, "Send");
			}
		} else {
			gbox = (Rect){(int)MARGIN, (int)by, (int)DOCK_A_L, (int)bh2};
			round_rect(MARGIN, by, DOCK_A_L, bh2, 22, WHITE);
			round_frame(MARGIN, by, DOCK_A_L, bh2, 22, 3, BLACK);
			if (!draft_open && !live_partial[0]) {
				text_box(BOLD, 13, MARGIN + 12, by + 18, DOCK_A_L - 24, 42, CENTRE, BLACK, "Push to talk");
				text_box(SANS, 8.5, MARGIN + 12, by + 62, DOCK_A_L - 24, 30, CENTRE, GRAY, "Hold anywhere");
			} else {
				text_box(BOLD, 13, MARGIN + 12, by, DOCK_A_L - 24, bh2, CENTRE, BLACK, "Push to talk");
			}
			double sx = MARGIN + DOCK_A_L + DOCK_BGAP;
			if (can_send) button(HOT_SEND, sx, by, DOCK_A_R, bh2, "Send", 1);
			else {
				round_rect(sx, by, DOCK_A_R, bh2, 22, WHITE);
				round_frame(sx, by, DOCK_A_R, bh2, 22, 2, LIGHT);
				text_box(SEMI, 12.5, sx + 8, by, DOCK_A_R - 16, bh2, CENTRE, GRAY, "Send");
			}
		}
	} else {   /* (Call: to try again, where the dock is in a call) */
		gbox = (Rect){0, 0, 0, 0};
		round_rect(MARGIN, by, w, bh2, 22, WHITE);
		round_frame(MARGIN, by, w, bh2, 22, 3, BLACK);
		double lw = text_w(BOLD, 14, "Call"), ix = DW / 2 - (lw + 70) / 2;
		icon_phone(ix + 22, by + bh2 / 2 + 4, 48, BLACK);
		text_box(BOLD, 14, ix + 70, by, lw + 10, bh2, LEFT, BLACK, "Call");
		hot_shape(HOT_CALL, MARGIN, by - 10, w, bh2 + 20, MARGIN, by, w, bh2, 22);
	}
	bottom = DOCK_TOP;
	/* Legacy saved-audio banner when online (e.g. Studio temporarily unreachable) and no inline audio bubble is shown */
	if (saved_cnt > 0 && on_net && !has_pending_audio() && bottom - y > 160) {
		double sh = 74, cy = bottom - sh - 6;
		int on_net = wifi_online();
		round_rect(MARGIN, cy, w, sh, 16, PALE);
		round_frame(MARGIN, cy, w, sh, 16, 2, BLACK);
		/* 5-bar waveform glyph on the left */
		double gx = MARGIN + 26, gmid = cy + sh / 2;
		static const double BH[5] = {10, 22, 32, 18, 12};
		for (int b = 0; b < 5; b++)
			round_rect(gx + b * 9, gmid - BH[b] / 2, 5, BH[b], 2.5, BLACK);
		char sb[160];
		snprintf(sb, sizeof(sb), on_net ? "Audio saved (%d s) · Tap to transcribe now"
						: "Wi-Fi lost · Audio saved (%d s), will resume when back",
			 saved_secs > 0 ? saved_secs : 1);
		text_wrap(SEMI, 8.5, MARGIN + 84, cy + 16, w - 100, 2, 0, LEFT, BLACK, sb);
		hot(HOT_SAVED_RETRY, MARGIN, cy, w, sh, 16);
		bottom = cy - 6;
	}
	hline(MARGIN, DW - MARGIN, y, 1, LIGHT);
	/* Pinned visual Desk pane: keeps tables/charts visible at the top with multi-visual ‹ 1/N › switcher & Show/Hide */
	pin_top = pin_bot = pin_max_off = 0;
	nview_hot = 0, naud_hot = 0;
	int vidxs[32], n_vis = views_collect(vidxs, 32), cur_vis = -1;
	for (int i = 0; i < n_vis; i++)
		if (pin_view[0] && !strcmp(lines[vidxs[i]], pin_view)) { cur_vis = i; break; }
	int pvw = 0, pvh = 0;
	const char *pvp = pin_view[0] ? agent_view_file(pin_view, &pvw, &pvh) : NULL;
	if (pvp && bottom - y > 180) {
		double avail = bottom - (y + 10), bar_h = 46, inner_w = w - 16;
		double sc = pvw > inner_w ? inner_w / pvw : 1.0;
		double dw_img = pvw * sc, dh_img = pvh * sc;
		double desk_h;
		if (pin_full) desk_h = avail;
		else {
			double max_split = avail * 0.58;
			if (avail - max_split < 160 && avail > 260) max_split = avail - 160;
			desk_h = dh_img + bar_h + 16;
			if (desk_h > max_split) desk_h = max_split;
			if (desk_h < 140) desk_h = 140;
		}
		double dy = y + 10;
		pin_top = dy + bar_h, pin_bot = dy + desk_h - 6;
		round_rect(MARGIN, dy, w, desk_h, 16, WHITE);
		round_frame(MARGIN, dy, w, desk_h, 16, 2.5, BLACK);
		double cw = 76, cx = MARGIN + w - cw - 10, cy = dy + 6, ch = 34;
		round_rect(cx, cy, cw, ch, 10, WHITE);
		round_frame(cx, cy, cw, ch, 10, 1.5, BLACK);
		text_box(SEMI, 8.0, cx, cy, cw, ch, CENTRE, BLACK, "Hide");
		hot_shape(HOT_VIEW_CLOSE, cx - 6, cy - 6, cw + 12, ch + 12, cx, cy, cw, ch, 10);
		double ew = 96, ex = cx - ew - 10;
		const char *elbl = pin_full ? "Split" : "Expand";
		round_rect(ex, cy, ew, ch, 10, WHITE);
		round_frame(ex, cy, ew, ch, 10, 1.5, BLACK);
		text_box(SEMI, 8.0, ex, cy, ew, ch, CENTRE, BLACK, elbl);
		hot_shape(HOT_VIEW_EXPAND, ex - 6, cy - 6, ew + 12, ch + 12, ex, cy, ew, ch, 10);
		double title_end = ex - 10;
		if (n_vis > 1 && cur_vis >= 0) {   /* multi-visual pager: ‹ 2/3 › */
			double nw = 38, nx = ex - nw - 10, px2 = nx - nw - 6;
			round_rect(px2, cy, nw, ch, 10, WHITE);
			round_frame(px2, cy, nw, ch, 10, 1.5, cur_vis > 0 ? BLACK : LIGHT);
			text_box(SEMI, 10.0, px2, cy, nw, ch, CENTRE, cur_vis > 0 ? BLACK : GRAY, "‹");
			if (cur_vis > 0) hot_shape(HOT_VIEW_PREV, px2 - 6, cy - 6, nw + 12, ch + 12, px2, cy, nw, ch, 10);
			round_rect(nx, cy, nw, ch, 10, WHITE);
			round_frame(nx, cy, nw, ch, 10, 1.5, cur_vis + 1 < n_vis ? BLACK : LIGHT);
			text_box(SEMI, 10.0, nx, cy, nw, ch, CENTRE, cur_vis + 1 < n_vis ? BLACK : GRAY, "›");
			if (cur_vis + 1 < n_vis) hot_shape(HOT_VIEW_NEXT, nx - 6, cy - 6, nw + 12, ch + 12, nx, cy, nw, ch, 10);
			title_end = px2 - 8;
		}
		char vhdr[48];
		if (n_vis > 1 && cur_vis >= 0) snprintf(vhdr, sizeof(vhdr), "Visual %d of %d", cur_vis + 1, n_vis);
		else snprintf(vhdr, sizeof(vhdr), "Visual on screen");
		text_box(SEMI, 8.5, MARGIN + 16, dy, title_end - (MARGIN + 16), bar_h, LEFT, DARK, vhdr);
		hline(MARGIN + 10, MARGIN + w - 10, dy + bar_h, 1, LIGHT);
		double ivh = pin_bot - pin_top;
		pin_max_off = dh_img > ivh ? dh_img - ivh : 0;
		if (pin_off < 0) pin_off = 0;
		if (pin_off > pin_max_off) pin_off = pin_max_off;
		Rect oldc = current_clip();
		set_clip(drect(MARGIN + 4, pin_top + 2, w - 8, ivh - 2));
		Gray g = image_load(pvp, dpx(dw_img), dpx(dh_img));
		if (g.px) {
			image_draw(&g, dpx(MARGIN + (w - dw_img) / 2), dpx(pin_top + 4 - pin_off));
			gray_free(&g);
		}
		set_clip(oldc);
		if (pin_max_off > 4 && ivh > 40) {
			double sh = ivh * ivh / dh_img;
			if (sh < 28) sh = 28;
			double sby = pin_top + 4 + (ivh - 8 - sh) * (pin_off / pin_max_off);
			round_rect(MARGIN + w - 10, pin_top + 4, 4, ivh - 8, 2, LIGHT);
			round_rect(MARGIN + w - 10, sby, 4, sh, 2, GRAY);
		}
		y = dy + desk_h + 6;
		if (pin_full) {
			bt_view_top = bt_view_bot = bt_max_off = 0;
			return;
		}
	} else if (n_vis > 0 && bottom - y > 100) {   /* Desk hidden: one-tap bar to bring back all visuals */
		double bh = 44, by2 = y + 8;
		char lbl[64];
		if (n_vis == 1) snprintf(lbl, sizeof(lbl), "1 visual hidden · Show");
		else snprintf(lbl, sizeof(lbl), "%d visuals hidden · Show", n_vis);
		double pw = text_w(SEMI, 8.5, lbl) + 36;
		if (pw > w) pw = w;
		round_rect(MARGIN, by2, pw, bh, 14, WHITE);
		round_frame(MARGIN, by2, pw, bh, 14, 1.5, BLACK);
		text_box(SEMI, 8.5, MARGIN + 16, by2, pw - 32, bh, LEFT, BLACK, lbl);
		hot_shape(HOT_VIEW_SHOW_ALL, MARGIN - 6, by2 - 6, pw + 12, bh + 12, MARGIN, by2, pw, bh, 14);
		y = by2 + bh + 4;
	}
	/* what was said: scrollable transcript, auto-following the newest at the foot unless the user scrolled up */
	int show_tool = show_think && tool_chip[0];
	double think_h = show_think ? line_h(SANS, LINE_PT) + (show_tool ? 8 : 18) : 0;
	double tool_h = show_tool ? line_h(SANS, 8.0) + 14 : 0;
	int live_inline = live_partial[0] && draft_open && nlines > 0 && who[nlines - 1] == 0;
	int live_own = live_partial[0] && !live_inline;
	static char live_buf[8200], live_lk[6000], live_tl[1200];
	live_buf[0] = live_lk[0] = live_tl[0] = 0;
	double live_h = 0;
	if (live_own) {
		live_split_parts(NULL, live_partial, live_lk, sizeof(live_lk), live_tl, sizeof(live_tl), live_buf, sizeof(live_buf));
		double tw = w * 0.92 - 2 * BUB_PX;
		live_h = live_wrap_draw(0, 0, tw, live_lk, live_tl, 0) * line_h(SANS, LINE_PT) + 2 * BUB_PY + TAIL_H + 18;
	}
	double top = y + 10, view = bottom - top, total = think_h + tool_h + live_h;
	for (int i = 0; i < nlines; i++) {
		if (live_inline && i == nlines - 1) {
			live_split_parts(lines[i], live_partial, live_lk, sizeof(live_lk), live_tl, sizeof(live_tl), live_buf, sizeof(live_buf));
			double tw = w * 0.92 - 2 * BUB_PX;
			total += live_wrap_draw(0, 0, tw, live_lk, live_tl, 0) * line_h(SANS, LINE_PT) + 2 * BUB_PY + TAIL_H + 18;
		} else total += said_h(i, w);
	}
	bt_view_top = top, bt_view_bot = bottom;
	bt_max_off = total > view ? total - view : 0;
	if (bt_follow) bt_off = bt_max_off;
	else if (bt_off < 0) bt_off = 0;
	else if (bt_off > bt_max_off) bt_off = bt_max_off, bt_follow = 1;
	double ly = top - bt_off;
	Rect old = current_clip();
	set_clip(drect(0, top, DW, view));
	int vis_ord = 0;
	for (int i = 0; i < nlines; i++) {
		const char *ltxt = (live_inline && i == nlines - 1) ? live_buf : lines[i];
		double hgt;
		if (live_inline && i == nlines - 1) {
			double tw = w * 0.92 - 2 * BUB_PX;
			hgt = live_wrap_draw(0, 0, tw, live_lk, live_tl, 0) * line_h(SANS, LINE_PT) + 2 * BUB_PY + TAIL_H + 18;
		} else hgt = said_h(i, w);
		if (who[i] == 3) vis_ord++;
		if (ly + hgt > top - 4 && ly < bottom) {
			if (who[i] == 2) tool_card(lines[i], ly, w);
			else if (who[i] == 3) {   /* compact tappable pill to toggle Show / Hide for any visual */
				int active = pin_view[0] && !strcmp(pin_view, lines[i]);
				double ph = 48, pw = 300;
				char lbl[64];
				if (n_vis > 1)
					snprintf(lbl, sizeof(lbl), active ? "Visual %d · Showing · Hide" : "Visual %d · Show", vis_ord);
				else
					snprintf(lbl, sizeof(lbl), active ? "Visual · Showing · Hide" : "Visual · Show");
				pw = text_w(SEMI, 8.5, lbl) + 44;
				if (pw > w) pw = w;
				round_rect(MARGIN, ly, pw, ph, 14, active ? PALE : WHITE);
				round_frame(MARGIN, ly, pw, ph, 14, 1.5, active ? GRAY : BLACK);
				text_box(SEMI, 8.5, MARGIN + 16, ly, pw - 32, ph, LEFT, active ? DARK : BLACK, lbl);
				if (nview_hot < 32 && ly >= top && ly + ph <= bottom) {
					view_hot_idx[nview_hot] = i;
					hot(HOT_VIEW_ROW0 + nview_hot, MARGIN, ly, pw, ph, 14);
					nview_hot++;
				}
			} else if (who[i] == 4) {   /* inline human audio bubble awaiting transcription */
				char base[96] = "";
				int secs = 1;
				const char *tab = strchr(lines[i], '\t');
				if (tab) snprintf(base, sizeof(base), "%.*s", (int)(tab - lines[i] < 95 ? tab - lines[i] : 95), lines[i]), secs = atoi(tab + 1);
				else snprintf(base, sizeof(base), "%s", lines[i]);
				double bw2 = w * 0.92 < 468.0 ? w * 0.92 : 468.0, bh = 84.0;
				double bx = DW - MARGIN - bw2;
				agent_draw_audio_bubble(bx, ly, bw2, bh, secs, !strcmp(bt_playing, base), agent_audio_syncing(base), wifi_online());
				if (naud_hot < 32 && ly >= top - 10 && ly + bh <= bottom + 10) {
					aud_hot_idx[naud_hot] = i;
					hot_shape(HOT_AUD_PLAY0 + naud_hot, bx + 10, ly + 10, 64, bh - 20, bx + 19, ly + bh / 2 - 23, 46, 46, 23);
					hot_shape(HOT_AUD_BODY0 + naud_hot, bx + 76, ly + 6, bw2 - 82, bh - 12, bx, ly, bw2, bh, 20);
					naud_hot++;
				}
			} else if (who[i] == 1) text_wrap(SANS, LINE_PT, MARGIN, ly, w, 0, 0, LEFT, BLACK, ltxt);
			else {   /* yours (0, 5 unsent, or 6 ephemeral placeholder): a dotted bubble on the right, 92% max width */
				double tw = w * 0.92 - 2 * BUB_PX, one = text_w(SANS, LINE_PT, ltxt);
				double bw2 = (one < tw ? one : tw) + 2 * BUB_PX;
				if (bw2 < 68.0) bw2 = 68.0;
				double bx = DW - MARGIN - bw2;
				dotted_bubble(bx, ly, bw2, hgt - 18 - TAIL_H, 20);
				if (live_inline && i == nlines - 1)
					live_wrap_draw(bx + BUB_PX, ly + BUB_PY, bw2 - 2 * BUB_PX, live_lk, live_tl, 1);
				else
					text_wrap(SANS, LINE_PT, bx + BUB_PX, ly + BUB_PY, bw2 - 2 * BUB_PX + 1, 0, 0, LEFT, who[i] == 6 ? GRAY : BLACK, ltxt);
			}
		}
		ly += hgt;
	}
	if (live_own) {
		if (ly + live_h > top - 4 && ly < bottom) {
			double tw = w * 0.92 - 2 * BUB_PX, one = text_w(SANS, LINE_PT, live_buf);
			double bw2 = (one < tw ? one : tw) + 2 * BUB_PX;
			if (bw2 < 68.0) bw2 = 68.0;
			double bx = DW - MARGIN - bw2;
			dotted_bubble(bx, ly, bw2, live_h - 18 - TAIL_H, 20);
			live_wrap_draw(bx + BUB_PX, ly + BUB_PY, bw2 - 2 * BUB_PX, live_lk, live_tl, 1);
		}
		ly += live_h;
	}
	if (show_think) {   /* Thinking… in the chat itself, where the Agent's reply will appear (as in agent_chat.c) */
		if (ly + think_h > top - 4 && ly < bottom)
			text(SANS, LINE_PT, MARGIN, ly, DARK, "Thinking…");
		ly += think_h;
		if (show_tool && ly + tool_h > top - 4 && ly < bottom) {
			double lh = line_h(SANS, 8.0), is = lh * 0.9;
			char lbl[180];
			snprintf(lbl, sizeof(lbl), "%s…", tool_chip);
			icon_tool(tool_icon, MARGIN + is / 2, ly + lh / 2, is, DARK);
			text_box(SANS, 8.0, MARGIN + is + 8, ly, w - is - 8, lh, LEFT, GRAY, lbl);
		}
	}
	set_clip(old);
	if (bt_max_off > 4 && view > 40) {   /* subtle scrollbar when earlier turns sit above */
		double sh = view * view / total;
		if (sh < 32) sh = 32;
		double sy2 = top + (view - sh) * (bt_off / bt_max_off);
		round_rect(DW - 12, top, 4, view, 2, LIGHT);
		round_rect(DW - 12, sy2, 4, sh, 2, GRAY);
	}
}
/* Delete confirmation card (blurred overlay; no single-tap delete) to end the voice call and discard the thread. */
static void delete_chat_files(const char *name) {
	if (!name || !name[0]) return;
	char p[720];
	size_t len = strlen(name);
	int stem = (int)(len > 6 ? len - 6 : len);
	snprintf(p, sizeof(p), "%s/chats/%s", cs_home, name);
	if (unlink(p) == 0) logm("butler: deleted chat (%s)", name);
	static const char *const EXTS[] = {".voice", ".book", ".set", ".src"};
	for (int i = 0; i < 4; i++) {
		snprintf(p, sizeof(p), "%s/chats/%.*s%s", cs_home, stem, name, EXTS[i]);
		unlink(p);
	}
}
#define BDC_W (DW - 2 * MARGIN)
#define BDC_H 280.0
#define BDC_X MARGIN
#define BDC_Y 380.0
enum { HOT_BDC_KEEP = 1, HOT_BDC_DELETE };
static Rect bdc_area(void) { return drect(BDC_X - 6, BDC_Y - 6, BDC_W + 18, BDC_H + 18); }
static void bdc_draw(void) {
	card_frame(BDC_X, BDC_Y, BDC_W, BDC_H);
	icon_trash(BDC_X + 60, BDC_Y + 62, 52, BLACK);
	text_box(SEMI, 14, BDC_X + 100, BDC_Y + 30, BDC_W - 130, 64, LEFT, BLACK,
		 call != C_OFF ? "End and delete this chat?" : "Delete this chat?");
	text_box(SANS, 10, BDC_X + 30, BDC_Y + 102, BDC_W - 60, 44, LEFT, DARK,
		 nlines ? "The call ends and this transcript is removed." : "End the call without saving a chat.");
	double bw = (BDC_W - 90) / 2;
	button(HOT_BDC_KEEP, BDC_X + 30, BDC_Y + BDC_H - 116, bw, 86, "Cancel", 1);
	button(HOT_BDC_DELETE, BDC_X + 60 + bw, BDC_Y + BDC_H - 116, bw, 86, "Delete", 0);
}
static void bdc_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	pop();   /* (Cancel, or a tap beside the card: stay in the call) */
	if (e->hot != HOT_BDC_DELETE) return;
	char doomed[64];
	snprintf(doomed, sizeof(doomed), "%s", chat);
	deleting_chat = call != C_OFF;
	said_clear();
	delete_chat_files(doomed);
	if (top() == &agent_call_screen) pop();   /* (bt_leave calls hang_up) */
	if (top() == &agent_screen) pop();        /* (if talked from an existing chat, return to Home) */
	redraw(RD_FULL);
}
static Screen butler_delete_card = {.name = "butler_delete", .draw = bdc_draw, .event = bdc_event, .overlay = 1, .area = bdc_area, .blur = 1};
/* back to the chat it was talked in (its file reopened there: typed on, or talked again) */
static void back_to_chat(void) {
	char n[64];
	snprintf(n, sizeof(n), "%s", chat);
	pop();
	if (n[0]) agent_back_from_call(n);
}
static void bt_finish_hold(void) {
	hold_rel_pending = 0;
	if (!holding) return;
	holding = 0;
	cap_timer_pause();
	if (call == C_HEARING) {
		call_pause();
		if (!pieces_out) pieces_out = 1;
	}
	vglyph_reset(&vg, 0);
	logm("butler: let go: written out");
	redraw_area(drect(MARGIN - 6, DOCK_R1_Y - 4, DW - 2 * MARGIN + 12, DOCK_BOT - DOCK_R1_Y + 10));
}
static void bt_hold_release_cb(void) {
	if (hold_rel_pending && top() == &agent_call_screen) bt_finish_hold();
	else hold_rel_pending = 0;
}
static void bt_event(const Ev *e) {
	/* State A -> State B: finger DOWN on Push to talk latches full-row living glyph across the entire screen. */
	if (e->type == EV_DOWN && call != C_OFF && call != C_STARTING && call != C_ENDING && !continuous && !holding && gbox.w > 0 &&
	    e->x0 >= gbox.x && e->x0 < gbox.x + gbox.w && e->y0 >= gbox.y && e->y0 < gbox.y + gbox.h) {
		holding = 1, hold_rel_pending = 0, bt_follow = 1;
		hold_last_x = e->x0, hold_last_y = e->y0;
		cap_timer_start();
		vglyph_reset(&vg, 220);
		call_talk();
		logm("butler: held to talk");
		redraw_area(drect(MARGIN - 6, DOCK_R1_Y - 4, DW - 2 * MARGIN + 12, DOCK_BOT - DOCK_R1_Y + 10));
		return;
	}
	/* While holding PTT (State B), finger drift anywhere on screen stays latched; <180 ms capacitive UP->DOWN dropouts re-latch silently. */
	if (holding) {
		if (e->type == EV_MOVE) {
			hold_last_x = e->x, hold_last_y = e->y;
			return;
		}
		if (e->type == EV_UP) {
			hold_last_x = e->x, hold_last_y = e->y;
			hold_rel_pending = 1;
			ui_after(180, bt_hold_release_cb);
			return;
		}
		if (e->type == EV_DOWN) {
			if (hold_rel_pending) {
				if (fabs(e->x0 - hold_last_x) + fabs(e->y0 - hold_last_y) <= 160.0) {
					hold_rel_pending = 0;
					hold_last_x = e->x0, hold_last_y = e->y0;
					return;
				}
				bt_finish_hold();
				/* fall through so fast intentional tap elsewhere (e.g. Send) registers cleanly */
			} else {
				return;
			}
		} else {
			return;
		}
	}
	if (e->type == EV_KEY && bt_max_off > 4) {
		double step = (bt_view_bot - bt_view_top) * 0.8;
		bt_off += (!strcmp(e->key, "pageup") ? -1 : 1) * step;
		if (bt_off < 0) bt_off = 0;
		bt_follow = bt_off >= bt_max_off - 2;
		if (bt_follow) bt_off = bt_max_off;
		redraw(RD_FAST);
		return;
	}
	if (e->type == EV_SWIPE && pin_max_off > 4 && (e->dir == 'u' || e->dir == 'd') &&
	    e->y0 >= pin_top && e->y0 <= pin_bot) {
		double step = (pin_bot - pin_top) * 0.78;
		pin_off += (e->dir == 'u' ? 1 : -1) * step;
		if (pin_off < 0) pin_off = 0;
		if (pin_off > pin_max_off) pin_off = pin_max_off;
		redraw(RD_FAST);
		return;
	}
	if (e->type == EV_SWIPE && bt_max_off > 4 && (e->dir == 'u' || e->dir == 'd') &&
	    e->y0 >= bt_view_top && e->y0 <= bt_view_bot) {
		double step = (bt_view_bot - bt_view_top) * 0.78;
		bt_off += (e->dir == 'u' ? 1 : -1) * step;
		if (bt_off < 0) bt_off = 0;
		bt_follow = bt_off >= bt_max_off - 2;
		if (bt_follow) bt_off = bt_max_off;
		redraw(RD_FAST);
		return;
	}
	if (e->type == EV_DOWN || e->type == EV_MOVE || e->type == EV_UP || e->type == EV_HOLD) return;
	int back = e->type == EV_TAP && e->hot == HOT_BACK;   /* (only ‹ ends/leaves; swipes do not go back) */
	if (back && call != C_OFF) {   /* (in a call ‹ hangs up; again, out of it, goes back) */
		if (call != C_ENDING) hang_up();
		redraw(RD_FAST);
		return;
	}
	if (back) { back_to_chat(); return; }
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_VOICE) { agent_voice_card(vb_x, voice_changed); return; }
	if (e->hot == HOT_DELETE) { push(&butler_delete_card); return; }
	if (e->hot == HOT_VIEW_EXPAND && pin_view[0]) { pin_full = !pin_full; pin_off = 0; redraw(RD_FAST); return; }
	if (e->hot == HOT_VIEW_CLOSE && pin_view[0]) {
		pin_set(NULL);
		call_context("User dismissed the visual from screen; do not say it is currently pinned.");
		redraw(RD_FAST);
		return;
	}
	if ((e->hot == HOT_VIEW_PREV || e->hot == HOT_VIEW_NEXT) && pin_view[0]) {
		int vidxs[32], n_vis = views_collect(vidxs, 32), cur = -1;
		for (int i = 0; i < n_vis; i++)
			if (!strcmp(lines[vidxs[i]], pin_view)) { cur = i; break; }
		int nxt = cur + (e->hot == HOT_VIEW_NEXT ? 1 : -1);
		if (cur >= 0 && nxt >= 0 && nxt < n_vis) { pin_set(lines[vidxs[nxt]]); redraw(RD_FAST); }
		return;
	}
	if (e->hot == HOT_VIEW_SHOW_ALL) {
		int vidxs[32], n_vis = views_collect(vidxs, 32);
		if (n_vis > 0) {
			const char *pick = last_pin_view[0] ? last_pin_view : lines[vidxs[n_vis - 1]];
			pin_set(pick);
			call_context("User re-opened the visual on screen.");
			redraw(RD_FAST);
		}
		return;
	}
	if (e->hot >= HOT_AUD_PLAY0 && e->hot < HOT_AUD_PLAY0 + naud_hot) {
		int idx = aud_hot_idx[e->hot - HOT_AUD_PLAY0];
		if (idx >= 0 && idx < nlines && who[idx] == 4) {
			char base[96] = "";
			const char *tab = strchr(lines[idx], '\t');
			if (tab) snprintf(base, sizeof(base), "%.*s", (int)(tab - lines[idx] < 95 ? tab - lines[idx] : 95), lines[idx]);
			else snprintf(base, sizeof(base), "%s", lines[idx]);
			if (!strcmp(bt_playing, base)) {
				bt_playing[0] = 0;
				call_play_wav_stop();
			} else if (base[0]) {
				char wp[760];
				snprintf(wp, sizeof(wp), "%s/chats/audio/%s", cs_home, base);
				if (exists(wp)) {
					snprintf(bt_playing, sizeof(bt_playing), "%s", base);
					call_play_wav(wp);
				}
			}
			redraw(RD_FAST);
		}
		return;
	}
	if (e->hot >= HOT_AUD_BODY0 && e->hot < HOT_AUD_BODY0 + naud_hot) {
		if (wifi_online()) { call_retry(); agent_sync_pending(); redraw(RD_FAST); }
		else toast("Will transcribe when Wi-Fi returns");
		return;
	}
	if (e->hot == HOT_SAVED_RETRY && saved_cnt > 0) {
		call_retry();
		redraw(RD_FAST);
		return;
	}
	if (e->hot >= HOT_VIEW_ROW0 && e->hot < HOT_VIEW_ROW0 + nview_hot) {
		int idx = view_hot_idx[e->hot - HOT_VIEW_ROW0];
		if (idx >= 0 && idx < nlines && who[idx] == 3) {
			if (pin_view[0] && !strcmp(pin_view, lines[idx])) {
				pin_set(NULL);
				call_context("User dismissed the visual from screen; do not say it is currently pinned.");
			} else {
				pin_set(lines[idx]);
				call_context("User opened a visual on screen.");
			}
			redraw(RD_FAST);
		}
		return;
	}
	if (e->hot == HOT_PTT && call != C_OFF && call != C_ENDING) {   /* Row 1 left: Continuous: On/Off pill */
		continuous = !continuous;
		continuous_save(continuous);
		call_continuous(continuous);
		if (continuous) {
			bt_follow = 1;
			vglyph_reset(&vg, 220);
			if ((call == C_LISTENING || call == C_SPEAKING) && !send_pending) {
				call_talk();
				cap_timer_start();
			}
		} else {
			cap_timer_pause();
			if (call == C_HEARING) {
				call_pause();
				if (!pieces_out) pieces_out = 1;
			}
			vglyph_reset(&vg, 0);
		}
		redraw_area(drect(MARGIN - 6, DOCK_R1_Y - 4, DW - 2 * MARGIN + 12, DOCK_BOT - DOCK_R1_Y + 10));
		return;
	}
	if (e->hot == HOT_GLYPH_INT && continuous && (call == C_SPEAKING || call == C_THINKING)) {
		bt_follow = 1;
		vglyph_reset(&vg, 220);
		call_talk();
		cap_timer_start();
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_SEND && call != C_OFF && call != C_ENDING) {   /* (what you said, all of it, answered — or Done while offline in Continuous) */
		if (!wifi_online()) {
			if (continuous && call != C_STARTING) {
				continuous = 0;
				call_continuous(0);
				cap_timer_pause();
				if (call == C_HEARING) {
					call_pause();
					if (!pieces_out) pieces_out = 1;
				}
				vglyph_reset(&vg, 0);
				logm("butler: done (offline continuous)");
				redraw(RD_FAST);
			}
			return;
		}
		int has_live = draft_open || pieces_out > 0 || live_partial[0];
		if ((!has_live && !has_unsent_user()) || send_pending || saved_cnt > 0) return;
		bt_playing[0] = 0;
		send_pending = 1, bt_follow = 1;
		cap_timer_reset();
		if (!has_live && has_unsent_user()) {
			for (int i = nlines - 1; i >= 0; i--) {
				if (who[i] == 5 && lines[i][0]) {
					call_say(lines[i]);
					logm("butler: send unsent");
					break;
				}
			}
		} else {
			call_send();
			logm("butler: send");
		}
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_CALL && call == C_OFF) resumed = nlines > 0, start(), redraw(RD_FAST);
}
static void call_screen_tick(void) {
	if (call == C_OFF || call == C_ENDING) return;
	if (!holding && !continuous) return;
	int bkt = ((int)cap_elapsed_s() / 5) * 5;
	if (bkt != cap_shown_bucket && !redraw_pending())
		redraw_area(drect(DW / 2 - 74, DOCK_R1_Y, 148, DOCK_R1_H));
}
static void bt_leave(void) { hold_rel_pending = 0; cap_timer_reset(); hang_up(); }   /* (leaving the screen ends the call: the app's other screens don't show it) */
static void bt_enter(void) {
	agent_models_refresh();   /* (the Studio's models asked for again: once in 10 minutes) */
	bt_follow = 1, bt_off = 0, deleting_chat = 0;
	continuous = continuous_cfg();
	if (call == C_OFF) note[0] = 0, said_clear(), nv = call_nv = 0, talk_set[0] = 0, cap_timer_reset();   /* (a new call, about nothing, unless told) */
	if (getenv("CYBERSLATE_PREVIEW") && !nlines) {   /* (previews: a conversation under the controls) */
		line_add(0, "What's a good book for a long train ride?");
		line_add(1, "Try The Remains of the Day by Kazuo Ishiguro. It's quiet, funny and sad, and it fits a long journey.");
		line_add(0, "Is it long?");
		line_add(1, "About two hundred and fifty pages, so a few hours of reading.");
	}
}
Screen agent_call_screen = {.name = "butler", .enter = bt_enter, .draw = bt_draw, .event = bt_event, .tick = call_screen_tick, .leave = bt_leave, .moves = 1};

