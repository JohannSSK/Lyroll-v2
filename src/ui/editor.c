#include "ui/editor.h"

#include <math.h>
#include <string.h>

#include "core/coroll.h"
#include "core/edit_history.h"
#include "core/lines.h"
#include "core/loop.h"
#include "core/lrc.h"
#include "core/search.h"
#include "remote/viewer_feed.h"
#include "settings/settings.h"
#include "ui/lyric_render.h"
/* Playback rates offered by the UI. Down to 0.25x so there is room to type
 * along, up to 2x so a long song can be skimmed while checking that letters
 * land where they should. GStreamer's scaletempo handles both directions. */
static const double RATES[] = {0.25, 0.33, 0.5, 0.75, 1.0, 1.25, 1.5, 2.0};
static const unsigned RATE_COUNT = G_N_ELEMENTS(RATES);

/* Writers of a "slower" report assume below-natural speed. The automatic
 * letters/words switch keys off this, not off an exact 1.0 comparison. */
#define RATE_NATURAL 1.0

/* How often the transport refreshes while playing. 30 Hz looks continuous
 * without waking the CPU pointlessly. */
#define TICK_MS 33

/* Coalesce scrubber motion into one flushing seek after the user pauses. */
#define SCALE_SEEK_DELAY_MS 100

struct Editor {
  Audio *audio;     /* borrowed */
  Library *library; /* borrowed */
  Db *db;           /* borrowed */

  GtkWidget *root;
  GtkWidget *header;
  GtkWidget *transport;
  GtkWidget *scale_box;
  GtkWidget *stage;
  GtkWidget *footer;
  GtkWidget *lyric_area; /* LyricRender's GtkWidget */
  LyricRender *render;

  GtkWidget *title_label;
  GtkWidget *status_label;
  GtkWidget *time_label;
  GtkWidget *position_scale;
  /* A slim band above the scrubber showing the practice passage, so a loop is
   * visible rather than something the user has to remember. */
  GtkWidget *loop_strip;
  GtkWidget *play_button;
  GtkWidget *rate_label;
  GtkWidget *save_label;
  GtkWidget *granularity_button;
  GtkWidget *view_button;
  GtkWidget *empty_state;

  LyricBuffer buffer;
  TimingParams timing;
  double font_size;  /* as chosen in Settings */
  size_t max_lines;  /* as chosen in Settings */
  /* Fullscreen viewer appearance, also from Settings. */
  double view_font_size;
  size_t view_max_lines;

  GtkWidget *back_button;
  GtkWidget *forward_button;

  /* The practice passage. Set explicitly (A and B) or around the playhead;
   * it survives pausing and re-setting, unlike the old anchor-on-play loop. */
  PracticeLoop loop;
  /* True while the user is choosing B: A is set, and the next press fixes B. */
  bool loop_picking_b;

  /* Behaviour knobs from Settings. */
  LyrollTimeMs seek_step_ms;
  int autosave_seconds; /* 0 = off */
  bool follow_playhead;
  bool practice_loop;
  double default_rate; /* rate every song starts at */
  char *song_id;
  char *song_title;
  LyrollTimeMs duration_ms;
  bool seeking; /* true while a scrubber seek is pending */
  LyrollTimeMs pending_seek_ms;
  guint seek_timeout_id;
  /* True while sync_status moves the slider. Programmatic updates must not
   * be mistaken for user seeks. */
  bool syncing_scale;
  bool granularity_pinned; /* the user chose it; do not follow the rate */
  LyrollGranularity granularity;
  bool view_mode;
  bool dirty;
  /* Undo/redo over the take. Snapshots of the buffer, not the audio: taking
   * back a letter must not need a re-take. */
  EditHistory history;
  bool ticking; /* the audio tick is installed on our behalf */
  unsigned tick_count;

  /* Lyric sharing with a phone viewer. Borrowed: the App owns the server and
   * clears this before stopping it. NULL when nobody is sharing. */
  ViewerServer *viewer;
  uint64_t viewer_song_print; /* fingerprint of what the viewer was sent */
  bool viewer_song_sent;
  ViewerPlayheadFeed viewer_feed;
  char last_error[256];
  /* A transient confirmation ("Nudged letter 12"), shown once about it. */
  char transient_status[160];

  /* CoRoll: the text is fixed by an .lrc and the user performs only the
   * timing. `take` is non-NULL exactly while a take is live. */
  CoRoll *take;
  bool coroll_mode; /* the open song is performed in CoRoll */
  char *lrc_name;   /* file name, for the header */
  /* Tags from the imported .lrc, so an export writes back the identity the
   * file came with instead of inventing one. */
  LrcMeta lrc_meta;

  EditorDirtyFn dirty_fn;
  void *dirty_data;
  EditorTakeDoneFn take_done_fn;
  void *take_done_data;
};

static void editor_update_render_params(Editor *self);
static void refresh_seek_labels(Editor *self);

/* ---- helpers --------------------------------------------------------- */

static char *format_ms(LyrollTimeMs ms) {
  if (ms < 0) {
    return g_strdup("--:--.-");
  }
  const long long total = (long long)ms;
  return g_strdup_printf("%lld:%02lld.%03lld", total / 60000,
                         (total % 60000) / 1000, total % 1000);
}

/* Nearest offered rate, so a DB/rounding value still lands on a button. */
static double snap_rate(double rate) {
  double best = RATES[0];
  double best_diff = fabs(rate - best);
  for (unsigned i = 1; i < RATE_COUNT; i++) {
    const double diff = fabs(rate - RATES[i]);
    if (diff < best_diff) {
      best = RATES[i];
      best_diff = diff;
    }
  }
  return best;
}

static void mark_dirty(Editor *self) {
  if (!self->dirty) {
    self->dirty = true;
  }
  if (self->save_label != NULL) {
    gtk_label_set_text(GTK_LABEL(self->save_label), "unsaved");
  }
  if (self->dirty_fn != NULL) {
    self->dirty_fn(self->dirty_data);
  }
}

static void push_render_buffer(Editor *self) {
  lyric_render_set_buffer(self->render, &self->buffer);
  lyric_render_set_writing(self->render,
                           self->view_mode && self->buffer.coroll);
}

/* After any change to the take: redraw, mark unsaved, and offer it for undo.
 * One place, so no mutation site can forget to be undoable. */
static void after_buffer_change(Editor *self) {
  self->transient_status[0] = '\0';
  push_render_buffer(self);
  mark_dirty(self);
  editor_sync_status(self);
  /* A failed commit only costs an undo step, never the take. */
  (void)history_commit(&self->history, &self->buffer);
}

/* ---- status ---------------------------------------------------------- */

void editor_report_status(Editor *self, const char *message) {
  if (self == NULL) {
    return;
  }
  if (message == NULL) {
    self->transient_status[0] = '\0';
  } else {
    g_strlcpy(self->transient_status, message, sizeof self->transient_status);
  }
  editor_sync_status(self);
}

void editor_sync_status(Editor *self) {
  if (self == NULL || !editor_has_song(self)) {
    return;
  }
  const bool playing = audio_is_playing(self->audio);
  const LyrollTimeMs pos = audio_song_ms(self->audio);
  const double rate = audio_get_rate(self->audio);

  lyric_render_set_song_time(self->render, pos);
  lyric_render_set_track_info(self->render, self->song_title,
                              self->duration_ms, playing);

  gtk_widget_set_sensitive(self->position_scale, self->duration_ms > 0);
  if (!self->seeking && self->duration_ms > 0) {
    const double frac = (double)pos / (double)self->duration_ms;
    self->syncing_scale = true;
    gtk_range_set_value(GTK_RANGE(self->position_scale),
                        frac < 0.0 ? 0.0 : (frac > 1.0 ? 1.0 : frac));
    self->syncing_scale = false;
  }

  if (self->time_label != NULL) {
    char *cur = format_ms(pos);
    char *dur = format_ms(self->duration_ms);
    char *text = g_strdup_printf("%s / %s", cur, dur);
    gtk_label_set_text(GTK_LABEL(self->time_label), text);
    g_free(text);
    g_free(cur);
    g_free(dur);
  }

  if (self->play_button != NULL) {
    gtk_button_set_label(GTK_BUTTON(self->play_button),
                         playing ? "Pause" : "Play");
  }

  if (self->status_label != NULL) {
    size_t revealed = lb_visible_count(&self->buffer, pos);
    const char *err = audio_error(self->audio);
    char *text;
    if (err != NULL) {
      text = g_strdup_printf("Audio error: %s", err);
    } else if (self->last_error[0] != '\0') {
      text = g_strdup(self->last_error);
    } else if (self->transient_status[0] != '\0') {
      text = g_strdup(self->transient_status);
    } else if (self->take != NULL) {
      const size_t typed = self->take->cursor;
      const size_t total = self->take->text.len;
      if (self->take->complete) {
        text = g_strdup_printf(
            "CoRoll · line %zu of %zu · all %zu typed · Save keeps it",
            coroll_line_of_cursor(self->take),
            coroll_line_count(self->take), total);
      } else if (typed == 0) {
        text = g_strdup(
            playing
                ? "CoRoll — type at your own pace. ← undo one; → type one; "
                  "Alt+← undoes a word, Alt+→ completes one."
                : "CoRoll — press Play or type. ← undo one; → type one; "
                  "Alt+← undoes a word, Alt+→ completes one.");
      } else {
        text = g_strdup_printf(
            "CoRoll · line %zu of %zu · %zu / %zu typed",
            coroll_line_of_cursor(self->take),
            coroll_line_count(self->take), typed, total);
      }
    } else if (self->coroll_mode) {
      const char *name = self->lrc_name != NULL ? self->lrc_name : "an .lrc";
      text = g_strdup_printf(
          "CoRoll song · import its .lrc again to perform it (was %s)", name);
    } else if (self->buffer.len == 0) {
      text = g_strdup(playing
                          ? "Listening — type the lyrics as you hear them."
                          : "Press Play, then type the lyrics as you hear "
                            "them.");
    } else {
      text = g_strdup_printf("%zu / %zu letters shown · typing at %.2fx",
                             revealed, self->buffer.len, rate);
    }
    gtk_label_set_text(GTK_LABEL(self->status_label), text);
    g_free(text);
  }

  if (self->rate_label != NULL) {
    char *text = g_strdup_printf("%.2fx", rate);
    gtk_label_set_text(GTK_LABEL(self->rate_label), text);
    g_free(text);
  }
}

