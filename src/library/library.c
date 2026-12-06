#include "library/library.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <gst/gst.h>
#include <gst/pbutils/pbutils.h>
#include <string.h>

#define ASSET_FILE_NAME "song.mp3"

/* Track length, best effort. Discoverer reads the container's own metadata, so
 * it is instant and does not need the file to be decoded. A file without any
 * length metadata (a raw stream) simply gets 0, and the player fills the value
 * in once it knows better. */
static LyrollTimeMs probe_duration(const char *path) {
  /* Import may run before the player exists; GStreamer refuses to create
   * elements until it is initialised, and gst_init is idempotent. */
  gst_init(NULL, NULL);
  GstDiscoverer *discoverer = gst_discoverer_new(2 * GST_SECOND, NULL);
  if (discoverer == NULL) {
    return 0;
  }
  char *uri = g_filename_to_uri(path, NULL, NULL);
  GstDiscovererInfo *info = NULL;
  if (uri != NULL) {
    info = gst_discoverer_discover_uri(discoverer, uri, NULL);
    g_free(uri);
  }
  LyrollTimeMs ms = 0;
  if (info != NULL) {
    const GstClockTime duration = gst_discoverer_info_get_duration(info);
    if (GST_CLOCK_TIME_IS_VALID(duration)) {
      ms = (LyrollTimeMs)(duration / GST_MSECOND);
    }
    gst_discoverer_info_unref(info);
  }
  gst_object_unref(discoverer);
  return ms;
}

struct Library {
  Db *db;
  char *root;
};

Library *library_open(Db *db, const char *assets_root) {
  g_return_val_if_fail(db != NULL, NULL);
  Library *lib = g_new0(Library, 1);
  lib->db = db;
  lib->root =
      (assets_root != NULL)
          ? g_strdup(assets_root)
          : g_build_filename(g_get_user_data_dir(), "lyroll", "assets", NULL);
  if (g_mkdir_with_parents(lib->root, 0700) != 0) {
    g_printerr("[library] cannot create %s\n", lib->root);
    library_free(lib);
    return NULL;
  }
  return lib;
}

void library_free(Library *lib) {
  if (lib == NULL) {
    return;
  }
  g_free(lib->root);
  g_free(lib);
}

const char *library_assets_root(const Library *lib) {
  g_return_val_if_fail(lib != NULL, NULL);
  return lib->root;
}

/* "/a/b/TOOL - Sober.mp3" -> "TOOL - Sober" */
static char *title_from_path(const char *path) {
  char *base = g_path_get_basename(path);
  char *dot = strrchr(base, '.');
  if (dot != NULL && dot != base) {
    *dot = '\0';
  }
  return base;
}

static void remove_asset_dir(const char *dir) {
  char *file = g_build_filename(dir, ASSET_FILE_NAME, NULL);
  g_remove(file);
  g_free(file);
  g_rmdir(dir);
}

char *library_import(Library *lib, const char *src_path, GError **error) {
  g_return_val_if_fail(lib != NULL && src_path != NULL, NULL);

  if (!g_file_test(src_path, G_FILE_TEST_IS_REGULAR)) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "File not found: %s",
                src_path);
    return NULL;
  }

  char *id = g_uuid_string_random();
  char *dir = g_build_filename(lib->root, id, NULL);
  char *dest = g_build_filename(dir, ASSET_FILE_NAME, NULL);

  if (g_mkdir_with_parents(dir, 0700) != 0) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                "Cannot create asset directory %s", dir);
    goto fail;
  }

  GFile *src = g_file_new_for_path(src_path);
  GFile *dst = g_file_new_for_path(dest);
  const gboolean copied =
      g_file_copy(src, dst, G_FILE_COPY_NONE, NULL, NULL, NULL, error);
  g_object_unref(src);
  g_object_unref(dst);
  if (!copied) {
    goto fail;
  }

  char *abs_src = g_canonicalize_filename(src_path, NULL);
  SongRecord rec = {
      .id = id,
      .title = title_from_path(src_path),
      .asset_path = g_build_filename(id, ASSET_FILE_NAME, NULL),
      .original_path = abs_src,
      .duration_ms = probe_duration(dest),
      .created_at = g_get_real_time() / G_USEC_PER_SEC,
  };
  const bool recorded = db_insert_song(lib->db, &rec);
  g_free(rec.title);
  g_free(rec.asset_path);
  g_free(abs_src);
  if (!recorded) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                "Could not record the song in the database");
    goto fail;
  }

  g_free(dest);
  g_free(dir);
  return id; /* ownership passes to the caller */

fail:
  remove_asset_dir(dir);
  g_free(dest);
  g_free(dir);
  g_free(id);
  return NULL;
}

