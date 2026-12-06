#include "ui/song_list.h"

#include <string.h>

#include "core/search.h"

struct SongList {
  GtkWidget *box;
  GtkWidget *list;
  GtkWidget *placeholder;
  GtkWidget *import_button;
  GtkWidget *remove_button;
  char *selected_id;

  /* Every song, and the filter over them. The rows are rebuilt from the
   * snapshot on each query change, so filtering never loses a song: the
   * snapshot is the truth and the list is a view of it. */
  SongRecord *songs;
  size_t song_count;
  GtkWidget *search_entry;

  SongListOpenFn open_fn;
  SongListImportFn import_fn;
  SongListRemoveFn remove_fn;
  void *user_data;

  bool busy; /* set while filling/selecting, so callbacks stay quiet */
};

/* Each row is a GtkListBoxRow whose child is a box holding the id (as object
 * data) and the two labels. Keeping the id on the row avoids parallel
 * arrays. */
#define ROW_SONG_ID "lyroll-song-id"

static void on_search_changed(GtkEditable *editable, gpointer user_data);

static void on_row_selected(GtkListBox *box, GtkListBoxRow *row,
                            gpointer user_data) {
  (void)box;
  SongList *list = user_data;
  if (list->busy) {
    return;
  }
  if (row == NULL) {
    g_free(list->selected_id);
    list->selected_id = NULL;
    gtk_widget_set_sensitive(list->remove_button, FALSE);
    return;
  }
  const char *id = g_object_get_data(G_OBJECT(row), ROW_SONG_ID);
  g_free(list->selected_id);
  list->selected_id = g_strdup(id);
  gtk_widget_set_sensitive(list->remove_button, TRUE);
  if (list->open_fn != NULL && id != NULL) {
    list->open_fn(list->user_data, id);
  }
}

static void on_import_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  SongList *list = user_data;
  if (list->import_fn != NULL) {
    list->import_fn(list->user_data);
  }
}

static void on_remove_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  SongList *list = user_data;
  if (list->remove_fn != NULL && list->selected_id != NULL) {
    list->remove_fn(list->user_data, list->selected_id);
  }
}

SongList *song_list_new(void) {
  SongList *list = g_new0(SongList, 1);

  list->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_margin_top(list->box, 12);
  gtk_widget_set_margin_bottom(list->box, 12);
  gtk_widget_set_margin_start(list->box, 12);
  gtk_widget_set_margin_end(list->box, 12);

  GtkWidget *heading = gtk_label_new("Songs");
  gtk_widget_add_css_class(heading, "heading");
  gtk_widget_set_halign(heading, GTK_ALIGN_START);
  gtk_box_append(GTK_BOX(list->box), heading);

  list->search_entry = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(list->search_entry), "Search songs");
  gtk_widget_set_tooltip_text(list->search_entry,
                              "Filter the library by title");
  g_signal_connect(list->search_entry, "changed",
                   G_CALLBACK(on_search_changed), list);
  gtk_box_append(GTK_BOX(list->box), list->search_entry);

  GtkWidget *scroller = gtk_scrolled_window_new();
  gtk_widget_set_vexpand(scroller, TRUE);
  gtk_widget_set_size_request(scroller, 260, -1);

  GtkWidget *overlay = gtk_overlay_new();
  list->placeholder = gtk_label_new(NULL);
  gtk_label_set_wrap(GTK_LABEL(list->placeholder), TRUE);
  gtk_label_set_justify(GTK_LABEL(list->placeholder), GTK_JUSTIFY_CENTER);
  gtk_widget_add_css_class(list->placeholder, "dim-label");
  gtk_widget_set_margin_top(list->placeholder, 24);
  gtk_widget_set_margin_bottom(list->placeholder, 24);
  gtk_widget_set_margin_start(list->placeholder, 12);
  gtk_widget_set_margin_end(list->placeholder, 12);

  list->list = gtk_list_box_new();
  gtk_list_box_set_selection_mode(GTK_LIST_BOX(list->list),
                                  GTK_SELECTION_SINGLE);
  gtk_list_box_set_show_separators(GTK_LIST_BOX(list->list), TRUE);
  g_signal_connect(list->list, "row-selected", G_CALLBACK(on_row_selected),
                   list);

  gtk_overlay_set_child(GTK_OVERLAY(overlay), list->list);
  gtk_overlay_add_overlay(GTK_OVERLAY(overlay), list->placeholder);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), overlay);
  gtk_box_append(GTK_BOX(list->box), scroller);

  GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  list->import_button = gtk_button_new_with_label("Import…");
  gtk_widget_set_tooltip_text(list->import_button, "Import audio (Ctrl+O)");
  gtk_widget_set_hexpand(list->import_button, TRUE);
  g_signal_connect(list->import_button, "clicked",
                   G_CALLBACK(on_import_clicked), list);
  list->remove_button = gtk_button_new_with_label("Remove");
  gtk_widget_set_tooltip_text(list->remove_button,
                              "Remove selected song (Ctrl+Shift+Delete)");
  gtk_widget_set_sensitive(list->remove_button, FALSE);
  g_signal_connect(list->remove_button, "clicked",
                   G_CALLBACK(on_remove_clicked), list);
  gtk_box_append(GTK_BOX(buttons), list->import_button);
  gtk_box_append(GTK_BOX(buttons), list->remove_button);
  gtk_box_append(GTK_BOX(list->box), buttons);

  return list;
}

