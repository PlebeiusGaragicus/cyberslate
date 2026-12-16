/*
 * sshshare.h — SSH › Add a computer's key (sshshare.c, the CyberSlate only: never in Bitchit's build). The screen
 * (app_ssh.c's ssh_share_open), and Web config's page (webconfig.c) offering the same key as a file.
 */
#ifndef CYBERSLATE_SSHSHARE_H
#define CYBERSLATE_SSHSHARE_H
#include <stddef.h>
#define SSH_SHARE_FILE "cyberslate_ed25519"   /* its name on the computer (~/.ssh/) */
int ssh_share_have(void);                    /* the key is made (and not forgotten) */
int ssh_share_make(char *err, size_t n);     /* 0: made (and in authorized_keys); else why in ERR */
void ssh_share_forget(void);                 /* out of authorized_keys, the private half deleted */
int ssh_share_pem(char *o, size_t n);        /* the private key (OpenSSH's format); 0: none */
int ssh_share_script(char *o, size_t n);     /* the lines a Terminal takes: the key saved, then ssh; 0: no key */
const char *ssh_share_host(void);            /* cyberslate.local */
void ssh_share_push(void);                   /* the screen */
#include "ui.h"
extern Screen ssh_share_screen, ssh_forget_screen;   /* (the screen; its Forget's warning card) */
extern void (*ssh_share_open)(void);         /* (app_ssh.c) the CyberSlate's prog_init: ssh_share_push; Bitchit: NULL */
#endif
