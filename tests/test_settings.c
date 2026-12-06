#undef NDEBUG /* asserts must stay active in every build type */

/* Settings: defaults, bounds, and the database round trip through a schema
 * migration. The model is pure C, so most of this needs no database; the
 * migration case proves an existing v1 library keeps its songs and letters. */

#include "db/db.h"
#include "settings/settings.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>
#include <sqlite3.h>

static void test_defaults_are_valid(void) {
  const LyrollSettings s = settings_defaults();
  assert(settings_valid(&s));
  assert(s.timing_offset_ms == 100);
  assert(s.default_rate == 1.0);
  assert(s.lyric_max_lines >= SETTINGS_LINES_MIN);
  assert(s.editor_font_size >= SETTINGS_FONT_MIN);
}

static void test_clamp_pulls_into_range(void) {
  LyrollSettings s = settings_defaults();

  s.timing_offset_ms = 100000;
  assert(settings_clamp(&s));
  assert(s.timing_offset_ms == SETTINGS_OFFSET_MAX_MS);

  s.timing_offset_ms = -100000;
  assert(settings_clamp(&s));
  assert(s.timing_offset_ms == SETTINGS_OFFSET_MIN_MS);

  /* Offsets beyond the old 500 ms cap are valid in either direction. */
  s.timing_offset_ms = 1250;
  assert(!settings_clamp(&s));
  assert(s.timing_offset_ms == 1250);
  s.timing_offset_ms = -1250;
  assert(!settings_clamp(&s));
  assert(s.timing_offset_ms == -1250);

  s.lyric_max_lines = 0;
  assert(settings_clamp(&s));
  assert(s.lyric_max_lines == SETTINGS_LINES_MIN);

  s.lyric_max_lines = 999;
  assert(settings_clamp(&s));
  assert(s.lyric_max_lines == SETTINGS_LINES_MAX);

  s.editor_font_size = 1.0;
  assert(settings_clamp(&s));
  assert(s.editor_font_size == SETTINGS_FONT_MIN);

  s.editor_font_size = 1000.0;
  assert(settings_clamp(&s));
  assert(s.editor_font_size == SETTINGS_FONT_MAX);

  s.default_rate = 0.0;
  assert(settings_clamp(&s));
  assert(s.default_rate == SETTINGS_RATE_MIN);

  s.default_rate = 99.0;
  assert(settings_clamp(&s));
  assert(s.default_rate == SETTINGS_RATE_MAX);
}

/* A NaN must not survive a round trip: comparisons against it are always
 * false, so a naive clamp would let it through and poison the layout. */
static void test_nan_is_replaced(void) {
  LyrollSettings s = settings_defaults();
  s.editor_font_size = NAN;
  s.default_rate = NAN;
  assert(settings_clamp(&s));
  assert(!isnan(s.editor_font_size));
  assert(!isnan(s.default_rate));
  assert(settings_valid(&s));
}

static void test_clamp_reports_no_change(void) {
  LyrollSettings s = settings_defaults();
  assert(!settings_clamp(&s));
  assert(settings_valid(&s));
}

static void test_equality(void) {
  LyrollSettings a = settings_defaults();
  LyrollSettings b = settings_defaults();
  assert(settings_equal(&a, &b));
  b.timing_offset_ms += 1;
  assert(!settings_equal(&a, &b));
}

static void test_offset_label(void) {
  char *plus = settings_offset_label(100);
  char *minus = settings_offset_label(-50);
  char *zero = settings_offset_label(0);
  assert(plus != NULL && strcmp(plus, "+100 ms") == 0);
  assert(minus != NULL && strcmp(minus, "-50 ms") == 0);
  assert(zero != NULL && strcmp(zero, "+0 ms") == 0);
  free(plus);
  free(minus);
  free(zero);
}

/* Nothing stored yet: the defaults come back, and that is not an error. */
static void test_db_load_without_row(Db *db) {
  LyrollSettings s;
  assert(db_load_settings(db, &s));
  const LyrollSettings expected = settings_defaults();
  assert(settings_equal(&s, &expected));
}

static void test_db_round_trip(Db *db) {
  LyrollSettings in = settings_defaults();
  in.timing_offset_ms = -175;
  in.lyric_max_lines = 6;
  in.editor_font_size = 28.0;
  in.default_rate = 0.5;

  assert(db_save_settings(db, &in));

  LyrollSettings out;
  assert(db_load_settings(db, &out));
  assert(settings_equal(&in, &out));

  /* Saving again replaces the single row rather than adding one. */
  LyrollSettings second = settings_defaults();
  assert(db_save_settings(db, &second));
  assert(db_load_settings(db, &out));
  assert(settings_equal(&second, &out));
}

