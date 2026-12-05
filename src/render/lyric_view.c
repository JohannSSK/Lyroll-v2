#include "render/lyric_view.h"

#include <stdlib.h>
#include <string.h>

/* One line of the song: character range [start_char, end_char) and the same
 * range as byte offsets into the UTF-8 string. '\n' is not part of a line. */
typedef struct {
  size_t start_char;
  size_t end_char;
  size_t start_byte;
  size_t end_byte;
} Line;

LyricViewParams lyric_view_default_params(void) {
  LyricViewParams p = {
      .max_lines = 4,
      .granularity = LYROLL_GRANULARITY_LETTER,
      .reveal_only = false,
      .follow_playhead = true,
  };
  return p;
}

/* Length in bytes of one UTF-8 sequence starting at s[0], or 1 when the
 * leading byte is malformed. Never reads past the NUL. */
static size_t utf8_seq_len(const char *s) {
  const unsigned char c = (unsigned char)s[0];
  if (c == 0) {
    return 0;
  }
  size_t len = 1;
  if ((c & 0xE0u) == 0xC0u) {
    len = 2;
  } else if ((c & 0xF0u) == 0xE0u) {
    len = 3;
  } else if ((c & 0xF8u) == 0xF0u) {
    len = 4;
  }
  for (size_t i = 1; i < len; i++) {
    if (s[i] == '\0') {
      return i; /* truncated sequence: take what is there */
    }
  }
  return len;
}

size_t lyric_view_bytes_for_chars(const char *utf8, size_t n_chars) {
  if (utf8 == NULL) {
    return 0;
  }
  size_t byte = 0;
  for (size_t chars = 0; chars < n_chars && utf8[byte] != '\0'; chars++) {
    byte += utf8_seq_len(utf8 + byte);
  }
  return byte;
}

void lyric_view_clear(LyricView *view) {
  if (view == NULL) {
    return;
  }
  free(view->lines);
  *view = (LyricView){0};
}

size_t lyric_view_line_of_char(const LyricBuffer *lb, size_t char_index) {
  if (lb == NULL || char_index == 0) {
    return 0;
  }
  size_t line = 0;
  /* Count the newlines strictly before char_index; a '\n' belongs to the
   * line it terminates. */
  size_t end = char_index;
  if (end > lb->len) {
    end = lb->len;
  }
  for (size_t i = 0; i < end; i++) {
    if (lb->items[i].codepoint == '\n') {
      line++;
    }
  }
  return line;
}

/* Split the buffer into lines. Returns the line count (>= 1) and stores a
 * malloc'd array in *out, or 0 on out-of-memory. */
static size_t split_lines(const LyricBuffer *lb, const char *utf8, Line **out) {
  size_t count = 1;
  for (size_t i = 0; i < lb->len; i++) {
    if (lb->items[i].codepoint == '\n') {
      count++;
    }
  }
  Line *lines = calloc(count, sizeof *lines);
  if (lines == NULL) {
    return 0;
  }

  size_t line = 0;
  size_t byte = 0;
  lines[0].start_char = 0;
  lines[0].start_byte = 0;
  for (size_t i = 0; i < lb->len; i++) {
    const size_t len = lyric_view_bytes_for_chars(utf8 + byte, 1);
    if (lb->items[i].codepoint == '\n') {
      lines[line].end_char = i;
      lines[line].end_byte = byte;
      line++;
      lines[line].start_char = i + 1;
      lines[line].start_byte = byte + len;
    }
    byte += len;
  }
  lines[line].end_char = lb->len;
  lines[line].end_byte = byte;
  *out = lines;
  return count;
}

/* Byte span of the highlight for the letter at index, widened to the word or
 * line that contains it. */
static bool is_word_separator(uint32_t codepoint) {
  return codepoint == ' ' || codepoint == '\t' || codepoint == '\n';
}

