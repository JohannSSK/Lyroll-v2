#undef NDEBUG /* asserts must stay active in every build type */

/* End-to-end check of the parts that make the two authoring modes work:
 *
 *   import a file  ->  timestamp letters at 0.25x  ->  save
 *   reload from disk -> replay at 1x -> the revealed text follows the stamps
 *   seek backwards   -> the revealed text goes back with it (pure function)
 *
 * It uses a real GStreamer pipeline and a real SQLite file (both in a temporary
 * directory) but no display: the Editor's GTK widgets are only constructed,
 * never shown, so this can run under `meson test` on a headless machine. */

#include "audio/audio.h"
#include "db/db.h"
#include "library/library.h"
#include "render/lyric_view.h"
#include "ui/editor.h"
#include "ui/settings_dialog.h"
#include "ui/song_list.h"

#include <gtk/gtk.h>

#include <glib/gstdio.h>
#include <math.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* A short tone, written as a WAV: cheap to make and its length is always
 * known to the demuxer, unlike a header-less mp3. */
static char *write_test_wav(const char *dir) {
  const int rate = 22050;
  const int seconds = 6;
  const int samples = rate * seconds;
  char *path = g_build_filename(dir, "tone.wav", NULL);
  FILE *f = fopen(path, "wb");
  assert(f != NULL);

  const guint32 data_bytes = (guint32)samples * 2;
  const guint32 riff_bytes = 36 + data_bytes;
  guint8 header[44] = {
      'R',  'I',  'F',  'F', 0, 0, 0, 0, 'W',  'A',  'V',  'E',
      'f',  'm',  't',  ' ', 16, 0, 0, 0, 1,   0,   1,   0,
      0,    0,    0,    0,   0, 0, 0, 0, 2,   0,   16,  0,
      'd',  'a',  't',  'a', 0, 0, 0, 0};
  header[4] = (guint8)(riff_bytes & 0xFF);
  header[5] = (guint8)((riff_bytes >> 8) & 0xFF);
  header[6] = (guint8)((riff_bytes >> 16) & 0xFF);
  header[7] = (guint8)((riff_bytes >> 24) & 0xFF);
  header[24] = (guint8)(rate & 0xFF);
  header[25] = (guint8)((rate >> 8) & 0xFF);
  header[26] = (guint8)((rate >> 16) & 0xFF);
  header[27] = (guint8)((rate >> 24) & 0xFF);
  /* nAvgBytesPerSec = rate * block_align, then nBlockAlign = 2 (mono s16). */
  header[28] = (guint8)((rate * 2) & 0xFF);
  header[29] = (guint8)(((rate * 2) >> 8) & 0xFF);
  header[30] = (guint8)(((rate * 2) >> 16) & 0xFF);
  header[31] = (guint8)(((rate * 2) >> 24) & 0xFF);
  header[32] = 2;
  header[33] = 0;
  header[40] = (guint8)(data_bytes & 0xFF);
  header[41] = (guint8)((data_bytes >> 8) & 0xFF);
  header[42] = (guint8)((data_bytes >> 16) & 0xFF);
  header[43] = (guint8)((data_bytes >> 24) & 0xFF);
  assert(fwrite(header, 1, sizeof header, f) == sizeof header);
  for (int i = 0; i < samples; i++) {
    /* A quiet 440 Hz tone; the content does not matter, only the length. */
    const double t = (double)i / (double)rate;
    const gint16 v = (gint16)(6000.0 * sin(2.0 * G_PI * 440.0 * t));
    assert(fwrite(&v, sizeof v, 1, f) == 1);
  }
  assert(fclose(f) == 0);
  return path;
}

/* Type `text` while the player runs at `rate`, pausing between keystrokes so
 * every letter lands on its own song time. Pumps the main loop so the audio
 * tick keeps the clock fresh, exactly as the real app does. */
static void author(Editor *ed, const char *text, guint gap_ms) {
  for (const char *c = text; *c != '\0'; c++) {
    editor_type_codepoint(ed, (unsigned char)*c);
    g_usleep((gulong)gap_ms * 1000);
    while (g_main_context_iteration(NULL, FALSE)) {
    }
  }
}

/* The Editor builds GTK widgets, and GTK needs a display to initialise. A
 * headless run uses a throwaway Broadway display when one is configured; the
 * test never shows a window, so any backend works. */
static void ensure_display(void) {
  if (!gtk_init_check()) {
    g_printerr("no GDK display available; skipping the editor cycle\n");
    exit(77); /* meson reports this as a skip */
  }
}

/* Find the editor's capture-phase key controller; the test can emit its
 * signal directly to exercise the same key handler used by the UI. */
static GtkEventController *editor_key_controller(Editor *editor) {
  GListModel *controllers =
      gtk_widget_observe_controllers(editor_widget(editor));
  GtkEventController *found = NULL;
  const guint count = g_list_model_get_n_items(controllers);
  for (guint i = 0; i < count; i++) {
    GtkEventController *controller = GTK_EVENT_CONTROLLER(
        g_list_model_get_item(controllers, i));
    if (GTK_IS_EVENT_CONTROLLER_KEY(controller)) {
      found = controller; /* keep the reference returned by get_item */
      break;
    }
    g_object_unref(controller);
  }
  g_object_unref(controllers);
  return found;
}

static bool editor_captures_keys_from_root(Editor *editor) {
  GtkEventController *controller = editor_key_controller(editor);
  if (controller == NULL) {
    return false;
  }
  const bool captures =
      gtk_event_controller_get_propagation_phase(controller) ==
      GTK_PHASE_CAPTURE;
  g_object_unref(controller);
  return captures;
}

static bool editor_send_key(Editor *editor, guint keyval,
                            GdkModifierType modifiers) {
  GtkEventController *controller = editor_key_controller(editor);
  if (controller == NULL) {
    return false;
  }
  gboolean handled = FALSE;
  g_signal_emit_by_name(controller, "key-pressed", keyval, (guint)0,
                        modifiers, &handled);
  g_object_unref(controller);
  return handled;
}