/* ---- transport ------------------------------------------------------- */

void editor_toggle_play(Editor *self) {
  g_return_if_fail(self != NULL);
  if (!editor_has_song(self)) {
    return;
  }
  if (audio_error(self->audio) != NULL) {
    return;
  }
  bool ok;
  if (audio_is_playing(self->audio)) {
    ok = audio_pause(self->audio);
  } else {
    /* A passage set with A/B is not discarded by pausing: that is the whole
     * point of setting one. Only a single-key loop around the playhead is
     * re-anchored, and only when the preference is on. */
    if (self->practice_loop && !self->loop.active) {
      const LyrollTimeMs at = audio_song_ms(self->audio);
      self->loop = loop_around(at >= 0 ? at : 0, self->seek_step_ms);
    }
    /* Restart when the song has finished so the user can check it again. */
    if (audio_at_eos(self->audio)) {
      ok = audio_seek_ms(self->audio, 0) && audio_play(self->audio);
    } else {
      ok = audio_play(self->audio);
    }
  }
  if (!ok) {
    g_strlcpy(self->last_error, "Playback could not start.",
              sizeof self->last_error);
  } else {
    self->last_error[0] = '\0';
  }
  /* Starting a take moves focus back to the lyrics: the Play button was just
   * clicked, and CoRoll listens on the editor, not on the toolbar. */
  if (ok && editor_coroll_active(self)) {
    gtk_widget_grab_focus(self->lyric_area);
  }
  editor_sync_status(self);
}

void editor_seek_relative(Editor *self, LyrollTimeMs delta_ms) {
  g_return_if_fail(self != NULL);
  if (!editor_has_song(self)) {
    return;
  }
  const LyrollTimeMs target = audio_song_ms(self->audio) + delta_ms;
  const LyrollTimeMs clamped = target < 0 ? 0 : target;
  (void)audio_seek_ms(self->audio, clamped);
  editor_sync_status(self);
}

void editor_set_rate(Editor *self, double rate) {
  g_return_if_fail(self != NULL);
  const double snapped = snap_rate(rate);
  self->tick_count = 0;
  (void)audio_set_rate(self->audio, snapped);
  if (!self->granularity_pinned) {
    /* Natural speed or faster -> words (a letter is gone too quickly to read);
     * slowed down -> letters (that is what you are placing).
     * RATE_NATURAL is exact here because the values come from RATES[]. */
    editor_set_granularity(
        self, snapped >= RATE_NATURAL ? LYROLL_GRANULARITY_WORD
                                      : LYROLL_GRANULARITY_LETTER);
  }
  editor_sync_status(self);
}

void editor_step_rate(Editor *self, int direction) {
  g_return_if_fail(self != NULL);
  const double current = audio_get_rate(self->audio);
  double best = current;
  if (direction < 0) {
    for (unsigned i = RATE_COUNT; i-- > 0;) {
      if (RATES[i] < current - 1e-9) {
        best = RATES[i];
        break;
      }
    }
  } else {
    for (unsigned i = 0; i < RATE_COUNT; i++) {
      if (RATES[i] > current + 1e-9) {
        best = RATES[i];
        break;
      }
    }
  }
  if (fabs(best - current) > 1e-9) {
    editor_set_rate(self, best);
  }
}

double editor_rate(const Editor *self) {
  g_return_val_if_fail(self != NULL, 1.0);
  return audio_get_rate(self->audio);
}

bool editor_is_playing(const Editor *self) {
  g_return_val_if_fail(self != NULL, false);
  return audio_is_playing(self->audio);
}

/* ---- capture --------------------------------------------------------- */

LyrollTimeMs editor_song_ms(const Editor *self) {
  g_return_val_if_fail(self != NULL, 0);
  return audio_song_ms(self->audio);
}

void editor_type_codepoint(Editor *self, uint32_t codepoint) {
  g_return_if_fail(self != NULL);
  if (!editor_has_song(self)) {
    return;
  }
  const LyrollTimeMs raw = editor_song_ms(self);
  const LyrollTimeMs corrected = timing_correct(raw, &self->timing);
  if (!lb_push_full(&self->buffer, codepoint, raw, corrected)) {
    return;
  }
  after_buffer_change(self);
}

/* ---- exporting ------------------------------------------------------- */

char *editor_suggested_lrc_name(const Editor *self) {
  if (self == NULL || !editor_has_song(self)) {
    return NULL;
  }
  const char *title =
      (self->song_title != NULL && self->song_title[0] != '\0')
          ? self->song_title
          : "lyrics";
  GString *safe = g_string_new(NULL);
  for (const char *p = title; *p != '\0'; p++) {
    /* Keep the name usable on every filesystem: no separators or colons. */
    const char c = *p;
    if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
        c == '"' || c == '<' || c == '>' || c == '|') {
      g_string_append_c(safe, '_');
    } else {
      g_string_append_c(safe, c);
    }
  }
  if (safe->len == 0) {
    g_string_append(safe, "lyrics");
  }
  g_string_append(safe, ".lrc");
  return g_string_free(safe, FALSE);
}

bool editor_export_lrc(Editor *self, const char *path, GError **error) {
  g_return_val_if_fail(self != NULL && path != NULL, false);
  g_return_val_if_fail(error == NULL || *error == NULL, false);

  LrcOutLine *lines = NULL;
  size_t count = 0;
  if (!lrc_lines_from_buffer(&self->buffer, &lines, &count)) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOMEM,
                "Not enough memory to prepare the file.");
    return false;
  }
  if (count == 0) {
    lrc_out_lines_free(lines, count);
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "There is nothing to export: the take is empty.");
    return false;
  }

  /* The header carries the song's identity, so an exported take opened in any
   * player says whose it is. The .lrc's own tags win when it had them. */
  LrcMeta meta;
  memset(&meta, 0, sizeof meta);
  if (self->lrc_meta.title == NULL) {
    meta.title = self->song_title;
  } else {
    meta = self->lrc_meta;
  }

  char *text = lrc_write(lines, count, &meta);
  lrc_out_lines_free(lines, count);
  if (text == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOMEM,
                "Not enough memory to write the file.");
    return false;
  }

  GError *write_error = NULL;
  /* replace_contents with no temp file: this is a small text file next to a
   * database, and a half-written one is recoverable by exporting again. */
  const bool ok = g_file_set_contents(path, text, -1, &write_error);
  g_free(text);
  if (!ok) {
    g_propagate_error(error, write_error);
  }
  return ok;
}

size_t editor_line_count(const Editor *self) {
  if (self == NULL || !editor_has_song(self)) {
    return 0;
  }
  return lines_count(&self->buffer);
}

size_t editor_current_line(const Editor *self) {
  if (self == NULL || !editor_has_song(self)) {
    return 0;
  }
  return lines_at_time(&self->buffer, editor_song_ms(self));
}

size_t editor_seek_to_line(Editor *self, size_t line) {
  if (self == NULL || !editor_has_song(self)) {
    return 0;
  }
  const size_t count = lines_count(&self->buffer);
  if (count == 0) {
    return 0;
  }
  if (line >= count) {
    line = count - 1;
  }
  const LyrollTimeMs start = lines_start_time(&self->buffer, line);
  /* Seeks are clamped by the audio engine, but a negative start (a corrected
   * time before zero) would be nonsense to ask for. */
  (void)audio_seek_ms(self->audio, start < 0 ? 0 : start);
  editor_sync_status(self);
  return line;
}

size_t editor_seek_line_step(Editor *self, int direction) {
  if (self == NULL || !editor_has_song(self)) {
    return 0;
  }
  const size_t count = lines_count(&self->buffer);
  if (count == 0) {
    return 0;
  }
  const size_t current = lines_at_time(&self->buffer, editor_song_ms(self));
  const size_t target = (direction >= 0) ? lines_next(current, count)
                                         : lines_previous(current, count);
  return editor_seek_to_line(self, target);
}

