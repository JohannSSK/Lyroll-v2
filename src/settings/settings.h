#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "util/types.h"

/* User-visible settings. Pure data: no GTK, no SQLite, no GLib, so the
 * defaults, clamping and validation can be unit-tested and reused by any
 * front end.
 *
 * Persistence lives in db/ (see db_load_settings / db_save_settings), the
 * dialog that edits this lives in ui/settings_dialog. */

typedef struct {
  /* Letters appear this many song-ms EARLIER than they were typed. One knob
   * covers typing lag and output latency; it is tuned by ear. May be
   * negative (letters appear later than typed). */
  LyrollTimeMs timing_offset_ms;

  /* Lines the lyric stage keeps on screen. */
  size_t lyric_max_lines;

  /* Point size of the lyric text in the main window. */
  double editor_font_size;

  /* Playback rate the editor starts at when a song is opened. Always one of
   * the offered rates; see editor_set_rate() for what is accepted. */
  double default_rate;
} LyrollSettings;

/* Bounds. The dialog clamps to these and the database refuses values outside
 * them, so a hand-edited or corrupted database cannot produce a broken UI. */
#define SETTINGS_OFFSET_MIN_MS (-500)
#define SETTINGS_OFFSET_MAX_MS 500
#define SETTINGS_LINES_MIN 1
#define SETTINGS_LINES_MAX 8
#define SETTINGS_FONT_MIN 8.0
#define SETTINGS_FONT_MAX 96.0
#define SETTINGS_RATE_MIN 0.25
#define SETTINGS_RATE_MAX 2.0

/* The values a first-run install uses. Exposed as macros because the UI
 * builds its first frame before any settings are loaded. */
#define SETTINGS_DEFAULT_OFFSET_MS 100
#define SETTINGS_DEFAULT_EDITOR_LINES 4
#define SETTINGS_DEFAULT_EDITOR_FONT 22.0
#define SETTINGS_DEFAULT_RATE 1.0

LyrollSettings settings_defaults(void);

/* True when `s` is self-consistent: every field inside its bounds. */
bool settings_valid(const LyrollSettings *s);

/* Out-of-range fields are pulled into range, NaNs and zero sizes replaced by
 * the defaults. Returns true when something had to change. Use this on values
 * coming from disk or from a widget before applying them. */
bool settings_clamp(LyrollSettings *s);

/* True when the two describe the same configuration. */
bool settings_equal(const LyrollSettings *a, const LyrollSettings *b);

/* Human-readable summary of the timing offset, e.g. "+100 ms" or "-50 ms".
 * Caller frees with free(). */
char *settings_offset_label(LyrollTimeMs offset_ms);