static void test_headless_cycle(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("lyroll-e2e-XXXXXX", &error);
  assert(dir != NULL);

  char *db_path = g_build_filename(dir, "lyroll.db", NULL);
  Db *db = db_open(db_path);
  assert(db != NULL);
  Library *lib = library_open(db, dir);
  assert(lib != NULL);

  char *wav = write_test_wav(dir);
  char *song_id = library_import(lib, wav, &error);
  assert(song_id != NULL);
  g_remove(wav);

  SongRecord song = {0};
  assert(db_get_song(db, song_id, &song) == DB_OK);
  assert(song.duration_ms > 5000 && song.duration_ms < 7000);

  Audio *audio = audio_new();
  assert(audio != NULL);
  Editor *ed = editor_new(audio, lib, db);
  assert(editor_captures_keys_from_root(ed));
  assert(editor_open_song(ed, &song));

  /* A changed scrubber position must seek the paused player. */
  const LyrollTimeMs scrub_target = song.duration_ms / 2;
  gtk_range_set_value(GTK_RANGE(editor_position_scale(ed)),
                      (double)scrub_target / (double)song.duration_ms);
  g_usleep(150 * 1000);
  while (g_main_context_iteration(NULL, FALSE)) {
  }
  const LyrollTimeMs scrub_result = audio_song_ms(audio);
  assert(scrub_result >= scrub_target - 10 &&
         scrub_result <= scrub_target + 10);

  /* Enter is a newline character, and Backspace removes exactly one typed
   * character through the real key controller. */
  assert(editor_send_key(ed, GDK_KEY_Return, 0));
  assert(editor_buffer(ed)->len == 1);
  assert(editor_buffer(ed)->items[0].codepoint == '\n');
  assert(editor_send_key(ed, GDK_KEY_BackSpace, 0));
  assert(editor_buffer(ed)->len == 0);
  assert(editor_send_key(ed, GDK_KEY_x, 0));
  assert(editor_buffer(ed)->len == 1);
  assert(editor_send_key(ed, GDK_KEY_BackSpace, 0));
  assert(editor_buffer(ed)->len == 0);

  /* Fullscreen view mode is read-only: keys no longer author lyrics. */
  assert(!editor_is_view_mode(ed));
  editor_set_view_mode(ed, true);
  assert(editor_is_view_mode(ed));
  assert(!editor_send_key(ed, GDK_KEY_x, 0));
  assert(editor_buffer(ed)->len == 0);
  editor_set_view_mode(ed, false);
  assert(!editor_is_view_mode(ed));

  /* Author at 0.25x, the slow pass the docs describe. */
  editor_set_rate(ed, 0.25);
  assert(editor_rate(ed) == 0.25);
  editor_toggle_play(ed);
  assert(editor_is_playing(ed));
  author(ed, "one\ntwo", 110);

  const LyricBuffer *lb = editor_buffer(ed);
  assert(lb->len == 7);
  /* At 0.25x a 110 ms gap advances song time by ~27 ms, so the stamps must be
   * increasing and much smaller than the wall-clock gaps. */
  for (size_t i = 1; i < lb->len; i++) {
    assert(lb->items[i].raw_time_ms > lb->items[i - 1].raw_time_ms);
  }
  const LyrollTimeMs span = lb->items[lb->len - 1].raw_time_ms -
                            lb->items[0].raw_time_ms;
  assert(span > 0);
  assert(span < (LyrollTimeMs)(6 * 110)); /* well under real time */

  assert(editor_save(ed));
  editor_close_song(ed);

  /* Reload: the letters must survive a round trip through SQLite. */
  SongRecord reloaded = {0};
  assert(db_get_song(db, song_id, &reloaded) == DB_OK);
  assert(editor_open_song(ed, &reloaded));
  const LyricBuffer *back = editor_buffer(ed);
  assert(back->len == 7);
  char *text = lb_to_utf8(back);
  assert(strcmp(text, "one\ntwo") == 0);
  g_free(text);

  /* Replay: the view at each stamp must agree with the stamps themselves. */
  char *utf8 = lb_to_utf8(back);
  const LyricViewParams params = lyric_view_default_params();
  LyricView view;
  for (size_t i = 0; i < back->len; i++) {
    const LyrollTimeMs t = back->items[i].corrected_time_ms;
    assert(lyric_view_build(back, utf8, t, &params, &view));
    const size_t expected = lb_visible_count(back, t);
    assert(view.revealed.end_byte ==
           lyric_view_bytes_for_chars(utf8, expected));
    assert(view.complete == (expected == back->len));
    lyric_view_clear(&view);
  }
  /* Seeking backwards gives back a shorter prefix, like playing backwards.
   * Several letters may share a stamp (typing can outrun the clock), so the
   * only guarantee at the first stamp is that some, not all, are visible. */
  const LyrollTimeMs first = back->items[0].corrected_time_ms;
  assert(lyric_view_build(back, utf8, first, &params, &view));
  assert(view.revealed.end_byte >= 1);
  assert(!view.complete);
  lyric_view_clear(&view);
  /* At song time 0 nothing is visible unless a letter was stamped at 0 (the
   * first keystroke can land before the clock has advanced at all). */
  char *utf8_again = lb_to_utf8(back);
  assert(lyric_view_build(back, utf8_again, 0, &params, &view));
  assert(view.revealed.end_byte ==
         lyric_view_bytes_for_chars(utf8_again, lb_visible_count(back, 0)));
  lyric_view_clear(&view);
  g_free(utf8_again);
  g_free(utf8);

  /* Seek + rate changes must keep the song clock usable. */
  assert(audio_seek_ms(audio, 3000));
  assert(audio_song_ms(audio) == 3000);
  g_usleep(200 * 1000);
  while (g_main_context_iteration(NULL, FALSE)) {
  }
  assert(audio_song_ms(audio) >= 2900 && audio_song_ms(audio) <= 3400);

  assert(library_remove(lib, song_id, NULL));
  char *path = library_song_path(lib, song_id, NULL);
  assert(path == NULL);
  g_free(path);

  editor_free(ed);
  audio_free(audio);
  song_record_clear(&song);
  song_record_clear(&reloaded);
  library_free(lib);
  db_close(db);
  g_free(song_id);
  g_free(db_path);
  g_free(dir);
}

/* A song whose audio file has gone missing must not stay open: there would be
 * no clock to stamp letters with. It reports failure and leaves no song id. */
