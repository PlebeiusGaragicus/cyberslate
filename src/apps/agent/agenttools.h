/* agenttools.h — the Agent's abilities for its own (C) screens: web, views, and calendar & to-do tools.
 * agenttools.c implements each tool. */
#ifndef AGENTTOOLS_H
#define AGENTTOOLS_H
#include <stddef.h>

#define AGENT_VIEW_W 682.0   /* a view's width as a chat draws it (agent_chat.c's text column), design units */

enum { AT_WEB = 1, AT_CAL = 2, AT_VIEWS = 4, AT_ALL = 7 };   /* the sets of abilities (Web, To-do & calendar, Generative UI) */
/* the tools of SETS as a "tools" array (malloc'd; NULL: none): Claude's shape or chat completions' */
char *agent_tools_json(int sets, int claude);
int agent_tool_is(const char *name);
char *agent_tools_prompt_for(int sets);   /* "## Abilities …" for the sets SETS (AT_*): malloc'd */
/* One call done: its result for the model (malloc'd). CONV: the conversation's file (a skill given once is found in it);
 * VOICE: CONV is a call's own file of skills given, added to here; no cap on the web for one answer. */
char *agent_tool(const char *name, const char *args, const char *conv, int voice);
void agent_tool_skills_from(long off);   /* a skill given before byte OFF of CONV is given again (a model that is sent earlier answers as text alone) */
void agent_tool_chip(const char *name, const char *args, char *out, int n);   /* a chip's words */
const char *agent_tool_icon(const char *name);                               /* icon_tool's name for it */
void agent_view_path(const char *view, char *p, size_t n);                   /* a view's picture: chats/views/HASH.png */
int agent_view_url(const char *view, char *u, size_t n);                     /* … as an address rich.c takes for a picture; 0: none drawn */
const char *agent_view_file(const char *url, int *w, int *h);                /* that address's file and size (rich.c's image callback) */
/* What add_todo, add_event or change_todo (ARGS) would do, for the user to approve: 1, or 0 and why in head. inbox
 * (malloc'd): what Calendar is handed on their yes (agent_note_do, which frees it). */
typedef struct {
	char head[140];   /* the question ("Add this to your To-do list?") */
	char yes[24], no[24];
	char card[600];   /* as agent_call.c's card: "todo\tTITLE\tWHEN" | "event\tTITLE\tYYYY-MM-DD\tHH:MM" */
	char what[400];   /* in words, for the model */
	char done[400];   /* what the model is told once it is done */
	char *inbox;
	int form;         /* an event: Calendar's form opens for Save */
} AgentNote;
int agent_note(const char *name, const char *args, AgentNote *n);
void agent_note_do(AgentNote *n);
void agent_call_note_card(const char *card, double y, double w);   /* agent_call.c: the sticky note, the invitation */
int agent_tool_main(int argc, char **argv);                                  /* `rossini agent-tool NAME ARGS [SKILLS_FILE]` */
#endif
