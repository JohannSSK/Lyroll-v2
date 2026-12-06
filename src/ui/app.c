#include "ui/app.h"

#include "audio/audio.h"
#include "db/db.h"
#include "qrcodegen.h"
#include "remote/viewer_server.h"
#include "library/library.h"
#include "timing/timing.h"
#include "settings/settings.h"
#include "ui/editor.h"
#include "ui/settings_dialog.h"
#include "ui/song_list.h"

#include <string.h>

struct App {
  GtkApplication *gtk_app; /* borrowed */
  GtkWidget *window;
  GtkWidget *split;
  /* "Library" or "Settings": the settings page is a real page in the window
   * rather than a pop-up, so it gets the whole width for its sections. */
  GtkWidget *stack;
  SongList *song_list;
  Editor *editor;

  Db *db;
  Library *library;
  Audio *audio;

  SettingsDialog *settings_dialog;
  LyrollSettings settings;
  GtkWidget *coroll_badge; /* shown while the open song is a CoRoll take */
  /* Find-a-line, as a page like Settings rather than a pop-up. */
  GtkWidget *find_box;
  GtkWidget *find_entry;
  GtkWidget *find_result;
  /* CoRoll report: what the finished take scored, line by line. */
  GtkWidget *report_box;
  GtkWidget *report_list;
  /* The keyboard cheat sheet, a page like the others. */
  GtkWidget *shortcuts_box;
  char *open_song_id;
  char *db_error;

  /* Lyric sharing with a phone viewer. NULL when not sharing. The window
   * shows the pairing code; closing it stops sharing. */
  ViewerServer *viewer;
  GtkWidget *viewer_window;
  GtkWidget *viewer_status;
  guint viewer_poll_id;
  uint8_t viewer_qr[qrcodegen_BUFFER_LEN_MAX];
};

static void show_settings_page(App *self, bool show);
static void app_viewer_stop(App *self);
static void app_show_report(App *self);
static void app_show_shortcuts(App *self);
static void app_prompt_replace_audio(App *self);
static void app_prompt_export_lrc(App *self);

/* A take just finished. Its timing is fresh in the user's mind, so this is
 * when the drift report is worth reading. */
static void on_take_done(void *user_data) { app_show_report(user_data); }

static void app_prompt_find_line(App *self);

/* One row per shortcut: the action, its accelerator, and what it does in
 * words. The accelerator is installed from this table and the cheat sheet is
 * built from it, so a new key cannot be undocumented and a documented key
 * cannot go missing. */
typedef struct {
  const char *action;
  const char *accel;
  const char *what;
} Shortcut;

static const Shortcut SHORTCUTS[] = {
    {"toggle-play", "<primary>space", "Play or pause"},
    {"save", "<primary>s", "Save the timing"},
    {"undo", "<primary>z", "Undo the last change"},
    {"redo", "<primary><shift>z", "Redo"},
    {"back", "<primary>Left", "Seek back one step"},
    {"forward", "<primary>Right", "Seek forward one step"},
    {"previous-line", "<primary>Page_Up", "Previous lyric line"},
    {"next-line", "<primary>Page_Down", "Next lyric line"},
    {"find-line", "<primary>f", "Find a line"},
    {"rate-slower", "<primary>Down", "Play slower"},
    {"rate-faster", "<primary>Up", "Play faster"},
    {"toggle-granularity", "<primary>g", "Highlight letters or words"},
    {"coroll", "<primary>l", "Start a CoRoll take"},
    {"coroll-restart", "<primary>r", "Restart the take"},
    {"loop-mark", "<primary>a", "Mark A, then B, to loop"},
    {"loop-line", "<primary><shift>a", "Loop the current line"},
    {"loop-clear", "<primary><alt>a", "Clear the loop"},
    {"replace-audio", "<primary><shift>o", "Replace the audio file"},
    {"import", "<primary>o", "Import a song"},
    {"remove", "<primary><shift>Delete", "Remove the song"},
    {"clear-letters", "<primary><shift>BackSpace", "Clear all letters"},
    {"export-lrc", "<primary><shift>e", "Export timing as .lrc"},
    {"toggle-view-mode", "F11", "Fullscreen lyric view"},
    {"toggle-viewer", "<primary><shift>v", "Share the song to the phone viewer"},
    {"shortcuts", "F1", "This list"},
    {"settings", "<primary>comma", "Settings"},
};

/* GTK's accelerator syntax is for machines. A person reading the sheet wants
 * "Ctrl+Shift+E". */
static char *accel_for_humans(const char *accel) {
  GString *out = g_string_new(NULL);
  const char *p = accel;
  while (*p != '\0') {
    if (*p == '<') {
      const char *close = strchr(p, '>');
      if (close == NULL) {
        g_string_append_c(out, *p++);
        continue;
      }
      char *token = g_strndup(p + 1, (gsize)(close - p - 1));
      const char *word = token;
      if (strcmp(token, "primary") == 0 || strcmp(token, "control") == 0) {
        word = "Ctrl";
      } else if (strcmp(token, "shift") == 0) {
        word = "Shift";
      } else if (strcmp(token, "alt") == 0) {
        word = "Alt";
      }
      g_string_append(out, word);
      g_string_append_c(out, '+');
      g_free(token);
      p = close + 1;
      continue;
    }
    /* Key names are GTK's; these are the ones that do not read as themselves. */
    struct {
      const char *gtk;
      const char *shown;
    } const KEYS[] = {{"space", "Space"},          {"comma", ","},
                      {"period", "."},             {"Delete", "Delete"},
                      {"BackSpace", "Backspace"},  {"Page_Down", "Page Down"},
                      {"Page_Up", "Page Up"},      {"parenleft", "["},
                      {"parenright", "]"}};
    bool matched = false;
    for (size_t k = 0; k < G_N_ELEMENTS(KEYS); k++) {
      const size_t n = strlen(KEYS[k].gtk);
      if (strncmp(p, KEYS[k].gtk, n) == 0) {
        g_string_append(out, KEYS[k].shown);
        p += n;
        matched = true;
        break;
      }
    }
    if (!matched) {
      g_string_append_c(out, *p++);
    }
  }
  return g_string_free(out, FALSE);
}

static void app_set_view_mode(App *self, bool view_mode) {
  if (view_mode && !editor_has_song(self->editor)) {
    return;
  }
  if (editor_is_view_mode(self->editor) == view_mode) {
    return;
  }

  editor_set_view_mode(self->editor, view_mode);
  gtk_widget_set_visible(song_list_widget(self->song_list), !view_mode);
  GtkWidget *titlebar = gtk_window_get_titlebar(GTK_WINDOW(self->window));
  if (titlebar != NULL) {
    gtk_widget_set_visible(titlebar, !view_mode);
  }
  if (view_mode) {
    gtk_window_fullscreen(GTK_WINDOW(self->window));
  } else {
    gtk_window_unfullscreen(GTK_WINDOW(self->window));
  }
}

Editor *app_editor(App *self) {
  g_return_val_if_fail(self != NULL, NULL);
  return self->editor;
}

/* ---- library --------------------------------------------------------- */

void app_refresh_library(App *self) {
  SongRecord *songs = NULL;
  size_t count = 0;
  if (!db_list_songs(self->db, &songs, &count)) {
    song_list_set_songs(self->song_list, NULL, 0, NULL);
    song_list_set_placeholder(self->song_list,
                              "The database could not be read.");
    return;
  }
  song_list_set_songs(self->song_list, songs, count, self->open_song_id);
  if (count == 0) {
    song_list_set_placeholder(
        self->song_list,
        "No songs yet.\nUse Import… to add an mp3 from your computer.");
  }
  song_records_free(songs, count);
}

/* ---- opening a song -------------------------------------------------- */

void app_open_song(App *self, const char *song_id) {
  if (song_id == NULL) {
    return;
  }
  if (self->open_song_id != NULL && strcmp(self->open_song_id, song_id) == 0) {
    return;
  }
  app_set_view_mode(self, false);
  /* Persist the previous song before letting go of it. */
  if (editor_has_song(self->editor)) {
    (void)editor_save(self->editor);
  }

  SongRecord song = {0};
  const DbStatus status = db_get_song(self->db, song_id, &song);
  if (status != DB_OK) {
    song_record_clear(&song);
    return;
  }
  const bool opened = editor_open_song(self->editor, &song);
  g_free(self->open_song_id);
  self->open_song_id = g_strdup(song_id);
  song_record_clear(&song);

  song_list_select(self->song_list, song_id);
  if (self->coroll_badge != NULL) {
    gtk_widget_set_visible(self->coroll_badge,
                           editor_is_coroll(self->editor));
  }
  if (!opened) {
    /* The editor already explained why; keep the selection so the user can
     * see which song failed. */
    return;
  }
}

