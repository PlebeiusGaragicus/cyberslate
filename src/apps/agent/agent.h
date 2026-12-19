/*
 * agent.h — the Assistant's page (agent_home.c), the models the slate asks (models.c) and the voice answers are
 * read aloud in (readaloud.c). The chats themselves are Python: pyapps/assistant and pyapps/blankslate (chatdoor.h).
 */
#ifndef CYBERSLATE_AGENT_H
#define CYBERSLATE_AGENT_H
#include <stddef.h>
#include "ui.h"

extern Screen agent_home_screen, agent_models_screen;
double agent_settings(double y);         /* Apps › hold Assistant: its rows (RApp.settings) */
int agent_settings_tap(const Ev *e);

/* the voice and speed answers are read aloud in, by a call and by the Python apps that speak (bot-voice.conf) */
void readaloud_apply(void);
const char *readaloud_voice(void);
int readaloud_rate(void), readaloud_nrates(void);
double readaloud_rate_x(int i);
void readaloud_rate_set(int r);
void readaloud_pick(void (*after)(void));

/* models (models.c, llm_core.c) */
int agent_models_main(int argc, char **argv);
void agent_models_refresh(void);         /* cache/models.txt asked for again, once in ten minutes at most */
void agent_default_model_open(void);     /* the screen that chooses the default */
int llm_models(char *def, size_t dn, char *cur, size_t cn);   /* the default model, twice; 0 = an endpoint is set up */
void studio_default_model(char *o, size_t n);
void studio_chosen_default(char *o, size_t n);
int studio_set_default(const char *id);
typedef struct { char name[160], efforts[120], def[24]; long context; int thinks; } LlmModel;
int llm_model_meta(const char *id, LlmModel *m);
int llm_effort_rank(const char *e);
const char *llm_effort_for(const LlmModel *m, const char *choice);
extern const char *const LLM_EFFORT_NAMES[7];   /* none … max, lowest first (llm_core.c) */
int book_tool_main(int argc, char **argv);   /* `cyberslate book-tool` (bookctx.c) */
#endif
