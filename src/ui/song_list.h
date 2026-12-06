#pragma once

#include <gtk/gtk.h>

#include "db/db.h"

/* The left pane: every imported song, newest first.
 *
 * A GtkListBox of rows built from a db_list_songs() snapshot; the pane does
 * not talk to the database itself, the App hands it records and listens for
 * selections. Two buttons (Import / Remove) are reported through callbacks so
 * the App keeps ownership of file dialogs and confirmation. */

typedef struct SongList SongList;

/* Called when the user picks a row (song id, borrowed for the call). */
typedef void (*SongListOpenFn)(void *user_data, const char *song_id);
/* Called for the Import button. */
typedef void (*SongListImportFn)(void *user_data);
/* Called for Remove, with the selected song id (borrowed). */
typedef void (*SongListRemoveFn)(void *user_data, const char *song_id);

SongList *song_list_new(void);
void song_list_free(SongList *list);

GtkWidget *song_list_widget(SongList *list);

void song_list_set_callbacks(SongList *list, SongListOpenFn open_fn,
                             SongListImportFn import_fn,
                             SongListRemoveFn remove_fn, void *user_data);

/* Replace the list contents. `songs` is borrowed for the call; the pane
 * copies what it shows. `selected_id` may be NULL. */
void song_list_set_songs(SongList *list, const SongRecord *songs, size_t count,
                         const char *selected_id);

/* Highlight a song without emitting the open callback. */
void song_list_select(SongList *list, const char *song_id);

/* The currently highlighted song id (owned by the pane) or NULL. */
const char *song_list_selected_id(const SongList *list);

/* Show a hint where the rows would be (empty library, database error). */
void song_list_set_placeholder(SongList *list, const char *text);

/* Enable/disable the Remove button (nothing selected -> disabled). */
void song_list_set_removable(SongList *list, bool removable);

/* Filter the rows by title. `query` follows the library's matching rule
 * (core/search.h): substring, case-insensitive, empty shows everything.
 * Provided for tests; the pane has its own search box. */
void song_list_filter(SongList *list, const char *query);

/* How many rows are currently shown, and how many songs are loaded. Exposed
 * for tests: a filter that hides the wrong count is the bug worth catching. */
size_t song_list_shown_count(const SongList *list);
size_t song_list_song_count(const SongList *list);

/* Index of the row for song_id, or -1. Exposed for tests. */
int song_list_row_for_id(const SongList *list, const char *song_id);
