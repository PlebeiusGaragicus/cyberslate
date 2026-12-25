/*
 * app_papers.h — what Papers' row in the app table names (src/shell/app_apps.c), and what its files share: the papers
 * (app_papers.c) and the arXiv topics it follows (papers_topics.c: config/papers-topics.txt). Files: papers_files.h.
 */
#ifndef APP_PAPERS_H
#define APP_PAPERS_H
#include "ui.h"

extern Screen papers_screen, papers_topics_screen, paper_screen, papers_choose_screen;
void papers_open_tab(int tab);
double papers_settings(double y);
int papers_settings_tap(const Ev *e);

#define FOLLOW_MAX 24   /* the topic menu's rows; past 12 it lays them two across */
int papers_followed(char out[][24], int max);   /* the ids followed, in the order chosen (the default eight if none set) */
const char *papers_cat_name(const char *id);    /* its name ("Machine learning"); NULL: not an arXiv category */
extern int papers_topics_rev;                   /* +1 at each change */

#endif