size_t editor_find_line(const Editor *self, const char *query) {
  if (self == NULL || !editor_has_song(self) || query == NULL) {
    return (size_t)-1;
  }
  if (query[0] == '\0' || lines_count(&self->buffer) == 0) {
    return (size_t)-1;
  }
  char *utf8 = lb_to_utf8(&self->buffer);
  if (utf8 == NULL) {
    return (size_t)-1;
  }

  /* UTF-8 never contains a '\n' byte inside a multibyte sequence, so the
   * lines can be split on the byte string directly. That keeps this O(n)
   * instead of re-encoding each line. */
  size_t found = (size_t)-1;
  size_t line = 0;
  const char *line_start = utf8;
  for (const char *p = utf8; *p != '\0'; p++) {
    const bool at_newline = (*p == '\n');
    if (!at_newline && p[1] != '\0') {
      continue;
    }
    /* [line_start, p) is the line; include the byte at p when it is text. */
    const char *line_end = at_newline ? p : p + 1;
    char *line_text = g_strndup(line_start, (gsize)(line_end - line_start));
    const bool hit = search_matches(line_text, query);
    g_free(line_text);
    if (hit) {
      found = line;
      break;
    }
    line++;
    line_start = at_newline ? p + 1 : p;
  }
  g_free(utf8);
  return found;
}

LyrollTimeMs editor_seek_step(const Editor *self) {
  g_return_val_if_fail(self != NULL, SETTINGS_DEFAULT_SEEK_MS);
  return self->seek_step_ms;
}

void editor_apply_settings(Editor *self, const LyrollSettings *settings) {
  g_return_if_fail(self != NULL && settings != NULL);

  LyrollSettings s = *settings;
  (void)settings_clamp(&s);

  /* The offset is the only setting that changes existing letters: recompute
   * from raw_time_ms so repeated retuning never drifts. */
  if (self->timing.offset_ms != s.timing_offset_ms) {
    self->timing.offset_ms = s.timing_offset_ms;
    (void)timing_apply(&self->buffer, &self->timing);
    if (self->song_id != NULL) {
      push_render_buffer(self);
      mark_dirty(self);
    }
  }

  if (self->font_size != s.editor_font_size) {
    self->font_size = s.editor_font_size;
    lyric_render_set_font_size(
        self->render, self->view_mode ? self->view_font_size : self->font_size);
  }
  if (self->max_lines != s.lyric_max_lines) {
    self->max_lines = s.lyric_max_lines;
    editor_update_render_params(self);
  }
  if (self->view_font_size != s.view_font_size ||
      self->view_max_lines != s.view_max_lines) {
    self->view_font_size = s.view_font_size;
    self->view_max_lines = s.view_max_lines;
    if (self->view_mode) {
      lyric_render_set_font_size(self->render, self->view_font_size);
    }
    editor_update_render_params(self);
  }
  /* Choosing a highlight in Settings is an explicit choice, so it wins over
   * the automatic rate rule and stays pinned afterwards. Changing only the
   * speed never touches the setting. */
  if (self->granularity != s.granularity) {
    self->granularity = s.granularity;
    self->granularity_pinned = true;
    editor_update_render_params(self);
  }
  if (self->seek_step_ms != s.seek_step_ms) {
    self->seek_step_ms = s.seek_step_ms;
    refresh_seek_labels(self);
  }
  self->autosave_seconds = s.autosave_seconds;
  self->follow_playhead = s.follow_playhead;
  self->practice_loop = s.practice_loop;

  /* The rate takes effect on the next song; changing it mid-take would jar
   * playback without moving any letter. */
  self->default_rate = s.default_rate;
}

double editor_font_size(const Editor *self) {
  g_return_val_if_fail(self != NULL, SETTINGS_DEFAULT_EDITOR_FONT);
  return self->font_size;
}

LyrollGranularity editor_granularity(const Editor *self) {
  g_return_val_if_fail(self != NULL, LYROLL_GRANULARITY_LETTER);
  return self->granularity;
}

static void editor_update_render_params(Editor *self) {
  LyricViewParams params = lyric_view_default_params();
  params.max_lines = self->view_mode ? self->view_max_lines : self->max_lines;
  params.granularity = self->granularity;
  params.reveal_only = self->view_mode &&
                       self->granularity == LYROLL_GRANULARITY_LETTER;
  params.follow_playhead = self->follow_playhead;
  /* A CoRoll take in fullscreen is a writing view: only the typed text, as if
   * it were being written. */
  lyric_render_set_writing(self->render,
                           self->view_mode && self->buffer.coroll);
  lyric_render_set_params(self->render, &params);
}

void editor_set_granularity(Editor *self, LyrollGranularity granularity) {
  g_return_if_fail(self != NULL);
  self->granularity = granularity;
  editor_update_render_params(self);
  if (self->granularity_button != NULL) {
    gtk_button_set_label(GTK_BUTTON(self->granularity_button),
                         granularity == LYROLL_GRANULARITY_WORD ? "Words"
                                                                : "Letters");
  }
  gtk_widget_queue_draw(self->lyric_area);
}

void editor_set_view_mode(Editor *self, bool view_mode) {
  g_return_if_fail(self != NULL);
  if (self->view_mode == view_mode) {
    return;
  }
  self->view_mode = view_mode;
  lyric_render_set_fullscreen(self->render, view_mode);
  gtk_widget_set_visible(self->header, !view_mode);
  gtk_widget_set_visible(self->transport, !view_mode);
  gtk_widget_set_visible(self->scale_box, !view_mode);
  gtk_widget_set_visible(self->footer, !view_mode);
  gtk_widget_set_margin_start(self->stage, view_mode ? 0 : 12);
  gtk_widget_set_margin_end(self->stage, view_mode ? 0 : 12);
  lyric_render_set_font_size(
      self->render, view_mode ? self->view_font_size : self->font_size);
  lyric_render_set_empty_text(
      self->render,
      view_mode ? "No timed lyrics yet."
                : "No letters yet. Press Play, then type.");
  editor_update_render_params(self);
  gtk_widget_grab_focus(self->lyric_area);
  gtk_widget_queue_draw(self->lyric_area);
}

bool editor_is_view_mode(const Editor *self) {
  g_return_val_if_fail(self != NULL, false);
  return self->view_mode;
}

void editor_toggle_granularity(Editor *self) {
  g_return_if_fail(self != NULL);
  self->granularity_pinned = true;
  editor_set_granularity(
      self, self->granularity == LYROLL_GRANULARITY_WORD
                ? LYROLL_GRANULARITY_LETTER
                : LYROLL_GRANULARITY_WORD);
}

void editor_backspace(Editor *self) {
  g_return_if_fail(self != NULL);
  if (!editor_has_song(self)) {
    return;
  }
  if (lb_pop(&self->buffer)) {
    after_buffer_change(self);
  }
}

/* ---- undo/redo ------------------------------------------------------- */

/* Replace the take with a history state and repaint. The history itself is
 * not committed: this state is already in it, and committing it again would
 * make undo a no-op by rewriting the branch. */
static void restore_from_history(Editor *self, const LyricBuffer *state) {
  lb_free(&self->buffer);
  self->buffer = *state;
  /* The snapshot is now owned by the editor, not the caller. */
  ((LyricBuffer *)state)->items = NULL;
  ((LyricBuffer *)state)->len = 0;
  ((LyricBuffer *)state)->cap = 0;

  push_render_buffer(self);
  mark_dirty(self);
  editor_sync_status(self);
}

bool editor_undo(Editor *self) {
  g_return_val_if_fail(self != NULL, false);
  if (!editor_has_song(self)) {
    return false;
  }
  LyricBuffer state;
  if (!history_undo(&self->history, &state)) {
    return false;
  }
  restore_from_history(self, &state);
  return true;
}

bool editor_redo(Editor *self) {
  g_return_val_if_fail(self != NULL, false);
  if (!editor_has_song(self)) {
    return false;
  }
  LyricBuffer state;
  if (!history_redo(&self->history, &state)) {
    return false;
  }
  restore_from_history(self, &state);
  return true;
}

bool editor_can_undo(const Editor *self) {
  return self != NULL && editor_has_song(self) &&
         history_can_undo(&self->history);
}

bool editor_can_redo(const Editor *self) {
  return self != NULL && editor_has_song(self) &&
         history_can_redo(&self->history);
}

/* ---- CoRoll ---------------------------------------------------------- */

void editor_coroll_stop(Editor *self) {
  if (self == NULL) {
    return;
  }
  if (self->take != NULL) {
    coroll_free(self->take);
    g_free(self->take);
    self->take = NULL;
  }
}

bool editor_coroll_active(const Editor *self) {
  return self != NULL && self->take != NULL;
}

bool editor_is_coroll(const Editor *self) {
  return self != NULL && self->coroll_mode;
}

const char *editor_coroll_source(const Editor *self) {
  if (self == NULL || self->take == NULL || self->lrc_name == NULL) {
    return NULL;
  }
  return self->lrc_name;
}