/* ---- replacing the audio --------------------------------------------- */

/* An audio replacement waiting for the user to confirm it. The path and song
 * id are captured now because the user can change selection meanwhile. */
typedef struct PendingReplace {
  App *app;
  char *path;
  char *song_id;
} PendingReplace;

static void pending_replace_free(PendingReplace *rep) {
  if (rep == NULL) {
    return;
  }
  g_free(rep->path);
  g_free(rep->song_id);
  g_free(rep);
}

/* Do the swap and reopen the song so the new audio is what plays. */
static void do_replace(PendingReplace *rep) {
  App *self = rep->app;
  GError *error = NULL;
  if (!library_replace_audio(self->library, rep->song_id, rep->path, &error)) {
    GtkAlertDialog *alert = gtk_alert_dialog_new(
        "The audio could not be replaced: %s",
        error != NULL ? error->message : "unknown error");
    gtk_alert_dialog_show(alert, GTK_WINDOW(self->window));
    g_object_unref(alert);
    g_clear_error(&error);
    pending_replace_free(rep);
    return;
  }

  /* Reopen: the player may hold the old file open, and the old inode is gone
   * now that the file was renamed over. */
  char *id = g_strdup(rep->song_id);
  app_refresh_library(self);
  app_open_song(self, id);
  g_free(id);
  pending_replace_free(rep);
}

static void on_replace_confirmed(GObject *source, GAsyncResult *result,
                                 gpointer user_data) {
  PendingReplace *rep = user_data;
  GError *error = NULL;
  const int choice =
      gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, &error);
  g_clear_error(&error);
  if (choice != 1) {
    pending_replace_free(rep);
    return;
  }
  do_replace(rep);
}

static void on_replace_audio_complete(GObject *source, GAsyncResult *result,
                                      gpointer user_data) {
  App *self = user_data;
  GError *error = NULL;
  GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result,
                                            &error);
  if (file == NULL) {
    g_clear_error(&error); /* cancelled */
    return;
  }
  char *path = g_file_get_path(file);
  g_object_unref(file);
  if (path == NULL) {
    return;
  }
  if (!editor_has_song(self->editor)) {
    g_free(path);
    return;
  }
  PendingReplace *rep = g_new0(PendingReplace, 1);
  rep->app = self;
  rep->path = path;
  rep->song_id = g_strdup(editor_song_id(self->editor));
  do_replace(rep);
}

/* ---- import / remove ------------------------------------------------- */

static void on_import_complete(GObject *source, GAsyncResult *result,
                               gpointer user_data) {
  App *self = user_data;
  GError *error = NULL;
  GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result,
                                            &error);
  if (file == NULL) {
    if (error != NULL && !g_error_matches(error, GTK_DIALOG_ERROR,
                                          GTK_DIALOG_ERROR_DISMISSED) &&
        !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
      GtkAlertDialog *alert = gtk_alert_dialog_new(
          "The file chooser failed: %s", error->message);
      gtk_alert_dialog_show(alert, GTK_WINDOW(self->window));
      g_object_unref(alert);
    }
    g_clear_error(&error);
    return;
  }

  char *path = g_file_get_path(file);
  g_object_unref(file);
  if (path == NULL) {
    return;
  }

  /* Already imported from this file? Offering to replace beats silently
   * making a second entry the user cannot tell apart. */
  char *existing = NULL;
  const bool duplicate =
      library_find_by_original_path(self->library, path, &existing) &&
      existing != NULL;
  if (duplicate) {
    PendingReplace *rep = g_new0(PendingReplace, 1);
    rep->app = self;
    rep->path = path; /* ownership moves to the prompt */
    rep->song_id = existing;

    GtkAlertDialog *alert = gtk_alert_dialog_new(
        "This file is already in the library. Replacing keeps the song's "
        "name and its timing, and swaps only the audio.");
    const char *buttons[] = {"Cancel", "Replace audio", NULL};
    gtk_alert_dialog_set_buttons(alert, buttons);
    gtk_alert_dialog_set_cancel_button(alert, 0);
    gtk_alert_dialog_set_default_button(alert, 1);
    gtk_alert_dialog_choose(alert, GTK_WINDOW(self->window), NULL,
                            on_replace_confirmed, rep);
    g_object_unref(alert);
    return;
  }
  g_free(existing);

  GError *import_error = NULL;
  char *id = library_import(self->library, path, &import_error);
  g_free(path);
  if (id == NULL) {
    GtkAlertDialog *alert =
        gtk_alert_dialog_new("Import failed: %s",
                             import_error != NULL ? import_error->message
                                                  : "unknown error");
    gtk_alert_dialog_show(alert, GTK_WINDOW(self->window));
    g_object_unref(alert);
    g_clear_error(&import_error);
    return;
  }
  app_refresh_library(self);
  app_open_song(self, id);
  g_free(id);
}

static void on_import_requested(void *user_data) {
  App *self = user_data;
  GtkFileDialog *dialog = gtk_file_dialog_new();
  gtk_file_dialog_set_title(dialog, "Import an mp3");
  GtkFileFilter *filter = gtk_file_filter_new();
  gtk_file_filter_set_name(filter, "Audio files");
  gtk_file_filter_add_mime_type(filter, "audio/mpeg");
  gtk_file_filter_add_pattern(filter, "*.mp3");
  GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
  g_list_store_append(filters, filter);
  gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
  gtk_file_dialog_set_default_filter(dialog, filter);
  gtk_file_dialog_open(dialog, GTK_WINDOW(self->window), NULL,
                       on_import_complete, self);
  g_object_unref(filters);
  g_object_unref(filter);
  g_object_unref(dialog);
}

/* ---- CoRoll: importing an .lrc --------------------------------------- */

/* The song whose text is about to be replaced, held across the async confirm
 * and file dialogs. The user can switch songs while a dialog is open, so the
 * target is captured when the action starts and never read from App state. */
typedef struct {
  App *app; /* borrowed; the dialogs are cancelled before the app goes away */
  char *song_id;
} CorollImport;

static void coroll_import_free(CorollImport *imp) {
  if (imp == NULL) {
    return;
  }
  g_free(imp->song_id);
  g_free(imp);
}

static void on_lrc_chosen(GObject *source, GAsyncResult *result,
                          gpointer user_data) {
  CorollImport *imp = user_data;
  App *self = imp->app;
  GError *error = NULL;
  GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result,
                                            &error);
  if (file == NULL) {
    g_clear_error(&error);
    coroll_import_free(imp);
    return;
  }
  char *path = g_file_get_path(file);
  g_object_unref(file);

  bool ok = false;
  if (path != NULL) {
    /* The take belongs to the song the user picked, even if they have moved
     * on. Open it first so the editor has the right buffer and audio. */
    if (imp->song_id != NULL &&
        (self->open_song_id == NULL ||
         strcmp(self->open_song_id, imp->song_id) != 0)) {
      app_open_song(self, imp->song_id);
    }
    ok = editor_coroll_load(self->editor, path);
  }
  g_free(path);
  if (ok) {
    if (self->coroll_badge != NULL) {
      gtk_widget_set_visible(self->coroll_badge, TRUE);
    }
    /* The file chooser had focus and closing it leaves focus nowhere useful;
     * a take that starts without keys reaching the editor is useless. */
    editor_focus_text(self->editor);
  }

  if (!ok) {
    /* Say why: a chooser that returns a path the sandbox cannot read is the
     * difference between "this file is bad" and "this file is unreachable". */
    const char *why = editor_last_error(self->editor);
    char *msg = (why != NULL && why[0] != '\0')
                    ? g_strdup(why)
                    : g_strdup("That file could not be used as the lyrics for "
                               "this song.");
    GtkAlertDialog *alert = gtk_alert_dialog_new("%s", msg);
    gtk_alert_dialog_show(alert, GTK_WINDOW(self->window));
    g_object_unref(alert);
    g_free(msg);
  }
  coroll_import_free(imp);
}

