#include "ui/settings_dialog.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* The settings page.
 *
 * Layout: one dialog with a timing & speed section and an editor section. Every
 * control is bound to a value the first time it is read, so the dialog has a
 * single source of truth: the widgets. Cancel discards; Apply hands the values
 * to the callback and leaves the dialog open, which lets the App report a
 * failed save without losing the user's edits.
 *
 * The dialog never touches the database or the other panes. That keeps it
 * testable headlessly and makes "apply" one atomic step in the App. */

struct SettingsDialog {
  GtkWidget *error_label;
  GtkWidget *reset_button;

  /* Called when Cancel is pressed; the App swaps back to the library page. */
  SettingsCancelFn cancel_fn;
  void *cancel_data;

  GtkWidget *offset_scale;
  GtkWidget *offset_label;
  GtkWidget *rate_den;
  GtkWidget *rate_label;

  GtkWidget *editor_font_spin;
  GtkWidget *editor_lines_spin;

  GtkWidget *view_font_spin;
  GtkWidget *view_lines_spin;
  GtkWidget *sidebar_spin;
  GtkWidget *seek_spin;
  GtkWidget *autosave_spin;
  GtkWidget *granularity_drop;
  GtkWidget *practice_loop_switch;
  GtkWidget *follow_switch;
  GtkWidget *phone_switch;

  /* Everything the page builds, so the body can be handed to the window and
   * the count is testable. */
  GtkWidget *body;
  GtkWidget *scroller;
  size_t control_count;

  SettingsApplyFn apply_fn;
  void *apply_data;
};

/* Rates the app supports, mirroring the editor's transport steps. */
static const double RATE_STEPS[] = {0.25, 0.33, 0.5, 0.75,
                                    1.0,  1.25, 1.5, 2.0};

double settings_dialog_rate_steps(double *out, size_t max) {
  const size_t n = G_N_ELEMENTS(RATE_STEPS);
  if (out == NULL) {
    return (double)n;
  }
  for (size_t i = 0; i < n && i < max; i++) {
    out[i] = RATE_STEPS[i];
  }
  return (double)n;
}

/* ---- helpers --------------------------------------------------------- */

static GtkWidget *section(const char *title, const char *subtitle) {
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *label = gtk_label_new(title);
  gtk_widget_add_css_class(label, "heading");
  gtk_widget_set_halign(label, GTK_ALIGN_START);
  gtk_box_append(GTK_BOX(box), label);
  if (subtitle != NULL) {
    GtkWidget *sub = gtk_label_new(subtitle);
    gtk_widget_add_css_class(sub, "dim-label");
    gtk_widget_set_halign(sub, GTK_ALIGN_START);
    gtk_label_set_wrap(GTK_LABEL(sub), TRUE);
    gtk_label_set_xalign(GTK_LABEL(sub), 0.0f);
    gtk_box_append(GTK_BOX(box), sub);
  }
  gtk_widget_set_margin_top(box, 8);
  return box;
}

/* A labelled row: text on the left, control on the right. */
static GtkWidget *row(const char *label, GtkWidget *control) {
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *text = gtk_label_new(label);
  gtk_widget_set_halign(text, GTK_ALIGN_START);
  gtk_widget_set_hexpand(text, TRUE);
  gtk_box_append(GTK_BOX(box), text);
  gtk_widget_set_halign(control, GTK_ALIGN_END);
  gtk_widget_set_valign(control, GTK_ALIGN_CENTER);
  gtk_box_append(GTK_BOX(box), control);
  return box;
}

static GtkWidget *spin(double min, double max, double step, double value,
                       int digits) {
  GtkWidget *s = gtk_spin_button_new_with_range(min, max, step);
  gtk_spin_button_set_digits(GTK_SPIN_BUTTON(s), (guint)digits);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(s), value);
  gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(s), TRUE);
  gtk_widget_set_size_request(s, 96, -1);
  return s;
}