void song_list_free(SongList *list) {
  if (list == NULL) {
    return;
  }
  g_free(list->selected_id);
  for (size_t i = 0; i < list->song_count; i++) {
    g_free(list->songs[i].id);
    g_free(list->songs[i].title);
    g_free(list->songs[i].asset_path);
    g_free(list->songs[i].original_path);
  }
  g_free(list->songs);
  g_free(list);
}

GtkWidget *song_list_widget(SongList *list) {
  g_return_val_if_fail(list != NULL, NULL);
  return list->box;
}

void song_list_set_callbacks(SongList *list, SongListOpenFn open_fn,
                             SongListImportFn import_fn,
                             SongListRemoveFn remove_fn, void *user_data) {
  g_return_if_fail(list != NULL);
  list->open_fn = open_fn;
  list->import_fn = import_fn;
  list->remove_fn = remove_fn;
  list->user_data = user_data;
}

static void clear_rows(SongList *list) {
  GtkWidget *child = gtk_widget_get_first_child(list->list);
  while (child != NULL) {
    GtkWidget *next = gtk_widget_get_next_sibling(child);
    gtk_list_box_remove(GTK_LIST_BOX(list->list), child);
    child = next;
  }
}

static GtkWidget *make_row(const SongRecord *song) {
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
  gtk_widget_set_margin_top(box, 6);
  gtk_widget_set_margin_bottom(box, 6);
  gtk_widget_set_margin_start(box, 6);
  gtk_widget_set_margin_end(box, 6);

  GtkWidget *title = gtk_label_new(song->title != NULL ? song->title : "?");
  gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
  gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
  gtk_box_append(GTK_BOX(box), title);

  char *subtitle;
  if (song->duration_ms > 0) {
    const long long s = (long long)(song->duration_ms / 1000);
    subtitle = g_strdup_printf("%lld:%02lld", s / 60, s % 60);
  } else {
    subtitle = g_strdup("no duration");
  }
  GtkWidget *meta = gtk_label_new(subtitle);
  gtk_widget_add_css_class(meta, "dim-label");
  gtk_widget_add_css_class(meta, "caption");
  gtk_label_set_xalign(GTK_LABEL(meta), 0.0f);
  gtk_box_append(GTK_BOX(box), meta);
  g_free(subtitle);

  return box;
}

/* One row per song that passes the filter. Keeps the current selection when
 * that song is still shown, so typing in the search box does not close the
 * song being edited. */
static void rebuild_rows(SongList *list, const char *keep_selected) {
  list->busy = true;
  clear_rows(list);

  const char *query = (list->search_entry != NULL)
                          ? gtk_editable_get_text(GTK_EDITABLE(list->search_entry))
                          : NULL;
  size_t shown = 0;
  for (size_t i = 0; i < list->song_count; i++) {
    if (!search_matches(list->songs[i].title, query)) {
      continue;
    }
    GtkWidget *row = gtk_list_box_row_new();
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row),
                               make_row(&list->songs[i]));
    g_object_set_data_full(G_OBJECT(row), ROW_SONG_ID,
                           g_strdup(list->songs[i].id), g_free);
    gtk_list_box_append(GTK_LIST_BOX(list->list), row);
    shown++;
  }
  gtk_widget_set_visible(list->placeholder, shown == 0);
  list->busy = false;

  gtk_widget_set_sensitive(list->remove_button, FALSE);
  g_free(list->selected_id);
  list->selected_id = NULL;
  if (keep_selected != NULL) {
    song_list_select(list, keep_selected);
    if (list->selected_id == NULL) {
      /* Filtered out: the song stays open, but nothing is highlighted. */
      gtk_widget_set_sensitive(list->remove_button, FALSE);
    }
  }
}

