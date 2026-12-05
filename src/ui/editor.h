#pragma once

#include <gtk/gtk.h>

#include "audio/audio.h"
#include "core/lyric_buffer.h"
#include "db/db.h"
#include "library/library.h"
#include "render/lyric_view.h"
#include "settings/settings.h"
#include "timing/timing.h"
#include "ui/lyric_render.h"

/* The editor for one song: transport controls, type-mode capture and a
 * fullscreen progressive lyric view.
 *
 * Ownership: the Editor borrows the Audio, Library and Db. It owns the
 * LyricBuffer it is editing and the timing parameters. The App decides when a
 * song is opened and passes the record in; the Editor loads letters itself
 * because it needs them in its own edit buffer.
 *
 * Capture: keystrokes are timestamped with audio_song_ms(), the song time that
 * is always usable (docs/SPIKE-gstreamer-position.md). Typing while paused
 * still records a time (the last good position); the pane shows that state so
 * it is not silent. */

typedef struct Editor Editor;

/* Called when the letters changed in a way worth persisting. */
typedef void (*EditorDirtyFn)(void *user_data);

Editor *editor_new(Audio *audio, Library *library, Db *db);
void editor_free(Editor *editor);

GtkWidget *editor_widget(Editor *editor);

/* Show only the enlarged lyric stage in progressive fullscreen view mode. */
void editor_set_view_mode(Editor *editor, bool view_mode);
bool editor_is_view_mode(const Editor *editor);

void editor_set_dirty_callback(Editor *editor, EditorDirtyFn fn,
                               void *user_data);

/* Start editing a song. Loads its letters from the database. */
bool editor_open_song(Editor *editor, const SongRecord *song);
/* Stop editing (saves nothing; the App saves on its own schedule). */
void editor_close_song(Editor *editor);
bool editor_has_song(const Editor *editor);
const char *editor_song_id(const Editor *editor);

/* Persist the current letters. Returns false if there is no song or the write
 * failed. */
bool editor_save(Editor *editor);

/* The buffer being edited, for saving and live rendering. */
const LyricBuffer *editor_buffer(const Editor *editor);

/* Song time currently usable for a timestamp: audio_song_ms() when a song is
 * loaded, 0 otherwise. */
LyrollTimeMs editor_song_ms(const Editor *editor);

/* Send a keystroke as if typed (used by tests and by the pane itself). */
void editor_type_codepoint(Editor *editor, uint32_t codepoint);
void editor_backspace(Editor *editor);
void editor_clear_letters(Editor *editor);

/* Transport, wired to the buttons but also callable from the app. */
void editor_toggle_play(Editor *editor);
void editor_seek_relative(Editor *editor, LyrollTimeMs delta_ms);
void editor_set_rate(Editor *editor, double rate);
void editor_step_rate(Editor *editor, int direction);
double editor_rate(const Editor *editor);
bool editor_is_playing(const Editor *editor);

/* Lyric stage and scrubber, exposed for integration tests. */
GtkWidget *editor_lyric_area(Editor *editor);

/* The renderer drawing the lyrics, for tests and inspection. */
LyricRender *editor_render(Editor *editor);

/* Apply user settings: the timing offset re-times the letters already
 * captured, the font size and line count re-layout the stage. */
void editor_apply_settings(Editor *editor, const LyrollSettings *settings);

/* How far one seek jumps, as chosen in Settings. The shortcut and the two
 * transport buttons share it so they cannot drift apart. */
LyrollTimeMs editor_seek_step(const Editor *editor);

/* Point size the lyric stage is using. */
double editor_font_size(const Editor *editor);
GtkWidget *editor_position_scale(Editor *editor);

/* Refresh the status labels from the current audio + buffer state. Called by
 * the audio tick; exported so tests can drive it without a real song. */
void editor_sync_status(Editor *editor);

/* What the highlight covers. The editor switches to words by itself once the
 * rate reaches 1x (a letter highlight flashes past too quickly to read at full
 * speed) and back to letters while slowed; the user can override that with the
 * "Letters"/"Words" button, which then sticks until they press it again. */
LyrollGranularity editor_granularity(const Editor *editor);
void editor_set_granularity(Editor *editor, LyrollGranularity granularity);
void editor_toggle_granularity(Editor *editor);

/* ---- CoRoll ---------------------------------------------------------- */

/* CoRoll keeps the words of an .lrc and makes the user perform only the
 * timing: every key press places the next character at that song time. These
 * entry points let the App drive the mode from its own UI. */

/* Load an .lrc into the open song and switch it to CoRoll. The previous
 * letters are replaced by the LRC's text. Returns false and leaves a message
 * in the editor's status line on failure. */
bool editor_coroll_load(Editor *editor, const char *lrc_path);

/* One key press. Returns true when it placed a character (which it always
 * does while a take is live and the line has arrived). */
bool editor_coroll_key(Editor *editor);

/* Complete the current or next whole word at one song time (Alt+Right). */
bool editor_coroll_word(Editor *editor);

/* Un-type the preceding word and adjacent whitespace (Alt+Left). */
bool editor_coroll_backspace_word(Editor *editor);

/* Called by the audio tick: place anything whose window has closed. Returns
 * true when the buffer changed. */
bool editor_coroll_tick(Editor *editor);

/* The most recent thing that went wrong in plain words (an .lrc that could not
 * be read, playback that could not start). Empty when nothing has failed. */
const char *editor_last_error(const Editor *editor);

/* Put keyboard focus back on the typing surface. Any control the user clicks
 * (Play, a header button, the file chooser) takes focus away, and CoRoll
 * listens on the editor, so a take that starts after a click must ask for
 * focus explicitly or every key press goes nowhere. */
void editor_focus_text(Editor *editor);

/* True once every character of the take has been typed. */
bool editor_coroll_complete(const Editor *editor);

/* How many characters of the .lrc have been typed, and the typed prefix as
 * UTF-8 (caller frees). The screen shows the whole ghost text; these are what
 * a take has actually produced so far. */
size_t editor_coroll_typed_count(const Editor *editor);
bool editor_coroll_typed_text(const Editor *editor, char **out);

/* Un-type the last character. A wrong key is a correction, not a time, so
 * Backspace works in a take and also after it is complete. */
bool editor_coroll_backspace(Editor *editor);

/* End the take now: everything still pending is placed at or before the end
 * of the song, and the result becomes savable. Returns false when there is no
 * take or it was already complete. */
bool editor_coroll_finish(Editor *editor);

/* Throw the timing away and perform the same text again. */
void editor_coroll_restart(Editor *editor);

/* Leave CoRoll and go back to typing the lyrics by hand. The letters stay
 * where they are. */
void editor_coroll_exit(Editor *editor);

/* Drop the live take without touching the mode flag or the letters. */
void editor_coroll_stop(Editor *editor);

/* True while a take is being performed. */
bool editor_coroll_active(const Editor *editor);

/* True when the open song is (or was last saved) in CoRoll. */
bool editor_is_coroll(const Editor *editor);

/* Base name of the .lrc behind the live take, or NULL. */
const char *editor_coroll_source(const Editor *editor);
