/*
 * Agent voice call screen — switches any Agent chat into a live spoken call over the headset mic
 * via call.c / rossini-butler, using the chat's model, mode, tool sets, and read-aloud voice/speed.
 * Transcript turns are saved back into the same chat file; ‹ End returns to typing in that chat.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "call.h"
#include "vglyph.h"
#include "cfg.h"
#include "json.h"
#include "llm_core.h"
#include <ctype.h>
#include "rossini.h"
#include "agenttools.h"
#include "agentopts.h"
#include "apps.h"
#include "ui.h"
#include "settings.h"
#include "speak.h"
#include "icons.h"

/* ---- what a call runs with (2026-12-04 evening: one chat, typed or talked; the user: "perhaps not the modality of
 * typing or speaking but rather a toggle of how I'd like the agent to reply"): the model, the conversation's style, the
 * sets of tools and Short replies of the chat it is talked in (its CHAT.set: talk_set; "": config/'s, a new chat's);
 * the voice and speed the Agent reads aloud with (bot-voice.conf: the ▾ in the chat's header and in a call's; a
 * Kindle voice there can't talk on a call: George does) --------------------------------------------------------------- */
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

/* ---- what the call is about (2026-12-03, the user: "continue so voice mode can also have content. We should allow it
 * to search books just like a text chat"): up to four books, papers or articles (one book at most) from the Agent's
 * picker, chosen before the call and the call's from its start; a new Voice mode starts with none. A book is searched
 * with the chat's tools (ls, read, grep, search: `rossini bookchat-tool DIR NAME ARGS`, a child a call); papers and
 * articles go whole into the call's instructions (llm_voice_context) --------------------------------------------------- */
