#pragma once

#include "db/db.h"

#include <gio/gio.h> /* GError domain: G_IO_ERROR */
#include <glib.h>

/* Song library: imported mp3s are COPIED into an app-owned assets directory,
 *   <assets>/<uuid>/song.mp3
 * and recorded in the database, so the original can be moved or deleted.
 * GLib/GIO and the db module only; no UI. */

typedef struct Library Library;

/* assets_root NULL means $XDG_DATA_HOME/lyroll/assets. The Db is borrowed,
 * not owned: it must outlive the Library. */
Library *library_open(Db *db, const char *assets_root);
void library_free(Library *lib); /* NULL ok */

const char *library_assets_root(const Library *lib);

/* Copy src_path into the library and record it. Returns the new song id
 * (g_free it), or NULL with error set. On failure nothing is left behind. */
char *library_import(Library *lib, const char *src_path, GError **error);

/* Absolute path of the song's audio file (g_free it), or NULL if the song is
 * unknown or its file is missing (error says which). */
char *library_song_path(Library *lib, const char *song_id, GError **error);

/* Remove the row (and its letters) and the asset directory. */
bool library_remove(Library *lib, const char *song_id, GError **error);