/* Replace the buffer with the take, fully timed, as it stands. */
static void coroll_push(Editor *self) {
  if (self->take == NULL) {
    return;
  }
  /* What is drawn is the full .lrc text as ghost text, so the user can see
   * what to type; the renderer paints the typed characters over it. What is
   * stored is only the typed prefix, built on save. */
  LyricBuffer ghost;
  lb_init(&ghost);
  size_t i = 0;
  for (; i < self->take->text.len; i++) {
    if (!lb_push(&ghost, self->take->text.items[i].codepoint, 0)) {
      lb_free(&ghost);
      return;
    }
  }
  ghost.coroll = true;
  /* The renderer counts how much to paint over the ghost by time, but a take
   * has no useful times on screen: what it should paint over is exactly what
   * has been typed. Stamp the typed prefix at time 0 and leave the rest
   * unreachable, so `revealed_chars` follows the cursor. */
  for (i = 0; i < self->take->cursor && i < ghost.len; i++) {
    ghost.items[i].corrected_time_ms = 0;
  }
  for (; i < ghost.len; i++) {
    ghost.items[i].corrected_time_ms = INT64_MAX;
  }
  lb_free(&self->buffer);
  self->buffer = ghost;
  push_render_buffer(self);
}

const char *editor_last_error(const Editor *self) {
  if (self == NULL) {
    return "";
  }
  return self->last_error;
}

bool editor_coroll_load(Editor *self, const char *lrc_path) {
  g_return_val_if_fail(self != NULL && lrc_path != NULL, false);
  if (!editor_has_song(self)) {
    return false;
  }

  char *error = NULL;
  char *text = lrc_read_file(lrc_path, &error);
  if (text == NULL) {
    char *msg = g_strdup_printf("Could not read the .lrc file: %s",
                                error != NULL ? error : "unknown error");
    g_strlcpy(self->last_error, msg, sizeof self->last_error);
    g_free(msg);
    editor_sync_status(self);
    return false;
  }
  Lrc lrc;
  const bool parsed = lrc_parse(text, &lrc);
  free(text);
  if (!parsed) {
    g_strlcpy(self->last_error,
              "That .lrc has no lyric lines Lyroll can read.",
              sizeof self->last_error);
    editor_sync_status(self);
    return false;
  }

  CoRoll *take = g_new0(CoRoll, 1);
  if (!coroll_begin(take, &lrc)) {
    g_free(take);
    lrc_free(&lrc);
    g_strlcpy(self->last_error, "The .lrc could not be prepared.",
              sizeof self->last_error);
    editor_sync_status(self);
    return false;
  }
  /* Take the .lrc's identity before freeing it: an export should write the
   * tags the file arrived with, not tags invented at save time. */
  g_free(self->lrc_meta.title);
  g_free(self->lrc_meta.artist);
  g_free(self->lrc_meta.album);
  g_free(self->lrc_meta.author);
  self->lrc_meta = (LrcMeta){.title = g_strdup(lrc.meta.title),
                             .artist = g_strdup(lrc.meta.artist),
                             .album = g_strdup(lrc.meta.album),
                             .author = g_strdup(lrc.meta.author)};
  lrc_free(&lrc);

  editor_coroll_stop(self);
  self->take = take;
  self->coroll_mode = true;
  g_free(self->lrc_name);
  self->lrc_name = g_path_get_basename(lrc_path);

  /* Show the whole text straight away, at its anchor times: the user is
   * performing timing, not transcribing, so the words are never a surprise. */
  coroll_push(self);
  self->buffer.coroll = true;
  (void)db_set_song_coroll(self->db, self->song_id, true);
  self->dirty = true; /* the letters are now the LRC's, so persist them */
  mark_dirty(self);
  self->last_error[0] = '\0';
  editor_sync_status(self);
  return true;
}

static bool editor_coroll_advance(Editor *self, bool whole_word) {
  if (self == NULL || !editor_has_song(self) || self->take == NULL) {
    return false;
  }
  const LyrollTimeMs now = audio_song_ms(self->audio);
  const bool advanced = whole_word ? coroll_press_word(self->take, now)
                                   : coroll_press(self->take, now);
  if (!advanced) {
    return false;
  }
  coroll_push(self);
  self->dirty = true;
  mark_dirty(self);
  editor_sync_status(self);
  if (self->take->complete) {
    /* The last character is in: that is the whole take. Stop the song so the
     * user can see nothing more is expected, and keep the real end time. */
    (void)audio_pause(self->audio);
    coroll_finish(self->take, now);
    coroll_push(self);
    if (self->take_done_fn != NULL) {
      self->take_done_fn(self->take_done_data);
    }
  }
  return true;
}

bool editor_coroll_key(Editor *self) {
  return editor_coroll_advance(self, false);
}

bool editor_coroll_word(Editor *self) {
  return editor_coroll_advance(self, true);
}

static bool editor_coroll_undo(Editor *self, bool whole_word) {
  if (self == NULL || self->take == NULL) {
    return false;
  }
  const bool removed = whole_word ? coroll_backspace_word(self->take)
                                  : coroll_backspace(self->take);
  if (!removed) {
    return false;
  }
  coroll_push(self);
  self->dirty = true;
  mark_dirty(self);
  editor_sync_status(self);
  return true;
}

/* Backspace inside a take un-types the last character, so a wrong key is not
 * permanent. It is a correction, not a time. */
bool editor_coroll_backspace(Editor *self) {
  return editor_coroll_undo(self, false);
}

/* Alt+Left un-types the preceding word. */
bool editor_coroll_backspace_word(Editor *self) {
  return editor_coroll_undo(self, true);
}

bool editor_coroll_tick(Editor *self) {
  if (self == NULL || self->take == NULL) {
    return false;
  }
  const LyrollTimeMs now = audio_song_ms(self->audio);
  const bool was_complete = self->take->complete;
  (void)coroll_tick(self->take, now);
  if (self->take->complete == was_complete) {
    return false;
  }
  coroll_push(self);
  self->dirty = true;
  mark_dirty(self);
  return true;
}

bool editor_coroll_complete(const Editor *self) {
  return self != NULL && self->take != NULL && self->take->complete;
}

size_t editor_coroll_typed_count(const Editor *self) {
  if (self == NULL || self->take == NULL) {
    return 0;
  }
  return self->take->cursor;
}

bool editor_coroll_typed_text(const Editor *self, char **out) {
  g_return_val_if_fail(out != NULL, false);
  *out = NULL;
  if (self == NULL || self->take == NULL) {
    return false;
  }
  LyricBuffer typed;
  lb_init(&typed);
  if (!coroll_result(self->take, &typed)) {
    lb_free(&typed);
    return false;
  }
  *out = lb_to_utf8(&typed);
  lb_free(&typed);
  return *out != NULL;
}

void editor_focus_text(Editor *self) {
  if (self == NULL) {
    return;
  }
  gtk_widget_grab_focus(self->lyric_area);
}

bool editor_coroll_report(const Editor *self, CoRollReport *report) {
  g_return_val_if_fail(report != NULL, false);
  if (self == NULL || self->take == NULL) {
    return false;
  }
  return coroll_report(self->take, report);
}

bool editor_coroll_report_line(const Editor *self,
                               const CoRollReport *report, size_t index,
                               char **out) {
  g_return_val_if_fail(out != NULL, false);
  *out = NULL;
  if (self == NULL || report == NULL || index >= report->count) {
    return false;
  }
  const CoRollLineScore *line = &report->lines[index];

  /* The words of that line, from the take's fixed text. */
  char *text = lb_to_utf8(&self->take->text);
  if (text == NULL) {
    return false;
  }
  const char *start = text;
  size_t seen = 0;
  while (*start != '\0' && seen < line->line_index) {
    start = strchr(start, '\n');
    if (start == NULL) {
      break;
    }
    start++;
    seen++;
  }
  char *words = (start != NULL) ? g_strndup(start, strcspn(start, "\n"))
                                : g_strdup("");
  g_free(text);

  if (!line->typed) {
    *out = g_strdup_printf("%zu. %s: not typed", line->line_index + 1, words);
    g_free(words);
    return true;
  }

  char drift[COROLL_DRIFT_TEXT_MAX];
  coroll_format_drift(drift, sizeof drift, line->drift_ms);
  const char *judgement = (line->drift_ms > 0)   ? "late"
                          : (line->drift_ms < 0) ? "early"
                                                  : "on time";
  if (line->drift_ms == 0) {
    *out = g_strdup_printf("%zu. %s: on time", line->line_index + 1, words);
  } else {
    *out = g_strdup_printf("%zu. %s: %s %s", line->line_index + 1, words,
                           drift, judgement);
  }
  g_free(words);
  return true;
}

bool editor_coroll_finish(Editor *self) {
  if (self == NULL || self->take == NULL || self->take->complete) {
    return false;
  }
  const LyrollTimeMs end = self->duration_ms > 0 ? self->duration_ms
                                                 : audio_song_ms(self->audio);
  coroll_finish(self->take, end);
  coroll_push(self);
  self->buffer.coroll = true;
  self->dirty = true;
  mark_dirty(self);
  editor_sync_status(self);
  return true;
}

void editor_coroll_restart(Editor *self) {
  g_return_if_fail(self != NULL);
  if (self->take == NULL) {
    return;
  }
  /* Keep the words but drop every time, so the take can be typed again. The
   * text is rebuilt from the take's own buffer, which is exactly the .lrc. */
  CoRoll fresh;
  bool ok = coroll_begin_text(&fresh, &self->take->text);
  if (!ok) {
    editor_coroll_stop(self);
    return;
  }
  coroll_free(self->take);
  *self->take = fresh;
  coroll_push(self);
  self->buffer.coroll = true;
  self->dirty = true;
  mark_dirty(self);
  self->last_error[0] = '\0';
  editor_sync_status(self);
}