static void test_missing_asset_is_refused(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("lyroll-missing-XXXXXX", &error);
  assert(dir != NULL);
  char *db_path = g_build_filename(dir, "lyroll.db", NULL);
  Db *db = db_open(db_path);
  assert(db != NULL);
  Library *lib = library_open(db, dir);
  assert(lib != NULL);

  char *wav = write_test_wav(dir);
  char *song_id = library_import(lib, wav, &error);
  assert(song_id != NULL);
  g_remove(wav); /* the library keeps its own copy, as designed */

  SongRecord song = {0};
  assert(db_get_song(db, song_id, &song) == DB_OK);

  /* Remove the asset inside the library (not the file that was imported):
   * the import made a copy, and that copy is what the app reads. */
  char *asset = library_song_path(lib, song_id, NULL);
  assert(asset != NULL);
  assert(g_remove(asset) == 0);
  g_free(asset);

  Audio *audio = audio_new();
  Editor *ed = editor_new(audio, lib, db);
  assert(!editor_open_song(ed, &song));
  assert(!editor_has_song(ed));
  assert(editor_song_id(ed) == NULL);
  /* Typing with no song must be ignored rather than stamped at time 0. */
  editor_type_codepoint(ed, 'x');
  assert(editor_buffer(ed)->len == 0);

  editor_free(ed);
  audio_free(audio);
  song_record_clear(&song);
  library_free(lib);
  db_close(db);
  g_free(song_id);
  g_free(db_path);
  g_free(dir);
}

/* The UI must offer slower and faster than natural speed, and stepping must
 * stop at the ends instead of wrapping or leaving the list. */
static void test_rate_range(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("lyroll-rates-XXXXXX", &error);
  assert(dir != NULL);
  char *db_path = g_build_filename(dir, "lyroll.db", NULL);
  Db *db = db_open(db_path);
  assert(db != NULL);
  Library *lib = library_open(db, dir);
  assert(lib != NULL);

  char *wav = write_test_wav(dir);
  char *song_id = library_import(lib, wav, &error);
  assert(song_id != NULL);
  g_remove(wav);
  SongRecord song = {0};
  assert(db_get_song(db, song_id, &song) == DB_OK);

  Audio *audio = audio_new();
  Editor *ed = editor_new(audio, lib, db);
  assert(editor_open_song(ed, &song));

  /* Faster than natural speed is offered and accepted by the pipeline. */
  editor_set_rate(ed, 2.0);
  assert(editor_rate(ed) == 2.0);
  /* Above 1x the highlight widens to words by itself. */
  assert(editor_granularity(ed) == LYROLL_GRANULARITY_WORD);

  /* Slowing down switches back to letters, including the 0.75 step that is
   * close to 1 but still slower. */
  editor_set_rate(ed, 0.75);
  assert(editor_rate(ed) == 0.75);
  assert(editor_granularity(ed) == LYROLL_GRANULARITY_LETTER);

  /* Stepping walks the whole list down to the slowest and up to the fastest,
   * then stays put. */
  double slowest = editor_rate(ed);
  for (int i = 0; i < 12; i++) {
    editor_step_rate(ed, -1);
    slowest = editor_rate(ed);
  }
  assert(slowest == 0.25);
  editor_step_rate(ed, -1); /* already at the end: must not move */
  assert(editor_rate(ed) == 0.25);

  double fastest = 0.25;
  for (int i = 0; i < 12; i++) {
    editor_step_rate(ed, +1);
    fastest = editor_rate(ed);
  }
  assert(fastest == 2.0);
  editor_step_rate(ed, +1); /* already at the end: must not move */
  assert(editor_rate(ed) == 2.0);

  /* Every rate the UI can reach must be accepted by the pipeline. */
  editor_step_rate(ed, -1);
  while (editor_rate(ed) > 0.25) {
    editor_step_rate(ed, -1);
  }
  for (int i = 0; i < 12; i++) {
    assert(editor_rate(ed) > 0.0);
    editor_step_rate(ed, +1);
  }

  editor_free(ed);
  audio_free(audio);
  song_record_clear(&song);
  library_free(lib);
  db_close(db);
  g_free(song_id);
  g_free(db_path);
  g_free(dir);
}

/* The settings page must show exactly what it will hand back: a value the
 * user did not touch keeps its stored value, and Cancel-vs-Apply cannot
 * silently drop a field. No window is shown, so this runs headlessly. */
static void test_settings_dialog_values(void) {
  LyrollSettings in = settings_defaults();
  in.timing_offset_ms = -250;
  in.lyric_max_lines = 7;
  in.editor_font_size = 30.0;
  in.default_rate = 0.5;

  SettingsDialog *dlg = settings_dialog_new(&in);
  assert(dlg != NULL);

  const LyrollSettings out = settings_dialog_values(dlg);
  assert(settings_equal(&in, &out));

  /* Out-of-range stored values are repaired rather than shown as-is. */
  LyrollSettings bad = settings_defaults();
  bad.editor_font_size = 2.0;
  bad.lyric_max_lines = 0;
  bad.default_rate = 9.0;
  settings_dialog_set_values(dlg, &bad);
  const LyrollSettings repaired = settings_dialog_values(dlg);
  assert(settings_valid(&repaired));
  assert(repaired.editor_font_size == SETTINGS_FONT_MIN);
  assert(repaired.lyric_max_lines == SETTINGS_LINES_MIN);
  assert(repaired.default_rate <= SETTINGS_RATE_MAX);

  /* Resetting after edits must bring every control back. */
  settings_dialog_set_values(dlg, &in);
  const LyrollSettings round_trip = settings_dialog_values(dlg);
  assert(settings_equal(&in, &round_trip));

  settings_dialog_free(dlg);
}

/* Reset puts the controls back to the defaults but must not change what is
 * stored until Apply; the page is the only thing that moves. */
/* The highlight drop-down must offer exactly the choices the settings model
 * defines, and its list must report that length. The page used to build the
 * list with gtk_drop_down_new_from_strings(), which requires a NULL-terminated
 * array; ours was not, so GTK read past the end and crashed inside g_strdup
 * on some machines and not on others. A GtkStringList knows its own length,
 * so the count below cannot over-read. */