static void choose_lrc_file(CorollImport *imp) {
  App *self = imp->app;
  GtkFileDialog *dialog = gtk_file_dialog_new();
  gtk_file_dialog_set_title(dialog, "Choose the .lrc for CoRoll");
  GtkFileFilter *filter = gtk_file_filter_new();
  gtk_file_filter_set_name(filter, "LRC lyrics");
  gtk_file_filter_add_pattern(filter, "*.lrc");
  gtk_file_filter_add_pattern(filter, "*.LRC");
  gtk_file_filter_add_mime_type(filter, "text/plain");
  GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
  g_list_store_append(filters, filter);
  gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
  gtk_file_dialog_set_default_filter(dialog, filter);
  gtk_file_dialog_open(dialog, GTK_WINDOW(self->window), NULL,
                       on_lrc_chosen, imp);
  g_object_unref(filters);
  g_object_unref(filter);
  g_object_unref(dialog);
}

static void on_lrc_replace_confirmed(GObject *source, GAsyncResult *result,
                                     gpointer user_data) {
  CorollImport *imp = user_data;
  GError *error = NULL;
  const int choice =
      gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, &error);
  g_clear_error(&error);
  if (choice != 1) {
    coroll_import_free(imp);
    return;
  }
  choose_lrc_file(imp);
}

/* Start a CoRoll take on the open song. The .lrc replaces its letters, so the
 * user confirms first unless the song is empty. */
static void on_coroll_import_requested(App *self) {
  if (!editor_has_song(self->editor)) {
    GtkAlertDialog *alert = gtk_alert_dialog_new(
        "Open a song first, then import its .lrc to perform it in CoRoll.");
    gtk_alert_dialog_show(alert, GTK_WINDOW(self->window));
    g_object_unref(alert);
    return;
  }

  CorollImport *imp = g_new0(CorollImport, 1);
  imp->app = self;
  imp->song_id = g_strdup(editor_song_id(self->editor));

  const LyricBuffer *lb = editor_buffer(self->editor);
  if (lb == NULL || lb->len == 0) {
    /* Nothing to lose: skip the confirmation. */
    choose_lrc_file(imp);
    return;
  }

  GtkAlertDialog *alert = gtk_alert_dialog_new(
      "CoRoll replaces this song's current lyrics with the text of an .lrc. "
      "You will then perform only the timing: every key places the next "
      "character; plain Left undoes one, plain Right types one, Alt+Left "
      "undoes a word, and Alt+Right completes a word.");
  const char *buttons[] = {"Cancel", "Choose .lrc…", NULL};
  gtk_alert_dialog_set_buttons(alert, buttons);
  gtk_alert_dialog_set_cancel_button(alert, 0);
  gtk_alert_dialog_set_default_button(alert, 1);
  gtk_alert_dialog_choose(alert, GTK_WINDOW(self->window), NULL,
                          on_lrc_replace_confirmed, imp);
  g_object_unref(alert);
}

static void on_coroll_restart_requested(App *self) {
  if (!editor_coroll_active(self->editor)) {
    return;
  }
  editor_coroll_restart(self->editor);
  editor_focus_text(self->editor);
}

static void on_coroll_exit_requested(App *self) {
  if (!editor_is_coroll(self->editor)) {
    return;
  }
  editor_coroll_exit(self->editor);
}

static void on_remove_confirmed(GObject *source, GAsyncResult *result,
                                gpointer user_data) {
  App *self = user_data;
  GError *error = NULL;
  const int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source),
                                                    result, &error);
  const char *song_id = g_object_get_data(source, "song-id");
  if (choice == 1 && song_id != NULL) {
    GError *remove_error = NULL;
    if (!library_remove(self->library, song_id, &remove_error)) {
      GtkAlertDialog *alert =
          gtk_alert_dialog_new("Remove failed: %s",
                               remove_error != NULL ? remove_error->message
                                                    : "unknown error");
      gtk_alert_dialog_show(alert, GTK_WINDOW(self->window));
      g_object_unref(alert);
      g_clear_error(&remove_error);
      return;
    }
    if (self->open_song_id != NULL &&
        strcmp(self->open_song_id, song_id) == 0) {
      app_set_view_mode(self, false);
      editor_close_song(self->editor);
      g_clear_pointer(&self->open_song_id, g_free);
    }
    app_refresh_library(self);
  }
  g_clear_error(&error);
}

static void on_remove_requested(void *user_data, const char *song_id) {
  App *self = user_data;
  SongRecord song = {0};
  if (db_get_song(self->db, song_id, &song) != DB_OK) {
    song_record_clear(&song);
    return;
  }
  const char *title = song.title != NULL ? song.title : "this song";
  GtkAlertDialog *alert =
      gtk_alert_dialog_new("Remove “%s” and its lyrics?", title);
  const char *buttons[] = {"Cancel", "Remove", NULL};
  gtk_alert_dialog_set_buttons(alert, buttons);
  gtk_alert_dialog_set_cancel_button(alert, 0);
  gtk_alert_dialog_set_default_button(alert, 0);
  g_object_set_data_full(G_OBJECT(alert), "song-id", g_strdup(song_id), g_free);
  gtk_alert_dialog_choose(alert, GTK_WINDOW(self->window), NULL,
                          on_remove_confirmed, self);
  g_object_unref(alert);
  song_record_clear(&song);
}

static void on_song_selected(void *user_data, const char *song_id) {
  app_open_song(user_data, song_id);
}

/* ---- save ------------------------------------------------------------ */

static void on_editor_dirty(void *user_data) {
  App *self = user_data;
  if (editor_has_song(self->editor)) {
    (void)editor_save(self->editor); /* autosave on every change */
  }
}

/* ---- settings -------------------------------------------------------- */

/* Push the stored settings into every pane. Safe before a song is open: the
 * editor remembers the values for the next one. */
static void apply_settings(App *self) {
  editor_apply_settings(self->editor, &self->settings);
  if (self->split != NULL) {
    gtk_paned_set_position(GTK_PANED(self->split), self->settings.sidebar_width);
  }
}

/* ---- keyboard cheat sheet -------------------------------------------- */

/* Lists every shortcut from the same table the accelerators come from. A
 * grid, because two columns of text side by side are far easier to scan than
 * a sentence per line. */
static void app_show_shortcuts(App *self) {
  if (self->stack == NULL) {
    return;
  }
  if (self->shortcuts_box == NULL) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_widget_set_margin_top(box, 16);
    gtk_widget_set_margin_bottom(box, 16);
    gtk_widget_set_valign(box, GTK_ALIGN_START);

    GtkWidget *title = gtk_label_new("Keyboard shortcuts");
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(box), title);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 24);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    for (size_t i = 0; i < G_N_ELEMENTS(SHORTCUTS); i++) {
      char *keys = accel_for_humans(SHORTCUTS[i].accel);
      GtkWidget *key_label = gtk_label_new(keys);
      gtk_widget_add_css_class(key_label, "monospace");
      gtk_label_set_xalign(GTK_LABEL(key_label), 1.0f);
      gtk_widget_set_halign(key_label, GTK_ALIGN_END);
      gtk_grid_attach(GTK_GRID(grid), key_label, 0, (int)i, 1, 1);

      GtkWidget *what = gtk_label_new(SHORTCUTS[i].what);
      gtk_label_set_xalign(GTK_LABEL(what), 0.0f);
      gtk_widget_set_halign(what, GTK_ALIGN_START);
      gtk_grid_attach(GTK_GRID(grid), what, 1, (int)i, 1, 1);
      g_free(keys);
    }
    gtk_box_append(GTK_BOX(box), grid);

    /* Not in the table: these actions take a number, which an accelerator
     * table cannot express in one row. */
    GtkWidget *extra = gtk_label_new(
        "[ and ] nudge the letter at the playhead 10 ms earlier or later. "
        "Ctrl+[ shifts the whole rest of the take.");
    gtk_widget_add_css_class(extra, "dim-label");
    gtk_label_set_wrap(GTK_LABEL(extra), TRUE);
    gtk_label_set_xalign(GTK_LABEL(extra), 0.0f);
    gtk_widget_set_margin_top(extra, 8);
    gtk_box_append(GTK_BOX(box), extra);

    GtkWidget *close = gtk_button_new_with_label("Close");
    gtk_widget_set_halign(close, GTK_ALIGN_START);
    gtk_widget_set_margin_top(close, 8);
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(show_settings_page),
                             self);
    gtk_box_append(GTK_BOX(box), close);

    self->shortcuts_box = box;
    gtk_stack_add_named(GTK_STACK(self->stack), box, "shortcuts");
  }
  gtk_stack_set_visible_child_name(GTK_STACK(self->stack), "shortcuts");
}

