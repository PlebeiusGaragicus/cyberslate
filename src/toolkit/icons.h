#ifndef CYBERSLATE_ICONS_H
#define CYBERSLATE_ICONS_H
/* app icons: draw icon_tile (black) first, then the glyph in WHITE */
void icon_tile(double cx, double cy, double s);
void icon_kindle(double cx, double cy, double s, int g);
void icon_bitcoin(double cx, double cy, double s, int g);
void icon_library(double cx, double cy, double s, int g);
void icon_terminal(double cx, double cy, double s, int g);
void icon_sysmon(double cx, double cy, double s, int g);
void icon_ssh(double cx, double cy, double s, int g);
void icon_eink(double cx, double cy, double s, int g);
void icon_touch(double cx, double cy, double s, int g);
void icon_eye(double cx, double cy, double s, int g);
void icon_life(double cx, double cy, double s, int g);
void icon_ant(double cx, double cy, double s, int g);
void icon_slime(double cx, double cy, double s, int g);
void icon_unblock(double cx, double cy, double s, int g);
void icon_ambient(double cx, double cy, double s, int g);
void icon_zen(double cx, double cy, double s, int g);
void icon_photo(double cx, double cy, double s, int g);
void icon_notes(double cx, double cy, double s, int g);
void icon_chat(double cx, double cy, double s, int g);
void icon_bubble(double cx, double cy, double s, int g);
void icon_speaking_head(double cx, double cy, double s, int g);   /* (the Reader: Read Along, 🗣️) */
void icon_agent(double cx, double cy, double s, int g);           /* the Agent: a speech bubble with a spark */
void icon_bot_head(double cx, double cy, double s, int g);        /* alias for icon_agent (Reader: BookChat) */
/* BookChat's tool calls: read (an open book), grep (a magnifier), search (a magnifier with a sparkle: ranked),
 * ls (a list); anything else a dot */
void icon_tool(const char *name, double cx, double cy, double s, int g);
void icon_tree(double cx, double cy, double s, int g);
void icon_backup(double cx, double cy, double s, int g);
void icon_calendar(double cx, double cy, double s, int g);
void icon_news(double cx, double cy, double s, int g);     /* newspaper (Today) */
void icon_brain(double cx, double cy, double s, int g);    /* a brain (the Agent's thinking, under its box); on white */
void icon_trash(double cx, double cy, double s, int g);    /* a small bin (a delete: the header's "trash", a card's) */
void icon_localsend(double cx, double cy, double s, int g); /* an arrow down into a tray (LocalSend tile and header icon) */
void icon_paper(double cx, double cy, double s, int g);    /* a paper (Papers) */
void icon_nostr(double cx, double cy, double s, int g);
/* a speech bubble for the user's own words: a dotted outline, its small tail (16 high) under its bottom right */
void dotted_bubble(double x, double y, double w, double h, double r);
/* status bar */
void icon_sun(double cx, double cy, double s, int g);
void icon_wifi(double cx, double cy, double s, int on, int g);
void icon_battery(double x, double y, double w, double h, int pct, int charging, int g);
#endif