/* The database must not be able to hold a config that breaks the UI. */
static void test_db_clamps_on_write(Db *db) {
  LyrollSettings bad = settings_defaults();
  bad.timing_offset_ms = 99999;
  bad.lyric_max_lines = 0;
  bad.editor_font_size = 1.0;
  assert(db_save_settings(db, &bad));

  LyrollSettings out;
  assert(db_load_settings(db, &out));
  assert(out.timing_offset_ms == SETTINGS_OFFSET_MAX_MS);
  assert(out.lyric_max_lines == SETTINGS_LINES_MIN);
  assert(out.editor_font_size == SETTINGS_FONT_MIN);
  assert(settings_valid(&out));
}

static void test_schema_version_bumped(Db *db) {
  assert(db_user_version(db) == DB_SCHEMA_VERSION);
  assert(DB_SCHEMA_VERSION == 5);
}

/* A v1 database is just songs + letters. Migrating it must keep both and add
 * the settings table. */
static void test_migrate_from_v1(const char *dir) {
  char *path = g_build_filename(dir, "v1.db", NULL);

  /* Build a v1 file by hand: the schema from the previous release. */
  sqlite3 *h = NULL;
  assert(sqlite3_open(path, &h) == SQLITE_OK);
  char *err = NULL;
  const char *v1 =
      "PRAGMA foreign_keys = ON;"
      "CREATE TABLE songs (id TEXT PRIMARY KEY, title TEXT NOT NULL,"
      " asset_path TEXT NOT NULL, original_path TEXT,"
      " duration_ms INTEGER NOT NULL DEFAULT 0,"
      " created_at INTEGER NOT NULL);"
      "CREATE TABLE letters (song_id TEXT NOT NULL"
      " REFERENCES songs(id) ON DELETE CASCADE, idx INTEGER NOT NULL,"
      " codepoint INTEGER NOT NULL, raw_time_ms INTEGER NOT NULL,"
      " corrected_time_ms INTEGER NOT NULL, PRIMARY KEY (song_id, idx));"
      "INSERT INTO songs VALUES ('s1','Kept','s1/song.mp3',NULL,5000,1);"
      "INSERT INTO letters VALUES ('s1',0,104,100,100);"
      "INSERT INTO letters VALUES ('s1',1,105,200,200);"
      "PRAGMA user_version = 1;";
  assert(sqlite3_exec(h, v1, NULL, NULL, &err) == SQLITE_OK);
  assert(sqlite3_close(h) == SQLITE_OK);

  Db *db = db_open(path);
  assert(db != NULL);
  assert(db_user_version(db) == DB_SCHEMA_VERSION);

  /* The song and both letters survived. */
  SongRecord song = {0};
  assert(db_get_song(db, "s1", &song) == DB_OK);
  assert(!song.coroll); /* the v1 songs table had no such column */
  assert(strcmp(song.title, "Kept") == 0);
  assert(song.duration_ms == 5000);
  LyricBuffer lb;
  lb_init(&lb);
  assert(db_load_letters(db, "s1", &lb));
  assert(lb.len == 2);
  assert(lb.items[0].codepoint == 'h');
  assert(lb.items[1].raw_time_ms == 200);
  lb_free(&lb);
  song_record_clear(&song);

  /* And settings now work on that file. */
  LyrollSettings s = settings_defaults();
  s.lyric_max_lines = 5;
  assert(db_save_settings(db, &s));
  LyrollSettings out;
  assert(db_load_settings(db, &out));
  assert(out.lyric_max_lines == 5);

  db_close(db);
  g_free(path);
}


/* A v2 database predates every settings column added after the first version.
 * Migrating it must leave the existing row intact and give the new columns
 * first-run values, so the app behaves the same as before the upgrade. */
