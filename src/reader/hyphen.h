/*
 * hyphen.h — Compact pure-C TeX/Liang hyphenation engine (loads dict/hyph_en_US.dic).
 */
#ifndef CYBERSLATE_HYPHEN_H
#define CYBERSLATE_HYPHEN_H

/* Load TeX/Liang patterns from "<dir>/dict/hyph_en_US.dic" (idempotent; no-op if already loaded). */
void hyphen_init(const char *dir);

/* Compute valid hyphenation break positions inside WORD[0..len-1].
 * Sets breaks[i] = 1 (for 0 <= i < len - 1) if a hyphen may be placed AFTER byte i
 * (leaving word[0..i] + "-" on the current line and word[i+1..len-1] on the next).
 * Leading/trailing punctuation (quotes, parens, commas, periods) is automatically skipped.
 * Returns the number of break positions found (0 if unavailable or word too short). */
int hyphen_points(const char *word, int len, unsigned char *breaks);

#endif