/* ---- CoRoll report --------------------------------------------------- */

/* Show how the finished take scored. Called right after a take completes, so
 * the user sees which lines ran late while the performance is fresh. */
static void app_show_report(App *self) {
  if (self->stack == NULL || !editor_has_song(self->editor)) {
    return;
  }
  CoRollReport report;
  if (!editor_coroll_report(self->editor, &report)) {
    return;
  }

  if (self->report_box == NULL) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_valign(box, GTK_ALIGN_START);

    GtkWidget *title = gtk_label_new("How the take went");
    gtk_widget_add_css_class(title, "title-3");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(box), title);

    self->report_list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_append(GTK_BOX(box), self->report_list);

    GtkWidget *close = gtk_button_new_with_label("Back");
    gtk_widget_set_halign(close, GTK_ALIGN_START);
    gtk_widget_set_margin_top(close, 8);
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(show_settings_page),
                             self);
    gtk_box_append(GTK_BOX(box), close);

    gtk_stack_add_named(GTK_STACK(self->stack), box, "report");
    self->report_box = box;
  }

  /* Rebuild the contents every time: the previous take's lines must not
   * linger under this one's heading. */
  GtkWidget *child = gtk_widget_get_first_child(self->report_list);
  while (child != NULL) {
    GtkWidget *next = gtk_widget_get_next_sibling(child);
    gtk_box_remove(GTK_BOX(self->report_list), child);
    child = next;
  }

  char *headline = g_strdup_printf(
      "Typically %lld ms out%s", (long long)report.mean_abs_drift_ms,
      report.worst_line != (size_t)-1 ? "" : " (nothing typed)");
  GtkWidget *lead = gtk_label_new(headline);
  gtk_widget_add_css_class(lead, "heading");
  gtk_widget_set_halign(lead, GTK_ALIGN_START);
  gtk_box_append(GTK_BOX(self->report_list), lead);
  g_free(headline);

  /* Only the lines that were actually performed: a report full of "not typed"
   * for a take the user stopped halfway helps nobody. */
  size_t shown = 0;
  for (size_t i = 0; i < report.count; i++) {
    char *text = NULL;
    if (!editor_coroll_report_line(self->editor, &report, i, &text)) {
      continue;
    }
    if (!report.lines[i].typed) {
      g_free(text);
      continue;
    }
    GtkWidget *row = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(row), 0.0f);
    gtk_widget_add_css_class(row, "monospace");
    gtk_box_append(GTK_BOX(self->report_list), row);
    g_free(text);
    shown++;
  }
  if (shown == 0) {
    GtkWidget *none = gtk_label_new("No line was timed: nothing to report.");
    gtk_widget_add_css_class(none, "dim-label");
    gtk_widget_set_halign(none, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(self->report_list), none);
  }

  coroll_report_free(&report);
  gtk_stack_set_visible_child_name(GTK_STACK(self->stack), "report");
}

static void on_report_action(GSimpleAction *action, GVariant *param,
                            gpointer user_data) {
  (void)action;
  (void)param;
  app_show_report((App *)user_data);
}

/* ---- find a line ------------------------------------------------------ */

/* The find page is built once and reused, like the settings page. It lists
 * the matching line and a count, and Enter jumps the audio there. */
static void on_find_changed(GtkEditable *editable, gpointer user_data) {
  App *self = user_data;
  const char *query = gtk_editable_get_text(editable);
  const size_t total = editor_line_count(self->editor);
  if (query == NULL || query[0] == '\0') {
    gtk_label_set_text(GTK_LABEL(self->find_result),
                       total > 0 ? "Type to find a line." : "No song open.");
    return;
  }
  const size_t found = editor_find_line(self->editor, query);
  if (found == (size_t)-1) {
    gtk_label_set_text(GTK_LABEL(self->find_result), "No line matches.");
    return;
  }
  char *msg = g_strdup_printf("Line %zu of %zu · Enter to jump there",
                              found + 1, total);
  gtk_label_set_text(GTK_LABEL(self->find_result), msg);
  g_free(msg);
}

static void on_find_activate(GtkEntry *entry, gpointer user_data) {
  (void)entry;
  App *self = user_data;
  const char *query = gtk_editable_get_text(GTK_EDITABLE(self->find_entry));
  if (query == NULL || query[0] == '\0') {
    return;
  }
  const size_t found = editor_find_line(self->editor, query);
  if (found == (size_t)-1) {
    return;
  }
  editor_seek_to_line(self->editor, found);
  show_settings_page(self, false);
  gtk_editable_set_text(GTK_EDITABLE(self->find_entry), "");
}

static void on_find_close(void *user_data) {
  show_settings_page((App *)user_data, false);
}

static void app_prompt_find_line(App *self) {
  if (self->stack == NULL) {
    return;
  }
  if (self->find_box == NULL) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_valign(box, GTK_ALIGN_START);

    GtkWidget *title = gtk_label_new("Find a line");
    gtk_widget_add_css_class(title, "title-3");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(box), title);

    self->find_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(self->find_entry),
                                   "Words from the line");
    gtk_box_append(GTK_BOX(box), self->find_entry);

    self->find_result = gtk_label_new("Type to find a line.");
    gtk_widget_set_halign(self->find_result, GTK_ALIGN_START);
    gtk_widget_add_css_class(self->find_result, "dim-label");
    gtk_box_append(GTK_BOX(box), self->find_result);

    GtkWidget *close = gtk_button_new_with_label("Close");
    gtk_widget_set_halign(close, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(box), close);

    g_signal_connect(self->find_entry, "changed", G_CALLBACK(on_find_changed),
                     self);
    g_signal_connect(self->find_entry, "activate",
                     G_CALLBACK(on_find_activate), self);
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(on_find_close), self);

    gtk_stack_add_named(GTK_STACK(self->stack), box, "find");
    self->find_box = box;
  }
  /* Recompute against whatever is open now; the page may be stale after a
   * song change. */
  on_find_changed(GTK_EDITABLE(self->find_entry), self);
  gtk_stack_set_visible_child_name(GTK_STACK(self->stack), "find");
  gtk_widget_grab_focus(self->find_entry);
}

static void show_settings_page(App *self, bool show) {
  if (self->stack == NULL) {
    return;
  }
  gtk_stack_set_visible_child_name(
      GTK_STACK(self->stack), show ? "settings" : "library");
}

/* Leaving the page without applying throws the edits away. */
static void on_settings_cancel(void *user_data) {
  App *self = user_data;
  if (self->settings_dialog != NULL) {
    settings_dialog_set_values(self->settings_dialog, &self->settings);
  }
  show_settings_page(self, false);
}

static void on_settings_apply(void *user_data, const LyrollSettings *values) {
  App *self = user_data;

  const LyrollSettings previous = self->settings;
  self->settings = *values;
  apply_settings(self);
  if (!db_save_settings(self->db, &self->settings)) {
    /* Put the panes back the way they were so what the user sees matches
     * what is stored. The page stays open and says why. */
    self->settings = previous;
    apply_settings(self);
    settings_dialog_set_error(self->settings_dialog,
                              "The settings could not be saved.");
    return;
  }
  /* Turning the phone viewer off stops a share that is already running. */
  if (previous.phone_viewer && !self->settings.phone_viewer &&
      self->viewer != NULL) {
    app_viewer_stop(self);
  }
  show_settings_page(self, false);
}

static void on_settings_requested(App *self) {
  if (self->settings_dialog == NULL) {
    /* Embedded from the start: the page is a child of the main window, so the
     * lyrics' sizes can be judged in the window they apply to. */
    self->settings_dialog = settings_dialog_new(&self->settings);
    settings_dialog_set_apply_callback(self->settings_dialog, on_settings_apply,
                                       self);
    settings_dialog_set_cancel_callback(self->settings_dialog, on_settings_cancel,
                                        self);
    GtkWidget *body = settings_dialog_body(self->settings_dialog);
    if (body != NULL) {
      GtkWidget *padding = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
      gtk_widget_set_margin_start(padding, 6);
      gtk_widget_set_margin_end(padding, 6);
      gtk_box_append(GTK_BOX(padding), body);
      gtk_stack_add_named(GTK_STACK(self->stack), padding, "settings");
    }
  }
  settings_dialog_set_values(self->settings_dialog, &self->settings);
  show_settings_page(self, true);
}

