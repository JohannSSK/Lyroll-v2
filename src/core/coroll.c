#include "core/coroll.h"

#include <stdlib.h>
#include <string.h>

void coroll_free(CoRoll *cr) {
  if (cr == NULL) {
    return;
  }
  for (size_t i = 0; i < cr->line_count; i++) {
    free(cr->lines[i].text);
  }
  free(cr->lines);
  free(cr->char_line);
  free(cr->origin);
  lb_free(&cr->buffer);
  memset(cr, 0, sizeof *cr);
}

bool coroll_begin(CoRoll *cr, const Lrc *lrc) {
  if (cr == NULL || lrc == NULL || lrc->len == 0) {
    return false;
  }
  memset(cr, 0, sizeof *cr);
  lb_init(&cr->buffer);

  cr->line_count = lrc->len;
  cr->lines = calloc(lrc->len, sizeof *cr->lines);
  if (cr->lines == NULL) {
    coroll_free(cr);
    return false;
  }
  for (size_t i = 0; i < lrc->len; i++) {
    const size_t n = strlen(lrc->lines[i].text);
    cr->lines[i].text = malloc(n + 1);
    if (cr->lines[i].text == NULL) {
      coroll_free(cr);
      return false;
    }
    memcpy(cr->lines[i].text, lrc->lines[i].text, n + 1);
    cr->lines[i].time_ms = lrc->lines[i].time_ms;
  }

  cr->char_count = lrc_char_count(lrc);
  const size_t slots = cr->char_count == 0 ? 1 : cr->char_count;
  cr->char_line = calloc(slots, sizeof *cr->char_line);
  cr->origin = calloc(slots, sizeof *cr->origin);
  if (cr->char_line == NULL || cr->origin == NULL) {
    coroll_free(cr);
    return false;
  }

  /* Map each character to the line it belongs to, counting code points the
   * same way lrc_char_count() does. The '\n' between lines belongs to the
   * line above it, so it lands with that line. */
  size_t idx = 0;
  for (size_t i = 0; i < cr->line_count; i++) {
    for (const char *p = cr->lines[i].text; *p != '\0'; p++) {
      if (((unsigned char)*p & 0xC0) != 0x80) {
        cr->char_line[idx++] = i;
      }
    }
    if (i + 1 < cr->line_count) {
      cr->char_line[idx++] = i;
    }
  }

  /* Time the text at its anchors so the renderer has something sensible to
   * draw if the take is abandoned before it starts. */
  if (!lrc_to_buffer(lrc, NULL, &cr->buffer)) {
    coroll_free(cr);
    return false;
  }
  return true;
}

static LyrollTimeMs line_time(const CoRoll *cr, size_t line) {
  return cr->lines[line].time_ms;
}

/* A character's window runs from its line's stamp to the next line's stamp.
 * The last line has no next stamp, so its window is open-ended: it stays
 * performable until the caller ends the take. */
static LyrollTimeMs char_window_start(const CoRoll *cr, size_t index) {
  if (index >= cr->char_count) {
    return 0;
  }
  return line_time(cr, cr->char_line[index]);
}

static bool char_has_window_end(const CoRoll *cr, size_t index) {
  if (index >= cr->char_count) {
    return false;
  }
  return cr->char_line[index] + 1 < cr->line_count;
}

static LyrollTimeMs char_window_end(const CoRoll *cr, size_t index) {
  const size_t line = cr->char_line[index];
  return line_time(cr, line + 1);
}

/* Where to put a character nobody pressed for: the moment its window closes,
 * but never before it opens (two lines can share a stamp). */
static LyrollTimeMs fill_time(const CoRoll *cr, size_t index,
                              LyrollTimeMs end_ms) {
  const LyrollTimeMs open = char_window_start(cr, index);
  const LyrollTimeMs close =
      char_has_window_end(cr, index) ? char_window_end(cr, index) : end_ms;
  return close > open ? close : open;
}