void editor_coroll_exit(Editor *self) {
  g_return_if_fail(self != NULL);
  editor_coroll_stop(self);
  self->coroll_mode = false;
  g_clear_pointer(&self->lrc_name, g_free);
  if (self->song_id != NULL) {
    (void)db_set_song_coroll(self->db, self->song_id, false);
  }
  self->buffer.coroll = false;
  push_render_buffer(self);
  self->last_error[0] = '\0';
  editor_sync_status(self);
}

/* ---- the practice passage -------------------------------------------- */

/* One place to repaint the band after any change to it. */
static void refresh_loop_strip(Editor *self) {
  if (self->loop_strip != NULL) {
    gtk_widget_queue_draw(self->loop_strip);
  }
}

/* The strip is 6 px tall and as wide as the scrubber; it draws the song as a
 * faint bar and the passage as a solid one. Clicking it seeks, which makes it
 * a second, coarser scrubber — a useful one, because the whole song is
 * visible at once. */
static void on_loop_strip_draw(GtkDrawingArea *area, cairo_t *cr, int width,
                               int height, gpointer user_data) {
  (void)area;
  Editor *self = user_data;
  if (width <= 0 || height <= 0) {
    return;
  }

  GdkRGBA track;
  gtk_widget_get_color(self->loop_strip, &track);
  track.alpha = 0.18f;
  gdk_cairo_set_source_rgba(cr, &track);
  cairo_rectangle(cr, 0, 0, width, height);
  cairo_fill(cr);

  if (!self->loop.active || self->duration_ms <= 0) {
    return;
  }
  const double x0 =
      (double)self->loop.start_ms / (double)self->duration_ms * width;
  double x1 = (double)self->loop.end_ms / (double)self->duration_ms * width;
  if (x1 < x0 + 2.0) {
    x1 = x0 + 2.0; /* a very short passage is still a visible mark */
  }

  GdkRGBA accent;
  gtk_widget_get_color(self->loop_strip, &accent);
  accent.alpha = 0.85f;
  gdk_cairo_set_source_rgba(cr, &accent);
  cairo_rectangle(cr, x0, 0, x1 - x0, height);
  cairo_fill(cr);
}

static void on_loop_strip_click(GtkGestureClick *gesture, int n_press,
                                double x, double y, gpointer user_data) {
  (void)gesture;
  (void)n_press;
  (void)y;
  Editor *self = user_data;
  if (!editor_has_song(self) || self->duration_ms <= 0) {
    return;
  }
  const int width = gtk_widget_get_width(self->loop_strip);
  if (width <= 0) {
    return;
  }
  double fraction = x / (double)width;
  fraction = CLAMP(fraction, 0.0, 1.0);
  const LyrollTimeMs target = (LyrollTimeMs)(fraction * self->duration_ms);
  (void)audio_seek_ms(self->audio, target);
  editor_sync_status(self);
}

bool editor_loop_mark(Editor *self) {
  g_return_val_if_fail(self != NULL, false);
  if (!editor_has_song(self)) {
    return false;
  }
  const LyrollTimeMs at = editor_song_ms(self);
  if (at < 0) {
    return false;
  }

  if (!self->loop_picking_b) {
    /* First press: A is where we are. B waits for the second press, so the
     * user can hear the phrase before choosing its end. */
    self->loop = loop_set(at, at + LOOP_MIN_LENGTH_MS);
    self->loop_picking_b = true;
    refresh_loop_strip(self);
    editor_report_status(self, "Loop start set. Press again to end it.");
    return false;
  }

  /* Second press: B. If it landed before A (the user rewound), the earlier
   * point becomes the start rather than producing an empty passage. */
  self->loop_picking_b = false;
  if (at <= self->loop.start_ms) {
    self->loop = loop_set(at, self->loop.start_ms);
  } else {
    self->loop = loop_set(self->loop.start_ms, at);
  }
  char *msg = g_strdup_printf("Looping %.1f s",
                             (double)loop_length(&self->loop) / 1000.0);
  editor_report_status(self, msg);
  g_free(msg);
  return true;
}

void editor_loop_around_playhead(Editor *self) {
  if (self == NULL || !editor_has_song(self)) {
    return;
  }
  const LyrollTimeMs at = editor_song_ms(self);
  self->loop = loop_around(at >= 0 ? at : 0, self->seek_step_ms);
  self->loop_picking_b = false;
  refresh_loop_strip(self);
  char *msg = g_strdup_printf("Looping %.1f s around here",
                             (double)loop_length(&self->loop) / 1000.0);
  editor_report_status(self, msg);
  g_free(msg);
}

void editor_loop_line(Editor *self, size_t line) {
  if (self == NULL || !editor_has_song(self)) {
    return;
  }
  const size_t count = lines_count(&self->buffer);
  if (count == 0) {
    return;
  }
  if (line >= count) {
    line = count - 1;
  }
  const LyrollTimeMs start = lines_start_time(&self->buffer, line);
  /* Up to the next line's start, or the end of the song for the last one. */
  LyrollTimeMs end;
  if (line + 1 < count) {
    end = lines_start_time(&self->buffer, line + 1);
  } else {
    end = self->duration_ms > start ? self->duration_ms
                                    : start + self->seek_step_ms;
  }
  self->loop = loop_set(start, end);
  self->loop_picking_b = false;
  refresh_loop_strip(self);
  char *msg = g_strdup_printf("Looping line %zu", line + 1);
  editor_report_status(self, msg);
  g_free(msg);
}

void editor_loop_clear(Editor *self) {
  if (self == NULL) {
    return;
  }
  self->loop = loop_none();
  self->loop_picking_b = false;
  refresh_loop_strip(self);
  editor_report_status(self, NULL);
}

PracticeLoop editor_loop(const Editor *self) {
  return (self != NULL) ? self->loop : loop_none();
}

bool editor_loop_picking_b(const Editor *self) {
  return self != NULL && self->loop_picking_b;
}

/* ---- correcting a letter --------------------------------------------- */

/* A nudge changes the buffer, so it goes through the same three steps as a
 * keystroke — redraw, mark unsaved, commit for undo — and is therefore just as
 * undoable. */
static void after_timing_change(Editor *self) {
  self->transient_status[0] = '\0';
  push_render_buffer(self);
  mark_dirty(self);
  editor_sync_status(self);
  (void)history_commit(&self->history, &self->buffer);
}

bool editor_nudge_letter(Editor *self, size_t index, LyrollTimeMs delta_ms) {
  g_return_val_if_fail(self != NULL, false);
  if (!editor_has_song(self) || self->take != NULL) {
    /* Inside a live take the letters are the performance; correcting them
     * mid-take would edit the very thing being measured. Finish first. */
    return false;
  }
  if (!timing_nudge_letter(&self->buffer, index, delta_ms)) {
    return false;
  }
  after_timing_change(self);
  return true;
}

size_t editor_nudge_at_playhead(Editor *self, LyrollTimeMs delta_ms) {
  g_return_val_if_fail(self != NULL, (size_t)-1);
  if (!editor_has_song(self) || self->take != NULL) {
    return (size_t)-1;
  }
  /* 120 ms is about the width of a sung syllable: near enough to mean "this
   * one", far enough that a stray key does nothing. */
  const LyrollTimeMs window = 120;
  const size_t index = timing_nearest_letter(&self->buffer,
                                             editor_song_ms(self), window);
  if (index == (size_t)-1 || !editor_nudge_letter(self, index, delta_ms)) {
    return (size_t)-1;
  }
  return index;
}

bool editor_shift_timing_from(Editor *self, size_t index,
                             LyrollTimeMs delta_ms) {
  g_return_val_if_fail(self != NULL, false);
  if (!editor_has_song(self) || self->take != NULL) {
    return false;
  }
  if (!timing_shift_from(&self->buffer, index, delta_ms)) {
    return false;
  }
  after_timing_change(self);
  return true;
}

bool editor_letter_at(const Editor *self, size_t index, uint32_t *codepoint,
                      LyrollTimeMs *corrected_ms) {
  g_return_val_if_fail(codepoint != NULL && corrected_ms != NULL, false);
  if (self == NULL || index >= self->buffer.len) {
    return false;
  }
  *codepoint = self->buffer.items[index].codepoint;
  *corrected_ms = self->buffer.items[index].corrected_time_ms;
  return true;
}

void editor_clear_letters(Editor *self) {
  g_return_if_fail(self != NULL);
  if (!editor_has_song(self)) {
    return;
  }
  lb_clear(&self->buffer);
  after_buffer_change(self);
}

/* ---- persistence ----------------------------------------------------- */

bool editor_has_song(const Editor *self) {
  return self != NULL && self->song_id != NULL;
}

const char *editor_song_id(const Editor *self) {
  return (self != NULL) ? self->song_id : NULL;
}

const LyricBuffer *editor_buffer(const Editor *self) {
  return (self != NULL) ? &self->buffer : NULL;
}

