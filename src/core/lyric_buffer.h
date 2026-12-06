#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Typed characters with the song time at which each was typed.
 * Pure C: no GTK, GStreamer or SQLite. This module must survive all stages.
 *
 * raw_time_ms is song time as reported by the audio engine (the position
 * spike confirmed it is song time, so no rate conversion is needed).
 * It is the raw keystroke time; any "sung time" correction lives elsewhere. */

typedef struct {
  uint32_t codepoint; /* Unicode code point; '\n' for Enter */
  int64_t raw_time_ms;       /* when the key was pressed (never changes) */
  int64_t corrected_time_ms; /* estimated sung time; == raw until the
                                correction heuristic exists */
} TypedChar;

typedef struct {
  TypedChar *items;
  size_t len;
  size_t cap;
  /* True when the buffer came from CoRoll: the text is fixed by an .lrc and
   * only the timing is the user's. Rendering uses it to keep unplaced
   * characters hidden. Persisted, so a reopened take still behaves. */
  bool coroll;
} LyricBuffer;

void lb_init(LyricBuffer *lb);
void lb_free(LyricBuffer *lb);

/* Append a freshly typed character. corrected_time_ms starts equal to
 * raw_time_ms (identity correction). Returns false only on out-of-memory. */
bool lb_push(LyricBuffer *lb, uint32_t codepoint, int64_t raw_time_ms);

/* Append a character with both times given (used when loading from disk). */
bool lb_push_full(LyricBuffer *lb, uint32_t codepoint, int64_t raw_time_ms,
                  int64_t corrected_time_ms);

/* Remove all characters but keep the allocation. */
void lb_clear(LyricBuffer *lb);

/* Remove the last character (backspace). Returns false if empty.
 * NOTE: the removed character's timing is discarded. Whether edits should
 * keep history is an open decision for FORMAT.md. */
bool lb_pop(LyricBuffer *lb);

/* Encode one code point as UTF-8 into `out`, which must have room for 4
 * bytes. Returns the number of bytes written (1..4); an invalid code point
 * becomes '?'. Exposed so the .lrc writer and the buffer agree byte for byte
 * instead of keeping two encoders. */
size_t lb_utf8_encode(uint32_t cp, char *out);

/* Newly allocated, NUL-terminated UTF-8 string of the whole buffer.
 * Caller frees with free(). Returns NULL on out-of-memory. */
char *lb_to_utf8(const LyricBuffer *lb);

/* Number of letters revealed at song time t_ms: the length of the longest
 * prefix whose corrected_time_ms <= t_ms. A pure function of (buffer, t), so
 * seeking backward gives exactly the same text as playing forward. */
size_t lb_visible_count(const LyricBuffer *lb, int64_t t_ms);

/* The same count, but only characters whose time is known. A CoRoll take is
 * laid out line by line while the user works, so characters later in the text
 * can be timed *earlier* than the ones before them; a take in progress also
 * leaves characters sitting at their line's anchor until they are placed.
 * Drawing a prefix would then reveal text that has not been performed yet.
 *
 * For a normal-mode buffer this equals lb_visible_count(). For a CoRoll buffer
 * it counts characters whose corrected_time_ms <= t_ms, in any order: the user
 * saw them, so they are on screen, regardless of their position in the text.
 *
 * Undone work is excluded: pass `limit` = cursor to hide characters past the
 * take's progress, or `limit` = lb->len to show everything stored. */
size_t lb_visible_count_any(const LyricBuffer *lb, int64_t t_ms,
                            size_t limit);
