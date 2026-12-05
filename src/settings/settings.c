#include "settings/settings.h"

#include <glib/gstdio.h>
#include <math.h>
#include <string.h>

const double settings_rate_steps[SETTINGS_RATE_COUNT] = {
    0.25, 0.33, 0.5, 0.75, 1.0, 1.25, 1.5, 2.0};

#define GROUP "lyroll"
#define KEY_DEFAULT_RATE "default-rate"
#define KEY_SKIP_SECONDS "skip-seconds"
#define KEY_TIMING_OFFSET "timing-offset-ms"
#define KEY_FONT_SIZE "lyric-font-size"
#define KEY_HIGHLIGHT "highlight"
#define KEY_CONFIRM_REMOVE "confirm-remove"

#define SETTINGS_DIR "lyroll"
#define SETTINGS_FILE "settings.ini"

static int clamp_int(int value, int lo, int hi) {
  return value < lo ? lo : (value > hi ? hi : value);
}

static double clamp_double(double value, double lo, double hi) {
  return value < lo ? lo : (value > hi ? hi : value);
}

AppSettings settings_defaults(void) {
  const AppSettings d = {
      .default_rate = 1.0,
      .skip_seconds = 5,
      .timing_offset_ms = 100,
      .lyric_font_size = 22.0,
      .highlight = SETTINGS_HIGHLIGHT_AUTO,
      .confirm_remove = true,
  };
  return d;
}

void settings_clamp(AppSettings *settings) {
  g_return_if_fail(settings != NULL);
  double best = settings_rate_steps[0];
  for (unsigned i = 1; i < SETTINGS_RATE_COUNT; i++) {
    if (fabs(settings->default_rate - settings_rate_steps[i]) <
        fabs(settings->default_rate - best)) {
      best = settings_rate_steps[i];
    }
  }
  settings->default_rate = best;
  settings->skip_seconds =
      clamp_int(settings->skip_seconds, SETTINGS_SKIP_MIN, SETTINGS_SKIP_MAX);
  settings->timing_offset_ms = clamp_int(settings->timing_offset_ms,
                                         SETTINGS_OFFSET_MIN,
                                         SETTINGS_OFFSET_MAX);
  settings->lyric_font_size =
      clamp_double(settings->lyric_font_size, SETTINGS_FONT_MIN,
                   SETTINGS_FONT_MAX);
  if (settings->highlight != SETTINGS_HIGHLIGHT_AUTO &&
      settings->highlight != SETTINGS_HIGHLIGHT_LETTERS &&
      settings->highlight != SETTINGS_HIGHLIGHT_WORDS) {
    settings->highlight = SETTINGS_HIGHLIGHT_AUTO;
  }
}

char *settings_default_path(void) {
  return g_build_filename(g_get_user_config_dir(), SETTINGS_DIR, SETTINGS_FILE,
                          NULL);
}

const char *settings_highlight_key(SettingsHighlight highlight) {
  switch (highlight) {
  case SETTINGS_HIGHLIGHT_LETTERS:
    return "letters";
  case SETTINGS_HIGHLIGHT_WORDS:
    return "words";
  case SETTINGS_HIGHLIGHT_AUTO:
  default:
    return "auto";
  }
}

static SettingsHighlight highlight_from_key(const char *key) {
  if (key == NULL) {
    return SETTINGS_HIGHLIGHT_AUTO;
  }
  if (strcmp(key, "letters") == 0) {
    return SETTINGS_HIGHLIGHT_LETTERS;
  }
  if (strcmp(key, "words") == 0) {
    return SETTINGS_HIGHLIGHT_WORDS;
  }
  return SETTINGS_HIGHLIGHT_AUTO;
}

/* Each read is independent: a bad value keeps that field's default and does
 * not stop the others from loading. */
static void read_all(GKeyFile *file, AppSettings *s) {
  GError *err = NULL;

  const double rate = g_key_file_get_double(file, GROUP, KEY_DEFAULT_RATE, &err);
  if (err == NULL) {
    s->default_rate = rate;
  }
  g_clear_error(&err);

  const int skip = g_key_file_get_integer(file, GROUP, KEY_SKIP_SECONDS, &err);
  if (err == NULL) {
    s->skip_seconds = skip;
  }
  g_clear_error(&err);

  const int offset = g_key_file_get_integer(file, GROUP, KEY_TIMING_OFFSET, &err);
  if (err == NULL) {
    s->timing_offset_ms = offset;
  }
  g_clear_error(&err);

  const double font = g_key_file_get_double(file, GROUP, KEY_FONT_SIZE, &err);
  if (err == NULL) {
    s->lyric_font_size = font;
  }
  g_clear_error(&err);

  char *highlight = g_key_file_get_string(file, GROUP, KEY_HIGHLIGHT, NULL);
  s->highlight = highlight_from_key(highlight);
  g_free(highlight);

  const gboolean confirm =
      g_key_file_get_boolean(file, GROUP, KEY_CONFIRM_REMOVE, &err);
  if (err == NULL) {
    s->confirm_remove = confirm;
  }
  g_clear_error(&err);
}

bool settings_load(const char *path, AppSettings *out, GError **error) {
  g_return_val_if_fail(path != NULL && out != NULL, false);
  *out = settings_defaults();

  if (!g_file_test(path, G_FILE_TEST_EXISTS)) {
    return true; /* first run: defaults are the answer */
  }

  GKeyFile *file = g_key_file_new();
  GError *err = NULL;
  if (!g_key_file_load_from_file(file, path, G_KEY_FILE_NONE, &err)) {
    g_propagate_error(error, err);
    g_key_file_unref(file);
    return false;
  }
  read_all(file, out);
  settings_clamp(out);
  g_key_file_unref(file);
  return true;
}

bool settings_save(const AppSettings *s, const char *path, GError **error) {
  g_return_val_if_fail(s != NULL && path != NULL, false);

  char *dir = g_path_get_dirname(path);
  const int made = g_mkdir_with_parents(dir, 0700);
  g_free(dir);
  if (made != 0) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                "Cannot create the settings folder for %s", path);
    return false;
  }

  GKeyFile *file = g_key_file_new();
  g_key_file_set_double(file, GROUP, KEY_DEFAULT_RATE, s->default_rate);
  g_key_file_set_integer(file, GROUP, KEY_SKIP_SECONDS, s->skip_seconds);
  g_key_file_set_integer(file, GROUP, KEY_TIMING_OFFSET, s->timing_offset_ms);
  g_key_file_set_double(file, GROUP, KEY_FONT_SIZE, s->lyric_font_size);
  g_key_file_set_string(file, GROUP, KEY_HIGHLIGHT,
                        settings_highlight_key(s->highlight));
  g_key_file_set_boolean(file, GROUP, KEY_CONFIRM_REMOVE, s->confirm_remove);

  gsize length = 0;
  char *text = g_key_file_to_data(file, &length, NULL);
  const bool ok =
      g_file_set_contents(path, text, (gssize)length, error) != FALSE;
  g_free(text);
  g_key_file_unref(file);
  return ok;
}
