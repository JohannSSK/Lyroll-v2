#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "core/lyric_buffer.h"
#include "util/types.h"

/* Moving between the lines of a take.
 *
 * A song is one LyricBuffer; '\n' ends each line. Long songs scroll past the
 * screen, so the reader needs to jump: to the next or the previous line, or
 * back to the line a given line starts at. This module answers those
 * questions in song time, which is what the audio position is.
 *
 * Pure C: no GTK, GLib, SQLite or GStreamer. */

/* Number of lines: one per '\n', plus a final line without one. An empty
 * buffer has zero lines. */
size_t lines_count(const LyricBuffer *lb);

/* 0-based index of the line containing character `char_index`, clamped to the
 * last line. Returns 0 for an empty buffer. */
size_t lines_of_char(const LyricBuffer *lb, size_t char_index);

/* Index of the first character of line `line`, clamped. */
size_t lines_first_char(const LyricBuffer *lb, size_t line);

/* Song time at which line `line` starts: the time of its first character.
 * The intent of "seek to this line". Clamped to the last line. On an empty
 * buffer returns 0. */
LyrollTimeMs lines_start_time(const LyricBuffer *lb, size_t line);

/* The line being sung at `t_ms`: the last line whose start time is at or
 * before t_ms. A time before the first line gives 0. Times are not assumed to
 * be in order (a CoRoll take may be out of time order), so this scans the
 * whole buffer rather than stopping early. */
size_t lines_at_time(const LyricBuffer *lb, LyrollTimeMs t_ms);

/* Step one line forward/back from `line`, clamped to the last/first line. */
size_t lines_next(size_t line, size_t line_count);
size_t lines_previous(size_t line, size_t line_count);