bool editor_save(Editor *self) {
  if (self == NULL || self->song_id == NULL) {
    return false;
  }
  if (!self->dirty) {
    return true;
  }
  /* What is stored is the typed prefix, not the ghost text on screen. */
  LyricBuffer stored;
  lb_init(&stored);
  const LyricBuffer *to_store = &self->buffer;
  if (self->take != NULL) {
    if (!coroll_result(self->take, &stored)) {
      lb_free(&stored);
      return false;
    }
    to_store = &stored;
  }
  const bool ok = db_save_letters(self->db, self->song_id, to_store);
  lb_free(&stored);
  if (!ok) {
    if (self->save_label != NULL) {
      gtk_label_set_text(GTK_LABEL(self->save_label), "save failed");
    }
    return false;
  }
  self->dirty = false;
  if (self->save_label != NULL) {
    gtk_label_set_text(GTK_LABEL(self->save_label), "saved");
  }
  return true;
}

/* ---- GTK signals ----------------------------------------------------- */

static void on_play_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  editor_toggle_play(user_data);
}

static void on_back_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  Editor *self = user_data;
  editor_seek_relative(self, -self->seek_step_ms);
}

static void on_forward_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  Editor *self = user_data;
  editor_seek_relative(self, self->seek_step_ms);
}

/* The two transport buttons say how far they jump. */
static void refresh_seek_labels(Editor *self) {
  if (self->back_button != NULL) {
    char *text = g_strdup_printf("« %llds",
                                 (long long)(self->seek_step_ms / 1000));
    gtk_button_set_label(GTK_BUTTON(self->back_button), text);
    g_free(text);
  }
  if (self->forward_button != NULL) {
    char *text = g_strdup_printf("%llds »",
                                 (long long)(self->seek_step_ms / 1000));
    gtk_button_set_label(GTK_BUTTON(self->forward_button), text);
    g_free(text);
  }
}

static void on_slower_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  editor_step_rate(user_data, -1);
}

static void on_faster_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  editor_step_rate(user_data, +1);
}

static void on_save_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  editor_save(user_data);
}

static void on_granularity_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  editor_toggle_granularity(user_data);
}

static void on_clear_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  editor_clear_letters(user_data);
}

static gboolean on_scale_seek_timeout(gpointer user_data) {
  Editor *self = user_data;
  self->seek_timeout_id = 0;
  self->seeking = false;
  if (!editor_has_song(self)) {
    return G_SOURCE_REMOVE;
  }
  (void)audio_seek_ms(self->audio, self->pending_seek_ms);
  editor_sync_status(self);
  return G_SOURCE_REMOVE;
}

static void cancel_pending_scale_seek(Editor *self) {
  if (self->seek_timeout_id != 0) {
    g_source_remove(self->seek_timeout_id);
    self->seek_timeout_id = 0;
  }
  self->seeking = false;
}

static void on_scale_value_changed(GtkRange *range, gpointer user_data) {
  Editor *self = user_data;
  if (self->syncing_scale || !editor_has_song(self) || self->duration_ms <= 0) {
    return;
  }

  /* Keep the user's target visible while coalescing rapid slider/keyboard
   * changes into one flushing seek. Unlike the old click gesture, this does
   * not depend on a release signal that GTK may cancel during a drag. */
  const double frac = gtk_range_get_value(range);
  self->pending_seek_ms = (LyrollTimeMs)(frac * (double)self->duration_ms);
  self->seeking = true;
  if (self->seek_timeout_id != 0) {
    g_source_remove(self->seek_timeout_id);
  }
  self->seek_timeout_id =
      g_timeout_add(SCALE_SEEK_DELAY_MS, on_scale_seek_timeout, self);
}

/* Typing surface: every key press that produces text becomes a letter.
 * Enter inserts a newline; Backspace deletes; Space types a space (Play/Pause
 * is the button and the <Ctrl>space accelerator). Fullscreen view mode is
 * read-only; its shortcuts propagate to the window actions. */
static gboolean on_key_pressed(GtkEventControllerKey *controller,
                               guint keyval, guint keycode,
                               GdkModifierType state, gpointer user_data) {
  (void)controller;
  (void)keycode;
  Editor *self = user_data;
  if (!editor_has_song(self)) {
    return GDK_EVENT_PROPAGATE;
  }
  if (editor_coroll_active(self) && keyval == GDK_KEY_Right &&
      (state & GDK_ALT_MASK) != 0 &&
      (state & (GDK_CONTROL_MASK | GDK_SUPER_MASK)) == 0) {
    (void)editor_coroll_word(self);
    return GDK_EVENT_STOP;
  }
  if (editor_coroll_active(self) && keyval == GDK_KEY_Left &&
      (state & GDK_ALT_MASK) != 0 &&
      (state & (GDK_CONTROL_MASK | GDK_SUPER_MASK)) == 0) {
    (void)editor_coroll_backspace_word(self);
    return GDK_EVENT_STOP;
  }
  if (editor_coroll_active(self) && keyval == GDK_KEY_Left &&
      (state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_ALT_MASK |
                GDK_SUPER_MASK)) == 0) {
    (void)editor_coroll_backspace(self);
    return GDK_EVENT_STOP;
  }
  if (editor_coroll_active(self) && keyval == GDK_KEY_Right &&
      (state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_ALT_MASK |
                GDK_SUPER_MASK)) == 0) {
    (void)editor_coroll_key(self);
    return GDK_EVENT_STOP;
  }
  if (self->view_mode) {
    return GDK_EVENT_PROPAGATE;
  }
  if ((state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK)) != 0) {
    return GDK_EVENT_PROPAGATE;
  }
  /* In CoRoll the text is fixed and any key means "this character, now". The
   * key itself does not matter, so a wrong letter is harmless, but Enter is
   * part of the text and is accepted like any other key. Backspace and plain
   * Left undo one character; Alt+Left undoes a word. Modifier-only and dead
   * keys are ignored so a stray Shift does not eat a character. */
  if (editor_coroll_active(self)) {
    if (keyval == GDK_KEY_BackSpace) {
      (void)editor_coroll_backspace(self);
      return GDK_EVENT_STOP;
    }
    const gunichar cp = gdk_keyval_to_unicode(keyval);
    if (cp == 0 && keyval != GDK_KEY_space && keyval != GDK_KEY_Return &&
        keyval != GDK_KEY_KP_Enter) {
      return GDK_EVENT_PROPAGATE;
    }
    (void)editor_coroll_key(self);
    return GDK_EVENT_STOP;
  }

  if (keyval == GDK_KEY_BackSpace) {
    editor_backspace(self);
    return GDK_EVENT_STOP;
  }
  if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
    editor_type_codepoint(self, '\n');
    return GDK_EVENT_STOP;
  }
  const gunichar codepoint = gdk_keyval_to_unicode(keyval);
  if (codepoint == 0 || g_unichar_iscntrl(codepoint)) {
    return GDK_EVENT_PROPAGATE;
  }
  editor_type_codepoint(self, codepoint);
  return GDK_EVENT_STOP;
}

/* The audio tick: refresh the transport and, once a second, autosave so a
 * crash cannot lose much. */
/* ---- lyric sharing ---------------------------------------------------- */

/* Sends the song if it differs from what the viewer last got. Checked every
 * tick, so every way of changing the letters is covered without a hook at
 * each one. */
static void viewer_sync_song(Editor *self) {
  if (self->viewer == NULL) {
    return;
  }
  const uint64_t print = viewer_feed_fingerprint(&self->buffer, self->song_id,
                                                 self->song_title);
  if (self->viewer_song_sent && print == self->viewer_song_print) {
    return;
  }
  if (self->song_id == NULL) {
    /* No song open: an empty song tells the viewer to show nothing. */
    viewer_server_publish_song(self->viewer, "", "", NULL, 0);
  } else {
    ViewerLetter *letters = NULL;
    size_t n = 0;
    if (!viewer_feed_letters(&self->buffer, &letters, &n)) {
      return; /* out of memory: try again next tick */
    }
    viewer_server_publish_song(
        self->viewer, self->song_id,
        self->song_title != NULL ? self->song_title : "", letters, n);
    free(letters);
  }
  self->viewer_song_print = print;
  self->viewer_song_sent = true;
}

static void viewer_publish_playhead(Editor *self) {
  if (self->viewer == NULL || self->song_id == NULL) {
    return;
  }
  const LyrollTimeMs t = editor_song_ms(self);
  const bool playing = audio_is_playing(self->audio);
  const double rate = editor_rate(self);
  const int64_t now_ms = g_get_monotonic_time() / 1000;
  if (viewer_feed_playhead_due(&self->viewer_feed, t, playing, rate, now_ms)) {
    viewer_server_publish_playhead(self->viewer, t, playing, rate);
  }
}

void editor_set_viewer(Editor *self, ViewerServer *viewer) {
  g_return_if_fail(self != NULL);
  self->viewer = viewer;
  self->viewer_song_sent = false;
  self->viewer_feed = (ViewerPlayheadFeed){0};
  viewer_sync_song(self);
}

/* ---- construction ---------------------------------------------------- */