/* Index of the offered rate closest to `rate`. */
static GtkWidget *toggle(bool value) {
  GtkWidget *sw = gtk_switch_new();
  gtk_switch_set_active(GTK_SWITCH(sw), value);
  gtk_widget_set_valign(sw, GTK_ALIGN_CENTER);
  return sw;
}

static GtkWidget *granularity_dropdown(LyrollGranularity current) {
  /* A string list of our own, rather than gtk_drop_down_new_from_strings():
   * that call takes a NULL-terminated array, and a miscounted one makes GTK
   * read past the end -- it crashed inside g_strdup on one machine and not
   * on another, which is the worst kind of bug. A GtkStringList has a length
   * and cannot be over-read. settings_granularity_name() stays the single
   * place the words are spelled. */
  GtkStringList *model = gtk_string_list_new(NULL);
  gtk_string_list_append(model,
                         settings_granularity_name(LYROLL_GRANULARITY_LETTER));
  gtk_string_list_append(model,
                         settings_granularity_name(LYROLL_GRANULARITY_WORD));

  GtkWidget *drop = gtk_drop_down_new(G_LIST_MODEL(model), NULL);
  g_object_unref(model); /* the drop-down holds its own reference */
  gtk_drop_down_set_selected(
      GTK_DROP_DOWN(drop),
      (guint)settings_granularity_to_choice(current));
  return drop;
}

static size_t rate_index(double rate) {
  size_t best = 0;
  for (size_t i = 0; i < G_N_ELEMENTS(RATE_STEPS); i++) {
    if (fabs(RATE_STEPS[i] - rate) < fabs(RATE_STEPS[best] - rate)) {
      best = i;
    }
  }
  return best;
}

/* The rate selector: a discrete slider over the same steps the transport
 * uses, so a default chosen here is always a value the "slower"/"faster"
 * buttons can land on. */
static GtkWidget *rate_scale(double rate) {
  const double last = (double)(G_N_ELEMENTS(RATE_STEPS) - 1);
  GtkWidget *scale =
      gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, last, 1.0);
  gtk_scale_set_draw_value(GTK_SCALE(scale), FALSE);
  gtk_widget_set_size_request(scale, 180, -1);
  gtk_range_set_round_digits(GTK_RANGE(scale), 0);
  gtk_widget_set_hexpand(scale, FALSE);

  gtk_range_set_value(GTK_RANGE(scale), (double)rate_index(rate));
  return scale;
}

static double scale_rate(GtkWidget *scale) {
  const int i = (int)lround(gtk_range_get_value(GTK_RANGE(scale)));
  const int last = (int)(G_N_ELEMENTS(RATE_STEPS) - 1);
  const int idx = i < 0 ? 0 : (i > last ? last : i);
  return RATE_STEPS[idx];
}

static void on_offset_changed(GtkRange *range, gpointer user_data) {
  SettingsDialog *self = user_data;
  (void)range;
  const LyrollTimeMs ms =
      (LyrollTimeMs)lround(gtk_range_get_value(GTK_RANGE(self->offset_scale)));
  char *label = settings_offset_label(ms);
  gtk_label_set_text(GTK_LABEL(self->offset_label), label);
  g_free(label);
}

static void on_rate_changed(GtkRange *range, gpointer user_data) {
  SettingsDialog *self = user_data;
  (void)range;
  char text[32];
  snprintf(text, sizeof text, "%.2fx", scale_rate(self->rate_den));
  gtk_label_set_text(GTK_LABEL(self->rate_label), text);
}

static void on_cancel(GtkButton *button, gpointer user_data) {
  SettingsDialog *self = user_data;
  (void)button;
  if (self->cancel_fn != NULL) {
    self->cancel_fn(self->cancel_data);
  }
}

/* Reset only touches the page; Apply is still needed to store it. */
static void on_reset(GtkButton *button, gpointer user_data) {
  (void)button;
  settings_dialog_reset_defaults(user_data);
}

