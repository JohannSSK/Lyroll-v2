#include "core/coroll.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void coroll_free(CoRoll *cr) {
  if (cr == NULL) {
    return;
  }
  free(cr->chars);
  lb_free(&cr->text);
  memset(cr, 0, sizeof *cr);
}

bool coroll_begin(CoRoll *cr, const Lrc *lrc) {
  if (cr == NULL || lrc == NULL || lrc->len == 0) {
    return false;
  }
  memset(cr, 0, sizeof *cr);
  lb_init(&cr->text);

  /* The text is fixed by the file: the line's own time never matters, only the
   * words. Times are all zero here because nobody has typed anything yet. */
  if (!lrc_to_buffer(lrc, NULL, &cr->text)) {
    coroll_free(cr);
    return false;
  }
  if (cr->text.len == 0) {
    coroll_free(cr);
    return false;
  }

  cr->chars = calloc(cr->text.len, sizeof *cr->chars);
  if (cr->chars == NULL) {
    coroll_free(cr);
    return false;
  }
  return true;
}

bool coroll_begin_text(CoRoll *cr, const LyricBuffer *text) {
  if (cr == NULL || text == NULL || text->len == 0) {
    return false;
  }
  memset(cr, 0, sizeof *cr);
  lb_init(&cr->text);
  for (size_t i = 0; i < text->len; i++) {
    /* Only the words matter; whatever timing the buffer carried is dropped. */
    if (!lb_push(&cr->text, text->items[i].codepoint, 0)) {
      coroll_free(cr);
      return false;
    }
  }
  cr->chars = calloc(cr->text.len, sizeof *cr->chars);
  if (cr->chars == NULL) {
    coroll_free(cr);
    return false;
  }
  return true;
}

bool coroll_press(CoRoll *cr, LyrollTimeMs now_ms) {
  if (cr == NULL || cr->complete || cr->cursor >= cr->text.len) {
    return false;
  }
  cr->chars[cr->cursor].time_ms = now_ms;
  cr->chars[cr->cursor].placed = true;
  cr->cursor++;
  cr->last_ms = now_ms;
  if (cr->cursor >= cr->text.len) {
    cr->complete = true;
  }
  return true;
}

static bool is_word_separator(uint32_t codepoint) {
  return (codepoint >= 0x09 && codepoint <= 0x0D) || codepoint == 0x20 ||
         codepoint == 0x85 || codepoint == 0xA0 || codepoint == 0x1680 ||
         (codepoint >= 0x2000 && codepoint <= 0x200A) ||
         codepoint == 0x2028 || codepoint == 0x2029 ||
         codepoint == 0x202F || codepoint == 0x205F || codepoint == 0x3000;
}

bool coroll_press_word(CoRoll *cr, LyrollTimeMs now_ms) {
  if (cr == NULL || cr->complete || cr->cursor >= cr->text.len) {
    return false;
  }

  /* If the cursor is between words, take the separators with the next word so
   * it ends up ready for the word after that. A trailing separator with no
   * word after it is left for a regular key press. */
  size_t end = cr->cursor;
  while (end < cr->text.len &&
         is_word_separator(cr->text.items[end].codepoint)) {
    end++;
  }
  if (end == cr->text.len) {
    return false;
  }
  while (end < cr->text.len &&
         !is_word_separator(cr->text.items[end].codepoint)) {
    end++;
  }

  while (cr->cursor < end) {
    if (!coroll_press(cr, now_ms)) {
      return false;
    }
  }
  return true;
}

bool coroll_backspace(CoRoll *cr) {
  if (cr == NULL || cr->cursor == 0) {
    return false;
  }
  cr->cursor--;
  cr->chars[cr->cursor].placed = false;
  cr->chars[cr->cursor].time_ms = 0;
  cr->complete = false;
  return true;
}

bool coroll_backspace_word(CoRoll *cr) {
  if (cr == NULL || cr->cursor == 0) {
    return false;
  }

  size_t end = cr->cursor;
  while (end > 0 && is_word_separator(cr->text.items[end - 1].codepoint)) {
    end--;
  }
  if (end == 0) {
    return false;
  }

  size_t start = end;
  while (start > 0 &&
         !is_word_separator(cr->text.items[start - 1].codepoint)) {
    start--;
  }
  while (start > 0 && is_word_separator(cr->text.items[start - 1].codepoint)) {
    start--;
  }

  while (cr->cursor > start) {
    if (!coroll_backspace(cr)) {
      return false;
    }
  }
  return true;
}

bool coroll_tick(CoRoll *cr, LyrollTimeMs now_ms) {
  if (cr == NULL) {
    return false;
  }
  if (now_ms > cr->last_ms) {
    cr->last_ms = now_ms;
  }
  return cr->complete;
}

void coroll_finish(CoRoll *cr, LyrollTimeMs end_ms) {
  if (cr == NULL) {
    return;
  }
  /* Everything left collapses to the end. Typed characters are untouched, so
   * a take that ran ahead of the audio keeps its real times. */
  for (size_t i = cr->cursor; i < cr->text.len; i++) {
    cr->chars[i].time_ms = end_ms;
    cr->chars[i].placed = true;
  }
  cr->cursor = cr->text.len;
  cr->complete = true;
}

/* Number of codepoints in `text` before byte `byte`, so a byte offset can be
 * compared with the character cursor. */