static void on_search_changed(GtkEditable *editable, gpointer user_data) {
  (void)editable;
  SongList *list = user_data;
  char *selected = g_strdup(list->selected_id);
  rebuild_rows(list, selected);
  g_free(selected);
}

void song_list_set_songs(SongList *list, const SongRecord *songs, size_t count,
                         const char *selected_id) {
  g_return_if_fail(list != NULL);

  /* Take a copy: the filter re-renders from it later. */
  for (size_t i = 0; i < list->song_count; i++) {
    g_free(list->songs[i].id);
    g_free(list->songs[i].title);
    g_free(list->songs[i].asset_path);
    g_free(list->songs[i].original_path);
  }
  g_free(list->songs);
  list->songs = NULL;
  list->song_count = 0;

  if (songs != NULL && count > 0) {
    list->songs = g_new0(SongRecord, count);
    list->song_count = count;
    for (size_t i = 0; i < count; i++) {
      list->songs[i] = songs[i];
      list->songs[i].id = g_strdup(songs[i].id);
      list->songs[i].title = g_strdup(songs[i].title);
      list->songs[i].asset_path = g_strdup(songs[i].asset_path);
      list->songs[i].original_path = g_strdup(songs[i].original_path);
    }
  }

  rebuild_rows(list, selected_id);
}

int song_list_row_for_id(const SongList *list, const char *song_id) {
  if (list == NULL || song_id == NULL) {
    return -1;
  }
  int index = 0;
  for (GtkWidget *row = gtk_widget_get_first_child(list->list); row != NULL;
       row = gtk_widget_get_next_sibling(row)) {
    const char *id = g_object_get_data(G_OBJECT(row), ROW_SONG_ID);
    if (id != NULL && strcmp(id, song_id) == 0) {
      return index;
    }
    index++;
  }
  return -1;
}

void song_list_select(SongList *list, const char *song_id) {
  g_return_if_fail(list != NULL);
  const int index = song_list_row_for_id(list, song_id);
  if (index < 0) {
    return;
  }
  GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list->list),
                                                     index);
  if (row == NULL) {
    return;
  }
  list->busy = true;
  gtk_list_box_select_row(GTK_LIST_BOX(list->list), row);
  list->busy = false;
  /* Selecting programmatically still has to record the id. */
  g_free(list->selected_id);
  list->selected_id = g_strdup(song_id);
  gtk_widget_set_sensitive(list->remove_button, TRUE);
}

const char *song_list_selected_id(const SongList *list) {
  g_return_val_if_fail(list != NULL, NULL);
  return list->selected_id;
}

void song_list_set_placeholder(SongList *list, const char *text) {
  g_return_if_fail(list != NULL);
  gtk_label_set_text(GTK_LABEL(list->placeholder), text != NULL ? text : "");
  const gboolean empty = (gtk_widget_get_first_child(list->list) == NULL);
  gtk_widget_set_visible(list->placeholder, empty);
}

void song_list_set_removable(SongList *list, bool removable) {
  g_return_if_fail(list != NULL);
  gtk_widget_set_sensitive(list->remove_button,
                           removable && list->selected_id != NULL);
}

void song_list_filter(SongList *list, const char *query) {
  g_return_if_fail(list != NULL);
  if (list->search_entry == NULL) {
    return;
  }
  gtk_editable_set_text(GTK_EDITABLE(list->search_entry),
                        query != NULL ? query : "");
}

size_t song_list_shown_count(const SongList *list) {
  if (list == NULL || list->list == NULL) {
    return 0;
  }
  size_t rows = 0;
  for (GtkWidget *row = gtk_widget_get_first_child(list->list); row != NULL;
       row = gtk_widget_get_next_sibling(row)) {
    rows++;
  }
  return rows;
}

size_t song_list_song_count(const SongList *list) {
  return (list != NULL) ? list->song_count : 0;
}
