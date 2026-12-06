#include "core/lines.h"

size_t lines_count(const LyricBuffer *lb) {
  if (lb == NULL || lb->len == 0) {
    return 0;
  }
  size_t count = 1;
  for (size_t i = 0; i < lb->len; i++) {
    if (lb->items[i].codepoint == '\n') {
      count++;
    }
  }
  /* A trailing newline ends the last line; it does not start an empty one. */
  if (lb->items[lb->len - 1].codepoint == '\n') {
    count--;
  }
  return count;
}

size_t lines_of_char(const LyricBuffer *lb, size_t char_index) {
  if (lb == NULL || lb->len == 0) {
    return 0;
  }
  if (char_index >= lb->len) {
    char_index = lb->len - 1;
  }
  size_t line = 0;
  for (size_t i = 0; i < char_index; i++) {
    if (lb->items[i].codepoint == '\n') {
      line++;
    }
  }
  return line;
}

size_t lines_first_char(const LyricBuffer *lb, size_t line) {
  if (lb == NULL || lb->len == 0) {
    return 0;
  }
  /* Clamp first, so an out-of-range line means "the last one" and not "the
   * first", which would make a seek to line 99 jump to the top of the song. */
  const size_t last = lines_count(lb) - 1;
  if (line > last) {
    line = last;
  }
  size_t current = 0;
  for (size_t i = 0; i < lb->len; i++) {
    if (current >= line) {
      return i;
    }
    if (lb->items[i].codepoint == '\n') {
      current++;
    }
  }
  return 0;
}

LyrollTimeMs lines_start_time(const LyricBuffer *lb, size_t line) {
  if (lb == NULL || lb->len == 0) {
    return 0;
  }
  const size_t first = lines_first_char(lb, line);
  return lb->items[first].raw_time_ms;
}

size_t lines_at_time(const LyricBuffer *lb, LyrollTimeMs t_ms) {
  const size_t count = lines_count(lb);
  if (count == 0) {
    return 0;
  }
  /* The line being sung is the one that started most recently at or before
   * t_ms. Nothing starts before t_ms only when t_ms precedes the whole song,
   * where the first line is the right answer. */
  size_t best = 0;
  LyrollTimeMs best_time = LYROLL_TIME_UNKNOWN;
  for (size_t line = 0; line < count; line++) {
    const LyrollTimeMs start = lines_start_time(lb, line);
    if (start <= t_ms && (best_time == LYROLL_TIME_UNKNOWN || start > best_time)) {
      best = line;
      best_time = start;
    }
  }
  return best;
}

size_t lines_next(size_t line, size_t line_count) {
  if (line_count == 0) {
    return 0;
  }
  return (line + 1 < line_count) ? line + 1 : line_count - 1;
}

size_t lines_previous(size_t line, size_t line_count) {
  if (line_count == 0) {
    return 0;
  }
  return (line > 0) ? line - 1 : 0;
}