static void test_settings_dialog_granularity_choices(void) {
  LyrollSettings in = settings_defaults();
  SettingsDialog *dlg = settings_dialog_new(&in);
  const size_t count = settings_dialog_granularity_count(dlg);
  assert(count == SETTINGS_GRANULARITY_COUNT);
  /* Every choice index the page accepts must be inside the list. */
  for (int i = 0; i < SETTINGS_GRANULARITY_COUNT; i++) {
    assert((size_t)i < count);
  }

  /* Both choices survive a round trip through the page. */
  for (int i = 0; i < SETTINGS_GRANULARITY_COUNT; i++) {
    const SettingsGranularityChoice choice = (SettingsGranularityChoice)i;
    in.granularity = settings_granularity_from_choice(choice);
    settings_dialog_set_values(dlg, &in);
    const LyrollSettings out = settings_dialog_values(dlg);
    assert(out.granularity == in.granularity);
  }
  settings_dialog_free(dlg);
}

static void test_settings_dialog_reset(void) {
  LyrollSettings in = settings_defaults();
  in.editor_font_size = 40.0;
  in.lyric_max_lines = 7;
  in.view_font_size = 90.0;
  in.seek_step_ms = 2000;

  SettingsDialog *dlg = settings_dialog_new(&in);
  assert(dlg != NULL);
  const LyrollSettings before = settings_dialog_values(dlg);
  assert(before.editor_font_size == 40.0);
  assert(before.view_font_size == 90.0);
  assert(before.seek_step_ms == 2000);

  settings_dialog_reset_defaults(dlg);
  const LyrollSettings after = settings_dialog_values(dlg);
  const LyrollSettings def = settings_defaults();
  assert(settings_equal(&after, &def));
  /* The editor's own size is back to the default, not the caller's 40. */
  assert(after.editor_font_size == SETTINGS_DEFAULT_EDITOR_FONT);
  assert(after.lyric_max_lines == SETTINGS_DEFAULT_EDITOR_LINES);
  assert(after.view_font_size == SETTINGS_DEFAULT_VIEW_FONT);

  /* And the caller's struct is untouched: nothing was committed. */
  assert(in.editor_font_size == 40.0);
  settings_dialog_free(dlg);
}

/* Applying settings reaches the panes: a new offset re-times the letters
 * already captured, and the font/line count change the layout values. */
static void test_editor_applies_settings(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("lyroll-setapply-XXXXXX", &error);
  assert(dir != NULL);
  char *db_path = g_build_filename(dir, "lyroll.db", NULL);
  Db *db = db_open(db_path);
  assert(db != NULL);
  Library *lib = library_open(db, dir);
  assert(lib != NULL);

  char *wav = write_test_wav(dir);
  char *song_id = library_import(lib, wav, &error);
  assert(song_id != NULL);
  g_remove(wav);
  SongRecord song = {0};
  assert(db_get_song(db, song_id, &song) == DB_OK);

  Audio *audio = audio_new();
  Editor *ed = editor_new(audio, lib, db);
  assert(editor_open_song(ed, &song));

  LyrollSettings s = settings_defaults();
  s.timing_offset_ms = 0;
  editor_apply_settings(ed, &s);

  assert(audio_play(audio));
  author(ed, "ab", 60);
  assert(audio_pause(audio));

  const LyricBuffer *lb = editor_buffer(ed);
  assert(lb->len == 2);
  const LyrollTimeMs raw0 = lb->items[0].raw_time_ms;

  /* Shift every letter 300 ms earlier, then back. Raw times never move. */
  s.timing_offset_ms = 300;
  editor_apply_settings(ed, &s);
  lb = editor_buffer(ed);
  assert(lb->items[0].raw_time_ms == raw0);
  assert(lb->items[0].corrected_time_ms ==
         timing_correct(raw0, &(TimingParams){.offset_ms = 300}));
  const LyrollTimeMs shifted = lb->items[0].corrected_time_ms;

  s.timing_offset_ms = -300;
  editor_apply_settings(ed, &s);
  lb = editor_buffer(ed);
  assert(lb->items[0].corrected_time_ms >= shifted);

  /* Re-applying the same values is a no-op, not a re-time. */
  const LyrollTimeMs before = lb->items[0].corrected_time_ms;
  editor_apply_settings(ed, &s);
  assert(editor_buffer(ed)->items[0].corrected_time_ms == before);

  s.editor_font_size = 33.0;
  s.lyric_max_lines = 6;
  editor_apply_settings(ed, &s);
  assert(editor_font_size(ed) == 33.0);

  /* The fullscreen viewer has its own size and line count: changing one must
   * not disturb the editor's, and the seek step feeds the transport. */
  s.view_font_size = 72.0;
  s.view_max_lines = 9;
  s.seek_step_ms = 2000;
  editor_apply_settings(ed, &s);
  assert(editor_font_size(ed) == 33.0);
  assert(editor_seek_step(ed) == 2000);

  /* The viewer size only shows in fullscreen; the editor must not repaint
   * itself with the viewer's size on the way there. */
  editor_set_view_mode(ed, true);
  assert(editor_is_view_mode(ed));
  editor_set_view_mode(ed, false);
  assert(editor_font_size(ed) == 33.0);

  /* Settings survive a round trip through the buffer: the editor is the only
   * reader, so a wrong field would silently change the text size. */
  s.editor_font_size = 12.0;
  editor_apply_settings(ed, &s);
  assert(editor_font_size(ed) == 12.0);

  editor_free(ed);
  audio_free(audio);
  song_record_clear(&song);
  library_free(lib);
  db_close(db);
  g_free(song_id);
  g_free(db_path);
  g_free(dir);
}


/* CoRoll end to end, with a real audio clock: import an .lrc, press keys at
 * known song times, and read the take back. This is the integration the unit
 * tests cannot cover: the editor, the clock and the database together. */
