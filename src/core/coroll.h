#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/lrc.h"
#include "core/lyric_buffer.h"
#include "util/types.h"

/* CoRoll: a typing test over the lyrics.
 *
 * An .lrc supplies the words, drawn as faint "ghost" text on screen. The user
 * types on top of them at whatever speed they like; each character is placed
 * at the song time of its key press, or the Alt+Right word-completion press.
 * Enter is part of the text and can also be pressed at any moment.
 *
 * There are no windows and no gating: a press always lands on the next
 * character, whenever it comes. Alt+Right can explicitly complete the current
 * or next whole word at once; Alt+Left removes the previous word. No other
 * text is filled in. If the song ends first, the song time simply stops moving
 * and the rest of the take collapses to that final moment, so the result never
 * runs past the audio.
 *
 * Pure C: no GTK, GStreamer, SQLite or GLib. The editor feeds it song time and
 * key presses; tests drive it with no audio at all. */

/* When one character was typed, and whether it has been yet. Kept on the
 * caller's stack: nothing here is allocated. */
typedef struct {
  LyrollTimeMs time_ms;
  bool placed;
} CoRollChar;

typedef struct {
  /* Every character of the lyric buffer, as the .lrc wrote it. */
  LyricBuffer text;

  /* Song time of each typed character, parallel to `text`. */
  CoRollChar *chars;

  /* Number of characters typed so far: 0 .. text.len. Presses always land on
   * the next one, so the typed text is exactly the first `cursor` characters
   * of `text`. */
  size_t cursor;

  /* True once the whole text has been typed. */
  bool complete;

  /* The last song time seen, so a take that outlives its song can be pinned
   * to the end rather than running off. */
  LyrollTimeMs last_ms;
} CoRoll;

/* Prepare a take from parsed LRC text. The line table is copied into one
 * LyricBuffer, lines separated by '\n'. Returns false on bad input or out of
 * memory; on failure `cr` is left zeroed. */
bool coroll_begin(CoRoll *cr, const Lrc *lrc);

/* Same, from an already-flattened buffer (the take's own text), so a restart
 * does not need the original .lrc. `text` is copied. */
bool coroll_begin_text(CoRoll *cr, const LyricBuffer *text);

void coroll_free(CoRoll *cr);

/* One key press at `now_ms` places the next character there, whenever that is
 * and whichever character it is (including '\n'). It is never refused. Returns
 * false only when there is nothing left to type. */
bool coroll_press(CoRoll *cr, LyrollTimeMs now_ms);

/* Alt+Right in the editor: complete the rest of the current word, or skip
 * intervening whitespace and complete the next word. The consumed characters
 * share `now_ms`. Returns false when there is no word left to complete. */
bool coroll_press_word(CoRoll *cr, LyrollTimeMs now_ms);

/* Step back: the last typed character is un-typed. Works after the take is
 * complete. Returns false when nothing has been typed. */
bool coroll_backspace(CoRoll *cr);

/* Alt+Left: remove the preceding word and its adjacent whitespace. */
bool coroll_backspace_word(CoRoll *cr);

/* Note how far the song has got, so a take pinned to the end uses the real
 * end. Returns true when the take is complete. */
bool coroll_tick(CoRoll *cr, LyrollTimeMs now_ms);

/* The song is over (or the user finished): anything still untyped collapses to
 * `end_ms` and the take is complete. Characters already typed keep their real
 * times, so pressing ahead of the audio stays honest. */
void coroll_finish(CoRoll *cr, LyrollTimeMs end_ms);

/* "line 3 of 12", 1-based, clamped. For the status line. */
size_t coroll_line_of_cursor(const CoRoll *cr);

/* Lines in the text. */
size_t coroll_line_count(const CoRoll *cr);

/* Build what to store: one LyricBuffer holding the typed prefix, each
 * character carrying the song time it was typed at. `out` is cleared first.
 * Returns false only on out-of-memory. */
bool coroll_result(const CoRoll *cr, LyricBuffer *out);

/* ---- how well the take went ------------------------------------------ */

/* How one line of a finished take compares with its anchor. A take is
 * performed against an .lrc, so each line has an intended start time; the
 * difference between that and where the user actually started the line is
 * what to practise. */
typedef struct {
  size_t line_index;      /* 0-based; matches coroll_line_of_cursor() - 1 */
  LyrollTimeMs anchor_ms; /* when the .lrc said the line starts */
  LyrollTimeMs typed_ms;  /* when its first character was actually typed */
  LyrollTimeMs drift_ms;  /* typed - anchor: positive is late */
  size_t char_count;      /* characters on the line, excluding the newline */
  /* False when the line's first character was never typed. Such a line has
   * no drift to judge, and counting it as on time would flatter the take. */
  bool typed;
} CoRollLineScore;

typedef struct {
  CoRollLineScore *lines;
  size_t count;

  /* Mean of |drift| across the lines, in ms. The headline number: "you were
   * typically 60 ms out". Zero when there are no lines. */
  LyrollTimeMs mean_abs_drift_ms;

  /* The worst line by |drift|, or (size_t)-1 when there are no lines. */
  size_t worst_line;
} CoRollReport;

/* Score a finished take against its anchors. The anchors are kept in the
 * take's own text when it came from an .lrc (coroll_begin() fills them), so
 * this needs nothing else. Returns false on out-of-memory; on failure
 * `report` is zeroed. */
bool coroll_report(const CoRoll *cr, CoRollReport *report);

void coroll_report_free(CoRollReport *report);

/* The same drift as a human reads it: "-40 ms", "+1.2 s". `out` needs
 * COROLL_DRIFT_TEXT_MAX bytes. */
#define COROLL_DRIFT_TEXT_MAX 24
void coroll_format_drift(char *out, size_t out_size, LyrollTimeMs drift_ms);