static void on_tick(LyrollTimeMs song_ms, bool position_valid,
                    void *user_data) {
  (void)song_ms;
  (void)position_valid;
  Editor *self = user_data;
  self->tick_count++;
  viewer_sync_song(self);
  viewer_publish_playhead(self);

  /* Practice loop: rewind by one step each time the playhead has moved a step
   * past where the loop started, so a phrase can be drilled without touching
   * the transport. Only while playing, so pausing still pauses. */
  if (position_valid && audio_is_playing(self->audio) &&
      loop_finished(&self->loop, song_ms)) {
    if (audio_seek_ms(self->audio, loop_restart_to(&self->loop))) {
      /* A one-step loop near the end of the song can reach the end and stop
       * the clock; restart so the drill keeps going. */
      if (audio_at_eos(self->audio)) {
        (void)audio_play(self->audio);
      }
    }
  }

  if (self->take != NULL) {
    (void)editor_coroll_tick(self);
  }
  editor_sync_status(self);
  /* Autosave is off at zero; otherwise every N seconds. The tick is 33 ms, so
   * round instead of truncating 1000/33 to 30, which would drift a little
   * faster than the chosen interval. */
  if (self->dirty && self->autosave_seconds > 0) {
    const unsigned ticks = (unsigned)(((long long)self->autosave_seconds *
                                           1000LL +
                                       TICK_MS / 2) /
                                      TICK_MS);
    if (ticks > 0 && self->tick_count % ticks == 0) {
      editor_save(self);
    }
  }
}

/* ---- construction ---------------------------------------------------- */

static GtkWidget *make_transport(Editor *self) {
  GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_margin_top(bar, 6);
  gtk_widget_set_margin_bottom(bar, 6);
  gtk_widget_set_margin_start(bar, 12);
  gtk_widget_set_margin_end(bar, 12);

  GtkWidget *back = gtk_button_new_with_label("« 5s");
  self->back_button = back;
  gtk_widget_set_tooltip_text(back, "Back (Ctrl+Left)");
  g_signal_connect(back, "clicked", G_CALLBACK(on_back_clicked), self);
  gtk_box_append(GTK_BOX(bar), back);

  self->play_button = gtk_button_new_with_label("Play");
  gtk_widget_add_css_class(self->play_button, "suggested-action");
  gtk_widget_set_tooltip_text(self->play_button, "Play / pause (Ctrl+Space)");
  g_signal_connect(self->play_button, "clicked", G_CALLBACK(on_play_clicked),
                   self);
  gtk_box_append(GTK_BOX(bar), self->play_button);

  GtkWidget *forward = gtk_button_new_with_label("5s \u00bb");
  self->forward_button = forward;
  gtk_widget_set_tooltip_text(forward, "Forward 5 seconds (Ctrl+Right)");
  g_signal_connect(forward, "clicked", G_CALLBACK(on_forward_clicked), self);
  gtk_box_append(GTK_BOX(bar), forward);

  GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
  gtk_widget_set_margin_start(sep, 6);
  gtk_widget_set_margin_end(sep, 6);
  gtk_box_append(GTK_BOX(bar), sep);

  GtkWidget *slower = gtk_button_new_with_label("− rate");
  gtk_widget_set_tooltip_text(slower, "Slower (Ctrl+Down)");
  g_signal_connect(slower, "clicked", G_CALLBACK(on_slower_clicked), self);
  gtk_box_append(GTK_BOX(bar), slower);

  self->rate_label = gtk_label_new("1.00x");
  gtk_widget_set_size_request(self->rate_label, 56, -1);
  gtk_box_append(GTK_BOX(bar), self->rate_label);

  GtkWidget *faster = gtk_button_new_with_label("+ rate");
  gtk_widget_set_tooltip_text(faster, "Faster (Ctrl+Up)");
  g_signal_connect(faster, "clicked", G_CALLBACK(on_faster_clicked), self);
  gtk_box_append(GTK_BOX(bar), faster);

  /* What the highlight covers. Follows the rate unless the user pins it. */
  self->granularity_button = gtk_button_new_with_label("Letters");
  gtk_widget_set_tooltip_text(
      self->granularity_button,
      "Letter mode reveals characters in fullscreen; word mode highlights "
      "a whole word. Follows playback rate until pinned (Ctrl+G).");
  g_signal_connect(self->granularity_button, "clicked",
                   G_CALLBACK(on_granularity_clicked), self);
  gtk_box_append(GTK_BOX(bar), self->granularity_button);

  GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(spacer, TRUE);
  gtk_box_append(GTK_BOX(bar), spacer);

  self->time_label = gtk_label_new("--:--.--- / --:--.---");
  gtk_widget_add_css_class(self->time_label, "monospace");
  gtk_box_append(GTK_BOX(bar), self->time_label);

  return bar;
}

Editor *editor_new(Audio *audio, Library *library, Db *db) {
  g_return_val_if_fail(audio != NULL && library != NULL && db != NULL, NULL);
  Editor *self = g_new0(Editor, 1);
  self->audio = audio;
  self->library = library;
  self->db = db;
  self->timing = timing_default_params();
  self->granularity = LYROLL_GRANULARITY_LETTER;
  lb_init(&self->buffer);
  history_init(&self->history);
  self->render = lyric_render_new();
  self->lyric_area = lyric_render_widget(self->render);
  self->font_size = SETTINGS_DEFAULT_EDITOR_FONT;
  self->max_lines = SETTINGS_DEFAULT_EDITOR_LINES;
  const LyrollSettings defaults = settings_defaults();
  self->view_font_size = defaults.view_font_size;
  self->view_max_lines = defaults.view_max_lines;
  self->seek_step_ms = defaults.seek_step_ms;
  self->autosave_seconds = defaults.autosave_seconds;
  self->follow_playhead = defaults.follow_playhead;
  self->practice_loop = defaults.practice_loop;
  self->default_rate = SETTINGS_DEFAULT_RATE;
  lyric_render_set_font_size(self->render, self->font_size);
  LyricViewParams params = lyric_view_default_params();
  params.max_lines = self->max_lines;
  lyric_render_set_params(self->render, &params);
  gtk_widget_set_hexpand(self->lyric_area, TRUE);
  gtk_widget_set_vexpand(self->lyric_area, TRUE);

  self->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

  /* Header: title, save state, display button. */
  self->header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_margin_top(self->header, 10);
  gtk_widget_set_margin_bottom(self->header, 4);
  gtk_widget_set_margin_start(self->header, 12);
  gtk_widget_set_margin_end(self->header, 12);
  self->title_label = gtk_label_new("No song open");
  gtk_widget_add_css_class(self->title_label, "title-3");
  gtk_label_set_ellipsize(GTK_LABEL(self->title_label), PANGO_ELLIPSIZE_END);
  gtk_box_append(GTK_BOX(self->header), self->title_label);

  GtkWidget *header_spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(header_spacer, TRUE);
  gtk_box_append(GTK_BOX(self->header), header_spacer);

  self->save_label = gtk_label_new("");
  gtk_widget_add_css_class(self->save_label, "dim-label");
  gtk_widget_add_css_class(self->save_label, "caption");
  gtk_box_append(GTK_BOX(self->header), self->save_label);

  gtk_box_append(GTK_BOX(self->root), self->header);

  /* Transport. */
  self->transport = make_transport(self);
  gtk_box_append(GTK_BOX(self->root), self->transport);

  /* Scrubber. */
  self->scale_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_margin_start(self->scale_box, 12);
  gtk_widget_set_margin_end(self->scale_box, 12);
  self->position_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL,
                                                  0.0, 1.0, 0.001);
  gtk_scale_set_draw_value(GTK_SCALE(self->position_scale), FALSE);
  gtk_widget_set_hexpand(self->position_scale, TRUE);
  gtk_widget_set_sensitive(self->position_scale, FALSE);
  gtk_widget_set_tooltip_text(
      self->position_scale,
      "Seek through the song. Use Ctrl+Left/Right for 5-second jumps.");
  g_signal_connect(self->position_scale, "value-changed",
                   G_CALLBACK(on_scale_value_changed), self);

  self->loop_strip = gtk_drawing_area_new();
  gtk_widget_set_size_request(self->loop_strip, -1, 6);
  gtk_widget_set_hexpand(self->loop_strip, TRUE);
  gtk_widget_set_tooltip_text(
      self->loop_strip,
      "The song at a glance; the marked passage is filled in. Click to seek.");
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(self->loop_strip),
                                 on_loop_strip_draw, self, NULL);
  GtkGesture *strip_click = gtk_gesture_click_new();
  g_signal_connect(strip_click, "pressed", G_CALLBACK(on_loop_strip_click),
                   self);
  gtk_widget_add_controller(self->loop_strip, GTK_EVENT_CONTROLLER(strip_click));
  gtk_box_append(GTK_BOX(self->scale_box), self->position_scale);
  gtk_box_append(GTK_BOX(self->root), self->loop_strip);
  gtk_box_append(GTK_BOX(self->root), self->scale_box);

  /* The lyric stage, with an empty-state hint from the renderer. */
  self->stage = gtk_frame_new(NULL);
  gtk_widget_set_margin_start(self->stage, 12);
  gtk_widget_set_margin_end(self->stage, 12);
  gtk_widget_set_vexpand(self->stage, TRUE);
  gtk_frame_set_child(GTK_FRAME(self->stage), self->lyric_area);
  gtk_box_append(GTK_BOX(self->root), self->stage);

  /* Footer: capture hint, view mode, clear, save. */
  self->footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_margin_top(self->footer, 6);
  gtk_widget_set_margin_bottom(self->footer, 10);
  gtk_widget_set_margin_start(self->footer, 12);
  gtk_widget_set_margin_end(self->footer, 12);
  self->status_label = gtk_label_new("Open a song to start.");
  gtk_widget_add_css_class(self->status_label, "dim-label");
  gtk_label_set_xalign(GTK_LABEL(self->status_label), 0.0f);
  gtk_widget_set_hexpand(self->status_label, TRUE);
  gtk_label_set_ellipsize(GTK_LABEL(self->status_label), PANGO_ELLIPSIZE_END);
  gtk_box_append(GTK_BOX(self->footer), self->status_label);

  self->view_button = gtk_button_new_with_label("Fullscreen");
  gtk_widget_set_tooltip_text(
      self->view_button, "Fullscreen lyric view (F11; Escape to exit)");
  gtk_actionable_set_action_name(GTK_ACTIONABLE(self->view_button),
                                 "win.toggle-view-mode");
  gtk_widget_set_sensitive(self->view_button, FALSE);
  gtk_box_append(GTK_BOX(self->footer), self->view_button);

  GtkWidget *clear = gtk_button_new_with_label("Clear letters");
  gtk_widget_set_tooltip_text(
      clear, "Delete every letter of this song (Ctrl+Shift+Backspace)");
  g_signal_connect(clear, "clicked", G_CALLBACK(on_clear_clicked), self);
  gtk_box_append(GTK_BOX(self->footer), clear);

  GtkWidget *save = gtk_button_new_with_label("Save");
  gtk_widget_add_css_class(save, "suggested-action");
  gtk_widget_set_tooltip_text(save, "Save now (Ctrl+S)");
  g_signal_connect(save, "clicked", G_CALLBACK(on_save_clicked), self);
  gtk_box_append(GTK_BOX(self->footer), save);
  gtk_box_append(GTK_BOX(self->root), self->footer);

  /* Keep initial focus in the editor, then capture keys at its root rather
   * than only on the drawing area. Clicking Play or another editor control
   * moves focus, but typing should still enter lyrics. Modified shortcuts
   * propagate. */
  gtk_widget_set_focusable(self->lyric_area, TRUE);
  GtkEventController *keys = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
  g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key_pressed), self);
  gtk_widget_add_controller(self->root, keys);

  return self;
}