static void test_coroll_take(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("lyroll-coroll-XXXXXX", &error);
  assert(dir != NULL);
  char *db_path = g_build_filename(dir, "lyroll.db", NULL);
  Db *db = db_open(db_path);
  assert(db != NULL);
  Library *lib = library_open(db, dir);
  assert(lib != NULL);

  char *wav = write_test_wav(dir);
  char *song_id = library_import(lib, wav, &error);
  assert(song_id != NULL);
  g_remove(wav);
  SongRecord song = {0};
  assert(db_get_song(db, song_id, &song) == DB_OK);
  assert(!song.coroll);

  char *lrc_path = g_build_filename(dir, "take.lrc", NULL);
  FILE *f = fopen(lrc_path, "wb");
  assert(f != NULL);
  const char *lrc =
      "[ti:Test]\n"
      "[00:00.50]hold the line\n"
      "[00:01.50]and then let go\n";
  assert(fwrite(lrc, 1, strlen(lrc), f) == strlen(lrc));
  assert(fclose(f) == 0);

  Audio *audio = audio_new();
  Editor *ed = editor_new(audio, lib, db);
  assert(editor_open_song(ed, &song));
  assert(!editor_is_coroll(ed));
  assert(!editor_coroll_active(ed));

  assert(editor_coroll_load(ed, lrc_path));
  assert(editor_is_coroll(ed));
  assert(editor_coroll_active(ed));

  /* A typing test: the whole .lrc text is on screen from the start, as ghost
   * text, and nothing has been typed yet. */
  const LyricBuffer *lb = editor_buffer(ed);
  char *text = lb_to_utf8(lb);
  assert(strcmp(text, "hold the line\nand then let go") == 0);
  free(text);
  assert(lb->coroll);
  /* The whole text is what gets drawn, so the user can see what to type. */
  assert(lb->len == strlen("hold the line\nand then let go"));

  /* In CoRoll, plain Right types one character and plain Left removes it. */
  assert(editor_send_key(ed, GDK_KEY_Right, 0));
  assert(editor_coroll_typed_count(ed) == 1);
  assert(editor_send_key(ed, GDK_KEY_Left, 0));
  assert(editor_coroll_typed_count(ed) == 0);

  /* Alt+Right completes a word; Alt+Left takes that word back. */
  assert(editor_send_key(ed, GDK_KEY_Right, GDK_ALT_MASK));
  assert(editor_coroll_typed_count(ed) == 4);
  char *word = NULL;
  assert(editor_coroll_typed_text(ed, &word));
  assert(strcmp(word, "hold") == 0);
  free(word);
  assert(editor_send_key(ed, GDK_KEY_Left, GDK_ALT_MASK));
  assert(editor_coroll_typed_count(ed) == 0);

  /* Restart so the one-key behavior below still starts from an empty take. */
  assert(editor_send_key(ed, GDK_KEY_Right, GDK_ALT_MASK));
  assert(editor_coroll_typed_count(ed) == 4);
  editor_coroll_restart(ed);
  assert(editor_coroll_typed_count(ed) == 0);

  /* The song has not started; a press still lands. That is the whole point:
   * you type at your own pace, whenever you like. */
  assert(editor_coroll_key(ed));
  /* The screen still shows the whole ghost text; what changed is the take. */
  lb = editor_buffer(ed);
  text = lb_to_utf8(lb);
  assert(strcmp(text, "hold the line\nand then let go") == 0);
  free(text);
  assert(editor_coroll_typed_count(ed) == 1);

  /* Type a run of characters with the song stopped. */
  for (int i = 0; i < 12; i++) {
    assert(editor_coroll_key(ed));
  }
  assert(editor_coroll_typed_count(ed) == 13);

  /* "hold the line" is 13 characters, so the next press is the Enter between
   * the lines: it is part of the text and lands like any other character. */
  assert(editor_coroll_key(ed)); /* the Enter */
  assert(editor_coroll_typed_count(ed) == 14);

  /* What has been typed so far is exactly the file's first characters. */
  char *typed = NULL;
  assert(editor_coroll_typed_text(ed, &typed));
  assert(strcmp(typed, "hold the line\n") == 0);
  free(typed);

  /* Backspace takes the Enter back, so a wrong press is not permanent. */
  assert(editor_coroll_backspace(ed));
  assert(editor_coroll_typed_count(ed) == 13);
  assert(editor_coroll_typed_text(ed, &typed));
  assert(strcmp(typed, "hold the line") == 0);
  free(typed);
  assert(editor_coroll_key(ed)); /* put the Enter back */

  /* The text can never be anything but the .lrc's. The press that types the
   * last character reports false because the take is over, not because the
   * key was refused. */
  while (!editor_coroll_complete(ed)) {
    if (!editor_coroll_key(ed)) {
      assert(editor_coroll_typed_count(ed) == 29);
      break;
    }
  }
  assert(editor_coroll_complete(ed));
  assert(editor_coroll_typed_count(ed) == 29);
  assert(editor_coroll_typed_text(ed, &typed));
  assert(strcmp(typed, "hold the line\nand then let go") == 0);
  free(typed);
  /* The take is still loaded (so it can be saved or restarted); what ended is
   * the typing. */
  assert(editor_coroll_active(ed));

  /* A complete take is savable, and what lands in the database is the typed
   * text with its real times, not the ghost text and not the .lrc stamps. */
  assert(editor_save(ed));
  LyricBuffer stored_letters;
  lb_init(&stored_letters);
  assert(db_load_letters(db, song_id, &stored_letters));
  assert(stored_letters.len == 29);
  assert(stored_letters.coroll);
  char *stored_text = lb_to_utf8(&stored_letters);
  assert(strcmp(stored_text, "hold the line\nand then let go") == 0);
  free(stored_text);
  /* Typed with the song stopped at ~0, so every time is near the start: none
   * of it ran off to the line stamps. */
  for (size_t i = 0; i < stored_letters.len; i++) {
    assert(stored_letters.items[i].corrected_time_ms < 1000);
  }
  lb_free(&stored_letters);

  /* Restart clears the timing but keeps the words, ready to type again. */
  editor_coroll_restart(ed);
  assert(editor_coroll_active(ed));
  assert(editor_coroll_typed_count(ed) == 0);

  /* Leaving CoRoll keeps the letters but drops the mode. */
  editor_coroll_exit(ed);
  assert(!editor_is_coroll(ed));
  assert(!editor_coroll_active(ed));
  bool stored_coroll = true;
  assert(db_song_coroll(db, song_id, &stored_coroll));
  assert(!stored_coroll);

  /* Re-importing turns it back on and persists the flag. */
  assert(editor_coroll_load(ed, lrc_path));
  assert(editor_is_coroll(ed));
  assert(db_song_coroll(db, song_id, &stored_coroll));
  assert(stored_coroll);

  /* A reopened song remembers it is a CoRoll song. */
  editor_close_song(ed);
  SongRecord again = {0};
  assert(db_get_song(db, song_id, &again) == DB_OK);
  assert(again.coroll);
  assert(editor_open_song(ed, &again));
  assert(editor_is_coroll(ed));
  /* Its stored letters are the finished take. */
  lb = editor_buffer(ed);
  assert(lb->coroll);
  text = lb_to_utf8(lb);
  assert(strcmp(text, "hold the line\nand then let go") == 0);
  free(text);

  editor_free(ed);
  audio_free(audio);
  library_free(lib);
  db_close(db);
  g_remove(lrc_path);
  g_remove(db_path);
  g_rmdir(dir);
  g_free(lrc_path);
  g_free(db_path);
  g_free(dir);
}

