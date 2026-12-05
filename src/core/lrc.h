#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/lyric_buffer.h"
#include "util/types.h"

/* Reading .lrc files for CoRoll.
 *
 * CoRoll fixes the text and lets the user own the timing. An .lrc file is the
 * natural source: it already says what the words are and roughly when each
 * line arrives. The timestamps are kept as *anchors* — each line owns the
 * window from its own stamp to the next line's — and the user's keystrokes
 * distribute the letters inside that window.
 *
 * Supported syntax:
 *   [mm:ss.xx]text        a line. Fractional part may be .x, .xx or .xxx.
 *   [mm:ss]text           same, no fraction.
 *   [offset:+300]         shifts every stamp later by 300 ms (negative works).
 *   [ti:] [ar:] [al:] [by:] [re:] [ve:] [length:]
 *                         metadata; ignored.
 *   [xx:yy.zz][aa:bb.cc]text
 *                         several stamps on one line: the text is emitted
 *                         once per stamp, so repeated choruses line up.
 *   blank lines           ignored (they are LRC separation, not lyrics).
 *
 * Anything that is not a bracketed tag or blank is treated as that line's
 * text, so a file with no timestamps still parses (every line gets time 0).
 * A line without a timestamp is appended to the previous timestamped line, so
 * wrapped long lines survive.
 *
 * Pure C: no GTK, GLib, SQLite, GStreamer or stdio. */

typedef struct {
  /* Text of the line, NUL-terminated, in UTF-8. Owned. */
  char *text;
  /* When the line is supposed to arrive, in song-ms, after [offset:] was
   * applied. */
  LyrollTimeMs time_ms;
} LrcLine;

typedef struct {
  LrcLine *lines;
  size_t len;
  size_t cap;
} Lrc;

void lrc_init(Lrc *lrc);
void lrc_free(Lrc *lrc);

/* Parse `text` (a whole .lrc file, NUL-terminated). Lines are sorted by time;
 * entries with equal times keep file order. Returns true when at least one
 * line with text was found. On failure nothing is left behind and `lrc` is
 * empty. */
bool lrc_parse(const char *text, Lrc *lrc);

/* Read a file from disk into a NUL-terminated buffer. Handles UTF-8 BOM and
 * CRLF. Returns NULL and sets *error when the file cannot be read or is
 * larger than a sanity limit (4 MiB). Caller frees the buffer. */
char *lrc_read_file(const char *path, char **error);

/* Total number of stored characters across all lines, counting the '\n'
 * between lines but not after the last one. This is the length of the lyric
 * buffer a CoRoll take produces. */
size_t lrc_char_count(const Lrc *lrc);

/* Flatten to one LyricBuffer: every character of every line, lines separated
 * by '\n'. Time comes from `times` when given (one entry per stored
 * character), otherwise from the line's own anchor. `times` must have
 * lrc_char_count() entries when non-NULL. The buffer is cleared first.
 * Returns false only on out-of-memory. */
bool lrc_to_buffer(const Lrc *lrc, const LyrollTimeMs *times, LyricBuffer *out);
