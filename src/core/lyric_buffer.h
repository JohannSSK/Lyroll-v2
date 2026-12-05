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

/* Newly allocated, NUL-terminated UTF-8 string of the whole buffer.
 * Caller frees with free(). Returns NULL on out-of-memory. */
char *lb_to_utf8(const LyricBuffer *lb);

/* Number of letters revealed at song time t_ms: the length of the longest
 * prefix whose corrected_time_ms <= t_ms. A pure function of (buffer, t), so
 * seeking backward gives exactly the same text as playing forward. */
size_t lb_visible_count(const LyricBuffer *lb, int64_t t_ms);
