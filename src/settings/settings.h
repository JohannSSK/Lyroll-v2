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
  /* Shift displayed/revealed letter times from the raw typing times. Positive
   * values make letters appear earlier; negative values make them appear
   * later. One knob covers typing lag and output latency, tuned by ear. */
  LyrollTimeMs timing_offset_ms;

  /* Lines the lyric stage keeps on screen. */
  size_t lyric_max_lines;

  /* Point size of the lyric text in the main window. */
  double editor_font_size;

  /* Playback rate the editor starts at when a song is opened. Always one of
   * the offered rates; see editor_set_rate() for what is accepted. */
  double default_rate;

  /* Point size of the lyric text in fullscreen. Its own value because the
   * viewer is read from across a room while the editor is read at a desk. */
  double view_font_size;

  /* Lines the viewer keeps on screen. */
  size_t view_max_lines;

  /* Width of the song list pane, in pixels. The pane can also be dragged; this
   * is what it starts at, and what it returns to. */
  int sidebar_width;

  /* How far the back/forward transport buttons jump. */
  LyrollTimeMs seek_step_ms;

  /* Autosave interval while editing, in seconds. 0 turns autosave off, so the
   * only writes are explicit ones. */
  int autosave_seconds;

  /* Letter or word granularity for replay highlights. */
  LyrollGranularity granularity;

  /* Confine playback to a range around the playhead instead of the whole song.
   * Tuned by ear: a short loop is easier to compare takes against. */
  bool practice_loop;

  /* Nudge the scroll to follow the line being sung, rather than staying put
   * until the text runs off the bottom. */
  bool follow_playhead;

  /* Show the open song's lyrics on a phone running Lyroll Viewer. Off until
   * the user turns it on: it opens a port on the local network and sends the
   * lyrics unencrypted, so it is opt-in. The share itself is started from the
   * window, not from this page. */
  bool phone_viewer;
} LyrollSettings;

/* Bounds. The dialog clamps to these and the database refuses values outside
 * them, so a hand-edited or corrupted database cannot produce a broken UI. */
#define SETTINGS_OFFSET_MIN_MS (-5000)
#define SETTINGS_OFFSET_MAX_MS 5000
#define SETTINGS_LINES_MIN 1
#define SETTINGS_LINES_MAX 8
#define SETTINGS_FONT_MIN 8.0
#define SETTINGS_FONT_MAX 96.0
#define SETTINGS_RATE_MIN 0.25
#define SETTINGS_RATE_MAX 2.0
#define SETTINGS_VIEW_FONT_MIN 16.0
#define SETTINGS_VIEW_FONT_MAX 160.0
#define SETTINGS_VIEW_LINES_MIN 1
#define SETTINGS_VIEW_LINES_MAX 12
#define SETTINGS_SIDEBAR_MIN 180
#define SETTINGS_SIDEBAR_MAX 640
#define SETTINGS_SEEK_MIN_MS 1000
#define SETTINGS_SEEK_MAX_MS 30000
#define SETTINGS_AUTOSAVE_MIN_S 0
#define SETTINGS_AUTOSAVE_MAX_S 120

/* The values a first-run install uses. Exposed as macros because the UI
 * builds its first frame before any settings are loaded. */
#define SETTINGS_DEFAULT_OFFSET_MS 100
#define SETTINGS_DEFAULT_EDITOR_LINES 4
#define SETTINGS_DEFAULT_EDITOR_FONT 22.0
#define SETTINGS_DEFAULT_RATE 1.0
#define SETTINGS_DEFAULT_VIEW_FONT 48.0
/* One line: fullscreen is a writing view, so the line being written is the
 * whole picture. The setting is there for anyone who wants more. */
#define SETTINGS_DEFAULT_VIEW_LINES 1
#define SETTINGS_DEFAULT_SIDEBAR 300
#define SETTINGS_DEFAULT_SEEK_MS 5000
#define SETTINGS_DEFAULT_AUTOSAVE_S 5
#define SETTINGS_DEFAULT_GRANULARITY LYROLL_GRANULARITY_LETTER
#define SETTINGS_DEFAULT_PRACTICE_LOOP false
#define SETTINGS_DEFAULT_FOLLOW_PLAYHEAD true
#define SETTINGS_DEFAULT_PHONE_VIEWER false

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

/* Human-readable name of a granularity ("Letters" / "Words"). Static. */
const char *settings_granularity_name(LyrollGranularity granularity);

/* Same, for the values a settings control offers. */
typedef enum {
  SETTINGS_GRANULARITY_LETTER = 0,
  SETTINGS_GRANULARITY_WORD = 1,
  SETTINGS_GRANULARITY_COUNT = 2,
} SettingsGranularityChoice;

LyrollGranularity settings_granularity_from_choice(SettingsGranularityChoice c);
SettingsGranularityChoice settings_granularity_to_choice(
    LyrollGranularity granularity);
