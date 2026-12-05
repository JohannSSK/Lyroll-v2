#include "ui/settings_window.h"

struct SettingsWindow {
  GtkWidget *window;
  AppSettings current;
  SettingsChangedFn on_changed;
  void *user_data;

  /* True while fill_widgets() writes the controls. Their signals then fire
   * for values that did not come from the user and must be ignored. */
  bool updating;

  GtkWidget *rate_dropdown;
  GtkWidget *skip_spin;
  GtkWidget *offset_spin;
  GtkWidget *font_spin;
  GtkWidget *highlight_dropdown;
  GtkWidget *confirm_check;
};

/* ---- layout helpers -------------------------------------------------- */

static void add_section(GtkBox *box, const char *title) {
  GtkWidget *label = gtk_label_new(title);
  gtk_widget_add_css_class(label, "heading");
  gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
  gtk_widget_set_margin_top(label, 12);
  gtk_box_append(box, label);
}

/* One setting: a title and explanation on the left, its control on the
 * right. */
static void add_row(GtkBox *box, const char *title, const char *subtitle,
                    GtkWidget *control) {
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
  gtk_widget_set_hexpand(text, TRUE);

  GtkWidget *name = gtk_label_new(title);
  gtk_label_set_xalign(GTK_LABEL(name), 0.0f);
  gtk_box_append(GTK_BOX(text), name);

  if (subtitle != NULL) {
    GtkWidget *hint = gtk_label_new(subtitle);
    gtk_widget_add_css_class(hint, "dim-label");
    gtk_widget_add_css_class(hint, "caption");
    gtk_label_set_xalign(GTK_LABEL(hint), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(hint), TRUE);
    gtk_box_append(GTK_BOX(text), hint);
  }

  gtk_box_append(GTK_BOX(row), text);
  gtk_box_append(GTK_BOX(row), control);
  gtk_box_append(box, row);
}

static GtkWidget *make_rate_dropdown(void) {
  GtkStringList *list = gtk_string_list_new(NULL);
  for (unsigned i = 0; i < SETTINGS_RATE_COUNT; i++) {
    char *text = g_strdup_printf("%gx", settings_rate_steps[i]);
    gtk_string_list_append(list, text);
    g_free(text);
  }
  GtkWidget *dropdown = gtk_drop_down_new(G_LIST_MODEL(list), NULL);
  g_object_unref(list);
  return dropdown;
}

static GtkWidget *make_highlight_dropdown(void) {
  const char *const labels[] = {"Follow playback rate", "Always letters",
                                "Always words", NULL};
  return gtk_drop_down_new_from_strings(labels);
}

static GtkWidget *make_int_spin(int lo, int hi, int step) {
  return gtk_spin_button_new_with_range(lo, hi, step);
}

static GtkWidget *make_float_spin(double lo, double hi, double step) {
  GtkWidget *spin = gtk_spin_button_new_with_range(lo, hi, step);
  gtk_spin_button_set_digits(GTK_SPIN_BUTTON(spin), 0);
  return spin;
}

/* ---- state ----------------------------------------------------------- */

static void fill_widgets(SettingsWindow *self) {
  self->updating = true;

  unsigned rate_index = 0;
  for (unsigned i = 0; i < SETTINGS_RATE_COUNT; i++) {
    if (settings_rate_steps[i] == self->current.default_rate) {
      rate_index = i;
    }
  }
  gtk_drop_down_set_selected(GTK_DROP_DOWN(self->rate_dropdown), rate_index);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(self->skip_spin),
                            self->current.skip_seconds);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(self->offset_spin),
                            self->current.timing_offset_ms);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(self->font_spin),
                            self->current.lyric_font_size);
  gtk_drop_down_set_selected(GTK_DROP_DOWN(self->highlight_dropdown),
                             (unsigned)self->current.highlight);
  gtk_check_button_set_active(GTK_CHECK_BUTTON(self->confirm_check),
                              self->current.confirm_remove);

  self->updating = false;
}

static void commit(SettingsWindow *self) {
  settings_clamp(&self->current);
  if (self->on_changed != NULL) {
    self->on_changed(&self->current, self->user_data);
  }
}

/* ---- signals --------------------------------------------------------- */

static void on_rate_changed(GtkDropDown *dropdown, GParamSpec *spec,
                            gpointer user_data) {
  (void)spec;
  SettingsWindow *self = user_data;
  const guint index = gtk_drop_down_get_selected(dropdown);
  if (self->updating || index >= SETTINGS_RATE_COUNT) {
    return;
  }
  self->current.default_rate = settings_rate_steps[index];
  commit(self);
}

static void on_skip_changed(GtkSpinButton *spin, gpointer user_data) {
  SettingsWindow *self = user_data;
  if (self->updating) {
    return;
  }
  self->current.skip_seconds = gtk_spin_button_get_value_as_int(spin);
  commit(self);
}

static void on_offset_changed(GtkSpinButton *spin, gpointer user_data) {
  SettingsWindow *self = user_data;
  if (self->updating) {
    return;
  }
  self->current.timing_offset_ms = gtk_spin_button_get_value_as_int(spin);
  commit(self);
}

