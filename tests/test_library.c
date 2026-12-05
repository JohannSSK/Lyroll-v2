#include "library/library.h"

#include <glib.h>
#include <glib/gstdio.h>

typedef struct {
  char *dir;
  char *assets;
  Db *db;
  Library *lib;
} Fixture;

static void setup(Fixture *f, gconstpointer u) {
  (void)u;
  GError *err = NULL;
  f->dir = g_dir_make_tmp("lyroll-lib-XXXXXX", &err);
  g_assert_no_error(err);
  char *dbp = g_build_filename(f->dir, "t.db", NULL);
  f->db = db_open(dbp);
  g_free(dbp);
  g_assert_nonnull(f->db);
  f->assets = g_build_filename(f->dir, "assets", NULL);
  f->lib = library_open(f->db, f->assets);
  g_assert_nonnull(f->lib);
}

static void rm_rf(const char *path) {
  if (g_file_test(path, G_FILE_TEST_IS_DIR)) {
    GDir *d = g_dir_open(path, 0, NULL);
    const char *n;
    while (d != NULL && (n = g_dir_read_name(d)) != NULL) {
      char *c = g_build_filename(path, n, NULL);
      rm_rf(c);
      g_free(c);
    }
    if (d != NULL) {
      g_dir_close(d);
    }
    g_rmdir(path);
  } else {
    g_remove(path);
  }
}

static void teardown(Fixture *f, gconstpointer u) {
  (void)u;
  library_free(f->lib);
  db_close(f->db);
  rm_rf(f->dir);
  g_free(f->assets);
  g_free(f->dir);
}

static char *make_source(Fixture *f, const char *name, const char *content) {
  char *p = g_build_filename(f->dir, name, NULL);
  GError *err = NULL;
  g_assert_true(g_file_set_contents(p, content, -1, &err));
  g_assert_no_error(err);
  return p;
}

static void test_import_survives_original_deletion(Fixture *f,
                                                   gconstpointer u) {
  (void)u;
  char *src = make_source(f, "TOOL - Sober.mp3", "fake mp3 bytes");
  GError *err = NULL;
  char *id = library_import(f->lib, src, &err);
  g_assert_no_error(err);
  g_assert_nonnull(id);
  g_assert_true(g_uuid_string_is_valid(id));

  /* assets/<uuid>/song.mp3 exists with the same content */
  char *asset = g_build_filename(f->assets, id, "song.mp3", NULL);
  g_assert_true(g_file_test(asset, G_FILE_TEST_IS_REGULAR));
  char *content = NULL;
  g_assert_true(g_file_get_contents(asset, &content, NULL, NULL));
  g_assert_cmpstr(content, ==, "fake mp3 bytes");
  g_free(content);

  /* a row exists */
  SongRecord rec = {0};
  g_assert_cmpint(db_get_song(f->db, id, &rec), ==, DB_OK);
  g_assert_cmpstr(rec.title, ==, "TOOL - Sober");
  char *expect_rel = g_strconcat(id, "/song.mp3", NULL);
  g_assert_cmpstr(rec.asset_path, ==, expect_rel);
  g_free(expect_rel);
  g_assert_cmpstr(rec.original_path, ==, src);
  song_record_clear(&rec);

  /* delete the original: everything still works */
  g_assert_cmpint(g_remove(src), ==, 0);
  char *path = library_song_path(f->lib, id, &err);
  g_assert_no_error(err);
  g_assert_cmpstr(path, ==, asset);
  g_assert_true(g_file_test(path, G_FILE_TEST_IS_REGULAR));

  g_free(path);
  g_free(asset);
  g_free(id);
  g_free(src);
}

static void test_distinct_ids(Fixture *f, gconstpointer u) {
  (void)u;
  char *src = make_source(f, "a.mp3", "x");
  char *a = library_import(f->lib, src, NULL);
  char *b = library_import(f->lib, src, NULL);
  g_assert_nonnull(a);
  g_assert_nonnull(b);
  g_assert_cmpstr(a, !=, b);
  g_free(a);
  g_free(b);
  g_free(src);
}

static void test_missing_source(Fixture *f, gconstpointer u) {
  (void)u;
  GError *err = NULL;
  char *gone = g_build_filename(f->dir, "nope.mp3", NULL);
  g_assert_null(library_import(f->lib, gone, &err));
  g_assert_error(err, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error(&err);

  SongRecord *list = NULL;
  size_t n = 0;
  g_assert_true(db_list_songs(f->db, &list, &n));
  g_assert_cmpuint(n, ==, 0);

  /* no stray asset directory */
  GDir *d = g_dir_open(f->assets, 0, NULL);
  g_assert_nonnull(d);
  g_assert_null(g_dir_read_name(d));
  g_dir_close(d);
  g_free(gone);
}

static void test_remove(Fixture *f, gconstpointer u) {
  (void)u;
  char *src = make_source(f, "r.mp3", "x");
  char *id = library_import(f->lib, src, NULL);
  g_assert_nonnull(id);
  GError *err = NULL;
  g_assert_true(library_remove(f->lib, id, &err));
  g_assert_no_error(err);

  char *dir = g_build_filename(f->assets, id, NULL);
  g_assert_false(g_file_test(dir, G_FILE_TEST_EXISTS));
  g_assert_cmpint(db_get_song(f->db, id, &(SongRecord){0}), ==, DB_NOT_FOUND);

  g_assert_false(library_remove(f->lib, id, &err));
  g_assert_error(err, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error(&err);
  g_free(dir);
  g_free(id);
  g_free(src);
}

static void test_missing_asset_reported(Fixture *f, gconstpointer u) {
  (void)u;
  char *src = make_source(f, "m.mp3", "x");
  char *id = library_import(f->lib, src, NULL);
  char *asset = g_build_filename(f->assets, id, "song.mp3", NULL);
  g_assert_cmpint(g_remove(asset), ==, 0);

  GError *err = NULL;
  g_assert_null(library_song_path(f->lib, id, &err));
  g_assert_error(err, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error(&err);

  g_assert_null(library_song_path(f->lib, "unknown", &err));
  g_assert_error(err, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error(&err);
  g_free(asset);
  g_free(id);
  g_free(src);
}

#define ADD(name, fn)                                                          \
  g_test_add("/library/" name, Fixture, NULL, setup, fn, teardown)

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  ADD("import_survives_original_deletion",
      test_import_survives_original_deletion);
  ADD("distinct_ids", test_distinct_ids);
  ADD("missing_source", test_missing_source);
  ADD("remove", test_remove);
  ADD("missing_asset_reported", test_missing_asset_reported);
  return g_test_run();
}
