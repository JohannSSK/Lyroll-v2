#include "db/db.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <sqlite3.h>

typedef struct {
  char *dir;
  char *path;
  Db *db;
} Fixture;

static void setup(Fixture *f, gconstpointer unused) {
  (void)unused;
  GError *err = NULL;
  f->dir = g_dir_make_tmp("lyroll-db-XXXXXX", &err);
  g_assert_no_error(err);
  f->path = g_build_filename(f->dir, "t.db", NULL);
  f->db = db_open(f->path);
  g_assert_nonnull(f->db);
}

static void remove_tree(const char *dir) {
  GDir *d = g_dir_open(dir, 0, NULL);
  const char *name;
  while (d != NULL && (name = g_dir_read_name(d)) != NULL) {
    char *p = g_build_filename(dir, name, NULL);
    g_remove(p);
    g_free(p);
  }
  if (d != NULL) {
    g_dir_close(d);
  }
  g_rmdir(dir);
}

static void teardown(Fixture *f, gconstpointer unused) {
  (void)unused;
  db_close(f->db);
  remove_tree(f->dir);
  g_free(f->path);
  g_free(f->dir);
}

static SongRecord make_song(const char *id, int64_t created) {
  SongRecord s = {0};
  s.id = g_strdup(id);
  s.title = g_strdup("Sober");
  s.asset_path = g_strdup_printf("%s/song.mp3", id);
  s.original_path = g_strdup("/home/x/Music/TOOL - Sober.mp3");
  s.duration_ms = 306000;
  s.created_at = created;
  return s;
}

static void test_version(Fixture *f, gconstpointer u) {
  (void)u;
  g_assert_cmpint(db_user_version(f->db), ==, DB_SCHEMA_VERSION);
}

static void test_song_roundtrip(Fixture *f, gconstpointer u) {
  (void)u;
  SongRecord in = make_song("11111111-1111-4111-8111-111111111111", 1000);
  g_assert_true(db_insert_song(f->db, &in));

  SongRecord out = {0};
  g_assert_cmpint(db_get_song(f->db, in.id, &out), ==, DB_OK);
  g_assert_cmpstr(out.id, ==, in.id);
  g_assert_cmpstr(out.title, ==, "Sober");
  g_assert_cmpstr(out.asset_path, ==, in.asset_path);
  g_assert_cmpstr(out.original_path, ==, in.original_path);
  g_assert_cmpint(out.duration_ms, ==, 306000);
  g_assert_cmpint(out.created_at, ==, 1000);

  g_assert_cmpint(db_get_song(f->db, "nope", &(SongRecord){0}), ==,
                  DB_NOT_FOUND);
  song_record_clear(&in);
  song_record_clear(&out);
}

static void test_null_original_path(Fixture *f, gconstpointer u) {
  (void)u;
  SongRecord in = make_song("22222222-2222-4222-8222-222222222222", 5);
  g_free(in.original_path);
  in.original_path = NULL;
  g_assert_true(db_insert_song(f->db, &in));
  SongRecord out = {0};
  g_assert_cmpint(db_get_song(f->db, in.id, &out), ==, DB_OK);
  g_assert_null(out.original_path);
  song_record_clear(&in);
  song_record_clear(&out);
}

static void test_duplicate_song_rejected(Fixture *f, gconstpointer u) {
  (void)u;
  SongRecord s = make_song("33333333-3333-4333-8333-333333333333", 1);
  g_assert_true(db_insert_song(f->db, &s));
  g_assert_false(db_insert_song(f->db, &s)); /* primary key */
  song_record_clear(&s);
}