char *library_song_path(Library *lib, const char *song_id, GError **error) {
  g_return_val_if_fail(lib != NULL && song_id != NULL, NULL);
  SongRecord rec = {0};
  const DbStatus st = db_get_song(lib->db, song_id, &rec);
  if (st != DB_OK) {
    g_set_error(error, G_IO_ERROR,
                st == DB_NOT_FOUND ? G_IO_ERROR_NOT_FOUND : G_IO_ERROR_FAILED,
                st == DB_NOT_FOUND ? "Unknown song %s"
                                   : "Database error reading song %s",
                song_id);
    return NULL;
  }
  char *path = g_build_filename(lib->root, rec.asset_path, NULL);
  song_record_clear(&rec);
  if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                "Audio file is missing: %s", path);
    g_free(path);
    return NULL;
  }
  return path;
}

bool library_remove(Library *lib, const char *song_id, GError **error) {
  g_return_val_if_fail(lib != NULL && song_id != NULL, false);
  const DbStatus st = db_delete_song(lib->db, song_id);
  if (st == DB_ERROR) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                "Database error removing song %s", song_id);
    return false;
  }
  char *dir = g_build_filename(lib->root, song_id, NULL);
  remove_asset_dir(dir);
  g_free(dir);
  if (st == DB_NOT_FOUND) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "Unknown song %s",
                song_id);
    return false;
  }
  return true;
}

/* ---- replacing the audio --------------------------------------------- */

bool library_find_by_original_path(Library *lib, const char *src_path,
                                   char **id) {
  g_return_val_if_fail(lib != NULL && src_path != NULL && id != NULL, false);
  *id = NULL;

  /* The path the import would record, so the comparison is against what is
   * stored rather than against how the user happened to type it. */
  char *canonical = g_canonicalize_filename(src_path, NULL);

  SongRecord *songs = NULL;
  size_t count = 0;
  if (!db_list_songs(lib->db, &songs, &count)) {
    g_free(canonical);
    return false;
  }
  bool found = false;
  for (size_t i = 0; i < count; i++) {
    if (songs[i].original_path != NULL &&
        strcmp(songs[i].original_path, canonical) == 0) {
      *id = g_strdup(songs[i].id);
      found = true;
      break;
    }
  }
  song_records_free(songs, count);
  g_free(canonical);
  return found;
}

bool library_replace_audio(Library *lib, const char *song_id,
                           const char *src_path, GError **error) {
  g_return_val_if_fail(lib != NULL && song_id != NULL && src_path != NULL,
                       false);

  if (!g_file_test(src_path, G_FILE_TEST_IS_REGULAR)) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "File not found: %s",
                src_path);
    return false;
  }

  SongRecord existing = {0};
  if (db_get_song(lib->db, song_id, &existing) != DB_OK) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "Unknown song %s",
                song_id);
    return false;
  }

  char *dir = g_build_filename(lib->root, song_id, NULL);
  char *dest = g_build_filename(dir, ASSET_FILE_NAME, NULL);
  char *incoming = g_strconcat(dest, ".incoming", NULL);

  /* 1. Copy the new audio in beside the old one. Nothing has changed yet if
   * this fails. */
  GFile *src = g_file_new_for_path(src_path);
  GFile *tmp = g_file_new_for_path(incoming);
  const gboolean copied =
      g_file_copy(src, tmp, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, error);
  g_object_unref(src);
  g_object_unref(tmp);
  if (!copied) {
    g_free(incoming);
    g_free(dest);
    g_free(dir);
    return false;
  }

  /* 2. Check the new file really is audio before committing to it, so a wrong
   * choice in the file dialog is caught while the old file is still intact. */
  const LyrollTimeMs duration = probe_duration(incoming);
  if (duration <= 0) {
    g_unlink(incoming);
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                "That file could not be read as audio.");
    g_free(incoming);
    g_free(dest);
    g_free(dir);
    return false;
  }

  /* 3. Swap. Renaming within one directory is atomic on every filesystem we
   * support; a crash between the two renames leaves an .incoming file and an
   * intact song, never a missing one. */
  if (g_rename(incoming, dest) != 0) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                "Could not replace the audio file.");
    g_unlink(incoming);
    g_free(incoming);
    g_free(dest);
    g_free(dir);
    return false;
  }
  g_free(incoming);

  /* 4. Update the duration, which the scrubber and the last-line loop use.
   * The id, title, letters and coroll flag stay untouched. */
  char *abs_src = g_canonicalize_filename(src_path, NULL);
  const bool recorded = db_update_song_audio(lib->db, song_id, abs_src, duration);
  g_free(abs_src);
  g_free(existing.id);
  g_free(existing.title);
  g_free(existing.asset_path);
  g_free(existing.original_path);
  g_free(dest);
  g_free(dir);

  if (!recorded) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                "The audio was replaced but its duration could not be saved.");
    return false;
  }
  return true;
}