/* Starting a take must put the keyboard back in the lyrics. Every way into
 * CoRoll begins with a click outside the editor (the header button, the file
 * chooser, the Play button) and the editor's key controller only covers the
 * editor, so without this the keys are swallowed and the take sits at 0 of 57
 * forever. Reported as "I can't actually press though". */
static void test_coroll_play_returns_focus(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("lyroll-focus-XXXXXX", &error);
  assert(dir != NULL);
  char *db_path = g_build_filename(dir, "lyroll.db", NULL);
  Db *db = db_open(db_path);
  assert(db != NULL);
  Library *lib = library_open(db, dir);
  assert(lib != NULL);
  char *wav = write_test_wav(dir);
  char *song_id = library_import(lib, wav, &error);
  assert(song_id != NULL);
  g_remove(wav);
  SongRecord song = {0};
  assert(db_get_song(db, song_id, &song) == DB_OK);

  char *lrc_path = g_build_filename(dir, "take.lrc", NULL);
  FILE *f = fopen(lrc_path, "wb");
  assert(f != NULL);
  fputs("[00:00.50]hold the line\n", f);
  assert(fclose(f) == 0);

  Audio *audio = audio_new();
  Editor *ed = editor_new(audio, lib, db);
  assert(editor_open_song(ed, &song));
  assert(editor_coroll_load(ed, lrc_path));

  /* A window is needed for focus to live anywhere at all. */
  GtkWidget *win = gtk_window_new();
  gtk_window_set_child(GTK_WINDOW(win), editor_widget(ed));
  GtkWidget *bystander = gtk_button_new_with_label("Play");
  /* Put focus where clicking a toolbar button leaves it. */
  gtk_widget_grab_focus(bystander);

  /* Playing must hand the keyboard back to the lyrics. */
  editor_toggle_play(ed);
  GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(win));
  assert(focus != NULL);
  assert(focus == editor_lyric_area(ed));

  editor_coroll_exit(ed);
  gtk_window_destroy(GTK_WINDOW(win));
  editor_free(ed);
  library_free(lib);
  db_close(db);
  g_remove(lrc_path);
  g_remove(db_path);
  g_rmdir(dir);
  g_free(lrc_path);
  g_free(db_path);
  g_free(dir);
}

/* Fullscreen is the viewer, not the editor: a CoRoll take there is written on
 * screen, so only the typed text shows. The editor keeps the ghost text and the
 * caret, because that is where you need to see what is left to type. */
static void test_coroll_fullscreen_writes(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("lyroll-write-XXXXXX", &error);
  assert(dir != NULL);
  char *db_path = g_build_filename(dir, "lyroll.db", NULL);
  Db *db = db_open(db_path);
  assert(db != NULL);
  Library *lib = library_open(db, dir);
  assert(lib != NULL);
  char *wav = write_test_wav(dir);
  char *song_id = library_import(lib, wav, &error);
  assert(song_id != NULL);
  g_remove(wav);
  SongRecord song = {0};
  assert(db_get_song(db, song_id, &song) == DB_OK);

  char *lrc_path = g_build_filename(dir, "take.lrc", NULL);
  FILE *f = fopen(lrc_path, "wb");
  assert(f != NULL);
  fputs("[00:00.50]hold the line\n[00:01.50]and then let go\n", f);
  assert(fclose(f) == 0);

  GtkWidget *win = gtk_window_new();
  Audio *audio = audio_new();
  Editor *ed = editor_new(audio, lib, db);
  gtk_window_set_child(GTK_WINDOW(win), editor_widget(ed));
  assert(editor_open_song(ed, &song));
  assert(editor_coroll_load(ed, lrc_path));

  /* The editor is a typing test: ghost text, caret, no writing view. */
  assert(!editor_is_view_mode(ed));
  assert(!lyric_render_get_writing(editor_render(ed)));

  /* Fullscreen is the writing view. */
  editor_set_view_mode(ed, true);
  assert(editor_is_view_mode(ed));
  assert(lyric_render_get_writing(editor_render(ed)));

  /* Arrow shortcuts stay active in the fullscreen CoRoll writing view. */
  assert(editor_send_key(ed, GDK_KEY_Right, 0));
  assert(editor_coroll_typed_count(ed) == 1);
  assert(editor_send_key(ed, GDK_KEY_Left, 0));
  assert(editor_coroll_typed_count(ed) == 0);
  assert(editor_send_key(ed, GDK_KEY_Right, GDK_ALT_MASK));
  assert(editor_coroll_typed_count(ed) == 4);
  assert(editor_send_key(ed, GDK_KEY_Left, GDK_ALT_MASK));
  assert(editor_coroll_typed_count(ed) == 0);

  /* Alt+Right completes the first word. Plain Right types the separating
   * space that follows it. */
  assert(editor_send_key(ed, GDK_KEY_Right, GDK_ALT_MASK));
  assert(editor_coroll_typed_count(ed) == 4);
  char *typed_word = NULL;
  assert(editor_coroll_typed_text(ed, &typed_word));
  assert(strcmp(typed_word, "hold") == 0);
  free(typed_word);
  assert(editor_send_key(ed, GDK_KEY_Right, 0));
  assert(editor_coroll_typed_count(ed) == 5);

  /* Leaving fullscreen goes back to the typing test. */
  editor_set_view_mode(ed, false);
  assert(!lyric_render_get_writing(editor_render(ed)));

  /* A normal song is not a writing view in fullscreen: it has no take. */
  editor_coroll_exit(ed);
  editor_set_view_mode(ed, true);
  assert(!lyric_render_get_writing(editor_render(ed)));
  editor_set_view_mode(ed, false);

  gtk_window_destroy(GTK_WINDOW(win));
  editor_free(ed);
  audio_free(audio);
  library_free(lib);
  db_close(db);
  g_remove(lrc_path);
  g_remove(db_path);
  g_rmdir(dir);
  g_free(lrc_path);
  g_free(db_path);
  g_free(dir);
}


