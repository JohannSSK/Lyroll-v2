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

/* Find a song already imported from the same original file, so re-importing
 * can offer to replace it instead of adding a duplicate. Compares canonical
 * paths, so "/music/a.mp3" and "/music/../music/a.mp3" are the same song.
 * Fills `*id` with an owned string and returns true when found. */
bool library_find_by_original_path(Library *lib, const char *src_path,
                                   char **id);

/* Replace a song's audio while keeping its id, title, letters and CoRoll flag.
 *
 * This is for the case that has no good workaround: the file was re-encoded,
 * or a better rip turned up, and the timing you spent an evening on belongs to
 * the song, not to the bytes on disk. Re-importing would make a second entry
 * and orphan the timing; removing first would delete it.
 *
 * The order matters. The new audio is copied to a temporary name beside the
 * old one, the database row is updated, and only then is the old file
 * replaced. A failure at any step leaves the song exactly as it was, so this
 * can never leave a row pointing at nothing.
 *
 * Returns a new sound path in `*new_path` (owned by the caller, may be NULL)
 * and true on success. */
bool library_replace_audio(Library *lib, const char *song_id,
                           const char *src_path, GError **error);
