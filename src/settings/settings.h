#pragma once

#include <glib.h>
#include <stdbool.h>

/* User preferences. Pure GLib: no GTK, GStreamer or SQLite, so the same
 * struct drives the settings window, the editor and the tests.
 *
 * Stored as an INI file at $XDG_CONFIG_HOME/lyroll/settings.ini (see
 * docs/decisions.md). Preferences are not song data, so they stay out of the
 * database. Every field has a default; a missing or unreadable value falls
 * back to it instead of failing the whole file. */

/* Playback rates offered by the UI, slowest first. */
#define SETTINGS_RATE_COUNT 8
extern const double settings_rate_steps[SETTINGS_RATE_COUNT];

typedef enum {
  SETTINGS_HIGHLIGHT_AUTO,    /* letters while slowed, words at 1x */
  SETTINGS_HIGHLIGHT_LETTERS, /* always a letter */
  SETTINGS_HIGHLIGHT_WORDS,   /* always a word */
} SettingsHighlight;

typedef struct {
  double default_rate;     /* rate a song opens at; one of settings_rate_steps */
  int skip_seconds;        /* how far Back/Forward move, 1..60 */
  int timing_offset_ms;    /* letters appear this much earlier, -500..500 */
  double lyric_font_size;  /* lyric stage font size in points, 12..48 */
  SettingsHighlight highlight;
  bool confirm_remove;     /* ask before removing a song */
} AppSettings;

/* Limits, shared with the settings window so its controls cannot go outside
 * what settings_clamp() accepts. */
#define SETTINGS_SKIP_MIN 1
#define SETTINGS_SKIP_MAX 60
#define SETTINGS_OFFSET_MIN (-500)
#define SETTINGS_OFFSET_MAX 500
#define SETTINGS_FONT_MIN 12.0
#define SETTINGS_FONT_MAX 48.0

AppSettings settings_defaults(void);

/* Force every field into its allowed range; snaps default_rate to the nearest
 * offered step. */
void settings_clamp(AppSettings *settings);

/* Newly allocated path of the settings file. Caller frees with g_free. */
char *settings_default_path(void);

/* Read settings from path. A missing file yields the defaults and returns
 * true. A file that exists but cannot be parsed returns false with *error set
 * and *out still holds the defaults. */
bool settings_load(const char *path, AppSettings *out, GError **error);

/* Write settings to path, creating its directory. */
bool settings_save(const AppSettings *settings, const char *path,
                   GError **error);

/* Human-readable names, for the settings window and for the file. */
const char *settings_highlight_key(SettingsHighlight highlight);