bool coroll_advance(CoRoll *cr, LyrollTimeMs now_ms) {
  if (cr == NULL || cr->complete) {
    return false;
  }
  bool changed = false;
  while (cr->cursor < cr->char_count) {
    const size_t idx = cr->cursor;
    /* Only the last line has no following stamp. Its window is open-ended, so
     * it stays performable until the caller ends the take. */
    if (!char_has_window_end(cr, idx)) {
      break;
    }
    /* Two lines can share a stamp. The window is then empty, and its letters
     * are performable only at that exact moment; they are never auto-filled,
     * because that would skip text the user could still have pressed. */
    if (char_window_end(cr, idx) <= char_window_start(cr, idx)) {
      break;
    }
    if (now_ms < char_window_end(cr, idx)) {
      break; /* this character's window is still open */
    }
    const LyrollTimeMs at = fill_time(cr, idx, now_ms);
    cr->buffer.items[idx].corrected_time_ms = at;
    cr->buffer.items[idx].raw_time_ms = at;
    cr->origin[idx] = COROLL_FILLED;
    cr->cursor++;
    changed = true;
  }
  if (cr->cursor >= cr->char_count) {
    cr->complete = true;
  }
  return changed;
}

bool coroll_finish(CoRoll *cr, LyrollTimeMs end_ms) {
  if (cr == NULL || cr->complete) {
    return false;
  }
  bool changed = false;
  while (cr->cursor < cr->char_count) {
    const size_t idx = cr->cursor;
    const LyrollTimeMs at = fill_time(cr, idx, end_ms);
    cr->buffer.items[idx].corrected_time_ms = at;
    cr->buffer.items[idx].raw_time_ms = at;
    cr->origin[idx] = COROLL_FILLED;
    cr->cursor++;
    changed = true;
  }
  cr->complete = true;
  return changed;
}

bool coroll_press(CoRoll *cr, LyrollTimeMs now_ms, CoRollPress *revealed) {
  if (cr == NULL || cr->complete || cr->cursor >= cr->char_count) {
    return false;
  }

  /* Catch up first. A late press must not place a character in a window that
   * already closed; those are filled in and the press applies to the next
   * one, so pressing never drags old text forward. */
  (void)coroll_advance(cr, now_ms);
  if (cr->complete || cr->cursor >= cr->char_count) {
    return false;
  }

  const size_t idx = cr->cursor;
  if (now_ms < char_window_start(cr, idx)) {
    return false; /* the line has not arrived yet */
  }

  cr->buffer.items[idx].corrected_time_ms = now_ms;
  cr->buffer.items[idx].raw_time_ms = now_ms;
  cr->origin[idx] = COROLL_PRESSED;
  cr->cursor++;

  if (revealed != NULL) {
    revealed->index = idx;
    revealed->line = cr->char_line[idx];
    revealed->time_ms = now_ms;
  }
  if (cr->cursor >= cr->char_count) {
    cr->complete = true;
  }
  return true;
}

LyrollTimeMs coroll_next_opens_at(const CoRoll *cr) {
  if (cr == NULL || cr->cursor >= cr->char_count) {
    return 0;
  }
  return char_window_start(cr, cr->cursor);
}

bool coroll_result(const CoRoll *cr, LyricBuffer *out) {
  if (cr == NULL || out == NULL) {
    return false;
  }
  lb_clear(out);
  for (size_t i = 0; i < cr->buffer.len; i++) {
    const TypedChar *c = &cr->buffer.items[i];
    if (!lb_push_full(out, c->codepoint, c->raw_time_ms,
                      c->corrected_time_ms)) {
      lb_clear(out);
      return false;
    }
  }
  return true;
}

CoRollTally coroll_tally(const CoRoll *cr) {
  CoRollTally t = {0, 0};
  if (cr == NULL) {
    return t;
  }
  for (size_t i = 0; i < cr->cursor; i++) {
    if (cr->origin[i] == COROLL_PRESSED) {
      t.pressed++;
    } else if (cr->origin[i] == COROLL_FILLED) {
      t.filled++;
    }
  }
  return t;
}
