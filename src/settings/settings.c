#include "settings/settings.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

/* Kept as plain numbers rather than the timing/ or editor constants so that
 * settings/ stays below both: those modules may change their defaults
 * without silently rewriting what a user already chose. The values match
 * TIMING_DEFAULT_OFFSET_MS and the editor's own first-run appearance. */
LyrollSettings settings_defaults(void) {
  LyrollSettings s = {
      .timing_offset_ms = SETTINGS_DEFAULT_OFFSET_MS,
      .lyric_max_lines = SETTINGS_DEFAULT_EDITOR_LINES,
      .editor_font_size = SETTINGS_DEFAULT_EDITOR_FONT,
      .default_rate = SETTINGS_DEFAULT_RATE,
  };
  return s;
}

static LyrollTimeMs clamp_ms(LyrollTimeMs v) {
  if (v < SETTINGS_OFFSET_MIN_MS) {
    return SETTINGS_OFFSET_MIN_MS;
  }
  if (v > SETTINGS_OFFSET_MAX_MS) {
    return SETTINGS_OFFSET_MAX_MS;
  }
  return v;
}

static size_t clamp_lines(size_t v) {
  if (v < SETTINGS_LINES_MIN) {
    return SETTINGS_LINES_MIN;
  }
  if (v > SETTINGS_LINES_MAX) {
    return SETTINGS_LINES_MAX;
  }
  return v;
}

/* NaN-safe. NaN fails every comparison, so it falls through to the
 * fallback rather than silently becoming a bound. */
static double clamp_font(double v, double fallback) {
  if (isnan(v)) {
    return fallback;
  }
  if (v < SETTINGS_FONT_MIN) {
    return SETTINGS_FONT_MIN;
  }
  if (v > SETTINGS_FONT_MAX) {
    return SETTINGS_FONT_MAX;
  }
  return v;
}

static double clamp_rate(double v) {
  if (isnan(v) || v < SETTINGS_RATE_MIN) {
    return SETTINGS_RATE_MIN;
  }
  if (v > SETTINGS_RATE_MAX) {
    return SETTINGS_RATE_MAX;
  }
  return v;
}

bool settings_valid(const LyrollSettings *s) {
  if (s == NULL) {
    return false;
  }
  if (s->timing_offset_ms < SETTINGS_OFFSET_MIN_MS ||
      s->timing_offset_ms > SETTINGS_OFFSET_MAX_MS) {
    return false;
  }
  if (s->lyric_max_lines < SETTINGS_LINES_MIN ||
      s->lyric_max_lines > SETTINGS_LINES_MAX) {
    return false;
  }
  if (!(s->editor_font_size >= SETTINGS_FONT_MIN &&
        s->editor_font_size <= SETTINGS_FONT_MAX)) {
    return false;
  }
  if (!(s->default_rate >= SETTINGS_RATE_MIN &&
        s->default_rate <= SETTINGS_RATE_MAX)) {
    return false;
  }
  return true;
}

bool settings_clamp(LyrollSettings *s) {
  if (s == NULL) {
    return false;
  }
  const LyrollSettings before = *s;
  s->timing_offset_ms = clamp_ms(s->timing_offset_ms);
  s->lyric_max_lines = clamp_lines(s->lyric_max_lines);
  s->editor_font_size =
      clamp_font(s->editor_font_size, SETTINGS_DEFAULT_EDITOR_FONT);
  s->default_rate = clamp_rate(s->default_rate);
  return !settings_equal(s, &before);
}

bool settings_equal(const LyrollSettings *a, const LyrollSettings *b) {
  if (a == NULL || b == NULL) {
    return a == b;
  }
  /* Exact comparison is right here: every value comes from a fixed list or a
   * whole-millisecond spinner, never from accumulated arithmetic. */
  return a->timing_offset_ms == b->timing_offset_ms &&
         a->lyric_max_lines == b->lyric_max_lines &&
         a->editor_font_size == b->editor_font_size &&
         a->default_rate == b->default_rate;
}

char *settings_offset_label(LyrollTimeMs offset_ms) {
  const int n = snprintf(NULL, 0, "%+lld ms", (long long)offset_ms);
  if (n < 0) {
    return NULL;
  }
  char *out = malloc((size_t)n + 1);
  if (out == NULL) {
    return NULL;
  }
  snprintf(out, (size_t)n + 1, "%+lld ms", (long long)offset_ms);
  return out;
}