static void load_settings(App *self) {
  self->settings = settings_defaults();
  if (self->db == NULL) {
    return;
  }
  LyrollSettings stored;
  if (!db_load_settings(self->db, &stored)) {
    return;
  }
  /* db_load_settings clamps; write back when the file disagreed so the
   * repaired values are what the next start reads. */
  if (settings_clamp(&stored)) {
    (void)db_save_settings(self->db, &stored);
  }
  self->settings = stored;
}

/* ---- window ---------------------------------------------------------- */

static gboolean on_window_key_pressed(GtkEventControllerKey *controller,
                                      guint keyval, guint keycode,
                                      GdkModifierType state,
                                      gpointer user_data) {
  (void)controller;
  (void)keycode;
  (void)state;
  App *self = user_data;
  if (keyval == GDK_KEY_Escape && editor_is_view_mode(self->editor)) {
    app_set_view_mode(self, false);
    return GDK_EVENT_STOP;
  }
  /* Escape leaves the settings page without applying, like Cancel. */
  if (keyval == GDK_KEY_Escape && self->settings_dialog != NULL &&
      gtk_stack_get_visible_child_name(GTK_STACK(self->stack)) != NULL &&
      g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(self->stack)),
                "settings") == 0) {
    on_settings_cancel(self);
    return GDK_EVENT_STOP;
  }
  return GDK_EVENT_PROPAGATE;
}

static gboolean on_close_requested(GtkWindow *window, gpointer user_data) {
  (void)window;
  App *self = user_data;
  if (editor_has_song(self->editor)) {
    (void)editor_save(self->editor);
  }
  return FALSE; /* let the default handler destroy the window */
}

/* ---- lyric sharing ---------------------------------------------------- */

/* The phone connects to this port on the computer's Wi-Fi address. Fixed so a
 * saved pairing keeps working; a clash shows an error rather than a new port. */
#define VIEWER_PORT 47600

static void show_viewer_error(App *self, const char *message) {
  GtkAlertDialog *alert = gtk_alert_dialog_new("%s", message);
  gtk_alert_dialog_show(alert, GTK_WINDOW(self->window));
  g_object_unref(alert);
}

/* Paints the pairing code: black modules on white, with the usual quiet zone. */
static void draw_viewer_qr(GtkDrawingArea *area, cairo_t *cr, int width,
                           int height, gpointer user_data) {
  (void)area;
  const uint8_t *qr = user_data;
  cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
  cairo_paint(cr);
  const int size = qrcodegen_getSize(qr);
  const int quiet = 4;
  const double cell = (double)MIN(width, height) / (size + 2 * quiet);
  cairo_set_source_rgb(cr, 0.0, 0.0, 0.0);
  for (int y = 0; y < size; y++) {
    for (int x = 0; x < size; x++) {
      if (qrcodegen_getModule(qr, x, y)) {
        cairo_rectangle(cr, (quiet + x) * cell, (quiet + y) * cell, cell, cell);
      }
    }
  }
  cairo_fill(cr);
}

static gboolean on_viewer_poll(gpointer user_data) {
  App *self = user_data;
  if (self->viewer != NULL && self->viewer_status != NULL) {
    gtk_label_set_text(
        GTK_LABEL(self->viewer_status),
        viewer_server_has_viewer(self->viewer)
            ? "Connected. The phone is showing the lyrics."
            : "Waiting for the phone. Scan the code in Lyroll Viewer.");
  }
  return G_SOURCE_CONTINUE;
}

static void on_viewer_stop_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  app_viewer_stop(user_data);
}

static void on_viewer_window_destroy(GtkWidget *window, gpointer user_data) {
  (void)window;
  App *self = user_data;
  self->viewer_window = NULL;
  self->viewer_status = NULL;
  if (self->viewer_poll_id != 0) {
    g_source_remove(self->viewer_poll_id);
    self->viewer_poll_id = 0;
  }
  /* Closing the window stops sharing. A no-op if the stop button got here
   * first. */
  app_viewer_stop(self);
}

static void show_viewer_window(App *self, const char *url) {
  GtkWidget *win = gtk_window_new();
  gtk_window_set_title(GTK_WINDOW(win), "Show the lyrics on a phone");
  gtk_window_set_transient_for(GTK_WINDOW(win), GTK_WINDOW(self->window));
  gtk_window_set_default_size(GTK_WINDOW(win), 420, 620);

  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_set_margin_top(box, 16);
  gtk_widget_set_margin_bottom(box, 16);
  gtk_widget_set_margin_start(box, 16);
  gtk_widget_set_margin_end(box, 16);

  GtkWidget *code = gtk_drawing_area_new();
  gtk_widget_set_size_request(code, 320, 320);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(code), draw_viewer_qr,
                                 self->viewer_qr, NULL);
  gtk_box_append(GTK_BOX(box), code);

  GtkWidget *hint = gtk_label_new(
      "Open Lyroll Viewer on the phone and scan this code. The phone and this "
      "computer must be on the same Wi-Fi.");
  gtk_label_set_wrap(GTK_LABEL(hint), TRUE);
  gtk_box_append(GTK_BOX(box), hint);

  /* The protocol is not encrypted (see docs/PROTOCOL.md). Say so where the
   * code is shown, since the lyrics and the token cross the network in clear. */
  GtkWidget *warning = gtk_label_new(
      "Sharing is not encrypted. Anyone on this network can read the lyrics "
      "and the code. Share only on a network you trust, such as your home "
      "Wi-Fi, not a public one.");
  gtk_label_set_wrap(GTK_LABEL(warning), TRUE);
  gtk_label_set_xalign(GTK_LABEL(warning), 0.0f);
  gtk_widget_add_css_class(warning, "warning");
  gtk_box_append(GTK_BOX(box), warning);

  GtkWidget *link = gtk_label_new(url);
  gtk_label_set_selectable(GTK_LABEL(link), TRUE);
  gtk_label_set_wrap(GTK_LABEL(link), TRUE);
  gtk_box_append(GTK_BOX(box), link);

  self->viewer_status = gtk_label_new("Waiting for the phone.");
  gtk_box_append(GTK_BOX(box), self->viewer_status);

  GtkWidget *stop = gtk_button_new_with_label("Stop sharing");
  g_signal_connect(stop, "clicked", G_CALLBACK(on_viewer_stop_clicked), self);
  gtk_box_append(GTK_BOX(box), stop);

  gtk_window_set_child(GTK_WINDOW(win), box);
  g_signal_connect(win, "destroy", G_CALLBACK(on_viewer_window_destroy), self);
  self->viewer_window = win;
  self->viewer_poll_id = g_timeout_add(500, on_viewer_poll, self);
  gtk_window_present(GTK_WINDOW(win));
}

static void app_viewer_start(App *self) {
  char token[33];
  if (!viewer_make_token(token)) {
    show_viewer_error(self, "Could not make a pairing code.");
    return;
  }
  char host[64];
  if (!viewer_lan_address(host, sizeof host)) {
    show_viewer_error(self,
                      "No network address found. Connect to Wi-Fi and try "
                      "again.");
    return;
  }
  char err[128] = "";
  ViewerServer *server = viewer_server_start(VIEWER_PORT, token,
                                             g_get_host_name(), err,
                                             sizeof err);
  if (server == NULL) {
    show_viewer_error(self, err);
    return;
  }
  char url[256];
  uint8_t scratch[qrcodegen_BUFFER_LEN_MAX];
  if (!viewer_pair_url(url, sizeof url, host, viewer_server_port(server),
                       token) ||
      !qrcodegen_encodeText(url, scratch, self->viewer_qr,
                            qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN,
                            qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO,
                            true)) {
    viewer_server_stop(server);
    show_viewer_error(self, "Could not make the pairing code.");
    return;
  }
  self->viewer = server;
  editor_set_viewer(self->editor, server);
  show_viewer_window(self, url);
}

