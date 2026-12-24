#ifndef CYBERSLATE_ICONS_H
#define CYBERSLATE_ICONS_H
/* app icons: draw icon_tile (black) first, then the glyph in WHITE */
void icon_tile(double cx, double cy, double s);
void icon_kindle(double cx, double cy, double s, int g);
void icon_ssh(double cx, double cy, double s, int g);
void icon_chat(double cx, double cy, double s, int g);
void icon_bubble(double cx, double cy, double s, int g);
void icon_speaking_head(double cx, double cy, double s, int g);   /* (Books: read aloud, 🗣️) */
void icon_agent(double cx, double cy, double s, int g);           /* the Agent: a speech bubble with a spark */
void icon_bot_head(double cx, double cy, double s, int g);        /* alias for icon_agent (Reader: BookChat) */
/* BookChat's tool calls: read (an open book), grep (a magnifier), search (a magnifier with a sparkle: ranked),
 * ls (a list); anything else a dot */
void icon_tool(const char *name, double cx, double cy, double s, int g);
void icon_news(double cx, double cy, double s, int g);     /* newspaper (Today) */
void icon_trash(double cx, double cy, double s, int g);    /* a small bin (a delete: the header's "trash", a card's) */
void icon_localsend(double cx, double cy, double s, int g); /* an arrow down into a tray (LocalSend tile and header icon) */
void icon_paper(double cx, double cy, double s, int g);    /* a paper (Papers) */
/* a speech bubble for the user's own words: a dotted outline, its small tail (16 high) under its bottom right */
void dotted_bubble(double x, double y, double w, double h, double r);
/* Messages' two protocols, and Storytime's tile */
void icon_whitenoise(double cx, double cy, double s, int g);      /* a cloud of a speech bubble: shh */
void icon_bitchat(double cx, double cy, double s, int g);         /* a speech bubble holding a three-node mesh */
void icon_storytime(double cx, double cy, double s, int g);       /* a pop-up castle book, a dragon, a moon, sparkles */
/* the twinkle in icons drawn on a 0–100 grid (corner (LEFT_X, TOP_Y), a unit SCALE design units) */
void icon_sparkle(double left_x, double top_y, double scale, double x, double y, double r, int g);
/* a tile drawn between these looks the same in dark mode as in light (DOTS: its edge is dotted_frame's) */
void tile_dark_begin(void);
void tile_dark_end(double cx, double cy, double s, int dots);
void dotted_frame(double cx, double cy, double s, double out);   /* a utility tile's dotted border, inset outward by OUT */
void icon_moon(double cx, double cy, double r, int g, int bg);   /* a crescent (BG: the colour around it) */
/* status bar */
void icon_sun(double cx, double cy, double s, int g);
void icon_wifi(double cx, double cy, double s, int on, int g);
#endif
