#include "library/library.h"

#include <glib.h>
#include <stdio.h>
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

/* A real, decodable WAV. Replacing audio checks that the new file is audio, so
 * a text file will not do. */
static char *make_wav(Fixture *f, const char *name, int seconds) {
  const int rate = 22050;
  const int samples = rate * seconds;
  char *path = g_build_filename(f->dir, name, NULL);
  FILE *fp = fopen(path, "wb");
  g_assert_nonnull(fp);

  const guint32 data_bytes = (guint32)samples * 2;
  const guint32 riff_bytes = 36 + data_bytes;
  guint8 header[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E',
                       'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0,
                       0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 16, 0,
                       'd', 'a', 't', 'a', 0, 0, 0, 0};
  header[4] = (guint8)(riff_bytes & 0xFF);
  header[5] = (guint8)((riff_bytes >> 8) & 0xFF);
  header[6] = (guint8)((riff_bytes >> 16) & 0xFF);
  header[7] = (guint8)((riff_bytes >> 24) & 0xFF);
  header[24] = (guint8)(rate & 0xFF);
  header[25] = (guint8)((rate >> 8) & 0xFF);
  header[28] = (guint8)((rate * 2) & 0xFF);
  header[29] = (guint8)(((rate * 2) >> 8) & 0xFF);
  header[40] = (guint8)(data_bytes & 0xFF);
  header[41] = (guint8)((data_bytes >> 8) & 0xFF);
  header[42] = (guint8)((data_bytes >> 16) & 0xFF);
  header[43] = (guint8)((data_bytes >> 24) & 0xFF);
  g_assert_cmpint(fwrite(header, 1, sizeof header, fp), ==, sizeof header);
  for (int i = 0; i < samples; i++) {
    const gint16 zero = 0;
    g_assert_cmpint(fwrite(&zero, 2, 1, fp), ==, 1);
  }
  g_assert_cmpint(fclose(fp), ==, 0);
  return path;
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

/* Replacing the audio keeps the song: same id, same letters, same CoRoll flag.
 * This is the case where re-importing would orphan an evening's timing. */
static void test_replace_audio_keeps_letters(Fixture *f, gconstpointer u) {
  (void)u;
  char *src = make_wav(f, "first.wav", 2);
  GError *err = NULL;
  char *id = library_import(f->lib, src, &err);
  g_assert_no_error(err);
  g_assert_nonnull(id);

  /* Give it letters and mark it as a take: the things that must survive. */
  LyricBuffer lb;
  lb_init(&lb);
  g_assert_true(lb_push(&lb, 'h', 100));
  g_assert_true(lb_push(&lb, 'i', 200));
  g_assert_true(db_save_letters(f->db, id, &lb));
  lb_free(&lb);
  /* The flag lives on the song row, not the letters. */
  g_assert_true(db_set_song_coroll(f->db, id, true));

  /* A second WAV of a different length, so the new duration is checkable. */
  char *replacement = make_wav(f, "second.wav", 3);

  SongRecord before = {0};
  g_assert_cmpint(db_get_song(f->db, id, &before), ==, DB_OK);
  g_assert_cmpint(before.duration_ms, >, 1900);
  g_assert_cmpint(before.duration_ms, <, 2100);

  g_assert_true(library_replace_audio(f->lib, id, replacement, &err));
  g_assert_no_error(err);

  /* The song still exists under the same id. */
  SongRecord after = {0};
  g_assert_cmpint(db_get_song(f->db, id, &after), ==, DB_OK);
  g_assert_cmpstr(after.id, ==, before.id);
  g_assert_cmpstr(after.title, ==, before.title);
  g_assert_true(after.coroll);
  /* The new source is recorded. */
  g_assert_cmpstr(after.original_path, !=, before.original_path);

  /* And the letters are untouched. */
  LyricBuffer back;
  lb_init(&back);
  g_assert_true(db_load_letters(f->db, id, &back));
  g_assert_cmpint(back.len, ==, 2);
  g_assert_cmpint(back.items[0].codepoint, ==, 'h');
  g_assert_true(back.coroll); /* db_load_letters reads the song's flag */
  lb_free(&back);

  /* The duration follows the new file, and no .incoming is left behind. */
  g_assert_cmpint(after.duration_ms, >, 2900);
  g_assert_cmpint(after.duration_ms, <, 3100);
  char *song_path = library_song_path(f->lib, id, &err);
  g_assert_no_error(err);
  char *incoming = g_strconcat(song_path, ".incoming", NULL);
  g_assert_false(g_file_test(incoming, G_FILE_TEST_EXISTS));
  g_free(incoming);
  g_free(song_path);

  g_free(src);
  g_free(replacement);
}

/* A replacement that is not audio must leave the song exactly as it was,
 * rather than deleting the working file for something unplayable. */
static void test_replace_audio_refuses_non_audio(Fixture *f, gconstpointer u) {
  (void)u;
  char *src = make_wav(f, "keep.wav", 2);
  GError *err = NULL;
  char *id = library_import(f->lib, src, &err);
  g_assert_no_error(err);

  char *bad = make_source(f, "notaudio.txt", "this is not audio at all");

  g_assert_false(library_replace_audio(f->lib, id, bad, &err));
  g_assert_nonnull(err);
  g_clear_error(&err);

  /* The original file is still there, at its original length. */
  SongRecord still = {0};
  g_assert_cmpint(db_get_song(f->db, id, &still), ==, DB_OK);
  g_assert_cmpint(still.duration_ms, >, 1900);
  g_assert_cmpint(still.duration_ms, <, 2100);
  char *song_path = library_song_path(f->lib, id, &err);
  g_assert_no_error(err);
  g_assert_true(g_file_test(song_path, G_FILE_TEST_IS_REGULAR));
  char *incoming = g_strconcat(song_path, ".incoming", NULL);
  g_assert_false(g_file_test(incoming, G_FILE_TEST_EXISTS));
  g_free(incoming);
  g_free(song_path);

  g_free(src);
  g_free(bad);
}

/* Re-importing the same file is detectable, so the UI can offer to replace
 * rather than silently making a second entry. */
static void test_find_by_original_path(Fixture *f, gconstpointer u) {
  (void)u;
  char *src = make_wav(f, "same.wav", 1);
  GError *err = NULL;
  char *id = library_import(f->lib, src, &err);
  g_assert_no_error(err);

  char *found = NULL;
  g_assert_true(library_find_by_original_path(f->lib, src, &found));
  g_assert_cmpstr(found, ==, id);
  g_free(found);

  /* A path that canonicalises to the same file is the same song. */
  char *roundabout = g_strdup_printf("%s/./same.wav", f->dir);
  found = NULL;
  g_assert_true(library_find_by_original_path(f->lib, roundabout, &found));
  g_assert_cmpstr(found, ==, id);
  g_free(found);
  g_free(roundabout);

  /* A file that was never imported is not found. */
  char *other = make_wav(f, "other.wav", 1);
  found = NULL;
  g_assert_false(library_find_by_original_path(f->lib, other, &found));
  g_assert_null(found);

  g_free(src);
  g_free(other);
}

/* Replacing an unknown song is an error, not a new song. */
static void test_replace_audio_unknown_song(Fixture *f, gconstpointer u) {
  (void)u;
  char *src = make_wav(f, "x.wav", 1);
  GError *err = NULL;
  g_assert_false(library_replace_audio(f->lib, "no-such-id", src, &err));
  g_assert_nonnull(err);
  g_clear_error(&err);

  /* A missing source is refused before anything is touched. */
  g_assert_false(
      library_replace_audio(f->lib, "no-such-id", "/nonexistent", &err));
  g_assert_nonnull(err);
  g_clear_error(&err);
  g_free(src);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  ADD("import_survives_original_deletion",
      test_import_survives_original_deletion);
  ADD("distinct_ids", test_distinct_ids);
  ADD("missing_source", test_missing_source);
  ADD("remove", test_remove);
  ADD("missing_asset_reported", test_missing_asset_reported);
  ADD("replace_audio_keeps_letters", test_replace_audio_keeps_letters);
  ADD("replace_audio_refuses_non_audio", test_replace_audio_refuses_non_audio);
  ADD("replace_audio_unknown_song", test_replace_audio_unknown_song);
  ADD("find_by_original_path", test_find_by_original_path);
  return g_test_run();
}