static void app_viewer_stop(App *self) {
  ViewerServer *server = self->viewer;
  if (server == NULL) {
    return;
  }
  /* Clear the borrowed pointers before the server goes away. */
  self->viewer = NULL;
  editor_set_viewer(self->editor, NULL);
  viewer_server_stop(server);
  if (self->viewer_window != NULL) {
    gtk_window_destroy(GTK_WINDOW(self->viewer_window));
  }
}

static void on_toggle_viewer_action(GSimpleAction *action, GVariant *param,
                                    gpointer user_data) {
  (void)action;
  (void)param;
  App *self = user_data;
  if (self->viewer != NULL) {
    app_viewer_stop(self);
    return;
  }
  /* Off by default. Sharing is opt-in, so the shortcut points at the setting
   * rather than opening a port. */
  if (!self->settings.phone_viewer) {
    show_viewer_error(self,
                      "The phone viewer is off. Turn it on under Settings, "
                      "in the Phone viewer section.");
    on_settings_requested(self);
    return;
  }
  app_viewer_start(self);
}

static void add_actions(App *self) {
  /* Installed from the one table, so the cheat sheet and the keys agree. */
  for (size_t i = 0; i < G_N_ELEMENTS(SHORTCUTS); i++) {
    const char *accels[] = {SHORTCUTS[i].accel, NULL};
    char *action = g_strdup_printf("win.%s", SHORTCUTS[i].action);
    gtk_application_set_accels_for_action(self->gtk_app, action, accels);
    g_free(action);
  }

  /* The bracket keys nudge a letter; a parameterised action needs its target
   * spelled out in the accelerator's action name, which the table cannot
   * express. */
  const char *earlier[] = {"bracketleft", NULL};
  const char *later[] = {"bracketright", NULL};
  gtk_application_set_accels_for_action(self->gtk_app, "win.nudge(-10)",
                                        earlier);
  gtk_application_set_accels_for_action(self->gtk_app, "win.nudge(10)", later);
  const char *shift[] = {"<primary>bracketleft", NULL};
  gtk_application_set_accels_for_action(self->gtk_app, "win.shift-from",
                                        shift);
}

static void on_save_action(GSimpleAction *action, GVariant *param,
                           gpointer user_data) {
  (void)action;
  (void)param;
  App *self = user_data;
  (void)editor_save(self->editor);
}

static void on_toggle_play_action(GSimpleAction *action, GVariant *param,
                                  gpointer user_data) {
  (void)action;
  (void)param;
  App *self = user_data;
  editor_toggle_play(self->editor);
}

static void on_slower_action(GSimpleAction *action, GVariant *param,
                             gpointer user_data) {
  (void)action;
  (void)param;
  editor_step_rate(((App *)user_data)->editor, -1);
}

static void on_faster_action(GSimpleAction *action, GVariant *param,
                             gpointer user_data) {
  (void)action;
  (void)param;
  editor_step_rate(((App *)user_data)->editor, +1);
}

static void on_back_action(GSimpleAction *action, GVariant *param,
                           gpointer user_data) {
  (void)action;
  (void)param;
  editor_seek_relative(((App *)user_data)->editor,
                       -editor_seek_step(((App *)user_data)->editor));
}

static void on_forward_action(GSimpleAction *action, GVariant *param,
                              gpointer user_data) {
  (void)action;
  (void)param;
  editor_seek_relative(((App *)user_data)->editor,
                       editor_seek_step(((App *)user_data)->editor));
}

static void on_import_action(GSimpleAction *action, GVariant *param,
                             gpointer user_data) {
  (void)action;
  (void)param;
  App *self = user_data;
  if (!editor_is_view_mode(self->editor)) {
    on_import_requested(self);
  }
}

static void on_remove_action(GSimpleAction *action, GVariant *param,
                             gpointer user_data) {
  (void)action;
  (void)param;
  App *self = user_data;
  if (editor_is_view_mode(self->editor)) {
    return;
  }
  const char *song_id = song_list_selected_id(self->song_list);
  if (song_id != NULL) {
    on_remove_requested(self, song_id);
  }
}

static void on_clear_letters_action(GSimpleAction *action, GVariant *param,
                                    gpointer user_data) {
  (void)action;
  (void)param;
  App *self = user_data;
  if (!editor_is_view_mode(self->editor)) {
    editor_clear_letters(self->editor);
  }
}

static void on_toggle_granularity_action(GSimpleAction *action, GVariant *param,
                                         gpointer user_data) {
  (void)action;
  (void)param;
  editor_toggle_granularity(((App *)user_data)->editor);
}

static void on_coroll_action(GSimpleAction *action, GVariant *param,
                             gpointer user_data) {
  (void)action;
  (void)param;
  on_coroll_import_requested(user_data);
}

static void on_coroll_restart_action(GSimpleAction *action, GVariant *param,
                                     gpointer user_data) {
  (void)action;
  (void)param;
  on_coroll_restart_requested(user_data);
}

static void on_coroll_exit_action(GSimpleAction *action, GVariant *param,
                                  gpointer user_data) {
  (void)action;
  (void)param;
  on_coroll_exit_requested(user_data);
}

static void on_settings_action(GSimpleAction *action, GVariant *param,
                               gpointer user_data) {
  (void)action;
  (void)param;
  on_settings_requested(user_data);
}

static void on_toggle_view_mode_action(GSimpleAction *action, GVariant *param,
                                       gpointer user_data) {
  (void)action;
  (void)param;
  App *self = user_data;
  app_set_view_mode(self, !editor_is_view_mode(self->editor));
}

static void on_export_lrc_chosen(GObject *source, GAsyncResult *result,
                                gpointer user_data) {
  App *self = user_data;
  GError *error = NULL;
  GFile *file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result,
                                            &error);
  if (file == NULL) {
    g_clear_error(&error); /* the user cancelled */
    return;
  }
  char *path = g_file_get_path(file);
  g_object_unref(file);
  if (path == NULL) {
    return;
  }
  /* A dialog that does not append it leaves "song" without the extension. */
  char *target = g_str_has_suffix(path, ".lrc") ? g_strdup(path)
                                                : g_strconcat(path, ".lrc", NULL);
  GError *write_error = NULL;
  if (!editor_export_lrc(self->editor, target, &write_error)) {
    char *msg = g_strdup_printf(
        "The .lrc could not be written:\n%s",
        write_error != NULL ? write_error->message : "unknown error");
    GtkAlertDialog *alert = gtk_alert_dialog_new("%s", msg);
    gtk_alert_dialog_show(alert, GTK_WINDOW(self->window));
    g_object_unref(alert);
    g_free(msg);
    g_clear_error(&write_error);
  }
  g_free(target);
  g_free(path);
}

/* Ask where to save the timing, then hand it to the editor. Shared by the
 * header button and the action so both open the same dialog. */
static void app_prompt_export_lrc(App *self) {
  if (!editor_has_song(self->editor)) {
    GtkAlertDialog *alert = gtk_alert_dialog_new(
        "Open a song first: its timing is what gets exported.");
    gtk_alert_dialog_show(alert, GTK_WINDOW(self->window));
    g_object_unref(alert);
    return;
  }

  GtkFileDialog *dialog = gtk_file_dialog_new();
  gtk_file_dialog_set_title(dialog, "Export timing as .lrc");
  gtk_file_dialog_set_accept_label(dialog, "Export");

  GtkFileFilter *filter = gtk_file_filter_new();
  gtk_file_filter_set_name(filter, "LRC lyrics");
  gtk_file_filter_add_pattern(filter, "*.lrc");
  gtk_file_filter_add_suffix(filter, "lrc");
  GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
  g_list_store_append(filters, filter);
  gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
  gtk_file_dialog_set_default_filter(dialog, filter);

  char *name = editor_suggested_lrc_name(self->editor);
  if (name != NULL) {
    GFile *folder = g_file_new_for_path(g_get_home_dir());
    gtk_file_dialog_set_initial_folder(dialog, folder);
    g_object_unref(folder);
    gtk_file_dialog_set_initial_name(dialog, name);
    g_free(name);
  }

  gtk_file_dialog_save(dialog, GTK_WINDOW(self->window), NULL,
                       on_export_lrc_chosen, self);
  g_object_unref(filters);
  g_object_unref(filter);
  g_object_unref(dialog);
}

static void on_export_lrc_action(GSimpleAction *action, GVariant *param,
                                 gpointer user_data) {
  (void)action;
  (void)param;
  app_prompt_export_lrc((App *)user_data);
}

