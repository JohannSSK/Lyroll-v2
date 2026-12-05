#include "ui/editor.h"

#include <math.h>
#include <string.h>

#include "settings/settings.h"
#include "ui/lyric_render.h"

/* Playback rates offered by the UI (settings_rate_steps). Down to 0.25x so
 * there is room to type along, up to 2x so a long song can be skimmed while
 * checking that letters land where they should. GStreamer's scaletempo handles
 * both directions. */
static const double *const RATES = settings_rate_steps;
static const unsigned RATE_COUNT = SETTINGS_RATE_COUNT;

/* Writers of a "slower" report assume below-natural speed. The automatic
 * letters/words switch keys off this, not off an exact 1.0 comparison. */
#define RATE_NATURAL 1.0

/* How often the transport refreshes while playing. 30 Hz looks continuous
 * without waking the CPU pointlessly. */
#define TICK_MS 33

struct Editor {
  Audio *audio;     /* borrowed */
  Library *library; /* borrowed */
  Db *db;           /* borrowed */

  GtkWidget *root;
  GtkWidget *lyric_area; /* LyricRender's GtkWidget */
  LyricRender *render;

  GtkWidget *title_label;
  GtkWidget *status_label;
  GtkWidget *time_label;
  GtkWidget *position_scale;
  GtkWidget *play_button;
  GtkWidget *back_button;
  GtkWidget *forward_button;
  GtkWidget *rate_label;
  GtkWidget *save_label;
  GtkWidget *granularity_button;
  GtkWidget *empty_state;

  LyricBuffer buffer;
  TimingParams timing;
  char *song_id;
  char *song_title;
  LyrollTimeMs duration_ms;
  bool seeking; /* guards the position slider while the user drags */
  /* True while sync_status moves the slider. The slider's value-changed
   * handler must not treat that as a user seek: doing so issues a flushing
   * seek ~30 times a second, which cuts the audio up. */
  bool syncing_scale;
  AppSettings settings; /* the last applied preferences */
  bool granularity_pinned; /* the user chose it; do not follow the rate */
  LyrollGranularity granularity;
  bool dirty;
  bool ticking; /* the audio tick is installed on our behalf */
  unsigned tick_count;
  char last_error[256];

  EditorDirtyFn dirty_fn;
  void *dirty_data;
};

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
}

/* ---- status ---------------------------------------------------------- */

