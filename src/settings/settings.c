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
      .view_font_size = SETTINGS_DEFAULT_VIEW_FONT,
      .view_max_lines = SETTINGS_DEFAULT_VIEW_LINES,
      .sidebar_width = SETTINGS_DEFAULT_SIDEBAR,
      .seek_step_ms = SETTINGS_DEFAULT_SEEK_MS,
      .autosave_seconds = SETTINGS_DEFAULT_AUTOSAVE_S,
      .granularity = SETTINGS_DEFAULT_GRANULARITY,
      .practice_loop = SETTINGS_DEFAULT_PRACTICE_LOOP,
      .follow_playhead = SETTINGS_DEFAULT_FOLLOW_PLAYHEAD,
      .phone_viewer = SETTINGS_DEFAULT_PHONE_VIEWER,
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

static size_t clamp_size(size_t v, size_t lo, size_t hi) {
  if (v < lo) {
    return lo;
  }
  if (v > hi) {
    return hi;
  }
  return v;
}

static int clamp_int(int v, int lo, int hi) {
  if (v < lo) {
    return lo;
  }
  if (v > hi) {
    return hi;
  }
  return v;
}

static LyrollTimeMs clamp_step(LyrollTimeMs v) {
  if (v < SETTINGS_SEEK_MIN_MS) {
    return SETTINGS_SEEK_MIN_MS;
  }
  if (v > SETTINGS_SEEK_MAX_MS) {
    return SETTINGS_SEEK_MAX_MS;
  }
  return v;
}

static LyrollGranularity clamp_granularity(LyrollGranularity g) {
  return g == LYROLL_GRANULARITY_WORD ? LYROLL_GRANULARITY_WORD
                                      : LYROLL_GRANULARITY_LETTER;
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
  if (!(s->view_font_size >= SETTINGS_VIEW_FONT_MIN &&
        s->view_font_size <= SETTINGS_VIEW_FONT_MAX)) {
    return false;
  }
  if (s->view_max_lines < SETTINGS_VIEW_LINES_MIN ||
      s->view_max_lines > SETTINGS_VIEW_LINES_MAX) {
    return false;
  }
  if (s->sidebar_width < SETTINGS_SIDEBAR_MIN ||
      s->sidebar_width > SETTINGS_SIDEBAR_MAX) {
    return false;
  }
  if (s->seek_step_ms < SETTINGS_SEEK_MIN_MS ||
      s->seek_step_ms > SETTINGS_SEEK_MAX_MS) {
    return false;
  }
  if (s->autosave_seconds < SETTINGS_AUTOSAVE_MIN_S ||
      s->autosave_seconds > SETTINGS_AUTOSAVE_MAX_S) {
    return false;
  }
  if (s->granularity != LYROLL_GRANULARITY_LETTER &&
      s->granularity != LYROLL_GRANULARITY_WORD) {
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
  s->view_font_size =
      clamp_font(s->view_font_size, SETTINGS_DEFAULT_VIEW_FONT);
  s->view_max_lines = clamp_size(s->view_max_lines, SETTINGS_VIEW_LINES_MIN,
                                 SETTINGS_VIEW_LINES_MAX);
  s->sidebar_width = clamp_int(s->sidebar_width, SETTINGS_SIDEBAR_MIN,
                               SETTINGS_SIDEBAR_MAX);
  s->seek_step_ms = clamp_step(s->seek_step_ms);
  s->autosave_seconds = clamp_int(s->autosave_seconds,
                                  SETTINGS_AUTOSAVE_MIN_S,
                                  SETTINGS_AUTOSAVE_MAX_S);
  s->granularity = clamp_granularity(s->granularity);
  s->practice_loop = s->practice_loop ? true : false;
  s->follow_playhead = s->follow_playhead ? true : false;
  s->phone_viewer = s->phone_viewer ? true : false;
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
         a->default_rate == b->default_rate &&
         a->view_font_size == b->view_font_size &&
         a->view_max_lines == b->view_max_lines &&
         a->sidebar_width == b->sidebar_width &&
         a->seek_step_ms == b->seek_step_ms &&
         a->autosave_seconds == b->autosave_seconds &&
         a->granularity == b->granularity &&
         a->practice_loop == b->practice_loop &&
         a->follow_playhead == b->follow_playhead &&
         a->phone_viewer == b->phone_viewer;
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

const char *settings_granularity_name(LyrollGranularity granularity) {
  return granularity == LYROLL_GRANULARITY_WORD ? "Words" : "Letters";
}

LyrollGranularity settings_granularity_from_choice(
    SettingsGranularityChoice c) {
  return c == SETTINGS_GRANULARITY_WORD ? LYROLL_GRANULARITY_WORD
                                        : LYROLL_GRANULARITY_LETTER;
}

SettingsGranularityChoice settings_granularity_to_choice(
    LyrollGranularity granularity) {
  return granularity == LYROLL_GRANULARITY_WORD ? SETTINGS_GRANULARITY_WORD
                                                : SETTINGS_GRANULARITY_LETTER;
}
