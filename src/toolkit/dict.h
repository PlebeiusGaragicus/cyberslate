/*
 * dict.h — the keyboard's English dictionary: spelling, completions, and
 * decoding where the fingers actually landed into the words they meant.
 */
#ifndef CYBERSLATE_DICT_H
#define CYBERSLATE_DICT_H

#define DICT_WORD 40
typedef struct { char word[DICT_WORD]; double cost; unsigned freq; } DictCand;

/* cyberslate/dict/en.txt (CYBERSLATE_DIR) + the user's words (CYBERSLATE_HOME/dict/user.txt); once */
int dict_load(void);
void dict_load_bg(void);   /* the same on a thread; dict_ready() once it's done */
int dict_ready(void);
/* the dictionary's spelling of a word, matched without case and apostrophes ("dont" → no,
 * "monday" → "Monday", "im" → no); NULL when it isn't a word */
const char *dict_lookup(const char *w);
/* candidates for a typed word: TX/TY are the N touch points (design units) of its letters.
 * Lower cost = better; sorted. Returns how many (≤ max). */
int dict_decode(const double *tx, const double *ty, int n, DictCand *out, int max);
/* candidates for a swipe: its path, N points in design units, T their times in centiseconds
 * (may be NULL); sorted, best first */
int dict_swipe(const double *x, const double *y, const double *t, int n, DictCand *out, int max);
/* cyberslate dict-eval FILE: accuracy of dict_swipe on "word<TAB>n x y t …" lines (no screen) */
int dict_eval_main(int argc, char **argv);
/* the most frequent words starting with PREFIX (letters, case-insensitive), longer than it */
int dict_complete(const char *prefix, DictCand *out, int max);
/* a word the user insisted on: never corrected again (saved to user.txt) */
void dict_learn(const char *w);
/* cyberslate dict-bench [RING]: load + decode timings, no screen */
int dict_bench_main(int argc, char **argv);
/* the key centre of a letter, design units: from keyboard.c */
int kb_letter_xy(char c, double *x, double *y);
#endif