static void on_apply(GtkButton *button, gpointer user_data) {
  SettingsDialog *self = user_data;
  (void)button;
  settings_dialog_set_error(self, NULL);
  if (self->apply_fn != NULL) {
    const LyrollSettings values = settings_dialog_values(self);
    self->apply_fn(self->apply_data, &values);
  }
}

/* ---- public API ------------------------------------------------------ */

SettingsDialog *settings_dialog_new(const LyrollSettings *current) {
  g_return_val_if_fail(current != NULL, NULL);

  LyrollSettings values = *current;
  (void)settings_clamp(&values);

  SettingsDialog *self = g_new0(SettingsDialog, 1);

  GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_set_margin_top(outer, 16);
  gtk_widget_set_margin_bottom(outer, 16);
  gtk_widget_set_margin_start(outer, 18);
  gtk_widget_set_margin_end(outer, 18);

  /* Timing and speed. */
  GtkWidget *timing = section(
      "Timing", "Shifts every letter by the same amount. Positive values make "
                "letters appear earlier.");
  self->offset_scale = gtk_scale_new_with_range(
      GTK_ORIENTATION_HORIZONTAL, (double)SETTINGS_OFFSET_MIN_MS,
      (double)SETTINGS_OFFSET_MAX_MS, 10.0);
  gtk_range_set_value(GTK_RANGE(self->offset_scale),
                      (double)values.timing_offset_ms);
  gtk_widget_set_size_request(self->offset_scale, 220, -1);
  gtk_scale_set_draw_value(GTK_SCALE(self->offset_scale), FALSE);
  self->offset_label = gtk_label_new(NULL);
  gtk_widget_add_css_class(self->offset_label, "monospace");
  gtk_widget_set_size_request(self->offset_label, 80, -1);

  char *offset_text = settings_offset_label(values.timing_offset_ms);
  gtk_label_set_text(GTK_LABEL(self->offset_label), offset_text);
  g_free(offset_text);

  GtkWidget *offset_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  gtk_widget_set_hexpand(self->offset_scale, TRUE);
  gtk_box_append(GTK_BOX(offset_row), self->offset_scale);
  gtk_box_append(GTK_BOX(offset_row), self->offset_label);
  gtk_box_append(GTK_BOX(timing),
                 row("Timing offset", offset_row));

  self->rate_den = rate_scale(values.default_rate);
  self->rate_label = gtk_label_new(NULL);
  gtk_widget_add_css_class(self->rate_label, "monospace");
  gtk_widget_set_size_request(self->rate_label, 48, -1);
  char rate_text[32];
  snprintf(rate_text, sizeof rate_text, "%.2fx", scale_rate(self->rate_den));
  gtk_label_set_text(GTK_LABEL(self->rate_label), rate_text);

  GtkWidget *rate_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  gtk_box_append(GTK_BOX(rate_row), self->rate_den);
  gtk_box_append(GTK_BOX(rate_row), self->rate_label);
  gtk_box_append(GTK_BOX(timing),
                 row("Default playback speed", rate_row));

  gtk_box_append(GTK_BOX(outer), timing);

  /* Editor pane. */
  GtkWidget *editor =
      section("Editor", "The authoring pane: one letter at a time.");
  self->editor_font_spin =
      spin(SETTINGS_FONT_MIN, SETTINGS_FONT_MAX, 1.0,
           values.editor_font_size, 1);
  gtk_box_append(GTK_BOX(editor),
                 row("Lyric text size (pt)", self->editor_font_spin));
  self->editor_lines_spin =
      spin((double)SETTINGS_LINES_MIN, (double)SETTINGS_LINES_MAX, 1.0,
           (double)values.lyric_max_lines, 0);
  gtk_box_append(GTK_BOX(editor),
                 row("Lines shown in the editor", self->editor_lines_spin));
  gtk_box_append(GTK_BOX(outer), editor);

  /* Fullscreen viewer. Its own size and line count: it is read from further
   * away than the editor is. */
  GtkWidget *viewer = section(
      "Fullscreen viewer", "What you see when the lyrics fill the screen.");
  self->view_font_spin =
      spin(SETTINGS_VIEW_FONT_MIN, SETTINGS_VIEW_FONT_MAX, 2.0,
           values.view_font_size, 0);
  gtk_box_append(GTK_BOX(viewer),
                 row("Lyric text size (pt)", self->view_font_spin));
  self->view_lines_spin =
      spin((double)SETTINGS_VIEW_LINES_MIN, (double)SETTINGS_VIEW_LINES_MAX,
           1.0, (double)values.view_max_lines, 0);
  gtk_box_append(GTK_BOX(viewer),
                 row("Lines on screen", self->view_lines_spin));
  gtk_box_append(GTK_BOX(outer), viewer);

  /* Playback. */
  GtkWidget *playback = section(
      "Playback", "Transport buttons and how the song advances.");
  self->seek_spin = spin(SETTINGS_SEEK_MIN_MS / 1000.0,
                         SETTINGS_SEEK_MAX_MS / 1000.0, 1.0,
                         (double)(values.seek_step_ms / 1000), 0);
  gtk_box_append(GTK_BOX(playback),
                 row("Back / forward step (s)", self->seek_spin));
  self->follow_switch = toggle(values.follow_playhead);
  gtk_box_append(GTK_BOX(playback),
                 row("Scroll to follow the song", self->follow_switch));
  gtk_box_append(GTK_BOX(outer), playback);

  /* Replay. */
  GtkWidget *replay = section(
      "Replay", "How the lyrics are revealed while the song is playing.");
  self->granularity_drop = granularity_dropdown(values.granularity);
  gtk_box_append(GTK_BOX(replay),
                 row("Highlight", self->granularity_drop));
  self->practice_loop_switch = toggle(values.practice_loop);
  gtk_box_append(GTK_BOX(replay),
                 row("Loop a few seconds around the playhead",
                     self->practice_loop_switch));
  gtk_box_append(GTK_BOX(outer), replay);

  /* Saving. */
  GtkWidget *saving = section(
      "Saving", "Autosave writes while you type. Zero turns it off.");
  self->autosave_spin =
      spin((double)SETTINGS_AUTOSAVE_MIN_S, (double)SETTINGS_AUTOSAVE_MAX_S,
           1.0, (double)values.autosave_seconds, 0);
  gtk_box_append(GTK_BOX(saving),
                 row("Autosave every (s)", self->autosave_spin));
  gtk_box_append(GTK_BOX(outer), saving);

  /* Window. */
  GtkWidget *window_section =
      section("Window", "The song list on the left can also be dragged.");
  self->sidebar_spin = spin((double)SETTINGS_SIDEBAR_MIN,
                            (double)SETTINGS_SIDEBAR_MAX, 10.0,
                            (double)values.sidebar_width, 0);
  gtk_box_append(GTK_BOX(window_section),
                 row("Song list width (px)", self->sidebar_spin));
  gtk_box_append(GTK_BOX(outer), window_section);

  /* Phone viewer. Off by default. The warnings sit on the page itself, because
   * the choice is about who can see the lyrics on the network. */
  GtkWidget *phone = section(
      "Phone viewer",
      "Shows the open song's lyrics on a phone running Lyroll Viewer. Start "
      "sharing from the window with Ctrl+Shift+V.");
  self->phone_switch = toggle(values.phone_viewer);
  gtk_box_append(GTK_BOX(phone),
                 row("Allow sharing lyrics to a phone", self->phone_switch));
  GtkWidget *phone_warning = gtk_label_new(
      "Only the local network is used. Nothing goes over the internet, and "
      "sharing never starts by itself.\n"
      "The connection is plain ws://, not encrypted. Anyone on the same "
      "network can read the lyrics and the pairing code. Use it only on a "
      "network you trust, such as your home Wi-Fi, never on a public one.");
  gtk_widget_add_css_class(phone_warning, "warning");
  gtk_label_set_wrap(GTK_LABEL(phone_warning), TRUE);
  gtk_label_set_xalign(GTK_LABEL(phone_warning), 0.0f);
  gtk_widget_set_halign(phone_warning, GTK_ALIGN_START);
  gtk_box_append(GTK_BOX(phone), phone_warning);
  gtk_box_append(GTK_BOX(outer), phone);

  self->control_count = 13;

  /* Footer: the error line, then the buttons. */
  self->error_label = gtk_label_new(NULL);
  gtk_widget_add_css_class(self->error_label, "error");
  gtk_label_set_wrap(GTK_LABEL(self->error_label), TRUE);
  gtk_label_set_xalign(GTK_LABEL(self->error_label), 0.0f);
  gtk_widget_set_visible(self->error_label, FALSE);
  gtk_box_append(GTK_BOX(outer), self->error_label);

  GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_halign(buttons, GTK_ALIGN_END);
  gtk_widget_set_margin_top(buttons, 4);
  GtkWidget *reset = gtk_button_new_with_label("Reset to defaults");
  gtk_widget_set_tooltip_text(reset,
                              "Put every control back to its default value. "
                              "Nothing is stored until you press Apply.");
  self->reset_button = reset;
  gtk_widget_set_hexpand(reset, TRUE);
  gtk_widget_set_halign(reset, GTK_ALIGN_START);
  GtkWidget *cancel = gtk_button_new_with_label("Cancel");
  GtkWidget *apply = gtk_button_new_with_label("Apply");
  gtk_widget_add_css_class(apply, "suggested-action");
  gtk_box_append(GTK_BOX(buttons), reset);
  gtk_box_append(GTK_BOX(buttons), cancel);
  gtk_box_append(GTK_BOX(buttons), apply);
  gtk_box_append(GTK_BOX(outer), buttons);

  /* Scrollable so the page still works in a short window and in fullscreen. */
  self->body = outer;
  self->scroller = gtk_scrolled_window_new();
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(self->scroller),
                                 GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(self->scroller), outer);
  gtk_widget_set_vexpand(self->scroller, TRUE);

  g_signal_connect(self->offset_scale, "value-changed",
                   G_CALLBACK(on_offset_changed), self);
  g_signal_connect(self->rate_den, "value-changed",
                   G_CALLBACK(on_rate_changed), self);
  g_signal_connect(reset, "clicked", G_CALLBACK(on_reset), self);
  g_signal_connect(cancel, "clicked", G_CALLBACK(on_cancel), self);
  g_signal_connect(apply, "clicked", G_CALLBACK(on_apply), self);

  return self;
}

