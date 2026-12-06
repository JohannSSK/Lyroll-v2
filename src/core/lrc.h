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
 *                         metadata; ti/ar/al/by are kept for writing back,
 *                         the rest is ignored.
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

/* Metadata tags, kept so a file can be written back with the identity it came
 * with. NULL means the tag was absent, which is different from empty. */
typedef struct {
  char *title;  /* [ti:] */
  char *artist; /* [ar:] */
  char *album;  /* [al:] */
  char *author; /* [by:] */
} LrcMeta;

typedef struct {
  LrcLine *lines;
  size_t len;
  size_t cap;
  /* Tags that appeared in the source, or all-NULL when there were none. */
  LrcMeta meta;
} Lrc;

void lrc_init(Lrc *lrc);
void lrc_free(Lrc *lrc);

/* Parse `text` (a whole .lrc file, NUL-terminated). Lines are sorted by time;
 * entries with equal times keep file order. Returns true when at least one
 * line with text was found. On failure nothing is left behind and `lrc` is
 * empty.
 *
 * `lrc` may be uninitialised, as the struct gets overwritten; but an Lrc that
 * already holds a parse must be lrc_free()d first, or its lines and tags are
 * leaked. */
bool lrc_parse(const char *text, Lrc *lrc);

/* Read a file from disk into a NUL-terminated buffer. Handles UTF-8 BOM and
 * CRLF. Returns NULL and sets *error when the file cannot be read or is
 * larger than a sanity limit (4 MiB). Caller frees the buffer. */
char *lrc_read_file(const char *path, char **error);

/* Total number of stored characters across all lines, counting the '\n'
 * between lines but not after the last one. This is the length of the lyric
 * buffer a CoRoll take produces. */
size_t lrc_char_count(const Lrc *lrc);

/* ---- writing --------------------------------------------------------- */

/* The timing of one line, for lrc_write(): the line's text in UTF-8 and when
 * it starts. Produced from a take; nothing here knows about audio. */
typedef struct {
  const char *text; /* NUL-terminated, no newlines */
  LyrollTimeMs time_ms;
} LrcOutLine;

/* Render lines as a .lrc file: optional metadata header, then one
 * "[mm:ss.xx]text" per line, LF endings, a trailing newline. `meta` may be
 * NULL, and any tag inside it may be NULL; absent tags are omitted rather than
 * written empty, so a file with no metadata stays that way.
 *
 * What this writes, lrc_parse() reads back to the same lines and metadata;
 * times are truncated to the 10 ms the format can hold, which is the only
 * difference the round trip is allowed to make.
 *
 * The buffer is NUL-terminated and owned by the caller (free()). Returns NULL
 * only on out-of-memory. An empty line list yields an empty string, not NULL.
 *
 * Pure C: no stdio, so the caller decides how to write the file. */
char *lrc_write(const LrcOutLine *lines, size_t count,
                const LrcMeta *meta);

/* Split a take into lines for lrc_write(): a line ends at every '\n'
 * character, and the line's time is the time of its first character. A final
 * line without a trailing Enter is included; an empty take yields count 0.
 * `out` receives an owned array and the lines' text is owned too: release
 * both with lrc_out_lines_free(). Returns false only on out-of-memory. */
bool lrc_lines_from_buffer(const LyricBuffer *lb, LrcOutLine **out,
                           size_t *count);

void lrc_out_lines_free(LrcOutLine *lines, size_t count);

/* Format one timestamp in the format lrc_parse() accepts: "[mm:ss.xx]".
 * `out` must have room for LRC_TIME_TEXT_MAX bytes. Exposed so the UI can
 * show a time in the same shape the file uses. */
#define LRC_TIME_TEXT_MAX 16
void lrc_format_time(char *out, size_t out_size, LyrollTimeMs time_ms);

/* Flatten to one LyricBuffer: every character of every line, lines separated
 * by '\n'. Time comes from `times` when given (one entry per stored
 * character), otherwise from the line's own anchor. `times` must have
 * lrc_char_count() entries when non-NULL. The buffer is cleared first.
 * Returns false only on out-of-memory. */
bool lrc_to_buffer(const Lrc *lrc, const LyrollTimeMs *times, LyricBuffer *out);