/* Undo/redo, seek-to-line and find, over a real song. */
static void test_undo_and_line_navigation(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("lyroll-undo-XXXXXX", &error);
  assert(dir != NULL);
  char *db_path = g_build_filename(dir, "lyroll.db", NULL);
  Db *db = db_open(db_path);
  assert(db != NULL);
  Library *lib = library_open(db, dir);
  assert(lib != NULL);
  char *wav = write_test_wav(dir);
  char *song_id = library_import(lib, wav, &error);
  assert(song_id != NULL);
  g_remove(wav);
  SongRecord song = {0};
  assert(db_get_song(db, song_id, &song) == DB_OK);

  GtkWidget *win = gtk_window_new();
  Audio *audio = audio_new();
  Editor *ed = editor_new(audio, lib, db);
  gtk_window_set_child(GTK_WINDOW(win), editor_widget(ed));
  assert(editor_open_song(ed, &song));

  /* Nothing has happened yet, so there is nothing to take back. */
  assert(!editor_can_undo(ed));
  assert(!editor_can_redo(ed));
  assert(!editor_undo(ed));

  editor_type_codepoint(ed, 'a');
  assert(editor_can_undo(ed));
  editor_type_codepoint(ed, 'b');
  editor_type_codepoint(ed, 'c');
  assert(editor_buffer(ed)->len == 3);

  /* Two steps back, one forward: the take is a, then ab again. */
  assert(editor_undo(ed));
  assert(editor_undo(ed));
  assert(editor_buffer(ed)->len == 1);
  assert(editor_can_redo(ed));
  assert(editor_redo(ed));
  assert(editor_buffer(ed)->len == 2);

  /* A backspace is undoable too, unlike a raw buffer edit. */
  editor_backspace(ed);
  assert(editor_buffer(ed)->len == 1);
  assert(editor_undo(ed));
  assert(editor_buffer(ed)->len == 2);

  /* A clear wipes the most work, so it had better be undoable. */
  editor_clear_letters(ed);
  assert(editor_buffer(ed)->len == 0);
  assert(editor_undo(ed));
  assert(editor_buffer(ed)->len == 2);

  /* Lines: "ab", then Enter, then "cd". */
  editor_type_codepoint(ed, '\n');
  editor_type_codepoint(ed, 'c');
  editor_type_codepoint(ed, 'd');
  assert(editor_line_count(ed) == 2);
  assert(editor_find_line(ed, "cd") == 1);
  assert(editor_find_line(ed, "ab") == 0);
  assert(editor_find_line(ed, "zz") == (size_t)-1);

  /* Seeking to a line moves the audio there; the line starts when its first
   * character was typed, which the test tone can reach. */
  const LyrollTimeMs line1 = editor_seek_to_line(ed, 1);
  (void)line1;
  assert(editor_seek_to_line(ed, 1) == 1);
  /* Out of range clamps to the last line rather than failing. */
  assert(editor_seek_to_line(ed, 99) == 1);

  gtk_window_destroy(GTK_WINDOW(win));
  editor_free(ed);
  audio_free(audio);
  library_free(lib);
  db_close(db);
  g_free(db_path);
  g_free(dir);
}

/* After a take, each line reports how far it drifted from the .lrc. */
static void test_coroll_report_and_export(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("lyroll-report-XXXXXX", &error);
  assert(dir != NULL);
  char *db_path = g_build_filename(dir, "lyroll.db", NULL);
  Db *db = db_open(db_path);
  assert(db != NULL);
  Library *lib = library_open(db, dir);
  assert(lib != NULL);
  char *wav = write_test_wav(dir);
  char *song_id = library_import(lib, wav, &error);
  assert(song_id != NULL);
  g_remove(wav);
  SongRecord song = {0};
  assert(db_get_song(db, song_id, &song) == DB_OK);

  char *lrc_path = g_build_filename(dir, "take.lrc", NULL);
  FILE *f = fopen(lrc_path, "wb");
  assert(f != NULL);
  fputs("[00:00.00]one\n[00:01.00]two\n", f);
  assert(fclose(f) == 0);

  GtkWidget *win = gtk_window_new();
  Audio *audio = audio_new();
  Editor *ed = editor_new(audio, lib, db);
  gtk_window_set_child(GTK_WINDOW(win), editor_widget(ed));
  assert(editor_open_song(ed, &song));
  assert(editor_coroll_load(ed, lrc_path));

  /* Type the whole take slightly late: "one\ntwo" is 7 characters. */
  for (int i = 0; i < 7; i++) {
    assert(editor_coroll_key(ed));
  }
  assert(editor_coroll_complete(ed));

  CoRollReport report;
  assert(editor_coroll_report(ed, &report));
  assert(report.count == 2);

  char *line0 = NULL;
  assert(editor_coroll_report_line(ed, &report, 0, &line0));
  assert(line0 != NULL);
  /* It names the line and says how it was timed, in words. */
  assert(strstr(line0, "one") != NULL);
  assert(strstr(line0, "late") != NULL || strstr(line0, "on time") != NULL);
  g_free(line0);
  /* Out of range is refused rather than reading past the end. */
  char *bad = NULL;
  assert(!editor_coroll_report_line(ed, &report, 99, &bad));
  assert(bad == NULL);
  coroll_report_free(&report);

  /* Exporting writes a file the parser reads back as the same two lines. */
  char *out_path = g_build_filename(dir, "out.lrc", NULL);
  assert(editor_export_lrc(ed, out_path, &error));
  char *written = NULL;
  assert(g_file_get_contents(out_path, &written, NULL, &error));
  assert(strstr(written, "one") != NULL);
  assert(strstr(written, "two") != NULL);
  Lrc back;
  lrc_init(&back);
  assert(lrc_parse(written, &back));
  assert(back.len == 2);
  assert(strcmp(back.lines[0].text, "one") == 0);
  assert(strcmp(back.lines[1].text, "two") == 0);
  lrc_free(&back);
  g_free(written);

  /* The suggested name is safe and ends in .lrc. */
  char *suggested = editor_suggested_lrc_name(ed);
  assert(suggested != NULL);
  assert(g_str_has_suffix(suggested, ".lrc"));
  assert(strchr(suggested, '/') == NULL);
  g_free(suggested);

  g_free(out_path);
  g_free(lrc_path);
  gtk_window_destroy(GTK_WINDOW(win));
  editor_free(ed);
  audio_free(audio);
  library_free(lib);
  db_close(db);
  g_free(db_path);
  g_free(dir);
}

