/*
 * record_words.h — the words a recorder acts on in its live transcript (cyberslate-mic's off the record):
 * "off the record" anywhere in what is said; and, said alone as a sentence, "on the record" and the questions whether
 * it still listens ("can you hear me", "are you still there"). No I/O: text in, word positions out.
 *
 * A word is a run of letters and digits; an apostrophe inside one is left out ("we're" is "were"); anything else
 * parts words, so "off-the-record" is three. Case is ignored. A sentence ends at . ? ! or an ellipsis.
 */
#ifndef CYBERSLATE_RECORD_WORDS_H
#define CYBERSLATE_RECORD_WORDS_H
#include <stddef.h>

enum { RW_NONE, RW_ON, RW_ASK };

/* How many words TEXT has. */
int rw_count(const char *text);
/* The byte offset in TEXT where word WORD begins (TEXT's length when it has no such word). */
size_t rw_offset(const char *text, int word);
/* The index of the word "off" where "off the record" is first said within one sentence of TEXT; -1 when it isn't. */
int rw_off_at(const char *text);
/* TEXT's last sentence, when it begins at or after word FROM and is one command and nothing else: RW_ON ("on the
 * record", "okay, we're back on the record"), RW_ASK ("can you hear me", "hey, are you still there"); else RW_NONE. */
int rw_said_alone(const char *text, int from);
/* When "off the record" is first said, in ms from the transcript's start, by a final's JSON: "sentences", each with
 * "tokens" ({"text", "start" in seconds}; a token that begins a word begins with a space) or "words" ([text,
 * start_ms, end_ms] or {"word"|"text", "start" in seconds}). -1 when the JSON has no times or the phrase isn't there. */
long long rw_off_ms(const char *json);

#endif