void editor_free(Editor *self) {
  if (self == NULL) {
    return;
  }
  cancel_pending_scale_seek(self);
  if (self->ticking) {
    audio_set_tick(self->audio, 0, NULL, NULL);
  }
  lyric_render_free(self->render); /* the GtkWidget goes with a parent */
  history_free(&self->history);
  lb_free(&self->buffer);
  g_free(self->song_id);
  g_free(self->song_title);
  g_free(self->lrc_meta.title);
  g_free(self->lrc_meta.artist);
  g_free(self->lrc_meta.album);
  g_free(self->lrc_meta.author);
  g_free(self);
}

GtkWidget *editor_widget(Editor *self) {
  g_return_val_if_fail(self != NULL, NULL);
  return self->root;
}

LyricRender *editor_render(Editor *self) {
  g_return_val_if_fail(self != NULL, NULL);
  return self->render;
}

GtkWidget *editor_lyric_area(Editor *self) {
  g_return_val_if_fail(self != NULL, NULL);
  return self->lyric_area;
}

GtkWidget *editor_position_scale(Editor *self) {
  g_return_val_if_fail(self != NULL, NULL);
  return self->position_scale;
}

void editor_set_dirty_callback(Editor *self, EditorDirtyFn fn,
                               void *user_data) {
  g_return_if_fail(self != NULL);
  self->dirty_fn = fn;
  self->dirty_data = user_data;
}

void editor_set_take_done_callback(Editor *self, EditorTakeDoneFn fn,
                                   void *user_data) {
  g_return_if_fail(self != NULL);
  self->take_done_fn = fn;
  self->take_done_data = user_data;
}

/* A song that cannot be played must not stay open: typing into it would stamp
 * every letter with a clock that never moves. Keep the letters on screen (so
 * the user can see what is there) but drop the song identity and explain. */
static void fail_open(Editor *self, const char *message) {
  g_free(self->song_id);
  self->song_id = NULL;
  g_free(self->song_title);
  self->song_title = NULL;
  self->duration_ms = 0;
  self->dirty = false;
  if (self->save_label != NULL) {
    gtk_label_set_text(GTK_LABEL(self->save_label), "");
  }
  if (self->status_label != NULL) {
    gtk_label_set_text(GTK_LABEL(self->status_label), message);
  }
  if (self->play_button != NULL) {
    gtk_button_set_label(GTK_BUTTON(self->play_button), "Play");
  }
  if (self->time_label != NULL) {
    gtk_label_set_text(GTK_LABEL(self->time_label), "--:--.--- / --:--.---");
  }
  if (self->position_scale != NULL) {
    gtk_widget_set_sensitive(self->position_scale, FALSE);
  }
  if (self->view_button != NULL) {
    gtk_widget_set_sensitive(self->view_button, FALSE);
  }
}

bool editor_open_song(Editor *self, const SongRecord *song) {
  g_return_val_if_fail(self != NULL && song != NULL && song->id != NULL,
                       false);

  editor_close_song(self);

  self->song_id = g_strdup(song->id);
  self->song_title = g_strdup(song->title != NULL ? song->title : "Untitled");
  self->duration_ms = song->duration_ms;

  editor_coroll_stop(self);
  self->coroll_mode = song->coroll;
  g_clear_pointer(&self->lrc_name, g_free);

  if (!db_load_letters(self->db, song->id, &self->buffer)) {
    gtk_label_set_text(GTK_LABEL(self->status_label),
                       "Could not load the saved letters.");
  }
  /* The flag is stored with the song; db_load_letters applies it, but a
   * freshly inserted song has none yet, so fall back to the record. */
  self->buffer.coroll = song->coroll || self->buffer.coroll;
  push_render_buffer(self);
  /* A new song starts a new history: undoing into the previous song's take
   * would be a way to lose work in both. */
  (void)history_reset(&self->history, &self->buffer);

  gtk_label_set_text(GTK_LABEL(self->title_label), self->song_title);
  gtk_label_set_text(GTK_LABEL(self->save_label), "saved");
  self->dirty = false;

  GError *error = NULL;
  char *path = library_song_path(self->library, song->id, &error);
  if (path == NULL) {
    char *msg = g_strdup_printf("Cannot open the audio file: %s",
                                error != NULL ? error->message : "unknown");
    fail_open(self, msg);
    g_free(msg);
    g_clear_error(&error);
    return false;
  }
  const bool opened = audio_open(self->audio, path);
  g_free(path);
  if (!opened) {
    fail_open(self, "Audio engine could not decode this file.");
    return false;
  }
  if (self->duration_ms <= 0) {
    const LyrollTimeMs measured = audio_duration_ms(self->audio);
    if (measured != LYROLL_TIME_UNKNOWN) {
      self->duration_ms = measured;
    }
  }

  gtk_widget_set_sensitive(self->view_button, TRUE);
  if (!self->ticking) {
    audio_set_tick(self->audio, TICK_MS, on_tick, self);
    self->ticking = true;
  }
  /* Not whatever the previous song was scrubbed to. */
  editor_set_rate(self, self->default_rate);

  editor_sync_status(self);
  gtk_widget_grab_focus(self->lyric_area);
  viewer_sync_song(self);
  return true;
}

void editor_close_song(Editor *self) {
  if (self == NULL) {
    return;
  }
  cancel_pending_scale_seek(self);
  if (self->ticking) {
    audio_set_tick(self->audio, 0, NULL, NULL);
    self->ticking = false;
  }
  (void)audio_pause(self->audio);
  editor_coroll_stop(self);
  self->coroll_mode = false;
  g_clear_pointer(&self->lrc_name, g_free);
  g_free(self->song_id);
  self->song_id = NULL;
  g_free(self->song_title);
  self->song_title = NULL;
  self->duration_ms = 0;
  self->dirty = false;
  lyric_render_set_track_info(self->render, NULL, 0, false);
  lb_clear(&self->buffer);
  push_render_buffer(self);
  (void)history_reset(&self->history, &self->buffer);
  if (self->title_label != NULL) {
    gtk_label_set_text(GTK_LABEL(self->title_label), "No song open");
  }
  if (self->save_label != NULL) {
    gtk_label_set_text(GTK_LABEL(self->save_label), "");
  }
  if (self->status_label != NULL) {
    gtk_label_set_text(GTK_LABEL(self->status_label),
                       "Open a song to start.");
  }
  if (self->time_label != NULL) {
    gtk_label_set_text(GTK_LABEL(self->time_label), "--:--.--- / --:--.---");
  }
  if (self->position_scale != NULL) {
    gtk_widget_set_sensitive(self->position_scale, FALSE);
    gtk_range_set_value(GTK_RANGE(self->position_scale), 0.0);
  }
  if (self->view_button != NULL) {
    gtk_widget_set_sensitive(self->view_button, FALSE);
  }
  if (self->play_button != NULL) {
    gtk_button_set_label(GTK_BUTTON(self->play_button), "Play");
  }
  /* Nothing is open now, so the viewer should show nothing. */
  viewer_sync_song(self);
}