static void on_undo_action(GSimpleAction *action, GVariant *param,
                           gpointer user_data) {
  (void)action;
  (void)param;
  editor_undo(((App *)user_data)->editor);
}

static void on_redo_action(GSimpleAction *action, GVariant *param,
                           gpointer user_data) {
  (void)action;
  (void)param;
  editor_redo(((App *)user_data)->editor);
}

static void on_next_line_action(GSimpleAction *action, GVariant *param,
                                gpointer user_data) {
  (void)action;
  (void)param;
  editor_seek_line_step(((App *)user_data)->editor, +1);
}

static void on_previous_line_action(GSimpleAction *action, GVariant *param,
                                    gpointer user_data) {
  (void)action;
  (void)param;
  editor_seek_line_step(((App *)user_data)->editor, -1);
}

static void on_find_line_action(GSimpleAction *action, GVariant *param,
                                gpointer user_data) {
  (void)action;
  (void)param;
  app_prompt_find_line((App *)user_data);
}

/* ---- loop, nudge, replace, shortcuts ---------------------------------- */

/* A then B, on one key. Works while playing, so the phrase can be heard
 * before B is chosen. */
static void on_loop_mark_action(GSimpleAction *action, GVariant *param,
                                gpointer user_data) {
  (void)action;
  (void)param;
  editor_loop_mark(((App *)user_data)->editor);
}

/* Loop the line the playhead is on, in one press. */
static void on_loop_line_action(GSimpleAction *action, GVariant *param,
                                gpointer user_data) {
  (void)action;
  (void)param;
  App *self = user_data;
  editor_loop_line(self->editor, editor_current_line(self->editor));
}

static void on_loop_clear_action(GSimpleAction *action, GVariant *param,
                                 gpointer user_data) {
  (void)action;
  (void)param;
  editor_loop_clear(((App *)user_data)->editor);
}

/* Bracket keys nudge the letter nearest the playhead: "[" moves it earlier,
 * "]" later. Reported in the status line so the user sees which letter moved
 * and to when, instead of guessing whether the key did anything. */
static void on_nudge_action(GSimpleAction *action, GVariant *param,
                            gpointer user_data) {
  (void)action;
  App *self = user_data;
  LyrollTimeMs delta = TIMING_NUDGE_MS;
  if (param != NULL && g_variant_is_of_type(param, G_VARIANT_TYPE_INT32)) {
    delta = (LyrollTimeMs)g_variant_get_int32(param);
  }
  const size_t index = editor_nudge_at_playhead(self->editor, delta);
  if (index == (size_t)-1) {
    editor_report_status(self->editor,
                         "No letter close enough to the playhead to nudge.");
    return;
  }
  uint32_t cp = 0;
  LyrollTimeMs at = 0;
  if (editor_letter_at(self->editor, index, &cp, &at)) {
    char *msg = g_strdup_printf("Nudged letter %zu to %lld ms", index + 1,
                                (long long)at);
    editor_report_status(self->editor, msg);
    g_free(msg);
  }
}

/* Shift everything from the playhead onward: the fix for a take that drifts
 * as a whole after one point. */
static void on_shift_from_action(GSimpleAction *action, GVariant *param,
                                 gpointer user_data) {
  (void)action;
  (void)param;
  App *self = user_data;
  const size_t from = timing_nearest_letter(editor_buffer(self->editor),
                                            editor_song_ms(self->editor), 400);
  if (from == (size_t)-1) {
    editor_report_status(self->editor,
                         "Put the playhead on the first letter to shift.");
    return;
  }
  if (editor_shift_timing_from(self->editor, from, -TIMING_NUDGE_MS)) {
    editor_report_status(self->editor,
                         "Shifted the rest of the take 10 ms earlier.");
  }
}

/* Ask for the replacement file, then swap it in. */
static void app_prompt_replace_audio(App *self) {
  if (!editor_has_song(self->editor)) {
    GtkAlertDialog *alert =
        gtk_alert_dialog_new("Open the song whose audio you want to replace.");
    gtk_alert_dialog_show(alert, GTK_WINDOW(self->window));
    g_object_unref(alert);
    return;
  }
  GtkFileDialog *dialog = gtk_file_dialog_new();
  gtk_file_dialog_set_title(dialog, "Replace this song's audio");
  GtkFileFilter *filter = gtk_file_filter_new();
  gtk_file_filter_set_name(filter, "Audio files");
  gtk_file_filter_add_pattern(filter, "*.mp3");
  gtk_file_filter_add_pattern(filter, "*.wav");
  gtk_file_filter_add_pattern(filter, "*.ogg");
  gtk_file_filter_add_pattern(filter, "*.flac");
  gtk_file_filter_add_mime_type(filter, "audio/*");
  GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
  g_list_store_append(filters, filter);
  gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
  gtk_file_dialog_set_default_filter(dialog, filter);
  gtk_file_dialog_open(dialog, GTK_WINDOW(self->window), NULL,
                       on_replace_audio_complete, self);
  g_object_unref(filters);
  g_object_unref(filter);
  g_object_unref(dialog);
}

static void on_replace_action(GSimpleAction *action, GVariant *param,
                              gpointer user_data) {
  (void)action;
  (void)param;
  app_prompt_replace_audio((App *)user_data);
}

static void on_shortcuts_action(GSimpleAction *action, GVariant *param,
                                gpointer user_data) {
  (void)action;
  (void)param;
  app_show_shortcuts((App *)user_data);
}

static void install_window_actions(App *self) {
  /* Designated initialisers keep -Wmissing-field-initializers quiet and make
   * the unused GActionEntry fields explicit. */
  const GActionEntry entries[] = {
      {.name = "save", .activate = on_save_action},
      {.name = "toggle-play", .activate = on_toggle_play_action},
      {.name = "rate-slower", .activate = on_slower_action},
      {.name = "rate-faster", .activate = on_faster_action},
      {.name = "back", .activate = on_back_action},
      {.name = "forward", .activate = on_forward_action},
      {.name = "import", .activate = on_import_action},
      {.name = "remove", .activate = on_remove_action},
      {.name = "clear-letters", .activate = on_clear_letters_action},
      {.name = "toggle-granularity",
       .activate = on_toggle_granularity_action},
      {.name = "coroll", .activate = on_coroll_action},
      {.name = "coroll-restart", .activate = on_coroll_restart_action},
      {.name = "coroll-exit", .activate = on_coroll_exit_action},
      {.name = "settings", .activate = on_settings_action},
      {.name = "toggle-view-mode", .activate = on_toggle_view_mode_action},
      {.name = "undo", .activate = on_undo_action},
      {.name = "redo", .activate = on_redo_action},
      {.name = "next-line", .activate = on_next_line_action},
      {.name = "previous-line", .activate = on_previous_line_action},
      {.name = "find-line", .activate = on_find_line_action},
      {.name = "export-lrc", .activate = on_export_lrc_action},
      {.name = "report", .activate = on_report_action},
      {.name = "toggle-viewer", .activate = on_toggle_viewer_action},
      {.name = "loop-mark", .activate = on_loop_mark_action},
      {.name = "loop-line", .activate = on_loop_line_action},
      {.name = "loop-clear", .activate = on_loop_clear_action},
      {.name = "nudge", .activate = on_nudge_action,
       .parameter_type = "i", .state = NULL, .change_state = NULL},
      {.name = "shift-from", .activate = on_shift_from_action},
      {.name = "replace-audio", .activate = on_replace_action},
      {.name = "shortcuts", .activate = on_shortcuts_action},
  };
  /* Actions belong to the window so they only fire while it has focus. */
  GSimpleActionGroup *group = g_simple_action_group_new();
  g_action_map_add_action_entries(G_ACTION_MAP(group), entries,
                                  G_N_ELEMENTS(entries), self);
  gtk_widget_insert_action_group(self->window, "win", G_ACTION_GROUP(group));
  g_object_unref(group);
}