static size_t chars_before(const LyricBuffer *lb, size_t byte) {
  size_t chars = 0;
  size_t seen = 0;
  for (size_t i = 0; i < lb->len; i++) {
    if (seen >= byte) {
      break;
    }
    /* The byte length of this codepoint in UTF-8. */
    const uint32_t cp = lb->items[i].codepoint;
    size_t len = 1;
    if (cp >= 0x80) {
      len = 2;
    }
    if (cp >= 0x800) {
      len = 3;
    }
    if (cp >= 0x10000) {
      len = 4;
    }
    seen += len;
    chars++;
  }
  return chars;
}

size_t coroll_line_of_cursor(const CoRoll *cr) {
  if (cr == NULL) {
    return 1;
  }
  size_t line = 1;
  for (size_t i = 0; i < cr->cursor && i < cr->text.len; i++) {
    if (cr->text.items[i].codepoint == '\n') {
      line++;
    }
  }
  return line;
}

size_t coroll_line_count(const CoRoll *cr) {
  if (cr == NULL || cr->text.len == 0) {
    return 0;
  }
  size_t lines = 1;
  for (size_t i = 0; i < cr->text.len; i++) {
    if (cr->text.items[i].codepoint == '\n') {
      lines++;
    }
  }
  return lines;
}

bool coroll_result(const CoRoll *cr, LyricBuffer *out) {
  if (cr == NULL || out == NULL) {
    return false;
  }
  lb_clear(out);
  for (size_t i = 0; i < cr->cursor; i++) {
    const LyrollTimeMs t = cr->chars[i].placed ? cr->chars[i].time_ms : 0;
    if (!lb_push_full(out, cr->text.items[i].codepoint, t, t)) {
      lb_clear(out);
      return false;
    }
  }
  out->coroll = true;
  return true;
}

/* Kept out of the public header: the byte/character mapping above is only
 * needed internally, but keeping the symbol referenced avoids a dead-code
 * warning in builds that inline everything else. */
size_t coroll_chars_before(const LyricBuffer *lb, size_t byte) {
  return chars_before(lb, byte);
}

/* ---- scoring --------------------------------------------------------- */

void coroll_report_free(CoRollReport *report) {
  if (report == NULL) {
    return;
  }
  free(report->lines);
  memset(report, 0, sizeof *report);
  report->worst_line = (size_t)-1;
}

void coroll_format_drift(char *out, size_t out_size, LyrollTimeMs drift_ms) {
  if (out == NULL || out_size == 0) {
    return;
  }
  const char sign = (drift_ms < 0) ? '-' : '+';
  const long long magnitude = (drift_ms < 0) ? -drift_ms : drift_ms;
  if (magnitude < 1000) {
    (void)snprintf(out, out_size, "%c%lld ms", sign, magnitude);
  } else {
    /* Seconds, one decimal: "1.2 s" is easier to act on than "1234 ms". */
    const long long tenths = (magnitude + 50) / 100;
    (void)snprintf(out, out_size, "%c%lld.%lld s", sign, tenths / 10,
                   tenths % 10);
  }
}

bool coroll_report(const CoRoll *cr, CoRollReport *report) {
  if (cr == NULL || report == NULL) {
    return false;
  }
  memset(report, 0, sizeof *report);
  report->worst_line = (size_t)-1;
  if (cr->text.len == 0) {
    return true;
  }

  /* Count lines first: one per newline, plus the text after the last one if
   * it is not itself a newline. */
  size_t line_total = 1;
  for (size_t i = 0; i < cr->text.len; i++) {
    if (cr->text.items[i].codepoint == '\n') {
      line_total++;
    }
  }
  if (cr->text.items[cr->text.len - 1].codepoint == '\n') {
    line_total--;
  }

  CoRollLineScore *lines = calloc(line_total, sizeof *lines);
  if (lines == NULL) {
    return false;
  }

  long long drift_sum = 0; /* absolute, so an early and a late line do not
                              cancel each other out */
  size_t scored = 0;       /* lines that were actually performed */
  size_t worst = (size_t)-1;
  long long worst_abs = -1;
  size_t line_index = 0;
  size_t line_start = 0;

  for (size_t i = 0; i <= cr->text.len; i++) {
    const bool at_end = (i == cr->text.len);
    if (!at_end && cr->text.items[i].codepoint != '\n') {
      continue;
    }
    if (line_index >= line_total) {
      break;
    }

    CoRollLineScore *line = &lines[line_index];
    line->line_index = line_index;
    line->char_count = i - line_start;
    /* lrc_to_buffer() leaves each character carrying its line's anchor, so
     * the first character's time is the anchor even after a take. */
    line->anchor_ms = cr->text.items[line_start].raw_time_ms;
    /* Typed time is only meaningful once that character was actually placed;
     * an untyped line has not been performed, so it scores as "no data". */
    const bool placed = (line_start < cr->text.len) &&
                        cr->chars[line_start].placed;
    if (placed) {
      line->typed = true;
      line->typed_ms = cr->chars[line_start].time_ms;
      line->drift_ms = line->typed_ms - line->anchor_ms;
      const long long magnitude =
          line->drift_ms < 0 ? -line->drift_ms : line->drift_ms;
      drift_sum += magnitude;
      scored++;
      if (magnitude > worst_abs) {
        worst_abs = magnitude;
        worst = line_index;
      }
    } else {
      line->typed = false;
      line->typed_ms = line->anchor_ms;
      line->drift_ms = 0;
    }

    line_index++;
    line_start = i + 1;
    if (at_end) {
      break;
    }
  }

  report->lines = lines;
  report->count = line_index;
  if (scored > 0) {
    report->mean_abs_drift_ms = (LyrollTimeMs)(drift_sum / (long long)scored);
  }
  report->worst_line = worst;
  return true;
}
