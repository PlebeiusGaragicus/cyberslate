/*
 * cab_web.h — read-only Markdown -> HTML viewer for the Assistant's cabinet
 * (CYBERSLATE_HOME/assistant/cabinet/), shared by Web Config and Piggyback.
 */
#ifndef CYBERSLATE_CAB_WEB_H
#define CYBERSLATE_CAB_WEB_H

/* Handle GET requests whose path after /<token> is "/files" or "/files/...".
 * BASE is "/<token>"; QS_SUFFIX is "" (Web Config) or "?sid=<sid>" (Piggyback);
 * BACK_LABEL is the top-left return label (e.g. "Settings" or "Piggyback").
 * Returns 1 if REST matched /files[/...] and a response was sent, 0 otherwise. */
int cab_web_serve(int fd, const char *rest, const char *query, const char *base,
                  const char *qs_suffix, const char *back_label);

#endif