void editor_sync_status(Editor *self) {
  if (self == NULL || !editor_has_song(self)) {
    return;
  }
  const bool playing = audio_is_playing(self->audio);
  const LyrollTimeMs pos = audio_song_ms(self->audio);
  const double rate = audio_get_rate(self->audio);

  lyric_render_set_song_time(self->render, pos);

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

void editor_skip(Editor *self, int direction) {
  g_return_if_fail(self != NULL);
  const LyrollTimeMs step =
      (LyrollTimeMs)self->settings.skip_seconds * 1000;
  editor_seek_relative(self, direction < 0 ? -step : step);
}

void editor_apply_settings(Editor *self, const AppSettings *settings) {
  g_return_if_fail(self != NULL && settings != NULL);
  AppSettings next = *settings;
  settings_clamp(&next);
  const int old_offset = self->settings.timing_offset_ms;
  self->settings = next;
  self->timing.offset_ms = next.timing_offset_ms;
  lyric_render_set_font_size(self->render, next.lyric_font_size);

  /* The skip buttons name their distance, so they follow the setting. */
  char *back = g_strdup_printf("« %ds", next.skip_seconds);
  char *forward = g_strdup_printf("%ds »", next.skip_seconds);
  gtk_button_set_label(GTK_BUTTON(self->back_button), back);
  gtk_button_set_label(GTK_BUTTON(self->forward_button), forward);
  g_free(back);
  g_free(forward);
  char *back_tip = g_strdup_printf("Back %d seconds (Ctrl+Left)",
                                   next.skip_seconds);
  char *forward_tip = g_strdup_printf("Forward %d seconds (Ctrl+Right)",
                                      next.skip_seconds);
  gtk_widget_set_tooltip_text(self->back_button, back_tip);
  gtk_widget_set_tooltip_text(self->forward_button, forward_tip);
  g_free(back_tip);
  g_free(forward_tip);

  /* A new offset re-times the letters already typed. Raw times are kept, so
   * this is exact and repeatable (see timing.h). */
  if (editor_has_song(self) && old_offset != next.timing_offset_ms) {
    timing_apply(&self->buffer, &self->timing);
    push_render_buffer(self);
    mark_dirty(self);
  }

  if (next.highlight == SETTINGS_HIGHLIGHT_AUTO) {
    self->granularity_pinned = false;
    editor_set_granularity(self, audio_get_rate(self->audio) >= 0.99
                                     ? LYROLL_GRANULARITY_WORD
                                     : LYROLL_GRANULARITY_LETTER);
  } else {
    self->granularity_pinned = true;
    editor_set_granularity(self, next.highlight == SETTINGS_HIGHLIGHT_WORDS
                                     ? LYROLL_GRANULARITY_WORD
                                     : LYROLL_GRANULARITY_LETTER);
  }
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
  push_render_buffer(self);
  mark_dirty(self);
  editor_sync_status(self);
}

LyrollGranularity editor_granularity(const Editor *self) {
  g_return_val_if_fail(self != NULL, LYROLL_GRANULARITY_LETTER);
  return self->granularity;
}

void editor_set_granularity(Editor *self, LyrollGranularity granularity) {
  g_return_if_fail(self != NULL);
  self->granularity = granularity;
  lyric_render_set_granularity(self->render, granularity);
  if (self->granularity_button != NULL) {
    gtk_button_set_label(GTK_BUTTON(self->granularity_button),
                         granularity == LYROLL_GRANULARITY_WORD ? "Words"
                                                                : "Letters");
  }
  gtk_widget_queue_draw(self->lyric_area);
}

void editor_backspace(Editor *self) {
  g_return_if_fail(self != NULL);
  if (!editor_has_song(self)) {
    return;
  }
  if (lb_pop(&self->buffer)) {
    push_render_buffer(self);
    mark_dirty(self);
    editor_sync_status(self);
  }
}

void editor_clear_letters(Editor *self) {
  g_return_if_fail(self != NULL);
  if (!editor_has_song(self)) {
    return;
  }
  lb_clear(&self->buffer);
  push_render_buffer(self);
  mark_dirty(self);
  editor_sync_status(self);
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
  if (!db_save_letters(self->db, self->song_id, &self->buffer)) {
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
  editor_skip(user_data, -1);
}

static void on_forward_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  editor_skip(user_data, 1);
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
  Editor *self = user_data;
  self->granularity_pinned = true;
  editor_set_granularity(
      self, self->granularity == LYROLL_GRANULARITY_WORD
                ? LYROLL_GRANULARITY_LETTER
                : LYROLL_GRANULARITY_WORD);
}

static void on_clear_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  editor_clear_letters(user_data);
}

static void on_scale_value_changed(GtkRange *range, gpointer user_data) {
  Editor *self = user_data;
  if (self->seeking || self->syncing_scale) {
    return; /* only a user drag seeks; the tick's own updates must not */
  }
  if (!editor_has_song(self) || self->duration_ms <= 0) {
    return;
  }
  const double frac = gtk_range_get_value(range);
  const LyrollTimeMs target = (LyrollTimeMs)(frac * (double)self->duration_ms);
  (void)audio_seek_ms(self->audio, target);
  editor_sync_status(self);
}

/* Dragging must not fire a seek ten times per second; latch it. */
static void on_scale_pressed(GtkGestureClick *gesture, int n_press, double x,
                             double y, gpointer user_data) {
  (void)gesture;
  (void)n_press;
  (void)x;
  (void)y;
  ((Editor *)user_data)->seeking = true;
}

static void on_scale_released(GtkGestureClick *gesture, int n_press, double x,
                              double y, gpointer user_data) {
  (void)gesture;
  (void)n_press;
  (void)x;
  (void)y;
  Editor *self = user_data;
  self->seeking = false;
  on_scale_value_changed(GTK_RANGE(self->position_scale), self);
}

/* Typing surface: every key press that produces text becomes a letter.
 * Enter inserts a newline; Backspace deletes; Space types a space (Play/Pause
 * is the button and the <Ctrl>space accelerator). */
