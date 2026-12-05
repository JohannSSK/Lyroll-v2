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
  GtkWindow *window; /* a strong ref, so it outlives its parent if it must */
  guint destroy_id;  /* ::destroy, to learn when GTK itself took it away */
  GtkWidget *error_label;

  GtkWidget *offset_scale;
  GtkWidget *offset_label;
  GtkWidget *rate_den;
  GtkWidget *rate_label;

  GtkWidget *editor_font_spin;
  GtkWidget *editor_lines_spin;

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
  gtk_window_close(self->window);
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

static void on_window_destroy(GtkWidget *widget, gpointer user_data) {
  (void)widget;
  SettingsDialog *self = user_data;
  /* GTK is dropping the window (the parent went away, or the application
   * shut down). Forget it; our own ref keeps the struct usable until free. */
  self->window = NULL;
}

SettingsDialog *settings_dialog_new(GtkWindow *parent,
                                    const LyrollSettings *current) {
  g_return_val_if_fail(current != NULL, NULL);

  LyrollSettings values = *current;
  (void)settings_clamp(&values);

  SettingsDialog *self = g_new0(SettingsDialog, 1);

  self->window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
  gtk_window_set_title(self->window, "Settings");
  gtk_window_set_modal(self->window, TRUE);
  gtk_window_set_resizable(self->window, FALSE);
  /* Closing hides the page; the App reuses it and resets the controls on
   * every open, so a Cancel really does discard the edits. */
  gtk_window_set_hide_on_close(self->window, TRUE);
  if (parent != NULL) {
    gtk_window_set_transient_for(self->window, parent);
  }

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
  GtkWidget *cancel = gtk_button_new_with_label("Cancel");
  GtkWidget *apply = gtk_button_new_with_label("Apply");
  gtk_widget_add_css_class(apply, "suggested-action");
  gtk_box_append(GTK_BOX(buttons), cancel);
  gtk_box_append(GTK_BOX(buttons), apply);
  gtk_box_append(GTK_BOX(outer), buttons);

  gtk_window_set_child(GTK_WINDOW(self->window), outer);

  self->destroy_id = g_signal_connect(self->window, "destroy",
                                      G_CALLBACK(on_window_destroy), self);

  g_signal_connect(self->offset_scale, "value-changed",
                   G_CALLBACK(on_offset_changed), self);
  g_signal_connect(self->rate_den, "value-changed",
                   G_CALLBACK(on_rate_changed), self);
  g_signal_connect(cancel, "clicked", G_CALLBACK(on_cancel), self);
  g_signal_connect(apply, "clicked", G_CALLBACK(on_apply), self);

  return self;
}

void settings_dialog_free(SettingsDialog *self) {
  if (self == NULL) {
    return;
  }
  if (self->window != NULL) {
    g_signal_handler_disconnect(self->window, self->destroy_id);
    self->destroy_id = 0;
    /* hide_on_close only affects the close request; releasing our ref is
     * what actually takes the window down. */
    GtkWindow *window = self->window;
    self->window = NULL;
    gtk_window_destroy(window);
    g_object_unref(window);
  }
  g_free(self);
}

GtkWidget *settings_dialog_widget(SettingsDialog *self) {
  g_return_val_if_fail(self != NULL, NULL);
  return GTK_WIDGET(self->window);
}

void settings_dialog_set_apply_callback(SettingsDialog *self,
                                        SettingsApplyFn fn, void *user_data) {
  g_return_if_fail(self != NULL);
  self->apply_fn = fn;
  self->apply_data = user_data;
}

void settings_dialog_present(SettingsDialog *self) {
  g_return_if_fail(self != NULL);
  if (self->window != NULL) {
    gtk_window_present(self->window);
  }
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
}