static void on_font_changed(GtkSpinButton *spin, gpointer user_data) {
  SettingsWindow *self = user_data;
  if (self->updating) {
    return;
  }
  self->current.lyric_font_size = gtk_spin_button_get_value(spin);
  commit(self);
}

static void on_highlight_changed(GtkDropDown *dropdown, GParamSpec *spec,
                                 gpointer user_data) {
  (void)spec;
  SettingsWindow *self = user_data;
  if (self->updating) {
    return;
  }
  self->current.highlight =
      (SettingsHighlight)gtk_drop_down_get_selected(dropdown);
  commit(self);
}

static void on_confirm_toggled(GtkCheckButton *check, gpointer user_data) {
  SettingsWindow *self = user_data;
  if (self->updating) {
    return;
  }
  self->current.confirm_remove = gtk_check_button_get_active(check);
  commit(self);
}

static void on_reset_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  SettingsWindow *self = user_data;
  self->current = settings_defaults();
  fill_widgets(self);
  commit(self);
}

/* ---- construction ---------------------------------------------------- */

SettingsWindow *settings_window_new(GtkWindow *parent,
                                    const AppSettings *initial,
                                    SettingsChangedFn on_changed,
                                    void *user_data) {
  g_return_val_if_fail(initial != NULL, NULL);
  SettingsWindow *self = g_new0(SettingsWindow, 1);
  self->current = *initial;
  settings_clamp(&self->current);
  self->on_changed = on_changed;
  self->user_data = user_data;

  self->window = gtk_window_new();
  gtk_window_set_transient_for(GTK_WINDOW(self->window), parent);
  gtk_window_set_title(GTK_WINDOW(self->window), "Settings");
  gtk_window_set_default_size(GTK_WINDOW(self->window), 480, 560);
  gtk_window_set_hide_on_close(GTK_WINDOW(self->window), TRUE);

  GtkWidget *scroller = gtk_scrolled_window_new();
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller),
                                 GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_vexpand(scroller, TRUE);

  GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_margin_top(page, 12);
  gtk_widget_set_margin_bottom(page, 12);
  gtk_widget_set_margin_start(page, 18);
  gtk_widget_set_margin_end(page, 18);
  GtkBox *box = GTK_BOX(page);

  add_section(box, "Playback");
  self->rate_dropdown = make_rate_dropdown();
  add_row(box, "Starting speed",
          "The playback rate a song opens at.", self->rate_dropdown);
  self->skip_spin = make_int_spin(SETTINGS_SKIP_MIN, SETTINGS_SKIP_MAX, 1);
  add_row(box, "Skip length (seconds)",
          "How far Back and Forward move, by button or Ctrl+arrow.",
          self->skip_spin);

  add_section(box, "Typing");
  self->offset_spin =
      make_int_spin(SETTINGS_OFFSET_MIN, SETTINGS_OFFSET_MAX, 10);
  add_row(box, "Timing offset (ms)",
          "Letters are placed this many milliseconds before you type them. "
          "Raise it if letters land late, lower it if they land early. "
          "Changes apply to the open song too.",
          self->offset_spin);
  self->highlight_dropdown = make_highlight_dropdown();
  add_row(box, "Highlight",
          "What the lyric highlight covers while you play.",
          self->highlight_dropdown);

  add_section(box, "Display");
  self->font_spin =
      make_float_spin(SETTINGS_FONT_MIN, SETTINGS_FONT_MAX, 1.0);
  add_row(box, "Lyric font size", NULL, self->font_spin);

  add_section(box, "Library");
  self->confirm_check =
      gtk_check_button_new_with_label("Ask before removing a song");
  gtk_widget_set_margin_top(self->confirm_check, 4);
  gtk_box_append(box, self->confirm_check);

  GtkWidget *reset = gtk_button_new_with_label("Reset to defaults");
  gtk_widget_set_halign(reset, GTK_ALIGN_START);
  gtk_widget_set_margin_top(reset, 18);
  gtk_box_append(box, reset);

  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), page);
  gtk_window_set_child(GTK_WINDOW(self->window), scroller);

  g_signal_connect(self->rate_dropdown, "notify::selected",
                   G_CALLBACK(on_rate_changed), self);
  g_signal_connect(self->skip_spin, "value-changed",
                   G_CALLBACK(on_skip_changed), self);
  g_signal_connect(self->offset_spin, "value-changed",
                   G_CALLBACK(on_offset_changed), self);
  g_signal_connect(self->font_spin, "value-changed",
                   G_CALLBACK(on_font_changed), self);
  g_signal_connect(self->highlight_dropdown, "notify::selected",
                   G_CALLBACK(on_highlight_changed), self);
  g_signal_connect(self->confirm_check, "toggled",
                   G_CALLBACK(on_confirm_toggled), self);
  g_signal_connect(reset, "clicked", G_CALLBACK(on_reset_clicked), self);

  fill_widgets(self);
  return self;
}

void settings_window_show(SettingsWindow *self) {
  g_return_if_fail(self != NULL);
  gtk_window_present(GTK_WINDOW(self->window));
}

void settings_window_free(SettingsWindow *self) {
  if (self == NULL) {
    return;
  }
  gtk_window_destroy(GTK_WINDOW(self->window));
  g_free(self);
}
