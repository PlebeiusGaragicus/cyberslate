/*
 * agent.h — the Assistant's page (agent_home.c): what its row in the app table names. The chats themselves are
 * Python: pyapps/assistant and pyapps/blankslate (the system's chatdoor.h is the way to one).
 */
#ifndef CYBERSLATE_AGENT_H
#define CYBERSLATE_AGENT_H
#include <stddef.h>
#include "ui.h"

extern Screen agent_home_screen, chat_picker_screen;
void agent_setup(void);
double agent_settings(double y);         /* its rows on its page in Apps (RApp.settings) */
int agent_settings_tap(const Ev *e);

#endif