static gboolean on_key_pressed(GtkEventControllerKey *controller,
                               guint keyval, guint keycode,
                               GdkModifierType state, gpointer user_data) {
  (void)controller;
  (void)keycode;
  Editor *self = user_data;
  if (!editor_has_song(self)) {
    return GDK_EVENT_PROPAGATE;
  }
  if ((state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK)) != 0) {
    return GDK_EVENT_PROPAGATE;
  }
  gunichar codepoint = gdk_keyval_to_unicode(keyval);
  if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
    codepoint = '\n';
  }
  if (keyval == GDK_KEY_BackSpace) {
    editor_backspace(self);
    return GDK_EVENT_STOP;
  }
  if (codepoint == 0 || g_unichar_iscntrl(codepoint)) {
    return GDK_EVENT_PROPAGATE;
  }
  editor_type_codepoint(self, codepoint);
  return GDK_EVENT_STOP;
}

/* The audio tick: refresh the transport and, once a second, autosave so a
 * crash cannot lose much. */
static void on_tick(LyrollTimeMs song_ms, bool position_valid,
                    void *user_data) {
  (void)song_ms;
  (void)position_valid;
  Editor *self = user_data;
  self->tick_count++;
  editor_sync_status(self);
  if (self->dirty && self->tick_count % 30 == 0) {
    editor_save(self);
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
  gtk_widget_set_tooltip_text(back, "Back 5 seconds (Ctrl+Left)");
  g_signal_connect(back, "clicked", G_CALLBACK(on_back_clicked), self);
  gtk_box_append(GTK_BOX(bar), back);

  self->play_button = gtk_button_new_with_label("Play");
  gtk_widget_add_css_class(self->play_button, "suggested-action");
  gtk_widget_set_tooltip_text(self->play_button, "Play / pause (Ctrl+Space)");
  g_signal_connect(self->play_button, "clicked", G_CALLBACK(on_play_clicked),
                   self);
  gtk_box_append(GTK_BOX(bar), self->play_button);

  GtkWidget *forward = gtk_button_new_with_label("5s »");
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
      "Highlight a letter (typing) or a whole word (replay). Follows the "
      "playback rate until you press it.");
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
  self->settings = settings_defaults();
  self->granularity = LYROLL_GRANULARITY_LETTER;
  lb_init(&self->buffer);
  self->render = lyric_render_new();
  self->lyric_area = lyric_render_widget(self->render);
  lyric_render_set_font_size(self->render, 22.0);
  gtk_widget_set_hexpand(self->lyric_area, TRUE);
  gtk_widget_set_vexpand(self->lyric_area, TRUE);

  self->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

  /* Header: title, save state, display button. */
  GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_margin_top(header, 10);
  gtk_widget_set_margin_bottom(header, 4);
  gtk_widget_set_margin_start(header, 12);
  gtk_widget_set_margin_end(header, 12);
  self->title_label = gtk_label_new("No song open");
  gtk_widget_add_css_class(self->title_label, "title-3");
  gtk_label_set_ellipsize(GTK_LABEL(self->title_label), PANGO_ELLIPSIZE_END);
  gtk_box_append(GTK_BOX(header), self->title_label);

  GtkWidget *header_spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(header_spacer, TRUE);
  gtk_box_append(GTK_BOX(header), header_spacer);

  self->save_label = gtk_label_new("");
  gtk_widget_add_css_class(self->save_label, "dim-label");
  gtk_widget_add_css_class(self->save_label, "caption");
  gtk_box_append(GTK_BOX(header), self->save_label);

  gtk_box_append(GTK_BOX(self->root), header);

  /* Transport. */
  gtk_box_append(GTK_BOX(self->root), make_transport(self));

  /* Scrubber. */
  GtkWidget *scale_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_margin_start(scale_box, 12);
  gtk_widget_set_margin_end(scale_box, 12);
  self->position_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL,
                                                  0.0, 1.0, 0.001);
  gtk_scale_set_draw_value(GTK_SCALE(self->position_scale), FALSE);
  gtk_widget_set_hexpand(self->position_scale, TRUE);
  gtk_widget_set_sensitive(self->position_scale, FALSE);
  g_signal_connect(self->position_scale, "value-changed",
                   G_CALLBACK(on_scale_value_changed), self);
  GtkGesture *click = gtk_gesture_click_new();
  g_signal_connect(click, "pressed", G_CALLBACK(on_scale_pressed), self);
  g_signal_connect(click, "released", G_CALLBACK(on_scale_released), self);
  gtk_widget_add_controller(self->position_scale, GTK_EVENT_CONTROLLER(click));
  gtk_box_append(GTK_BOX(scale_box), self->position_scale);
  gtk_box_append(GTK_BOX(self->root), scale_box);

  /* The lyric stage, with an empty-state hint from the renderer. */
  GtkWidget *stage = gtk_frame_new(NULL);
  gtk_widget_set_margin_start(stage, 12);
  gtk_widget_set_margin_end(stage, 12);
  gtk_widget_set_vexpand(stage, TRUE);
  gtk_frame_set_child(GTK_FRAME(stage), self->lyric_area);
  gtk_box_append(GTK_BOX(self->root), stage);

  /* Footer: capture hint, clear, save. */
  GtkWidget *footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_margin_top(footer, 6);
  gtk_widget_set_margin_bottom(footer, 10);
  gtk_widget_set_margin_start(footer, 12);
  gtk_widget_set_margin_end(footer, 12);
  self->status_label = gtk_label_new("Open a song to start.");
  gtk_widget_add_css_class(self->status_label, "dim-label");
  gtk_label_set_xalign(GTK_LABEL(self->status_label), 0.0f);
  gtk_widget_set_hexpand(self->status_label, TRUE);
  gtk_label_set_ellipsize(GTK_LABEL(self->status_label), PANGO_ELLIPSIZE_END);
  gtk_box_append(GTK_BOX(footer), self->status_label);

  GtkWidget *clear = gtk_button_new_with_label("Clear letters");
  gtk_widget_set_tooltip_text(clear, "Delete every letter of this song");
  g_signal_connect(clear, "clicked", G_CALLBACK(on_clear_clicked), self);
  gtk_box_append(GTK_BOX(footer), clear);

  GtkWidget *save = gtk_button_new_with_label("Save");
  gtk_widget_add_css_class(save, "suggested-action");
  gtk_widget_set_tooltip_text(save, "Save now (Ctrl+S)");
  g_signal_connect(save, "clicked", G_CALLBACK(on_save_clicked), self);
  gtk_box_append(GTK_BOX(footer), save);
  gtk_box_append(GTK_BOX(self->root), footer);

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
  if (self->ticking) {
    audio_set_tick(self->audio, 0, NULL, NULL);
  }
  lyric_render_free(self->render); /* the GtkWidget goes with a parent */
  lb_free(&self->buffer);
  g_free(self->song_id);
  g_free(self->song_title);
  g_free(self);
}

