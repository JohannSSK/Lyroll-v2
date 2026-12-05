/* B5 test window (not a unit test): plays a file, changes rate, shows the
 * song time. Run: ./build/audio_window path/to/song.mp3 */

#include "audio/audio.h"

#include <gtk/gtk.h>

typedef struct {
  Audio *audio;
  GtkWidget *time_label;
  GtkWidget *state_label;
} Ui;

static void on_tick(LyrollTimeMs song_ms, bool valid, void *user_data) {
  Ui *ui = user_data;
  char *t = g_strdup_printf("song_time_ms = %lld%s", (long long)song_ms,
                            valid ? "" : "   (no position)");
  gtk_label_set_text(GTK_LABEL(ui->time_label), t);
  g_free(t);

  char *s = g_strdup_printf("rate %.2fx   %s%s", audio_get_rate(ui->audio),
                            audio_is_playing(ui->audio) ? "playing" : "paused",
                            audio_at_eos(ui->audio) ? "   (end)" : "");
  gtk_label_set_text(GTK_LABEL(ui->state_label), s);
  g_free(s);
}

static void on_play_pause(GtkButton *b, gpointer user_data) {
  (void)b;
  Ui *ui = user_data;
  if (audio_is_playing(ui->audio)) {
    audio_pause(ui->audio);
  } else {
    audio_play(ui->audio);
  }
}

static void on_rate(GtkButton *b, gpointer user_data) {
  Ui *ui = user_data;
  const double rate = g_strtod(gtk_button_get_label(b), NULL);
  audio_set_rate(ui->audio, rate);
}

static void on_activate(GtkApplication *app, gpointer user_data) {
  Ui *ui = user_data;
  GtkWidget *win = gtk_application_window_new(app);
  gtk_window_set_title(GTK_WINDOW(win), "Lyroll audio test");
  gtk_window_set_default_size(GTK_WINDOW(win), 520, 220);

  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_set_margin_top(box, 16);
  gtk_widget_set_margin_bottom(box, 16);
  gtk_widget_set_margin_start(box, 16);
  gtk_widget_set_margin_end(box, 16);

  ui->time_label = gtk_label_new("song_time_ms = 0");
  ui->state_label = gtk_label_new("paused");
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *play = gtk_button_new_with_label("Play / Pause");
  g_signal_connect(play, "clicked", G_CALLBACK(on_play_pause), ui);
  gtk_box_append(GTK_BOX(row), play);
  const char *rates[] = {"1.0", "0.5", "0.25"};
  for (size_t i = 0; i < G_N_ELEMENTS(rates); i++) {
    GtkWidget *r = gtk_button_new_with_label(rates[i]);
    g_signal_connect(r, "clicked", G_CALLBACK(on_rate), ui);
    gtk_box_append(GTK_BOX(row), r);
  }
  gtk_box_append(GTK_BOX(box), ui->time_label);
  gtk_box_append(GTK_BOX(box), ui->state_label);
  gtk_box_append(GTK_BOX(box), row);
  gtk_window_set_child(GTK_WINDOW(win), box);

  audio_set_tick(ui->audio, 16, on_tick, ui);
  gtk_window_present(GTK_WINDOW(win));
}

int main(int argc, char **argv) {
  if (argc < 2) {
    g_printerr("usage: %s song.mp3\n", argv[0]);
    return 2;
  }
  Ui ui = {0};
  ui.audio = audio_new();
  if (ui.audio == NULL || !audio_open(ui.audio, argv[1])) {
    audio_free(ui.audio);
    return 1;
  }
  GtkApplication *app =
      gtk_application_new("org.lyroll.AudioTest", G_APPLICATION_NON_UNIQUE);
  g_signal_connect(app, "activate", G_CALLBACK(on_activate), &ui);
  char *args[] = {argv[0], NULL}; /* the path is ours, not GApplication's */
  const int status = g_application_run(G_APPLICATION(app), 1, args);
  g_object_unref(app);
  audio_free(ui.audio);
  return status;
}