static void test_migrate_from_v2(const char *dir) {
  char *path = g_build_filename(dir, "v2.db", NULL);
  /* A previous run leaves the database and its WAL sidecars behind. */
  remove(path);
  char *wal = g_strconcat(path, "-wal", NULL);
  char *shm = g_strconcat(path, "-shm", NULL);
  remove(wal);
  remove(shm);
  g_free(wal);
  g_free(shm);
  sqlite3 *h = NULL;
  assert(sqlite3_open(path, &h) == SQLITE_OK);
  char *err = NULL;
  const char *v2 =
      "CREATE TABLE songs (id TEXT PRIMARY KEY, title TEXT NOT NULL,"
      " asset_path TEXT NOT NULL, original_path TEXT,"
      " duration_ms INTEGER NOT NULL DEFAULT 0,"
      " created_at INTEGER NOT NULL);"
      "CREATE TABLE letters (song_id TEXT NOT NULL"
      " REFERENCES songs(id) ON DELETE CASCADE, idx INTEGER NOT NULL,"
      " codepoint INTEGER NOT NULL, raw_time_ms INTEGER NOT NULL,"
      " corrected_time_ms INTEGER NOT NULL, PRIMARY KEY (song_id, idx));"
      "CREATE TABLE settings (id INTEGER PRIMARY KEY CHECK (id = 1),"
      " timing_offset_ms INTEGER NOT NULL, lyric_max_lines INTEGER NOT NULL,"
      " editor_font_size REAL NOT NULL, default_rate REAL NOT NULL);"
      "INSERT INTO settings VALUES (1, 250, 7, 30.0, 0.75);"
      "PRAGMA user_version = 2;";
  const int rc = sqlite3_exec(h, v2, NULL, NULL, &err);
  if (rc != SQLITE_OK) {
    fprintf(stderr, "v2 setup failed (rc=%d): %s\n", rc,
            err != NULL ? err : "(no message)");
    sqlite3_free(err);
  }
  assert(rc == SQLITE_OK);
  assert(sqlite3_close(h) == SQLITE_OK);

  Db *db = db_open(path);
  assert(db != NULL);
  assert(db_user_version(db) == DB_SCHEMA_VERSION);

  LyrollSettings out;
  assert(db_load_settings(db, &out));
  /* What the user had before the upgrade is untouched. */
  assert(out.timing_offset_ms == 250);
  assert(out.lyric_max_lines == 7);
  assert(out.editor_font_size == 30.0);
  assert(out.default_rate == 0.75);
  /* The new columns carry first-run values. */
  assert(out.view_font_size == SETTINGS_DEFAULT_VIEW_FONT);
  assert(out.view_max_lines == SETTINGS_DEFAULT_VIEW_LINES);
  assert(out.sidebar_width == SETTINGS_DEFAULT_SIDEBAR);
  assert(out.seek_step_ms == SETTINGS_DEFAULT_SEEK_MS);
  assert(out.autosave_seconds == SETTINGS_DEFAULT_AUTOSAVE_S);
  assert(out.granularity == LYROLL_GRANULARITY_LETTER);
  assert(!out.practice_loop);
  assert(out.follow_playhead);
  /* The phone viewer is opt-in: an upgrade must never switch sharing on. */
  assert(!out.phone_viewer);

  db_close(db);
  g_free(path);
}

/* Every new field survives a save/load round trip, including the toggles. */
static void test_new_fields_round_trip(Db *db) {
  LyrollSettings s = settings_defaults();
  s.view_font_size = 64.0;
  s.view_max_lines = 9;
  s.sidebar_width = 420;
  s.seek_step_ms = 1500;
  s.autosave_seconds = 0; /* off */
  s.granularity = LYROLL_GRANULARITY_WORD;
  s.practice_loop = true;
  s.follow_playhead = false;
  s.phone_viewer = true;
  assert(db_save_settings(db, &s));

  LyrollSettings out;
  assert(db_load_settings(db, &out));
  assert(out.view_font_size == 64.0);
  assert(out.view_max_lines == 9);
  assert(out.sidebar_width == 420);
  assert(out.seek_step_ms == 1500);
  assert(out.autosave_seconds == 0);
  assert(out.phone_viewer);
  assert(out.granularity == LYROLL_GRANULARITY_WORD);
  assert(out.practice_loop);
  assert(!out.follow_playhead);
}

int main(void) {
  test_defaults_are_valid();
  test_clamp_pulls_into_range();
  test_nan_is_replaced();
  test_clamp_reports_no_change();
  test_equality();
  test_offset_label();
  printf("model ok\n");

  GError *error = NULL;
  char *dir = g_dir_make_tmp("lyroll-settings-XXXXXX", &error);
  assert(dir != NULL);
  char *path = g_build_filename(dir, "lyroll.db", NULL);
  Db *db = db_open(path);
  assert(db != NULL);

  test_db_load_without_row(db);
  test_db_round_trip(db);
  test_db_clamps_on_write(db);
  test_new_fields_round_trip(db);
  test_schema_version_bumped(db);
  db_close(db);

  test_migrate_from_v2(dir);
  test_migrate_from_v1(dir);

  g_free(path);
  g_free(dir);
  printf("ok\n");
  return 0;
}