void settings_dialog_free(SettingsDialog *self) {
  if (self == NULL) {
    return;
  }
  g_free(self);
}

void settings_dialog_set_apply_callback(SettingsDialog *self,
                                        SettingsApplyFn fn, void *user_data) {
  g_return_if_fail(self != NULL);
  self->apply_fn = fn;
  self->apply_data = user_data;
}

void settings_dialog_set_cancel_callback(SettingsDialog *self,
                                         SettingsCancelFn fn,
                                         void *user_data) {
  g_return_if_fail(self != NULL);
  self->cancel_fn = fn;
  self->cancel_data = user_data;
}


void settings_dialog_set_error(SettingsDialog *self, const char *message) {
  g_return_if_fail(self != NULL);
  gtk_label_set_text(GTK_LABEL(self->error_label),
                     message != NULL ? message : "");
  gtk_widget_set_visible(self->error_label, message != NULL);
}

LyrollSettings settings_dialog_values(const SettingsDialog *self) {
  g_return_val_if_fail(self != NULL, settings_defaults());

  LyrollSettings values = settings_defaults();
  values.timing_offset_ms =
      (LyrollTimeMs)lround(gtk_range_get_value(GTK_RANGE(self->offset_scale)));
  values.default_rate = scale_rate(self->rate_den);
  values.editor_font_size =
      gtk_spin_button_get_value(GTK_SPIN_BUTTON(self->editor_font_spin));
  values.lyric_max_lines =
      (size_t)lround(gtk_spin_button_get_value(GTK_SPIN_BUTTON(
          self->editor_lines_spin)));
  values.view_font_size =
      gtk_spin_button_get_value(GTK_SPIN_BUTTON(self->view_font_spin));
  values.view_max_lines =
      (size_t)lround(gtk_spin_button_get_value(
          GTK_SPIN_BUTTON(self->view_lines_spin)));
  values.sidebar_width =
      (int)lround(gtk_spin_button_get_value(GTK_SPIN_BUTTON(
          self->sidebar_spin)));
  values.seek_step_ms =
      (LyrollTimeMs)lround(gtk_spin_button_get_value(GTK_SPIN_BUTTON(
          self->seek_spin))) * 1000;
  values.autosave_seconds =
      (int)lround(gtk_spin_button_get_value(GTK_SPIN_BUTTON(
          self->autosave_spin)));
  values.granularity = settings_granularity_from_choice(
      (SettingsGranularityChoice)gtk_drop_down_get_selected(
          GTK_DROP_DOWN(self->granularity_drop)));
  values.practice_loop =
      gtk_switch_get_active(GTK_SWITCH(self->practice_loop_switch));
  values.follow_playhead =
      gtk_switch_get_active(GTK_SWITCH(self->follow_switch));
  values.phone_viewer =
      gtk_switch_get_active(GTK_SWITCH(self->phone_switch));
  (void)settings_clamp(&values);
  return values;
}