static LyricSpan highlight_span(const LyricBuffer *lb, const char *utf8,
                                size_t index,
                                LyrollGranularity granularity) {
  LyricSpan span = {0, 0};
  if (index >= lb->len) {
    return span;
  }
  const uint32_t current = lb->items[index].codepoint;
  if (is_word_separator(current)) {
    return span; /* separators are revealed as spacing, not as a highlight */
  }

  size_t first = index;
  size_t last = index; /* inclusive */
  if (granularity != LYROLL_GRANULARITY_LETTER) {
    while (first > 0) {
      const uint32_t prev = lb->items[first - 1].codepoint;
      if (prev == '\n') {
        break;
      }
      const bool word_break = granularity == LYROLL_GRANULARITY_WORD &&
                              is_word_separator(prev);
      if (word_break) {
        break;
      }
      first--;
    }
    while (last + 1 < lb->len) {
      const uint32_t next = lb->items[last + 1].codepoint;
      if (next == '\n') {
        break;
      }
      if (granularity == LYROLL_GRANULARITY_WORD &&
          is_word_separator(next)) {
        break;
      }
      last++;
    }
  }
  span.start_byte = lyric_view_bytes_for_chars(utf8, first);
  span.end_byte = lyric_view_bytes_for_chars(utf8, last + 1);
  return span;
}

bool lyric_view_build(const LyricBuffer *lb, const char *utf8,
                      LyrollTimeMs t_ms, const LyricViewParams *params,
                      LyricView *view) {
  if (lb == NULL || utf8 == NULL || params == NULL || view == NULL) {
    return false;
  }
  *view = (LyricView){0};
  view->highlight_index = (size_t)-1;
  view->reveal_only = params->reveal_only;

  /* Normal mode appends as the user types, so the revealed text is a prefix.
   * A CoRoll take is performed line by line and can end up out of time order,
   * so each character is revealed on its own merit and the highlight is the
   * character most recently due. */
  const size_t revealed = lb_visible_count_any(lb, t_ms, lb->len);
  view->revealed_chars = revealed;
  view->complete = (revealed == lb->len);
  if (lb->coroll) {
    view->revealed.start_byte = 0;
    /* A CoRoll view is not a prefix: the renderer draws characters
     * individually, so the whole text counts as revealed and per-character
     * timing decides what is visible. */
    view->revealed.end_byte = lyric_view_bytes_for_chars(utf8, lb->len);
    size_t latest = (size_t)-1;
    LyrollTimeMs best = 0;
    for (size_t i = 0; i < lb->len; i++) {
      const LyrollTimeMs t = lb->items[i].corrected_time_ms;
      if (t <= t_ms && (latest == (size_t)-1 || t >= best)) {
        best = t;
        latest = i;
      }
    }
    if (latest != (size_t)-1) {
      view->highlight_index = latest;
      view->highlight = highlight_span(lb, utf8, latest, params->granularity);
    }
  } else {
    view->revealed.start_byte = 0;
    view->revealed.end_byte = lyric_view_bytes_for_chars(utf8, revealed);
    if (revealed > 0) {
      view->highlight_index = revealed - 1;
      view->highlight = highlight_span(lb, utf8, revealed - 1,
                                       params->granularity);
    }
  }

  Line *all = NULL;
  const size_t total = split_lines(lb, utf8, &all);
  if (total == 0) {
    return false;
  }
  view->total_lines = total;

  /* Scroll so the current line sits in the last visible slot. */
  const size_t current = lyric_view_line_of_char(lb, revealed);
  const size_t max_lines = (params->max_lines == 0) ? 1 : params->max_lines;
  size_t first = 0;
  if (!params->follow_playhead && total > max_lines) {
    /* Keep the window still: page down a whole screen when the current line
     * would otherwise fall off the bottom. */
    first = (current / max_lines) * max_lines;
    if (first + max_lines > total) {
      first = total - max_lines;
    }
  } else if (current + 1 > max_lines) {
    first = current + 1 - max_lines;
  }
  size_t shown = params->reveal_only ? current + 1 - first : total - first;
  if (shown > max_lines) {
    shown = max_lines;
  }

  view->lines = calloc(shown, sizeof *view->lines);
  if (view->lines == NULL) {
    free(all);
    return false;
  }
  for (size_t i = 0; i < shown; i++) {
    const Line *src = &all[first + i];
    view->lines[i].start_byte = src->start_byte;
    view->lines[i].end_byte = src->end_byte;
  }
  /* How many characters exist before the first visible line. The typing test
   * needs it: when earlier lines scroll out of view, the cursor is still
   * counted from the start of the whole text. */
  view->first_char = all[first].start_char;
  view->line_count = shown;
  view->first_line = first;
  free(all);
  return true;
}