App *app_new(GtkApplication *gtk_app) {
  g_return_val_if_fail(GTK_IS_APPLICATION(gtk_app), NULL);
  App *self = g_new0(App, 1);
  self->gtk_app = gtk_app;

  self->db = db_open_default();
  if (self->db == NULL) {
    self->db_error = g_strdup("Could not open the Lyroll database.");
  } else {
    self->library = library_open(self->db, NULL);
    self->audio = audio_new();
  }
  if (self->library == NULL || self->audio == NULL) {
    if (self->db_error == NULL) {
      self->db_error = g_strdup("Could not start the audio engine.");
    }
  }

  self->song_list = song_list_new();
  song_list_set_callbacks(self->song_list, on_song_selected,
                          on_import_requested, on_remove_requested, self);

  self->editor = editor_new(self->audio, self->library, self->db);
  editor_set_dirty_callback(self->editor, on_editor_dirty, self);
  editor_set_take_done_callback(self->editor, on_take_done, self);

  self->split = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
  gtk_paned_set_start_child(GTK_PANED(self->split),
                            song_list_widget(self->song_list));
  gtk_paned_set_end_child(GTK_PANED(self->split), editor_widget(self->editor));
  gtk_paned_set_position(GTK_PANED(self->split), 300);
  gtk_paned_set_shrink_start_child(GTK_PANED(self->split), FALSE);
  gtk_paned_set_resize_start_child(GTK_PANED(self->split), FALSE);

  /* The library and the settings page share the window: a stack swaps them,
   * so Settings is a page with real room for its sections and the header bar
   * stays put. */
  self->stack = gtk_stack_new();
  /* No transition: the two pages have nothing in common to cross-fade
   * between, and a transition that does not finish leaves the old page on
   * screen while the stack already reports the new one. */
  gtk_stack_set_transition_type(GTK_STACK(self->stack),
                                GTK_STACK_TRANSITION_TYPE_NONE);
  gtk_stack_add_named(GTK_STACK(self->stack), self->split, "library");

  self->window = gtk_application_window_new(gtk_app);
  gtk_window_set_title(GTK_WINDOW(self->window), "Lyroll");
  gtk_window_set_default_size(GTK_WINDOW(self->window), 1080, 640);

  /* The settings button lives in the title bar so it is reachable with no
   * song open, which is exactly when the defaults matter. */
  GtkWidget *header = gtk_header_bar_new();

  /* CoRoll lives next to Settings and is always visible, so the mode can be
   * discovered without opening a menu. The badge tells the user which mode
   * the open song is in. */
  self->coroll_badge = gtk_label_new("CoRoll");
  gtk_widget_add_css_class(self->coroll_badge, "caption");
  gtk_widget_add_css_class(self->coroll_badge, "accent");
  gtk_widget_set_tooltip_text(
      self->coroll_badge,
      "This song is in CoRoll: its text is fixed and you perform the timing");
  /* Sits between the CoRoll button and the Settings button, so it reads as a
   * note about the open song rather than a second button. */
  gtk_widget_set_margin_start(self->coroll_badge, 10);
  gtk_widget_set_margin_end(self->coroll_badge, 10);
  gtk_widget_set_visible(self->coroll_badge, FALSE);

  GtkWidget *coroll_button = gtk_button_new_with_label("CoRoll…");
  gtk_widget_set_tooltip_text(
      coroll_button,
      "Perform an .lrc in time (Ctrl+L). In CoRoll, plain Left undoes one "
      "character, plain Right types one, Alt+Left undoes a word, and "
      "Alt+Right completes one.");
  gtk_widget_add_css_class(coroll_button, "flat");
  /* Give it real width: a 42 px target next to the window controls is easy to
   * miss and easy to hit by accident. */
  gtk_widget_set_size_request(coroll_button, 92, -1);
  g_signal_connect_swapped(coroll_button, "clicked",
                           G_CALLBACK(on_coroll_import_requested), self);
  /* The badge says the open song is a CoRoll take; the ellipsis keeps the
   * button that starts one visually distinct from it. */
  /* Export and Report are next to CoRoll: they are the two things a finished
   * take is for, and a shortcut alone would leave them undiscoverable. */
  GtkWidget *export_button = gtk_button_new_with_label("Export…");
  gtk_widget_set_tooltip_text(
      export_button, "Write the timing as an .lrc (Ctrl+Shift+E)");
  gtk_widget_add_css_class(export_button, "flat");
  g_signal_connect_swapped(export_button, "clicked",
                           G_CALLBACK(app_prompt_export_lrc), self);
  gtk_header_bar_pack_end(GTK_HEADER_BAR(header), export_button);

  GtkWidget *loop_button = gtk_button_new_with_label("Loop");
  gtk_widget_set_tooltip_text(
      loop_button,
      "Mark A then B to loop a phrase (Ctrl+A); Ctrl+Shift+A loops the line");
  gtk_widget_add_css_class(loop_button, "flat");
  g_signal_connect_swapped(loop_button, "clicked", G_CALLBACK(editor_loop_mark),
                           self->editor);
  gtk_header_bar_pack_end(GTK_HEADER_BAR(header), loop_button);

  GtkWidget *shortcuts_button = gtk_button_new_with_label("?");
  gtk_widget_set_tooltip_text(shortcuts_button, "Keyboard shortcuts (F1)");
  gtk_widget_add_css_class(shortcuts_button, "flat");
  g_signal_connect_swapped(shortcuts_button, "clicked",
                           G_CALLBACK(app_show_shortcuts), self);
  gtk_header_bar_pack_end(GTK_HEADER_BAR(header), shortcuts_button);

  GtkWidget *report_button = gtk_button_new_with_label("Report");
  gtk_widget_set_tooltip_text(report_button,
                              "How the last take compared with the .lrc");
  gtk_widget_add_css_class(report_button, "flat");
  g_signal_connect_swapped(report_button, "clicked",
                           G_CALLBACK(app_show_report), self);
  gtk_header_bar_pack_end(GTK_HEADER_BAR(header), report_button);

  gtk_header_bar_pack_end(GTK_HEADER_BAR(header), coroll_button);
  gtk_header_bar_pack_end(GTK_HEADER_BAR(header), self->coroll_badge);

  /* Labelled, not just a gear: an icon alone is 24 px and says nothing about
   * what it opens. It also cannot be confused with the window controls. */
  GtkWidget *settings_button = gtk_button_new_with_label("Settings…");
  gtk_widget_set_tooltip_text(settings_button, "Settings (Ctrl+,)");
  gtk_widget_add_css_class(settings_button, "flat");
  gtk_widget_set_size_request(settings_button, 96, -1);
  g_signal_connect_swapped(settings_button, "clicked",
                           G_CALLBACK(on_settings_requested), self);
  /* Packed last, so it sits next to the window controls and stays clickable
   * when the title bar is narrow. */
  gtk_header_bar_pack_end(GTK_HEADER_BAR(header), settings_button);
  gtk_window_set_titlebar(GTK_WINDOW(self->window), header);
  gtk_window_set_child(GTK_WINDOW(self->window), self->stack);
  g_signal_connect(self->window, "close-request",
                   G_CALLBACK(on_close_requested), self);
  GtkEventController *view_keys = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(view_keys, GTK_PHASE_CAPTURE);
  g_signal_connect(view_keys, "key-pressed",
                   G_CALLBACK(on_window_key_pressed), self);
  gtk_widget_add_controller(self->window, view_keys);

  install_window_actions(self);
  add_actions(self);

  /* After every pane exists so the first frame already uses the saved
   * values. */
  load_settings(self);
  apply_settings(self);

  if (self->db_error != NULL) {
    song_list_set_placeholder(self->song_list, self->db_error);
    song_list_set_removable(self->song_list, false);
  } else {
    app_refresh_library(self);
    if (self->db == NULL) {
      song_list_set_removable(self->song_list, false);
    }
  }

  gtk_window_present(GTK_WINDOW(self->window));
  return self;
}

void app_free(App *self) {
  if (self == NULL) {
    return;
  }
  if (editor_has_song(self->editor)) {
    (void)editor_save(self->editor);
  }
  if (self->settings_dialog != NULL) {
    settings_dialog_free(self->settings_dialog);
    self->settings_dialog = NULL;
  }
  app_viewer_stop(self);
  editor_free(self->editor);
  song_list_free(self->song_list);
  if (self->audio != NULL) {
    audio_free(self->audio);
  }
  if (self->library != NULL) {
    library_free(self->library);
  }
  if (self->db != NULL) {
    db_close(self->db);
  }
  g_free(self->open_song_id);
  g_free(self->db_error);
  g_free(self);
}

GtkWindow *app_window(App *self) {
  g_return_val_if_fail(self != NULL, NULL);
  return GTK_WINDOW(self->window);
}