#define VMAX 4
static char vdir[VMAX][700], vtitle[VMAX][256];
static int vkind[VMAX], nv;
static const char *voice_add(const char *dir, const char *title) {   /* (bookchat_pick's: NULL, or why not) */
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
/* the whole call, kept as a chat in the Agent's History as it goes (2026-11-30, the user: "We should see the voice mode
 * chats in the history.. and also tapping 'Voice mode' should always open a new chat"): chats/<date-time>.jsonl
 * (bookchat_voice_save), written again at each line. The screen opens empty; a call starts a new chat */
static char **lines, chat[64];
static int call_nv;   /* (the items the call in this chat began with) */
static int resumed;   /* (butler_resume: what was said is an earlier call's (or chat's), the next call goes on in it) */
static int loading;   /* (… being read: not written back meanwhile) */
static int *who, nlines, cap;   /* who: 3 a view's picture (agenttools.c's address of it); 0 you, 1 the Agent, 2 a tool's card ("todo\tTITLE\tWHEN" | "event\tTITLE\tYYYY-MM-DD\tHH:MM") */
static void card_text(const char *c, char *o, size_t n) {   /* a card as History keeps it: a line of the Agent's */
	char k[16] = "", t[300] = "", a[40] = "", b[16] = "";
	sscanf(c, "%15[^\t]\t%299[^\t]\t%39[^\t]\t%15[^\t]", k, t, a, b);
	snprintf(o, n, "(%s: %s%s%s%s%s)", !strcmp(k, "todo") ? "To-do" : "Event", t, a[0] ? ", " : "", a, b[0] ? " " : "", b);
}
static void said_save(void) {
	if (!nlines || loading || getenv("KAPPS_PREVIEW")) return;
	char **l = malloc(sizeof(char *) * (size_t)nlines);
	int *w = malloc(sizeof(int) * (size_t)nlines);
	int *own = calloc((size_t)nlines, sizeof(int));
	if (!l || !w || !own) { free(l), free(w), free(own); return; }
	int m = 0;
	for (int i = 0; i < nlines; i++) {
		char *s = lines[i];
		int ag = who[i] ? 1 : 0, alloc = 0;
		if (who[i] == 2) { char b[400]; card_text(lines[i], b, sizeof(b)); s = strdup(b), alloc = 1; }
		else if (who[i] == 3) s = strdup("(A view was shown.)"), alloc = 1;
		if (!s) continue;
		/* Merge consecutive user PTT bubbles into one alternating user message in the .jsonl file */
		if (m > 0 && !ag && !w[m - 1]) {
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
		snprintf(sc, sizeof(sc), "%s/chats/%.*s.book", kapps_home, (int)(strlen(chat) > 6 ? strlen(chat) - 6 : strlen(chat)), chat);
		b[0] = 0;
		for (int i = 0; i < call_nv && n < (int)sizeof(b); i++) n += snprintf(b + n, sizeof(b) - n, "%s\t%s\n", vdir[i], vtitle[i]);
		write_file(sc, b);
	}
	for (int i = 0; i < m; i++) if (own[i]) free(l[i]);
	free(l), free(w), free(own);
}
static void said_clear(void) {
	for (int i = 0; i < nlines; i++) free(lines[i]);
	nlines = 0, chat[0] = 0;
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
	}
	said_save();
}

/* ---- call state ---------------------------------------------------------------------------------------------------- */
enum { C_OFF, C_STARTING, C_LISTENING, C_HEARING, C_THINKING, C_SPEAKING, C_ENDING };
static int call = C_OFF;
static VGlyph vg = {.rows = 3};
static int holding, pieces_out, draft_open;   /* push to talk: a finger on the glyph; held phrases being written out; your bubble takes more words */
static double bt_off, bt_max_off, bt_view_top, bt_view_bot;   /* transcript scroll state */
static int bt_follow = 1;
static Rect gbox;                             /* glyph button rect for push-to-talk hold */
static char note[200];
static int note_soft;   /* (the note is a hint for one tap: the call's next state clears it) */
/* who Claude is here; the Assistant's paragraph and its tools (until 2026-11-30 evening constants in rossini-butler:
 * the helper knows nothing of the To-do or the calendar now) */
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
/* Push to talk (2026-12-04, the user: "a push-to-talk toggle option while a call is active so I can switch between
 * modes"; their memo of 2026-12-03: wind, background noise, walking): butler.conf ptt=1, switched in a call (the
 * helper's `ptt 1|0` at once) and the next call's from its start. On: the mic's voice starts no turn and cuts nothing
 * in; Talk (or the headset's Play) begins a phrase, cutting in on an answer, and Send (or Play again) ends it */
static int ptt_on(void) {
	char p[700], v[8];
	cfg_path(p, sizeof(p), "butler.conf");
	return cfg_get(p, "ptt", v, sizeof(v)) && !strcmp(v, "1");
}
static void ptt_set(int on) {
	char p[700];
	cfg_path(p, sizeof(p), "butler.conf");
	cfg_set(p, "ptt", on ? "1" : "0");
	logm("butler: push to talk %s", on ? "on" : "off");
}
/* A tool Claude called (`ID NAME JSON`), answered with call_tool_result (agenttools.c has the tools):
 *   the web, a view, the calendar read: a child (`rossini agent-tool`), its words the result; a view drawn is shown
 *     in what was said, as its picture;
 *   add_todo, add_event, change_todo: nothing is done: its card is put on the screen and waits for the word (the
 *     user, 2026-12-02: "Verbal approval can be given only when the user specifically uses the word approved.
 *     Otherwise the user is free to say anything else after that"). heard() listens: "approved" does it at once,
 *     "cancel" drops it; anything else leaves it waiting, and a new call replaces it;
 *   answer_note: what became of it. */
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
	if (call != C_OFF && call != C_ENDING) {
		char url[80];
		if (j->view && out && !strncmp(out, "Shown", 5) && agent_view_url(j->view, url, sizeof(url))) line_add(3, url), redraw(RD_FAST);
		if (out && strlen(out) > 7300) {   /* (a call's result line holds ~7.5 kB: a long one cut where it says so) */
			static char cut[7500];
			snprintf(cut, sizeof(cut), "%.7100s\n[Cut here: the rest didn't fit. Read less at once (offset and limit) or search.]", out);
			call_tool_result(j->id, cut);
		} else call_tool_result(j->id, out && *out ? out : "That couldn't be done.");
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
	if (book_tool) {   /* the book's: as the chat's turn runs them (`rossini bookchat-tool DIR NAME ARGS`) */
		ToolJob *j = calloc(1, sizeof(*j));
		size_t jl = strlen(js) * 4 + 16;
		char *qj = malloc(jl), *cmd = malloc(jl + 2400), qs[900], qd[1500];
		if (!j || !qj || !cmd) { free(j), free(qj), free(cmd); call_tool_result(id, "That couldn't be done."); return; }
		snprintf(j->id, sizeof(j->id), "%s", id), snprintf(j->name, sizeof(j->name), "%s", name);
		sh_quote(qs, sizeof(qs), self_exe), sh_quote(qd, sizeof(qd), call_book()), sh_quote(qj, jl, js);
		snprintf(cmd, jl + 2400, "exec %s book-tool %s %s %s 2>/dev/null", qs, qd, name, qj);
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
	snprintf(marks, sizeof(marks), "%s/chats/.voice-skills", kapps_home);
	sh_quote(qs, sizeof(qs), self_exe), sh_quote(qm, sizeof(qm), marks), sh_quote(qj, jl, js);
	snprintf(cmd, jl + 2400, "exec %s agent-tool %s %s %s 2>/dev/null", qs, name, qj, qm);
	spawn(cmd, tool_done, j);   /* (tool_done comes even if it couldn't start) */
	free(qj), free(cmd);
}
static void back_to_chat(void);
static void on_call(const char *what, const char *v, void *ctx) {
	(void)ctx;
	if (!strcmp(what, "wave")) {   /* (what the mic hears: the glyph's row alone, nothing else drawn) */
		vglyph_wave(&vg, v);
		if (call != C_OFF && call != C_ENDING && top() == &agent_call_screen) vglyph_frame(&vg, 1);
		return;
	}
	if (!strcmp(what, "state")) {
		if (note_soft) note[0] = 0, note_soft = 0;
		call = !strcmp(v, "listening") ? C_LISTENING : !strcmp(v, "hearing") ? C_HEARING : !strcmp(v, "thinking") ? C_THINKING : C_SPEAKING;
		if (call == C_THINKING) draft_open = 0, pieces_out = 0, bt_follow = 1;   /* (sent: the next words are a new bubble) */
	} else if (!strcmp(what, "holding")) {
		pieces_out = atoi(v);
	} else if (!strcmp(what, "heard+")) {   /* (continuation chunk of the same >30 s hold: appends to current bubble) */
		if (draft_open && nlines && who[nlines - 1] == 0) said_more(nlines - 1, v), said_save();
		else line_add(0, v), draft_open = 1;
		bt_follow = 1;
		logm("butler: held+: %.120s", v);
		heard(v);
	} else if (!strcmp(what, "heard")) {   /* (a distinct PTT press written out: its own bubble, kept for Send) */
		line_add(0, v), draft_open = 1, bt_follow = 1;
		logm("butler: held: %.120s", v);
		heard(v);
	} else if (!strcmp(what, "you") || !strcmp(what, "typed")) {
		draft_open = 0, bt_follow = 1;
		line_add(0, v);
		logm("butler: you: %.120s", v);
		heard(v);
	} else if (!strcmp(what, "agent")) line_add(1, v);   /* (a sentence as it starts to be said: shown then, not at the turn's end) */
	else if (!strcmp(what, "cut")) {
		if (nlines && who[nlines - 1] == 1) said_more(nlines - 1, "…"), said_save();
		return;
	} else if (!strcmp(what, "err")) snprintf(note, sizeof(note), "%s", v), note_soft = 0;
	else if (!strcmp(what, "unheard")) {
		snprintf(note, sizeof(note), "Nothing was heard: hold the dots while you speak"), note_soft = 1;
	}
	else if (!strcmp(what, "tool")) tool_do(v);
	else if (!strcmp(what, "ending")) { call = C_ENDING; return; }
	else if (!strcmp(what, "ended")) {   /* (the glyph's two-level frames leave their traces: one flash takes them) */
		call = C_OFF, pn = 0, pn_line = -1, holding = pieces_out = draft_open = 0, bt_follow = 1, bt_off = 0;
		/* back to the chat it was talked in, its box under what was said (2026-12-04 evening: "‹ End goes back to
		 * typing with the whole conversation still there"; the Agent's home until then); an error that ended it is
		 * read here first */
		if (top() == &agent_call_screen && !(note[0] && !note_soft)) note[0] = 0, back_to_chat();
		redraw(RD_FLASH);
		return;
	}
	redraw(RD_FAST);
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
	snprintf(marks, sizeof(marks), "%s/chats/.voice-skills", kapps_home);
	write_file(marks, "");   /* (the skills given in this call: none yet) */
	pn = 0, pn_line = -1;
	CallOpts o = {.owner = "Voice mode", .model = mid, .ptt = ptt_on(), .voice = v, .speed = speed_x(), .prompt = prompt,
		      .tools = tools, .can_end = 1, .first = first, .wave = 1, .long_replies = long_replies()};
	vglyph_reset(&vg, 0);
	if (!call_start(&o, on_call, NULL, why, sizeof(why))) { snprintf(note, sizeof(note), "%s", why); return; }
	call = C_STARTING, note[0] = 0, holding = pieces_out = draft_open = 0;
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
/* (rossini.h) Voice mode in front and its call started with TEXT as the first thing said (Journal's Start a
 * conversation, Send to Assistant): 0 when it can't be (the lock, a call on, no Wi-Fi, no headset for calls) */
/* (2026-12-02: for an hour this opened the Python app's Voice mode, pyapps/agent/voice.py, which called at once and had
 * no model, voice or speed on its screen. The user: "I didn't ask for that to be changed..". Since 2026-12-04 evening
 * there is no Voice mode of its own: a chat is typed or talked, and Talk beside its box brings this screen up with the
 * call already ringing) */
void agent_call_open(void) {   /* (rossini.h) a call in a new chat, about nothing */
	if (top() != &agent_call_screen) push(&agent_call_screen);
	if (call == C_OFF) talk_set[0] = 0, start();
	redraw(RD_FAST);
}
/* (rossini.h's bookchat_voice_resume, set by rossini: Talk in a chat that has begun) the filed chat chats/NAME (its
 * .book: what it is about; its .set: its settings) talked on at once: what was said shown, the call told it and
 * written on in the same file */
void agent_call_resume(const char *name) {
	char p[700], b[VMAX * 1000 + 100];
	if (call != C_OFF) { if (top() != &agent_call_screen) push(&agent_call_screen); return; }
	if (top() != &agent_call_screen) push(&agent_call_screen);   /* (its enter: about nothing, nothing said) */
	snprintf(p, sizeof(p), "%s/chats/%s", kapps_home, name);
	snprintf(chat, sizeof(chat), "%s", name);
	char *all = malloc(4 << 20);
	if (all && read_file(p, all, 4 << 20) <= 0) all[0] = 0;
	loading = 1;
	for (char *l = all; l && *l;) {   /* {"role":…,"content":…} a line */
		char *e = strchr(l, '\n');
		if (e) *e = 0;
		static jtok t[64];
		int nt = json_parse(l, strlen(l), t, 64), r = nt > 0 ? json_get(l, t, 0, "role") : -1, c = nt > 0 ? json_get(l, t, 0, "content") : -1;
		if (r >= 0 && c >= 0 && t[c].type == J_STR) {
			char *txt = json_strdup(l, t, c);
			if (txt && *txt) line_add(json_eq(l, t, r, "assistant") ? 1 : 0, txt);
			free(txt);
		}
		l = e ? e + 1 : NULL;
	}
	free(all);
	loading = 0;
	snprintf(p, sizeof(p), "%s/chats/%.*s.book", kapps_home, (int)(strlen(name) > 6 ? strlen(name) - 6 : strlen(name)), name);
	if (read_file(p, b, sizeof(b)) > 0)   /* (what it is about: "DIR TAB TITLE" a line) */
		for (char *l = b; *l;) {
			char *e = strchr(l, '\n'), *tb = strchr(l, '\t');
			if (e) *e = 0;
			if (tb && tb != l) { *tb = 0; voice_add(l, tb + 1); }
			l = e ? e + 1 : l + strlen(l);
		}
	snprintf(talk_set, sizeof(talk_set), "%s/chats/%.*s.set", kapps_home, (int)(strlen(name) > 6 ? strlen(name) - 6 : strlen(name)), name);
	if (!exists(talk_set)) talk_set[0] = 0;   /* (a chat that began as a call: the settings of now) */
	resumed = nlines > 0;
	call_nv = nv;
	logm("butler: %s talked on (%d lines, about %d)", name, nlines, nv);
	start();
	redraw(RD_FAST);
}
/* (rossini.h's bookchat_voice_new) Talk in a chat not begun: a call about its items (DIRS, TITLES), with the settings
 * of now (config/'s) */
void agent_call_new(const char *const *dirs, const char *const *titles, int n) {
	if (call != C_OFF) { if (top() != &agent_call_screen) push(&agent_call_screen); return; }
	if (top() != &agent_call_screen) push(&agent_call_screen);
	for (int i = 0; i < n; i++) { const char *why = voice_add(dirs[i], titles[i]); if (why) logm("butler: %s: %s", titles[i], why); }
	talk_set[0] = 0;
	start();
	redraw(RD_FAST);
}
void agent_call_open_about(const char *dir, const char *title) {   /* (rossini.h; Journal's Share with Agent › Voice: a new
	chat about the entry, talked in at once) */
	agent_article_new(dir, title);
	agent_call_new(&dir, &title, 1);
}
int agent_call_ptt_button(void) {   /* (rossini.h) the headset's Play in a Voice mode call with push to talk: Talk, then Send */
	if (call == C_OFF || call == C_ENDING || call == C_STARTING || !ptt_on()) return 0;
	if (call == C_HEARING) call_send();
	else call_talk();
	logm("butler: the headset's Play: %s", call == C_HEARING ? "send" : "talk");
	return 1;
}   /* (rossini.h) from the Agent's home: ‹ goes back there */
int agent_call_with(const char *text) {   /* (rossini.h) */
	if (lock_showing() || call_busy() || !call_cmd || !wifi_online() || !headset_stack()) return 0;
	if (top() != &agent_call_screen) push(&agent_call_screen);
	start_as(text);
	if (call == C_OFF) return 0;
	logm("butler: the call begins with what was handed (%zu characters)", strlen(text));
	redraw(RD_FAST);
	return 1;
}

/* ---- the screen ------------------------------------------------------------------------------------------------------------ */
enum { HOT_CALL = 1, HOT_VOICE, HOT_PTT = 50, HOT_SEND };
static void icon_phone(double cx, double cy, double s, int g) {   /* a handset: the arc and its two ends */
	arc(cx, cy, s * 0.42, s * 0.16, 200, 340, g);
	disc(cx - s * 0.40, cy - s * 0.12, s * 0.13, g);
	disc(cx + s * 0.40, cy - s * 0.12, s * 0.13, g);
}
void icon_agent_call(double cx, double cy, double s, int g) {   /* (rossini.h) its tile: a bow tie */
	double xy[] = {cx - s * 0.36, cy - s * 0.20, cx, cy, cx - s * 0.36, cy + s * 0.20};
	polygon(xy, 3, g);
	double xy2[] = {cx + s * 0.36, cy - s * 0.20, cx, cy, cx + s * 0.36, cy + s * 0.20};
	polygon(xy2, 3, g);
	disc(cx, cy, s * 0.08, g);
}
/* the screen, top down (2026-11-30, the user: "Voice controls should be at the top", "The model selector should be on the
 * screen as well", "greatly reduce the size of the call button.. to give more space for the convo"): the model (three
 * choices), the voice › and the speed − 1× +, then a small call button with the state beside it, then what was said
 * as the Agent's chat shows it: your words in a dotted bubble on the right, its words as text on the left. The model
 * and the voice are greyed in a call (they are the call's from its start); the speed changes it from the next sentence */
#define CTL_H 64.0
#define GPAD 12.0     /* (the glyph's button: its frame this far round the dots) */
#define SEND_W 150.0
#define LINE_PT 9.0   /* (the chat's own size, T_PT: the user, 2026-12-04, "The font for an active voice chat is slightly larger than … thread viewing mode. Let's make the smaller font default") */
#define BUB_PX 18.0
#define BUB_PY 10.0
#define TAIL_H 16.0
#define CARD_H 190.0
static double said_h(int i, double w) {   /* line I's height as drawn (a bubble's with its tail), and the gap after it */
	if (who[i] == 2) return CARD_H + 24;
	if (who[i] == 3) { int vw, vh; return agent_view_file(lines[i], &vw, &vh) ? vh + 18 : 0; }
	double tw = who[i] ? w : w * 0.8 - 2 * BUB_PX;
	double h = text_lines(SANS, LINE_PT, tw, lines[i]) * line_h(SANS, LINE_PT);
	return (who[i] ? h : h + 2 * BUB_PY + TAIL_H) + 18;
}
/* what the Assistant did, as a thing (the user, 2026-11-30: "a nice cute calendar event, todo item … skeuomorphic
 * scribble on a sticky note or a calendar event or post card with date/time like an invitation"): a to-do is a
 * sticky note, its words in marker, its corner turned up; an event an invitation: a torn-off calendar leaf (the month
 * in a black band, the day big) beside the title in script and the time */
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
/* the voice and its speed, in the header as the chat's (the user, 2026-12-04: "I like how the text chat has the voice
 * icon with down chevron.. we should have our voice select and speed select on the top bar - always always"): the
 * speaking head and a ▾, a tap the chat's card (bookchat_voice_card); a speed changed there is the call's from its next
 * sentence (a voice, from the next call) */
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
/* a call's screen (2026-12-04 evening): the header ‹ End and the voice ▾; what was said fills it; at the foot what the
 * call is doing and, at the right of that line, Push to talk (a small button: "Or maybe it should be right along the
 * right side of the screen at the bottom... small text button"), then the voice's glyph (with push to talk the button
 * you hold to talk, Send beside it). Out of a call (one that couldn't start): the note, and Call to try again */
static void bt_draw(void) {
	clear_screen(WHITE);
	int in_call = call != C_OFF;
	double bottom = DH - 24, w = DW - 2 * MARGIN, y = HEADER_H + 16;
	if (in_call) header_end(call == C_ENDING ? "Ending…" : "End");   /* (‹ End hangs up) */
	header(in_call ? "" : "Talk", NULL, 0);
	/* (the voice ▾ right after ‹ End, where the chat has it after its title: the user, 2026-12-04, "it should be
	 * consistent when we're viewing an old thread and hug the left side") */
	const char *el = call == C_ENDING ? "Ending…" : "End";
	vb_x = in_call ? 12 + (30 + 18 + 12 + text_w(BOLD, 11.5, el) + 26) + 20 : 76 + text_w(SEMI, 15, "Talk") + 16;
	voice_button(vb_x);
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
	double bh2 = vglyph_h(&vg) + 2 * GPAD, by = DH - 24 - bh2, sy = by - 50;
	if (in_call) {
		int pt = ptt_on(), held = holding || call == C_HEARING;
		if (pt) {
			vg.cols = (int)((w - SEND_W - 20 - 2 * GPAD) / VG_P);
			double gw = vglyph_w(&vg) + 2 * GPAD;
			vg.x = MARGIN + GPAD, vg.y = by + GPAD;
			gbox = (Rect){(int)MARGIN, (int)by, (int)gw, (int)bh2};
			round_frame(MARGIN, by, gw, bh2, 22, held ? 7 : 2.5, BLACK);
			button(HOT_SEND, DW - MARGIN - SEND_W, by, SEND_W, bh2, "Send", draft_open || pieces_out > 0);
		} else {
			vg.cols = 0, vg.x = (DW - VG_W) / 2, vg.y = by + GPAD;
			gbox = (Rect){0, 0, 0, 0};
		}
		vglyph_draw(&vg);
		/* (one line, no hint beside it: the user, 2026-12-04, "I don't need it to say 'Your turn' but instead 'hold
		 * below to talk'") */
		const char *s1 = call == C_STARTING ? "Calling…" : held ? "Hearing you" : pt && pieces_out > 0 ? "Writing out…"
			       : call == C_LISTENING ? (pt ? "Hold below to talk" : "Listening") : call == C_HEARING ? "Hearing you"
			       : call == C_THINKING ? "Thinking" : call == C_SPEAKING ? "Speaking" : "Ending…";
		const char *pl = pt ? "Push to talk: On" : "Push to talk: Off";
		double pw = text_w(SANS, 8.5, pl) + 36, ph = 44, px = DW - MARGIN - pw, py = sy + 1;
		text_box(SEMI, 10, MARGIN, sy, px - MARGIN - 12, 44, LEFT, BLACK, s1);
		if (pt) round_rect(px, py, pw, ph, ph / 2, BLACK);
		else round_frame(px, py, pw, ph, ph / 2, 2, BLACK);
		text_box(SANS, 8.5, px, py, pw, ph, CENTRE, pt ? WHITE : BLACK, pl);
		hot_shape(HOT_PTT, px - 10, py - 10, pw + 20, ph + 20, px, py, pw, ph, ph / 2);
	} else {   /* (Call: to try again, where the glyph is in a call) */
		round_rect(MARGIN, by, w, bh2, 22, WHITE);
		round_frame(MARGIN, by, w, bh2, 22, 3, BLACK);
		double lw = text_w(BOLD, 14, "Call"), ix = DW / 2 - (lw + 70) / 2;
		icon_phone(ix + 22, by + bh2 / 2 + 4, 48, BLACK);
		text_box(BOLD, 14, ix + 70, by, lw + 10, bh2, LEFT, BLACK, "Call");
		hot_shape(HOT_CALL, MARGIN, by - 10, w, bh2 + 20, MARGIN, by, w, bh2, 22);
	}
	bottom = sy - 10;
	hline(MARGIN, DW - MARGIN, y, 1, LIGHT);
	/* what was said: scrollable transcript, auto-following the newest at the foot unless the user scrolled up */
	double top = y + 14, view = bottom - top, total = 0;
	for (int i = 0; i < nlines; i++) total += said_h(i, w);
	bt_view_top = top, bt_view_bot = bottom;
	bt_max_off = total > view ? total - view : 0;
	if (bt_follow) bt_off = bt_max_off;
	else if (bt_off < 0) bt_off = 0;
	else if (bt_off > bt_max_off) bt_off = bt_max_off, bt_follow = 1;
	double ly = top - bt_off;
	Rect old = current_clip();
	set_clip(drect(0, top, DW, view));
	for (int i = 0; i < nlines; i++) {
		double hgt = said_h(i, w);
		if (ly + hgt > top - 4 && ly < bottom) {
			if (who[i] == 2) tool_card(lines[i], ly, w);
			else if (who[i] == 3) {   /* a view's picture, whole or not at all */
				int vw, vh;
				const char *vp = agent_view_file(lines[i], &vw, &vh);
				if (vp && ly >= top - 1) {
					Gray g = image_load(vp, dpx(vw), dpx(vh));
					if (g.px) image_draw(&g, dpx(MARGIN + (w - vw) / 2), dpx(ly)), gray_free(&g);
				}
			} else if (who[i]) text_wrap(SANS, LINE_PT, MARGIN, ly, w, 0, 0, LEFT, BLACK, lines[i]);
			else {   /* yours: a dotted bubble on the right, as your questions in the Agent's chat */
				double tw = w * 0.8 - 2 * BUB_PX, one = text_w(SANS, LINE_PT, lines[i]);
				double bw2 = (one < tw ? one : tw) + 2 * BUB_PX, bx = DW - MARGIN - bw2;
				dotted_bubble(bx, ly, bw2, hgt - 18 - TAIL_H, 20);
				text_wrap(SANS, LINE_PT, bx + BUB_PX, ly + BUB_PY, bw2 - 2 * BUB_PX + 1, 0, 0, LEFT, BLACK, lines[i]);
			}
		}
		ly += hgt;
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
/* back to the chat it was talked in (its file reopened there: typed on, or talked again) */
static void back_to_chat(void) {
	char n[64];
	snprintf(n, sizeof(n), "%s", chat);
	pop();
	if (n[0]) agent_back_from_call(n);
}
static void bt_event(const Ev *e) {
	/* push to talk: a finger down on the glyph talks, its lift writes it out (the next words join your bubble) */
	if (e->type == EV_DOWN && call != C_OFF && call != C_STARTING && call != C_ENDING && ptt_on() && gbox.w > 0 &&
	    e->x0 >= gbox.x && e->x0 < gbox.x + gbox.w && e->y0 >= gbox.y && e->y0 < gbox.y + gbox.h) {
		holding = 1, bt_follow = 1;
		call_talk();
		logm("butler: held to talk");
		redraw_area(drect(gbox.x - 8, gbox.y - 60, DW - gbox.x, gbox.h + 68));   /* (the frame and the line over it, at once) */
		return;
	}
	if (e->type == EV_UP && holding) {
		holding = 0;
		if (call == C_HEARING) {
			call_pause();
			if (!pieces_out) pieces_out = 1;   /* (synced to exact pending count by helper's `holding N`) */
		}
		logm("butler: let go: written out");
		redraw(RD_FAST);
		return;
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
	int back = e->type == EV_TAP && e->hot == HOT_BACK;   /* (‹ only: no swipe goes back since 2026-12-05, #183) */
	if (back && call != C_OFF) {   /* (in a call ‹ hangs up; again, out of it, goes back) */
		if (call != C_ENDING) hang_up();
		redraw(RD_FAST);
		return;
	}
	if (back) { back_to_chat(); return; }
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_VOICE) { agent_voice_card(vb_x, voice_changed); return; }
	if (e->hot == HOT_PTT && call != C_OFF) {   /* (in a call: the helper at once, and the next call's) */
		ptt_set(!ptt_on());
		call_ptt(ptt_on());
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_SEND && call != C_OFF && call != C_ENDING) {   /* (what you said, all of it, answered) */
		if (!draft_open && !pieces_out) return;
		call_send();
		logm("butler: send");
		return;   /* (the helper's state line redraws: Thinking) */
	}
	if (e->hot == HOT_CALL && call == C_OFF) resumed = nlines > 0, start(), redraw(RD_FAST);
}
static void bt_leave(void) { hang_up(); }   /* (leaving the screen ends the call: the app's other screens don't show it) */
static void bt_enter(void) {
	agent_models_refresh();   /* (the Studio's models asked for again: once in 10 minutes) */
	bt_follow = 1, bt_off = 0;
	if (call == C_OFF) note[0] = 0, said_clear(), nv = call_nv = 0, talk_set[0] = 0;   /* (a new call, about nothing, unless told) */
	if (getenv("KAPPS_PREVIEW") && !nlines) {   /* (previews: a conversation under the controls) */
		line_add(0, "What's a good book for a long train ride?");
		line_add(1, "Try The Remains of the Day by Kazuo Ishiguro. It's quiet, funny and sad, and it fits a long journey.");
		line_add(0, "Is it long?");
		line_add(1, "About two hundred and fifty pages, so a few hours of reading.");
	}
}
Screen agent_call_screen = {.name = "butler", .enter = bt_enter, .draw = bt_draw, .event = bt_event, .leave = bt_leave, .moves = 1};

