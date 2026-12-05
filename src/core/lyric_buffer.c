#include "core/lyric_buffer.h"

#include <stdlib.h>

#define INITIAL_CAP 64

void lb_init(LyricBuffer *lb) {
  lb->items = NULL;
  lb->len = 0;
  lb->cap = 0;
  lb->coroll = false;
}

void lb_free(LyricBuffer *lb) {
  free(lb->items);
  lb_init(lb);
}

bool lb_push(LyricBuffer *lb, uint32_t codepoint, int64_t raw_time_ms) {
  return lb_push_full(lb, codepoint, raw_time_ms, raw_time_ms);
}

void lb_clear(LyricBuffer *lb) { lb->len = 0; }

bool lb_push_full(LyricBuffer *lb, uint32_t codepoint, int64_t raw_time_ms,
                  int64_t corrected_time_ms) {
  if (lb->len == lb->cap) {
    const size_t new_cap = (lb->cap == 0) ? INITIAL_CAP : lb->cap * 2;
    TypedChar *grown = realloc(lb->items, new_cap * sizeof *grown);
    if (grown == NULL) {
      return false;
    }
    lb->items = grown;
    lb->cap = new_cap;
  }
  lb->items[lb->len].codepoint = codepoint;
  lb->items[lb->len].raw_time_ms = raw_time_ms;
  lb->items[lb->len].corrected_time_ms = corrected_time_ms;
  lb->len++;
  return true;
}

bool lb_pop(LyricBuffer *lb) {
  if (lb->len == 0) {
    return false;
  }
  lb->len--;
  return true;
}

/* Encode one code point as UTF-8 into out (at least 4 bytes).
 * Invalid code points (surrogates, > U+10FFFF) become '?'. Returns length. */
static size_t utf8_encode(uint32_t cp, char *out) {
  if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
    out[0] = '?';
    return 1;
  }
  if (cp < 0x80u) {
    out[0] = (char)cp;
    return 1;
  }
  if (cp < 0x800u) {
    out[0] = (char)(0xC0u | (cp >> 6));
    out[1] = (char)(0x80u | (cp & 0x3Fu));
    return 2;
  }
  if (cp < 0x10000u) {
    out[0] = (char)(0xE0u | (cp >> 12));
    out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    out[2] = (char)(0x80u | (cp & 0x3Fu));
    return 3;
  }
  out[0] = (char)(0xF0u | (cp >> 18));
  out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
  out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
  out[3] = (char)(0x80u | (cp & 0x3Fu));
  return 4;
}

char *lb_to_utf8(const LyricBuffer *lb) {
  char *s = malloc(lb->len * 4 + 1);
  if (s == NULL) {
    return NULL;
  }
  size_t n = 0;
  for (size_t i = 0; i < lb->len; i++) {
    n += utf8_encode(lb->items[i].codepoint, s + n);
  }
  s[n] = '\0';
  return s;
}

size_t lb_visible_count(const LyricBuffer *lb, int64_t t_ms) {
  size_t n = 0;
  while (n < lb->len && lb->items[n].corrected_time_ms <= t_ms) {
    n++;
  }
  return n;
}

size_t lb_visible_count_any(const LyricBuffer *lb, int64_t t_ms, size_t limit) {
  if (lb == NULL) {
    return 0;
  }
  if (!lb->coroll) {
    /* Normal mode has one time per character and appends as it goes, so the
     * prefix is the answer and is cheaper to compute. */
    return lb_visible_count(lb, t_ms);
  }
  const size_t end = limit < lb->len ? limit : lb->len;
  size_t n = 0;
  for (size_t i = 0; i < end; i++) {
    if (lb->items[i].corrected_time_ms <= t_ms) {
      n++;
    }
  }
  return n;
}
