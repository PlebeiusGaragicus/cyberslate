/*
 * agent.h — public interface to the Agent app (agent_chat.c, agent_call.c, llm.c).
 */
#ifndef CYBERSLATE_AGENT_H
#define CYBERSLATE_AGENT_H
#include <stddef.h>
#include "ui.h"

/* Screens */
extern Screen agent_screen, agent_home_screen, agent_picker_screen, agent_models_screen;
extern Screen agent_more_screen, agent_speed_screen, agent_call_screen, agent_book_chats_screen;

/* Chat & content entry points */
typedef struct { char name[24], title[160]; long when; int voice, turns; } AgentChatRef;   /* name "" = current chat */
extern int (*agent_online)(void);
void agent_online_changed(void);
void agent_headset_changed(void);
void agent_stop_turn(void);
void agent_ask(const char *book_dir, const char *title);
void agent_book_chats(const char *book_dir, const char *title);
void agent_open(const char *book_dir, const char *title, const char *name);
int agent_chats_about(const char *book_dir, AgentChatRef *out, int max);
void agent_article(const char *dir, const char *title);
void agent_article_new(const char *dir, const char *title);
int agent_article_cache(const char *app, const char *key, const char *title, const char *author, const char *url,
			const char *md, char *dir, size_t dn, int *words);
void agent_pick(const char *(*add)(const char *dir, const char *title));
int agent_item_kind(const char *dir);   /* 0 book, 1 paper, 2 article, 3 audio; -1 missing */
double agent_content_bars(double y, const char *const *title, const int *kind, int n, int x_hot0, const int *read,
			  int read_hot0, int add_hot, const char *const *tag);
double agent_bar_h(void);
extern void (*agent_listen_at)(const char *dir, double s);
void agent_listen_new(const char *dir, const char *title);
void agent_start(const char *text);
typedef struct { char name[40], title[160]; long when; int voice, turns; } AgentSeededRef;   /* name "" = current chat */
void agent_seed(const char *user, const char *answer, const char *key);
int agent_seeded_find(const char *key, char *out, size_t n);
int agent_seeded_list(const char *key, AgentSeededRef *out, int max);
int agent_seeded_resume(const char *key, const char *name);   /* name NULL = newest, "" = current, "STAMP.jsonl" = that chat */
void agent_model_label(char *o, size_t n);
void agent_settings_from_apps(void);
void agent_models_refresh(void);
void agent_default_model_open(void);
double agent_settings(double y);
int agent_settings_tap(const Ev *e);
void dotted_bubble(double x, double y, double w, double h, double r);
void agent_draw_audio_bubble(double bx, double ly, double bw, double bh, int secs, int playing, int syncing, int online_now);
void agent_sync_pending(void);
int agent_audio_syncing(const char *base);
int agent_call_owns_audio(const char *base);

/* Read-aloud voice/rate shared across apps (bot-voice.conf) */
void readaloud_apply(void);
const char *readaloud_voice(void);
int readaloud_rate(void), readaloud_nrates(void);
double readaloud_rate_x(int i);
void readaloud_rate_set(int r);
void readaloud_pick(void (*after)(void));

/* Voice calls (agent_call.c) */
int agent_call_with(const char *text);
void icon_agent_call(double cx, double cy, double s, int g);
void agent_call_open(void);
void agent_call_open_about(const char *dir, const char *title);
void agent_call_resume(const char *name);
void agent_call_new(const char *const *dirs, const char *const *titles, int n);
int agent_call_ptt_button(void);
int agent_call_capturing(void);
void agent_call_power_stop(void);
extern void (*agent_voice_resume)(const char *name);
extern void (*agent_voice_new)(const char *const *dirs, const char *const *titles, int n);
void agent_back_from_call(const char *name);
void agent_voice_card(double anchor_x, void (*changed)(void));
void agent_voice_save(char *name, size_t nn, const char *const *text, const int *agent, int n);

/* LLM engine, models, settings, and skills (llm.c) */
int agent_turn_main(int argc, char **argv);
int book_tool_main(int argc, char **argv);
int agent_models_main(int argc, char **argv);
int llm_models(char *def, size_t dn, char *cur, size_t cn);   /* 0 = configured */
void llm_next_model(const char *id);
const char *llm_next_model_id(void);
void llm_setting(const char *name, char *out, size_t n);
void llm_set_setting(const char *name, const char *value);
void llm_next_setting(const char *name, const char *value);
void llm_next_reset(void);
void llm_default_setting(const char *name, char *out, size_t n);
char *llm_mode_body(char *label, size_t ln);
int llm_tool_sets(void);
void llm_chat_set(const char *path);
long llm_context(void);
void studio_default_model(char *o, size_t n);
void studio_chosen_default(char *o, size_t n);
int studio_set_default(const char *id);
typedef struct { char name[160], efforts[120], def[24]; long context; int thinks; } LlmModel;
int llm_model_meta(const char *id, LlmModel *m);
int llm_effort_rank(const char *e);
const char *llm_effort_for(const LlmModel *m, const char *choice);
typedef struct { char name[32], label[64], length[12], thinking[12]; int order, hidden; char *body; } Skill;
int skills_load(Skill **out);
void skills_free(Skill *s, int n);
const Skill *skill_of(const Skill *s, int n, const char *text, const char **rest);
int llm_book_fits(long tokens, long context);
char *llm_voice_context(char *const *dirs, int n);
char *llm_book_tools_claude(void);
int llm_complete(const char *system, const char *user, int stream_fd, char **out, int *cut, char *err, size_t errn);
#endif
