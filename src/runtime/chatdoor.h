/*
 * chatdoor.h — the way from C to Blank Slate (pyapps/blankslate: the voice that knows nothing of the owner). A chat
 * is opened there by an item put in its inbox ({"kind": "open", …}: sessionkit.goto_open) and the app opened at
 * "open"; its kept chats are read from the list it writes (blankslate/chats.tsv: sessionlog).
 */
#ifndef CYBERSLATE_CHATDOOR_H
#define CYBERSLATE_CHATDOOR_H
#include <stddef.h>
#include "ui.h"
#define CHAT_APP "blankslate"
typedef struct { char id[40], title[200], about[200]; long when; int turns, pending, live; } ChatRef;   /* id "held": the one in front; LIVE: an answer coming */
/* the kept chats, newest first: all of them (KEY NULL) or the ones with KEY; how many */
int chat_list(const char *key, ChatRef *out, int max);
/* a thing of the Reader's cache (DIR: a book, a paper, an article, a recording's transcript) as a chat's key */
void chat_key_of(const char *dir, char *key, size_t n);
int chat_new(void);                                             /* a fresh chat; 0: the app isn't here */
int chat_about(const char *dir, const char *title, int fresh);   /* about DIR: its last chat again, or FRESH: a new one */
int chat_about_pick(const char *dir, const char *title);         /* … its chats to choose from (a new one when there are none) */
int chat_take(const char *id);                                   /* a kept chat taken up again */
int chat_add(const char *dir, const char *title);                /* DIR added to the chat in front (the picker's choice) */
extern Screen chat_picker_screen;                                /* (chatpick.c) Books, Papers, Articles, Listening */
int chat_take_key(const char *key, const char *id);              /* … one with KEY (ID NULL: the newest); 0: there is none */
/* a chat that has begun: USER sent to the model (SHOWN in its bubble, if given) and ANSWER its reply, tagged KEY */
int chat_seed(const char *user, const char *shown, const char *answer, const char *key);
int chat_start(const char *text);                                /* a new chat, TEXT its first message, sent */
extern void (*chat_listen_at)(const char *dir, double s);        /* a recording played from S seconds (< 0: where it was) */
/* an article kept under cache/books/article-HASH/ (meta: kind=article, app, source; paper.md), HASH of APP and KEY
 * (TITLE if KEY is empty): 0 = written, DIR its folder */
int chat_article_cache(const char *app, const char *key, const char *title, const char *author, const char *url,
		       const char *md, char *dir, size_t dn, int *words);
#endif
