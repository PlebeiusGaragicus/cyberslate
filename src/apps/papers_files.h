/*
 * papers_files.h — Papers › Files tab (ABVStudio GLM-OCR document queue, LocalSend upload,
 * paged Markdown reader, original scan page viewer, and Blank Slate handoff).
 */
#ifndef CYBERSLATE_PAPERS_FILES_H
#define CYBERSLATE_PAPERS_FILES_H
#include "ui.h"

enum {
	HOT_PTAB0        = 50,   /* 50 ArXiv, 51 Files */
	HOT_PF_RECEIVE   = 52,
	HOT_PF_PROVIDERS = 53,
	HOT_PF_ASK       = 54,
	HOT_PF_PAGES     = 55,
	HOT_PF_RETRY     = 56,
	HOT_PF_DEL       = 57,
	HOT_PF_ROW0      = 400,
};

void papers_files_enter(void);
void papers_files_resume(void);
void papers_files_leave(void);
void papers_files_tick(void);
int papers_files_syncing(void);
void papers_files_refresh_tap(void);
void papers_files_draw_bar_right(double x0, double y, double h);
void papers_files_draw_status(double y, double h);
void papers_files_draw_body(double list_y, double pager_y);
int papers_files_event(const Ev *e);

extern Screen papers_screen, papers_file_screen, papers_file_pages_screen;
int papers_ocr_req_main(int argc, char **argv);

#endif