static void test_letters_roundtrip(Fixture *f, gconstpointer u) {
  (void)u;
  SongRecord s = make_song("44444444-4444-4444-8444-444444444444", 1);
  g_assert_true(db_insert_song(f->db, &s));

  LyricBuffer in;
  lb_init(&in);
  g_assert_true(lb_push_full(&in, 'h', 100, 0));
  g_assert_true(lb_push_full(&in, 'i', 250, 150));
  g_assert_true(lb_push_full(&in, '\n', 400, 300));
  g_assert_true(lb_push_full(&in, 0x03B1, 900, 800));    /* alpha */
  g_assert_true(lb_push_full(&in, 0x1F600, 1200, 1100)); /* astral */
  g_assert_true(db_save_letters(f->db, s.id, &in));

  LyricBuffer out;
  lb_init(&out);
  g_assert_true(lb_push(&out, 'z', 1)); /* must be cleared by load */
  g_assert_true(db_load_letters(f->db, s.id, &out));
  g_assert_cmpuint(out.len, ==, in.len);
  for (size_t i = 0; i < in.len; i++) {
    g_assert_cmpuint(out.items[i].codepoint, ==, in.items[i].codepoint);
    g_assert_cmpint(out.items[i].raw_time_ms, ==, in.items[i].raw_time_ms);
    g_assert_cmpint(out.items[i].corrected_time_ms, ==,
                    in.items[i].corrected_time_ms);
  }

  /* saving again replaces, not appends */
  lb_pop(&in);
  g_assert_true(db_save_letters(f->db, s.id, &in));
  g_assert_true(db_load_letters(f->db, s.id, &out));
  g_assert_cmpuint(out.len, ==, 4);

  /* empty save clears */
  lb_clear(&in);
  g_assert_true(db_save_letters(f->db, s.id, &in));
  g_assert_true(db_load_letters(f->db, s.id, &out));
  g_assert_cmpuint(out.len, ==, 0);

  lb_free(&in);
  lb_free(&out);
  song_record_clear(&s);
}

static void test_reopen_persists(Fixture *f, gconstpointer u) {
  (void)u;
  SongRecord s = make_song("55555555-5555-4555-8555-555555555555", 1);
  g_assert_true(db_insert_song(f->db, &s));
  LyricBuffer lb;
  lb_init(&lb);
  g_assert_true(lb_push(&lb, 'q', 42));
  g_assert_true(db_save_letters(f->db, s.id, &lb));
  db_close(f->db);

  f->db = db_open(f->path);
  g_assert_nonnull(f->db);
  LyricBuffer back;
  lb_init(&back);
  g_assert_true(db_load_letters(f->db, s.id, &back));
  g_assert_cmpuint(back.len, ==, 1);
  g_assert_cmpint(back.items[0].raw_time_ms, ==, 42);
  lb_free(&lb);
  lb_free(&back);
  song_record_clear(&s);
}

static void test_unknown_song(Fixture *f, gconstpointer u) {
  (void)u;
  LyricBuffer lb;
  lb_init(&lb);
  g_assert_true(db_load_letters(f->db, "nope", &lb));
  g_assert_cmpuint(lb.len, ==, 0);

  /* foreign keys: cannot save letters for a song that does not exist */
  g_assert_true(lb_push(&lb, 'a', 1));
  g_assert_false(db_save_letters(f->db, "nope", &lb));
  lb_free(&lb);
}

static void test_cascade_delete(Fixture *f, gconstpointer u) {
  (void)u;
  SongRecord s = make_song("66666666-6666-4666-8666-666666666666", 1);
  g_assert_true(db_insert_song(f->db, &s));
  LyricBuffer lb;
  lb_init(&lb);
  g_assert_true(lb_push(&lb, 'a', 1));
  g_assert_true(db_save_letters(f->db, s.id, &lb));

  g_assert_cmpint(db_delete_song(f->db, s.id), ==, DB_OK);
  g_assert_cmpint(db_delete_song(f->db, s.id), ==, DB_NOT_FOUND);
  g_assert_true(db_load_letters(f->db, s.id, &lb));
  g_assert_cmpuint(lb.len, ==, 0);

  /* nothing left behind in the letters table */
  sqlite3 *raw = NULL;
  g_assert_cmpint(sqlite3_open(f->path, &raw), ==, SQLITE_OK);
  sqlite3_stmt *st = NULL;
  g_assert_cmpint(
      sqlite3_prepare_v2(raw, "SELECT COUNT(*) FROM letters", -1, &st, NULL),
      ==, SQLITE_OK);
  g_assert_cmpint(sqlite3_step(st), ==, SQLITE_ROW);
  g_assert_cmpint(sqlite3_column_int(st, 0), ==, 0);
  sqlite3_finalize(st);
  sqlite3_close(raw);

  lb_free(&lb);
  song_record_clear(&s);
}

