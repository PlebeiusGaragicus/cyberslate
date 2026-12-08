/* agentopts.h — the Agent's options as a new chat and Voice mode both show them (agentopts.c): the Model row (two
 * providers, each a card of its models) and the Tools (a chip a set). */
#ifndef AGENTOPTS_H
#define AGENTOPTS_H

#define OPT_CAP_H 34.0   /* a caption's height ("Model", "Tools", "Conversation style") */
/* a caption over a row: Y its top; returns where the row goes */
double opt_caption(double y, const char *label);
/* "Model": a pill of two halves, Anthropic and Studio, each with its model's name under it (NULL: none chosen there),
 * the provider in use black; a tap on a half is HOT_A or HOT_S. Returns the row's bottom */
double model_row(double y, int studio, const char *anthropic_name, const char *studio_name, int hot_a, int hot_s);
/* the same look, one provider the whole width (an app's Model or Voice setting): KICKER over NAME, a tap is HOT_ID */
double pick_pill(double y, const char *kicker, const char *name, int hot_id);
/* a card over the screen: TITLE, a note under it, a row a model (IDS, NAMES: copied), CUR's black; a tap on a row is
 * PICK(id), then the card closes; a tap beside it closes it */
void model_card_open(const char *title, const char *note, const char *const *ids, const char *const *names, int n, const char *cur,
		     void (*pick)(const char *id));
/* "Tools": a chip with a box a set (Web, To-do & calendar, Generative UI: agenttools.h's AT_* in that order), SETS
 * those ticked; set i's tap is HOT0 + i. Returns the row's bottom */
#define OPT_NSETS 3
extern const int OPT_SET_BIT[OPT_NSETS];
double tool_chips(double y, int sets, int hot0);
#endif