LyricLineParts lyric_view_line_parts(const LyricView *view, LyricSpan line) {
  LyricLineParts parts = {0};
  if (view == NULL || line.end_byte <= line.start_byte) {
    return parts;
  }

  size_t revealed_end = view->revealed.end_byte;
  if (revealed_end < line.start_byte) {
    revealed_end = line.start_byte;
  } else if (revealed_end > line.end_byte) {
    revealed_end = line.end_byte;
  }

  bool has_highlight =
      view->highlight_index != (size_t)-1 &&
      view->highlight.start_byte >= line.start_byte &&
      view->highlight.start_byte < line.end_byte;
  size_t highlight_start = view->highlight.start_byte;
  size_t highlight_end = view->highlight.end_byte;
  if (highlight_end > line.end_byte) {
    highlight_end = line.end_byte;
  }
  if (highlight_start < line.start_byte || highlight_start > revealed_end ||
      highlight_end <= highlight_start) {
    has_highlight = false;
  }

  if (!has_highlight) {
    parts.before = (LyricSpan){line.start_byte, revealed_end};
    parts.highlight = (LyricSpan){revealed_end, revealed_end};
    parts.after = (LyricSpan){revealed_end, revealed_end};
    const size_t pending_start =
        view->reveal_only ? line.end_byte : revealed_end;
    parts.pending = (LyricSpan){pending_start, line.end_byte};
    return parts;
  }

  const size_t after_end =
      (revealed_end > highlight_end) ? revealed_end : highlight_end;
  parts.before = (LyricSpan){line.start_byte, highlight_start};
  parts.highlight = (LyricSpan){highlight_start, highlight_end};
  parts.after = (LyricSpan){highlight_end, after_end};
  const size_t pending_start = view->reveal_only ? line.end_byte : after_end;
  parts.pending = (LyricSpan){pending_start, line.end_byte};
  parts.has_highlight = true;
  return parts;
}

/* ---- caret geometry --------------------------------------------------- */

/* Characters in a byte span of UTF-8. */
static size_t span_chars(const char *text, size_t start_byte, size_t end_byte) {
  size_t n = 0;
  for (size_t b = start_byte; b < end_byte; b++) {
    if (((unsigned char)text[b] & 0xC0) != 0x80) {
      n++;
    }
  }
  return n;
}

LyricCaretLine lyric_view_caret_line(const LyricView *view, size_t line_index,
                                     size_t typed, const char *utf8) {
  LyricCaretLine out = {0};
  if (view == NULL || utf8 == NULL || line_index >= view->line_count) {
    return out;
  }
  /* Characters before this line, counted from the first visible one. */
  size_t chars_seen = view->first_char;
  for (size_t i = 0; i < line_index; i++) {
    const LyricSpan prev = view->lines[i];
    const size_t chars = span_chars(utf8, prev.start_byte, prev.end_byte);
    chars_seen += chars + (utf8[prev.end_byte] == '\n' ? 1 : 0);
  }
  const LyricSpan line = view->lines[line_index];
  const size_t line_chars = span_chars(utf8, line.start_byte, line.end_byte);
  const bool has_newline = utf8[line.end_byte] == '\n';

  size_t typed_here = 0;
  if (typed > chars_seen) {
    typed_here = typed - chars_seen;
    if (typed_here > line_chars) {
      typed_here = line_chars;
    }
  }
  out.typed_on_line = typed_here;
  /* The caret is on this line while the cursor is inside its characters or at
   * the very end of it (where the next key is the newline). */
  out.on_this_line = typed >= chars_seen && typed <= chars_seen + line_chars;
  out.ends_with_newline = has_newline;
  return out;
}

double lyric_view_block_x(double width, double widest) {
  if (widest >= width) {
    return 0.0;
  }
  return (width - widest) * 0.5;
}