static void test_list_newest_first(Fixture *f, gconstpointer u) {
  (void)u;
  SongRecord a = make_song("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa", 100);
  SongRecord b = make_song("bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb", 200);
  g_assert_true(db_insert_song(f->db, &a));
  g_assert_true(db_insert_song(f->db, &b));

  SongRecord *list = NULL;
  size_t n = 0;
  g_assert_true(db_list_songs(f->db, &list, &n));
  g_assert_cmpuint(n, ==, 2);
  g_assert_cmpstr(list[0].id, ==, b.id);
  g_assert_cmpstr(list[1].id, ==, a.id);
  song_records_free(list, n);
  song_record_clear(&a);
  song_record_clear(&b);
}

static void test_list_empty(Fixture *f, gconstpointer u) {
  (void)u;
  SongRecord *list = (SongRecord *)0x1;
  size_t n = 99;
  g_assert_true(db_list_songs(f->db, &list, &n));
  g_assert_cmpuint(n, ==, 0);
  g_assert_null(list);
}

/* A prototype database: letters keyed by file path, user_version 0. */
static void test_migrates_prototype(Fixture *f, gconstpointer u) {
  (void)u;
  char *old_path = g_build_filename(f->dir, "proto.db", NULL);
  sqlite3 *raw = NULL;
  g_assert_cmpint(sqlite3_open(old_path, &raw), ==, SQLITE_OK);
  g_assert_cmpint(
      sqlite3_exec(raw,
                   "CREATE TABLE letters(song_id TEXT, idx INTEGER,"
                   " codepoint INTEGER, raw_time_ms INTEGER,"
                   " corrected_time_ms INTEGER, PRIMARY KEY (song_id, idx));"
                   "INSERT INTO letters VALUES('/a.mp3',0,97,10,10);",
                   NULL, NULL, NULL),
      ==, SQLITE_OK);
  sqlite3_close(raw);

  Db *db = db_open(old_path);
  g_assert_nonnull(db);
  g_assert_cmpint(db_user_version(db), ==, DB_SCHEMA_VERSION);
  db_close(db);

  g_assert_cmpint(sqlite3_open(old_path, &raw), ==, SQLITE_OK);
  sqlite3_stmt *st = NULL;
  g_assert_cmpint(sqlite3_prepare_v2(raw,
                                     "SELECT COUNT(*) FROM letters_prototype",
                                     -1, &st, NULL),
                  ==, SQLITE_OK);
  g_assert_cmpint(sqlite3_step(st), ==, SQLITE_ROW);
  g_assert_cmpint(sqlite3_column_int(st, 0), ==, 1); /* data kept */
  sqlite3_finalize(st);
  sqlite3_close(raw);
  g_free(old_path);
}

static void test_newer_schema_refused(Fixture *f, gconstpointer u) {
  (void)u;
  char *p = g_build_filename(f->dir, "future.db", NULL);
  sqlite3 *raw = NULL;
  g_assert_cmpint(sqlite3_open(p, &raw), ==, SQLITE_OK);
  g_assert_cmpint(
      sqlite3_exec(raw, "PRAGMA user_version = 99", NULL, NULL, NULL), ==,
      SQLITE_OK);
  sqlite3_close(raw);
  g_assert_null(db_open(p));
  g_free(p);
}

#define ADD(name, fn)                                                          \
  g_test_add("/db/" name, Fixture, NULL, setup, fn, teardown)

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  ADD("version", test_version);
  ADD("song_roundtrip", test_song_roundtrip);
  ADD("null_original_path", test_null_original_path);
  ADD("duplicate_song_rejected", test_duplicate_song_rejected);
  ADD("letters_roundtrip", test_letters_roundtrip);
  ADD("reopen_persists", test_reopen_persists);
  ADD("unknown_song", test_unknown_song);
  ADD("cascade_delete", test_cascade_delete);
  ADD("list_newest_first", test_list_newest_first);
  ADD("list_empty", test_list_empty);
  ADD("migrates_prototype", test_migrates_prototype);
  ADD("newer_schema_refused", test_newer_schema_refused);
  return g_test_run();
}