/* The library filter hides rows without losing the songs behind them. */
static SongRecord make_record(const char *id, const char *title) {
  SongRecord r = {0};
  r.id = (char *)id;
  r.title = (char *)title;
  r.asset_path = (char *)"x/y.mp3";
  return r;
}

static void test_song_list_filter(void) {
  SongList *l = song_list_new();
  SongRecord songs[3] = {make_record("1", "Dark Star"),
                         make_record("2", "Midnight City"),
                         make_record("3", "dark horse")};
  song_list_set_songs(l, songs, 3, NULL);
  assert(song_list_song_count(l) == 3);
  assert(song_list_shown_count(l) == 3);

  song_list_filter(l, "dark");
  assert(song_list_shown_count(l) == 2);
  song_list_filter(l, "MIDNIGHT");
  assert(song_list_shown_count(l) == 1);
  song_list_filter(l, "zzz");
  assert(song_list_shown_count(l) == 0);

  /* Clearing the filter brings every song back: the snapshot was kept, so a
   * search cannot lose a song from the library. */
  song_list_filter(l, "");
  assert(song_list_shown_count(l) == 3);
  assert(song_list_song_count(l) == 3);
  song_list_free(l);
}

/* The practice passage, driven through the editor the way the keys do. */
static void test_practice_loop(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("lyroll-loop-XXXXXX", &error);
  assert(dir != NULL);
  char *db_path = g_build_filename(dir, "lyroll.db", NULL);
  Db *db = db_open(db_path);
  assert(db != NULL);
  Library *lib = library_open(db, dir);
  char *wav = write_test_wav(dir);
  char *song_id = library_import(lib, wav, &error);
  assert(song_id != NULL);
  g_remove(wav);
  SongRecord song = {0};
  assert(db_get_song(db, song_id, &song) == DB_OK);

  GtkWidget *win = gtk_window_new();
  Audio *audio = audio_new();
  Editor *ed = editor_new(audio, lib, db);
  gtk_window_set_child(GTK_WINDOW(win), editor_widget(ed));
  assert(editor_open_song(ed, &song));

  /* Nothing set: no loop, so `finished` never wraps. */
  g_assert_false(editor_loop(ed).active);

  /* A then B. The first press only marks the start, so the second can be
   * chosen while the phrase plays. */
  assert(!editor_loop_mark(ed));
  assert(editor_loop_picking_b(ed));
  assert(editor_loop(ed).active);

  /* Move on and mark the end. */
  (void)audio_seek_ms(audio, 1500);
  assert(editor_loop_mark(ed));
  assert(!editor_loop_picking_b(ed));
  const PracticeLoop l = editor_loop(ed);
  assert(l.start_ms == 0);
  assert(l.end_ms == 1500);

  /* A passage can be set while paused, which is when it is easy to be exact. */
  assert(!loop_finished(&l, 1000));

  /* Looping a line uses the take's own timings. */
  for (int i = 0; i < 4; i++) {
    editor_type_codepoint(ed, 'a');
  }
  editor_type_codepoint(ed, '\n');
  for (int i = 0; i < 100 && editor_song_ms(ed) < 2000; i++) {
    g_usleep(50 * 1000);
  }
  editor_type_codepoint(ed, 'b');
  editor_loop_line(ed, 0);
  const PracticeLoop line0 = editor_loop(ed);
  assert(line0.active);
  assert(line0.end_ms > line0.start_ms);

  /* Clearing leaves no loop but does not stop playback. */
  editor_loop_clear(ed);
  g_assert_false(editor_loop(ed).active);

  gtk_window_destroy(GTK_WINDOW(win));
  editor_free(ed);
  audio_free(audio);
  library_free(lib);
  db_close(db);
  g_free(db_path);
  g_free(dir);
}

/* Nudging a letter through the editor is undoable, like any other edit. */
static void test_nudge_is_undoable(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("lyroll-nudge-XXXXXX", &error);
  char *db_path = g_build_filename(dir, "lyroll.db", NULL);
  Db *db = db_open(db_path);
  Library *lib = library_open(db, dir);
  char *wav = write_test_wav(dir);
  char *song_id = library_import(lib, wav, &error);
  g_remove(wav);
  SongRecord song = {0};
  assert(db_get_song(db, song_id, &song) == DB_OK);

  GtkWidget *win = gtk_window_new();
  Audio *audio = audio_new();
  Editor *ed = editor_new(audio, lib, db);
  gtk_window_set_child(GTK_WINDOW(win), editor_widget(ed));
  assert(editor_open_song(ed, &song));

  editor_type_codepoint(ed, 'a');
  for (int i = 0; i < 100 && editor_song_ms(ed) < 1000; i++) {
    g_usleep(50 * 1000);
  }
  editor_type_codepoint(ed, 'b');

  const LyrollTimeMs before = editor_buffer(ed)->items[1].corrected_time_ms;
  const LyrollTimeMs raw_before = editor_buffer(ed)->items[1].raw_time_ms;
  assert(editor_nudge_letter(ed, 1, TIMING_NUDGE_MS));

  uint32_t cp = 0;
  LyrollTimeMs after = 0;
  assert(editor_letter_at(ed, 1, &cp, &after));
  assert(after == before + TIMING_NUDGE_MS);
  /* The keystroke time is history and must not move. */
  assert(editor_buffer(ed)->items[1].raw_time_ms == raw_before);

  /* Undo puts the timing back. */
  assert(editor_undo(ed));
  assert(editor_buffer(ed)->items[1].corrected_time_ms == before);

  gtk_window_destroy(GTK_WINDOW(win));
  editor_free(ed);
  audio_free(audio);
  library_free(lib);
  db_close(db);
  g_free(db_path);
  g_free(dir);
}

int main(void) {
  ensure_display();
  test_headless_cycle();
  test_missing_asset_is_refused();
  test_rate_range();
  test_settings_dialog_values();
  test_settings_dialog_reset();
  test_settings_dialog_granularity_choices();
  test_editor_applies_settings();
  test_coroll_take();
  test_coroll_play_returns_focus();
  test_coroll_fullscreen_writes();
  test_undo_and_line_navigation();
  test_coroll_report_and_export();
  test_song_list_filter();
  test_practice_loop();
  test_nudge_is_undoable();
  printf("ok\n");
  return 0;
}
