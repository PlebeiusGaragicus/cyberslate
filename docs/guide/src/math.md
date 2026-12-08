# Math

Learn and practise math, from middle school to college, on a board that draws each step. **Practice** makes
problems at your level and solves them step by step; **Lessons** are short animated explainers, read aloud;
**Ask** explains any math question you type, on the board.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## Getting here

Apps › **Math**, on the first page. The first screen has the three parts.

> app math
> shot home

The Practice card says how many skills you have tried and mastered.

## Practice

> app math:practice
> shot skills

The skills, by level: **Middle school** (one- and two-step equations, proportions, percents, negative numbers),
**High school** (variables on both sides, brackets, slope, systems, factoring, the quadratic formula, exponents) and
**College** (derivatives, limits, integrals, geometric series). The five dots are your streak: five right in a row
and the skill says **Mastered ✓**. Tap a skill for a problem.

### A problem

> app math:problem:hs-both-sides:7
> wait 1
> shot problem

The question, the problem, and your streak. Answer one of three ways (the tabs; the first one is the app's setting):

- **Choices**: tap one of four answers. The wrong ones are the usual mistakes.
- **Type**: type the answer and tap **Check** (or the keyboard's return). A fraction as 3/4, a negative with a minus
  (−3/4), two answers with a comma (2, −1); "x =" can be left out.
- **Say**: tap, say the answer ("x equals minus three halves", "two and minus one"), then **Done**. It needs a
  headset with a microphone and Wi-Fi (your words are written out by the Studio). The voice's dots show while the
  microphone is on.

> app math:problem:hs-both-sides:7:type
> wait 1
> shot type

Typing opens a number pad instead of the keyboard: the digits as on a calculator's ten keys (7 8 9 on top), with
**−**, **/**, **,** and **.** beside them, the backspace at the top right and return at the bottom right. No words
are suggested over it. **ABC** switches to the letters (their **123** comes back to the pad); the key under the
comma is the microphone while a headset with one is connected (dictation), a space otherwise.

> app math:problem:hs-both-sides:7
> wait 1
> tap 199 717
> wait 1
> shot right

After an answer: **Right!** or **Not quite**, with the answer, and for a usual mistake what it was ("The 10 changes
sign when it moves"). **Show me how** plays the whole solution; **Next problem** draws a new one of the same skill
(**Try again** after a wrong answer, or skip to a new one). A problem counts once, at its first answer.

### Hint and Show me how

> app math:solution:hs-brackets:3:-1
> wait 1
> shot solution

The solution on the board: the problem at the top, and for each step its sentence written beside where the line
will go, then a copy of the line above flying down and changing as it goes, landing as the next line. The = signs
stand one under another; the last line is boxed. **Hint** (in the problem's header) plays one step and stops:
**Next step** plays the next. **Show me how** plays them all; **Again** plays it once more. The solutions are made
by the app from the problem's own numbers, never by a model: they are always right.

## Lessons

> app math:lessons
> wait 1
> shot lessons

Cards with each lesson's last picture: **What is a limit?**, **The derivative**, **Adding fractions**, **An infinite
sum that ends**, **Slope and graphing a line**. Explainers you asked for (below) follow under **Asked by you**.
**Ask** in the header opens Ask.

> app math:lesson:limits:60
> wait 1
> shot lesson

A lesson draws itself while a voice reads its words, which are also shown under the board. The voice is the one in
the settings (Micah v1's unless you pick another of the Studio's). The first time a lesson opens, its animation is
worked out (**Drawing the lesson…**, a few seconds) and kept, so it opens at once after that. The first time it plays
in a voice, its first sentence is fetched before it starts (**Getting the voice ready**; **Skip voice** plays it
silent) and the rest while it plays: if a sentence isn't there yet when the lesson reaches it, the board waits for it.
Every sentence fetched is kept, even when the lesson is left early or Wi-Fi drops halfway, so the next time only the
missing ones are asked for. Without headphones or Wi-Fi it plays silent, with its words. **Again** plays it once
more.

## Ask

> app math:ask
> shot ask

Type a question (or tap one of the examples) and tap **Explain**. A model writes the explainer as an animated scene;
it is tried on the board first, and if some of it doesn't work the model is shown what and asked once more. It then
plays like a lesson, read aloud, and is kept with the lessons. Writing one takes from several seconds to a minute or
two, depending on the model. It needs Wi-Fi.

## Settings

Hold the Math tile in Apps:

> app apps:info:math
> wait 1
> shot settings
> tap 379 650
> wait 1
> shot voices

- **Answer by**: how a problem asks for its answer first: Choices, Typing or Saying it.
- **Voice** (Lessons): who reads the lessons aloud. Tap it for a card of the Studio's voices, yours (cloned) first,
  **No voice** at the top for silent lessons with their words. Micah v1 unless you pick another; the list is the
  Studio's, fetched again (once a minute at most) while this page is open.
- **Model** (Ask): who writes the explainers you ask for. Tap it for a card of the Studio's models; the Studio's
  own default unless you pick one. Claude isn't offered here: an app's model is always the Studio's.

## Good to know

- Everything but Ask, Say and the voice works offline.
- Your progress is kept on the Kindle (each skill's streak, best streak and score).
- Each screen with moving pictures is flashed clean once it settles, and when you go back from it.
