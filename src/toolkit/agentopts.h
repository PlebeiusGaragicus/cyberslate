/* agentopts.h — the look of a choice of model or voice (agentopts.c): a caption, a pill that names what is chosen, and
 * the card of what there is to choose from. An app's Model and Voice settings in Apps use them. */
#ifndef AGENTOPTS_H
#define AGENTOPTS_H

#define OPT_CAP_H 34.0   /* a caption's height ("Model", "Voice") */
/* a caption over a row: Y its top; returns where the row goes */
double opt_caption(double y, const char *label);
/* a pill the whole width: KICKER over NAME (NULL: none chosen), a tap is HOT_ID. Returns the row's bottom */
double pick_pill(double y, const char *kicker, const char *name, int hot_id);
/* a card over the screen: TITLE, a note under it, a row a model (IDS, NAMES: copied), CUR's black; a tap on a row is
 * PICK(id), then the card closes; a tap beside it closes it */
void model_card_open(const char *title, const char *note, const char *const *ids, const char *const *names, int n, const char *cur,
		     void (*pick)(const char *id));
#endif
