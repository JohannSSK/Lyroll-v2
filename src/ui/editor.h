#pragma once

#include <gtk/gtk.h>

#include "audio/audio.h"
#include "core/coroll.h"
#include "core/loop.h"
#include "core/lyric_buffer.h"
#include "db/db.h"
#include "library/library.h"
#include "remote/viewer_server.h"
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

/* Called once when a CoRoll take is completed by its last keystroke, after the
 * take is stored. The app uses it to show the per-line drift report. */
typedef void (*EditorTakeDoneFn)(void *user_data);
void editor_set_take_done_callback(Editor *editor, EditorTakeDoneFn fn,
                                   void *user_data);

/* Start editing a song. Loads its letters from the database. */
bool editor_open_song(Editor *editor, const SongRecord *song);
/* Stop editing (saves nothing; the App saves on its own schedule). */
void editor_close_song(Editor *editor);
bool editor_has_song(const Editor *editor);
const char *editor_song_id(const Editor *editor);

/* Share the open song and its playhead with a phone viewer (docs/PROTOCOL.md).
 * The server is borrowed: the App starts it and must call this with NULL
 * before stopping it. NULL stops sharing. */
void editor_set_viewer(Editor *editor, ViewerServer *viewer);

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

/* Take back the last change to the take (a letter, a backspace, a clear) or
 * put it back. Undo covers the text and its times but not the audio position:
 * after undoing, the song keeps playing where it was. Returns true when
 * something changed, so the caller can decide whether to redraw. */
bool editor_undo(Editor *editor);
bool editor_redo(Editor *editor);

/* After a CoRoll take: how the timing compared with the .lrc, line by line.
 * The report is filled from the take, so call it before the take is saved
 * over. Returns false when no take has been performed. The caller frees the
 * lines with coroll_report_free(). */
bool editor_coroll_report(const Editor *editor, CoRollReport *report);

/* One line of that report, ready to show: "4. in the dark: +40 ms late".
 * `out` is filled from the report and the take's text. False when the index
 * is out of range. */
bool editor_coroll_report_line(const Editor *editor,
                               const CoRollReport *report, size_t index,
                               char **out);

/* Write the take's timing as an .lrc file. `path` is written whole; an
 * existing file is replaced. The format is minute:second.hundredths, which is
 * all an .lrc can hold, so times are truncated to 10 ms. Returns false and
 * sets `error` when the file cannot be written or the take is empty. */
bool editor_export_lrc(Editor *editor, const char *path, GError **error);

/* A suggested file name for the export: the song title, made safe, plus
 * ".lrc". Owned by the caller. NULL when no song is open. */
char *editor_suggested_lrc_name(const Editor *editor);

/* Whether there is anything to undo or redo, for enabling menu items. */
bool editor_can_undo(const Editor *editor);
bool editor_can_redo(const Editor *editor);
void editor_clear_letters(Editor *editor);

/* ---- the practice passage ------------------------------------------- */

/* Mark the start of a passage at the playhead (A). The next press of the
 * same key marks the end (B); the song then repeats A..B. Works while
 * playing, which is the only time you can hear where the phrase starts.
 *
 * Returns true when the passage is now active. */
bool editor_loop_mark(Editor *editor);

/* Loop a window around the playhead, one seek step long, without two presses.
 * Replaces any passage already set. */
void editor_loop_around_playhead(Editor *editor);

/* Loop exactly one line of the take, start to start. This is the one-key way
 * to drill the line you are looking at. */
void editor_loop_line(Editor *editor, size_t line);

/* Clear the passage; playback continues from where it is. */
void editor_loop_clear(Editor *editor);

/* The passage as set, for drawing it on the scrubber. */
PracticeLoop editor_loop(const Editor *editor);

/* Whether the user is part-way through marking a passage (A set, no B yet). */
bool editor_loop_picking_b(const Editor *editor);

/* Correct the timing of one letter without retyping it. `delta_ms` moves its
 * corrected time; the raw keystroke time is never touched, and the move is
 * clamped so the take stays in order. This is the fix for "one letter was
 * mistimed but the rest of the take is fine".
 *
 * The change is undoable like any other edit. Returns true when the letter
 * actually moved. */
bool editor_nudge_letter(Editor *editor, size_t index, LyrollTimeMs delta_ms);

/* Nudge the letter nearest the current playhead, which is what the keys do
 * when nothing is selected. Returns the index moved, or (SIZE_MAX). */
size_t editor_nudge_at_playhead(Editor *editor, LyrollTimeMs delta_ms);

/* Shift every letter from `index` to the end, for a take that drifted as a
 * whole after a certain point. Undoable. */
bool editor_shift_timing_from(Editor *editor, size_t index,
                             LyrollTimeMs delta_ms);

/* Letter and time of the nth character of the take, for the status line. */
bool editor_letter_at(const Editor *editor, size_t index, uint32_t *codepoint,
                      LyrollTimeMs *corrected_ms);

/* Transport, wired to the buttons but also callable from the app. */
void editor_toggle_play(Editor *editor);
void editor_seek_relative(Editor *editor, LyrollTimeMs delta_ms);

/* Jump to the start of a line of the take, which is how a long song is
 * navigated without scrubbing blindly. `line` is 0-based and clamped; with no
 * song open nothing happens. Returns the line actually jumped to, or 0. */
size_t editor_seek_to_line(Editor *editor, size_t line);

/* The line being sung at the current audio position. */
size_t editor_current_line(const Editor *editor);

/* Step to the start of the next/previous line and play from there. Returns
 * the line landed on. */
size_t editor_seek_line_step(Editor *editor, int direction);

/* Lines in the take, 0 when no song is open. */
size_t editor_line_count(const Editor *editor);

/* The first line whose text contains `query` (the library's matching rule),
 * or (size_t)-1 when nothing matches. Used by the lyric view's find. */
size_t editor_find_line(const Editor *editor, const char *query);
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

/* Put a one-off message in the status line ("Nudged letter 12 to 1840 ms").
 * It replaces the usual status until the next edit or tick clears it, so the
 * result of a key press is visible where the user is already looking. Passing
 * NULL clears it. */
void editor_report_status(Editor *editor, const char *message);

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