GtkWidget *editor_widget(Editor *self) {
  g_return_val_if_fail(self != NULL, NULL);
  return self->root;
}

GtkWidget *editor_lyric_area(Editor *self) {
  g_return_val_if_fail(self != NULL, NULL);
  return self->lyric_area;
}

void editor_set_dirty_callback(Editor *self, EditorDirtyFn fn,
                               void *user_data) {
  g_return_if_fail(self != NULL);
  self->dirty_fn = fn;
  self->dirty_data = user_data;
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
}

bool editor_open_song(Editor *self, const SongRecord *song) {
  g_return_val_if_fail(self != NULL && song != NULL && song->id != NULL,
                       false);

  editor_close_song(self);

  self->song_id = g_strdup(song->id);
  self->song_title = g_strdup(song->title != NULL ? song->title : "Untitled");
  self->duration_ms = song->duration_ms;

  if (!db_load_letters(self->db, song->id, &self->buffer)) {
    gtk_label_set_text(GTK_LABEL(self->status_label),
                       "Could not load the saved letters.");
  }
  push_render_buffer(self);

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

  /* Saved corrected times may predate the current offset setting. Re-time in
   * memory; they are saved again on the next edit. */
  timing_apply(&self->buffer, &self->timing);
  push_render_buffer(self);
  editor_set_rate(self, self->settings.default_rate);

  if (!self->ticking) {
    audio_set_tick(self->audio, TICK_MS, on_tick, self);
    self->ticking = true;
  }
  editor_sync_status(self);
  gtk_widget_grab_focus(self->lyric_area);
  return true;
}

void editor_close_song(Editor *self) {
  if (self == NULL) {
    return;
  }
  if (self->ticking) {
    audio_set_tick(self->audio, 0, NULL, NULL);
    self->ticking = false;
  }
  (void)audio_pause(self->audio);
  g_free(self->song_id);
  self->song_id = NULL;
  g_free(self->song_title);
  self->song_title = NULL;
  self->duration_ms = 0;
  self->dirty = false;
  lb_clear(&self->buffer);
  push_render_buffer(self);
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
  if (self->play_button != NULL) {
    gtk_button_set_label(GTK_BUTTON(self->play_button), "Play");
  }
}