void settings_dialog_set_values(SettingsDialog *self,
                                const LyrollSettings *values) {
  g_return_if_fail(self != NULL && values != NULL);
  LyrollSettings v = *values;
  (void)settings_clamp(&v);

  settings_dialog_set_error(self, NULL);
  gtk_range_set_value(GTK_RANGE(self->offset_scale),
                      (double)v.timing_offset_ms);
  gtk_range_set_value(GTK_RANGE(self->rate_den),
                      (double)rate_index(v.default_rate));
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(self->editor_font_spin),
                            v.editor_font_size);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(self->editor_lines_spin),
                            (double)v.lyric_max_lines);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(self->view_font_spin),
                            v.view_font_size);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(self->view_lines_spin),
                            (double)v.view_max_lines);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(self->sidebar_spin),
                            (double)v.sidebar_width);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(self->seek_spin),
                            (double)(v.seek_step_ms / 1000));
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(self->autosave_spin),
                            (double)v.autosave_seconds);
  gtk_drop_down_set_selected(
      GTK_DROP_DOWN(self->granularity_drop),
      (guint)settings_granularity_to_choice(v.granularity));
  gtk_switch_set_active(GTK_SWITCH(self->practice_loop_switch),
                        v.practice_loop);
  gtk_switch_set_active(GTK_SWITCH(self->follow_switch), v.follow_playhead);
  gtk_switch_set_active(GTK_SWITCH(self->phone_switch), v.phone_viewer);
}

size_t settings_dialog_granularity_count(const SettingsDialog *self) {
  g_return_val_if_fail(self != NULL, 0);
  GListModel *model = gtk_drop_down_get_model(GTK_DROP_DOWN(
      self->granularity_drop));
  return model != NULL ? g_list_model_get_n_items(model) : 0;
}

GtkWidget *settings_dialog_body(SettingsDialog *self) {
  g_return_val_if_fail(self != NULL, NULL);
  /* The whole page, scrollbar included. Built embedded, so there is nothing to
   * take out of a window first. */
  return self->scroller;
}

void settings_dialog_reset_defaults(SettingsDialog *self) {
  g_return_if_fail(self != NULL);
  const LyrollSettings defaults = settings_defaults();
  settings_dialog_set_values(self, &defaults);
}

size_t settings_dialog_control_count(const SettingsDialog *self) {
  g_return_val_if_fail(self != NULL, 0);
  return self->control_count;
}
