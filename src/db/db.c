#include "db/db.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <sqlite3.h>

struct Db {
  sqlite3 *h;
};

static bool exec(sqlite3 *h, const char *sql) {
  char *err = NULL;
  if (sqlite3_exec(h, sql, NULL, NULL, &err) != SQLITE_OK) {
    g_printerr("[db] %s: %s\n", sql, err != NULL ? err : "unknown error");
    sqlite3_free(err);
    return false;
  }
  return true;
}

static sqlite3_stmt *prepare(sqlite3 *h, const char *sql) {
  sqlite3_stmt *st = NULL;
  if (sqlite3_prepare_v2(h, sql, -1, &st, NULL) != SQLITE_OK) {
    g_printerr("[db] prepare failed: %s\n  %s\n", sqlite3_errmsg(h), sql);
    return NULL;
  }
  return st;
}

static bool bind_text(sqlite3_stmt *st, int i, const char *s) {
  const int rc = (s == NULL)
                     ? sqlite3_bind_null(st, i)
                     : sqlite3_bind_text(st, i, s, -1, SQLITE_TRANSIENT);
  return rc == SQLITE_OK;
}

static int get_user_version(sqlite3 *h) {
  sqlite3_stmt *st = prepare(h, "PRAGMA user_version");
  if (st == NULL) {
    return -1;
  }
  int v = -1;
  if (sqlite3_step(st) == SQLITE_ROW) {
    v = sqlite3_column_int(st, 0);
  }
  sqlite3_finalize(st);
  return v;
}

static bool table_exists(sqlite3 *h, const char *name, bool *exists) {
  sqlite3_stmt *st =
      prepare(h, "SELECT 1 FROM sqlite_master WHERE type='table' AND name=?");
  if (st == NULL) {
    return false;
  }
  bool ok = bind_text(st, 1, name);
  if (ok) {
    const int rc = sqlite3_step(st);
    ok = (rc == SQLITE_ROW || rc == SQLITE_DONE);
    *exists = (rc == SQLITE_ROW);
  }
  sqlite3_finalize(st);
  return ok;
}

static bool migrate(sqlite3 *h) {
  const int v = get_user_version(h);
  if (v < 0) {
    return false;
  }
  if (v > DB_SCHEMA_VERSION) {
    g_printerr("[db] database is from a newer Lyroll (schema %d > %d)\n", v,
               DB_SCHEMA_VERSION);
    return false;
  }
  if (v == DB_SCHEMA_VERSION) {
    return true;
  }

  /* One transaction carries the file through every step, so a failure leaves
   * the version it started at. Steps are cumulative and cheap to read: each
   * `if` is the migration that takes the file from v to v+1. */
  if (!exec(h, "BEGIN IMMEDIATE")) {
    return false;
  }
  bool ok = true;

  if (v < 1) {
    /* A new file, or the prototype's single-table database. */
    bool has_old = false;
    ok = table_exists(h, "letters", &has_old);
    if (ok && has_old) {
      ok = exec(h, "ALTER TABLE letters RENAME TO letters_prototype");
    }
    ok = ok && exec(h, "CREATE TABLE songs ("
                       " id TEXT PRIMARY KEY,"
                       " title TEXT NOT NULL,"
                       " asset_path TEXT NOT NULL,"
                       " original_path TEXT,"
                       " duration_ms INTEGER NOT NULL DEFAULT 0,"
                       " created_at INTEGER NOT NULL)");
    ok = ok && exec(h, "CREATE TABLE letters ("
                       " song_id TEXT NOT NULL"
                       "   REFERENCES songs(id) ON DELETE CASCADE,"
                       " idx INTEGER NOT NULL,"
                       " codepoint INTEGER NOT NULL,"
                       " raw_time_ms INTEGER NOT NULL,"
                       " corrected_time_ms INTEGER NOT NULL,"
                       " PRIMARY KEY (song_id, idx))");
  }

  if (ok && v < 2) {
    /* A singleton row: the settings page always edits exactly one record. */
    ok = exec(h, "CREATE TABLE settings ("
                 " id INTEGER PRIMARY KEY CHECK (id = 1),"
                 " timing_offset_ms INTEGER NOT NULL,"
                 " lyric_max_lines INTEGER NOT NULL,"
                 " editor_font_size REAL NOT NULL,"
                 " default_rate REAL NOT NULL)");
  }

  if (ok && v < 3) {
    /* CoRoll takes are stored in the same letters table, but a reopened take
     * must render like one: unplaced characters stay hidden, and text may be
     * out of time order. */
    ok = exec(h, "ALTER TABLE songs ADD COLUMN coroll INTEGER NOT NULL"
                 " DEFAULT 0");
  }

  if (ok && v < 4) {
    /* The settings page grew: viewer text size and line count, the song list
     * width, the transport step, autosave, the replay granularity, and two
     * behaviour toggles. Each new column carries the value a first-run install
     * would have, so an existing database keeps its current behaviour. */
    ok = exec(h, "ALTER TABLE settings ADD COLUMN view_font_size REAL"
                 " NOT NULL DEFAULT " G_STRINGIFY(SETTINGS_DEFAULT_VIEW_FONT));
    ok = ok && exec(h, "ALTER TABLE settings ADD COLUMN view_max_lines INTEGER"
                       " NOT NULL DEFAULT "
                       G_STRINGIFY(SETTINGS_DEFAULT_VIEW_LINES));
    ok = ok && exec(h, "ALTER TABLE settings ADD COLUMN sidebar_width INTEGER"
                       " NOT NULL DEFAULT "
                       G_STRINGIFY(SETTINGS_DEFAULT_SIDEBAR));
    ok = ok && exec(h, "ALTER TABLE settings ADD COLUMN seek_step_ms INTEGER"
                       " NOT NULL DEFAULT "
                       G_STRINGIFY(SETTINGS_DEFAULT_SEEK_MS));
    ok = ok && exec(h, "ALTER TABLE settings ADD COLUMN autosave_seconds"
                       " INTEGER NOT NULL DEFAULT "
                       G_STRINGIFY(SETTINGS_DEFAULT_AUTOSAVE_S));
    ok = ok && exec(h, "ALTER TABLE settings ADD COLUMN granularity INTEGER"
                       " NOT NULL DEFAULT 0");
    ok = ok && exec(h, "ALTER TABLE settings ADD COLUMN practice_loop INTEGER"
                       " NOT NULL DEFAULT 0");
    ok = ok && exec(h, "ALTER TABLE settings ADD COLUMN follow_playhead"
                       " INTEGER NOT NULL DEFAULT 1");
  }

  if (ok && v < 5) {
    /* The phone viewer is opt-in, so an existing database starts with it off. */
    ok = exec(h, "ALTER TABLE settings ADD COLUMN phone_viewer INTEGER"
                 " NOT NULL DEFAULT 0");
  }

  ok = ok && exec(h, "PRAGMA user_version = " G_STRINGIFY(DB_SCHEMA_VERSION));
  if (!ok) {
    exec(h, "ROLLBACK");
    return false;
  }
  return exec(h, "COMMIT");
}

Db *db_open(const char *path) {
  g_return_val_if_fail(path != NULL, NULL);
  sqlite3 *h = NULL;
  if (sqlite3_open(path, &h) != SQLITE_OK) {
    g_printerr("[db] cannot open %s: %s\n", path,
               h != NULL ? sqlite3_errmsg(h) : "out of memory");
    sqlite3_close(h);
    return NULL;
  }
  /* Per connection. foreign_keys must be set outside a transaction. */
  if (!exec(h, "PRAGMA foreign_keys = ON") ||
      !exec(h, "PRAGMA journal_mode = WAL") || !migrate(h)) {
    sqlite3_close(h);
    return NULL;
  }
  Db *db = g_new0(Db, 1);
  db->h = h;
  return db;
}

Db *db_open_default(void) {
  char *dir = g_build_filename(g_get_user_data_dir(), "lyroll", NULL);
  if (g_mkdir_with_parents(dir, 0700) != 0) {
    g_printerr("[db] cannot create %s\n", dir);
    g_free(dir);
    return NULL;
  }
  char *path = g_build_filename(dir, "lyroll.db", NULL);
  Db *db = db_open(path);
  g_free(path);
  g_free(dir);
  return db;
}

void db_close(Db *db) {
  if (db == NULL) {
    return;
  }
  sqlite3_close(db->h);
  g_free(db);
}

int db_user_version(Db *db) {
  g_return_val_if_fail(db != NULL, -1);
  return get_user_version(db->h);
}

/* ---- songs ------------------------------------------------------------ */

bool db_insert_song(Db *db, const SongRecord *song) {
  g_return_val_if_fail(db != NULL && song != NULL, false);
  g_return_val_if_fail(song->id != NULL && song->title != NULL &&
                           song->asset_path != NULL,
                       false);
  sqlite3_stmt *st =
      prepare(db->h, "INSERT INTO songs (id, title, asset_path, original_path,"
                     " duration_ms, created_at, coroll)"
                     " VALUES (?, ?, ?, ?, ?, ?, ?)");
  if (st == NULL) {
    return false;
  }
  bool ok = bind_text(st, 1, song->id) && bind_text(st, 2, song->title) &&
            bind_text(st, 3, song->asset_path) &&
            bind_text(st, 4, song->original_path) &&
            sqlite3_bind_int64(st, 5, song->duration_ms) == SQLITE_OK &&
            sqlite3_bind_int64(st, 6, song->created_at) == SQLITE_OK &&
            sqlite3_bind_int(st, 7, song->coroll ? 1 : 0) == SQLITE_OK;
  if (ok && sqlite3_step(st) != SQLITE_DONE) {
    g_printerr("[db] insert song failed: %s\n", sqlite3_errmsg(db->h));
    ok = false;
  }
  sqlite3_finalize(st);
  return ok;
}

static void read_song_row(sqlite3_stmt *st, SongRecord *out) {
  out->id = g_strdup((const char *)sqlite3_column_text(st, 0));
  out->title = g_strdup((const char *)sqlite3_column_text(st, 1));
  out->asset_path = g_strdup((const char *)sqlite3_column_text(st, 2));
  out->original_path = g_strdup((const char *)sqlite3_column_text(st, 3));
  out->duration_ms = sqlite3_column_int64(st, 4);
  out->created_at = sqlite3_column_int64(st, 5);
  out->coroll = sqlite3_column_int(st, 6) != 0;
}

#define SONG_COLUMNS                                                           \
  "id, title, asset_path, original_path, duration_ms, created_at, coroll"

DbStatus db_get_song(Db *db, const char *id, SongRecord *out) {
  g_return_val_if_fail(db != NULL && id != NULL && out != NULL, DB_ERROR);
  sqlite3_stmt *st =
      prepare(db->h, "SELECT " SONG_COLUMNS " FROM songs WHERE id = ?");
  if (st == NULL) {
    return DB_ERROR;
  }
  DbStatus result = DB_ERROR;
  if (bind_text(st, 1, id)) {
    const int rc = sqlite3_step(st);
    if (rc == SQLITE_ROW) {
      read_song_row(st, out);
      result = DB_OK;
    } else if (rc == SQLITE_DONE) {
      result = DB_NOT_FOUND;
    } else {
      g_printerr("[db] get song failed: %s\n", sqlite3_errmsg(db->h));
    }
  }
  sqlite3_finalize(st);
  return result;
}

bool db_list_songs(Db *db, SongRecord **out, size_t *count) {
  g_return_val_if_fail(db != NULL && out != NULL && count != NULL, false);
  *out = NULL;
  *count = 0;
  sqlite3_stmt *st =
      prepare(db->h, "SELECT " SONG_COLUMNS
                     " FROM songs ORDER BY created_at DESC, rowid DESC");
  if (st == NULL) {
    return false;
  }
  GArray *rows = g_array_new(FALSE, TRUE, sizeof(SongRecord));
  int rc;
  while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
    SongRecord s;
    read_song_row(st, &s);
    g_array_append_val(rows, s);
  }
  sqlite3_finalize(st);
  if (rc != SQLITE_DONE) {
    g_printerr("[db] list songs failed: %s\n", sqlite3_errmsg(db->h));
    song_records_free((SongRecord *)rows->data, rows->len);
    g_array_free(rows, FALSE);
    return false;
  }
  *count = rows->len;
  *out = (SongRecord *)g_array_free(rows, FALSE); /* NULL when empty */
  return true;
}

DbStatus db_delete_song(Db *db, const char *id) {
  g_return_val_if_fail(db != NULL && id != NULL, DB_ERROR);
  sqlite3_stmt *st = prepare(db->h, "DELETE FROM songs WHERE id = ?");
  if (st == NULL) {
    return DB_ERROR;
  }
  DbStatus result = DB_ERROR;
  if (bind_text(st, 1, id)) {
    if (sqlite3_step(st) == SQLITE_DONE) {
      result = (sqlite3_changes(db->h) > 0) ? DB_OK : DB_NOT_FOUND;
    } else {
      g_printerr("[db] delete song failed: %s\n", sqlite3_errmsg(db->h));
    }
  }
  sqlite3_finalize(st);
  return result;
}

void song_record_clear(SongRecord *song) {
  if (song == NULL) {
    return;
  }
  g_free(song->id);
  g_free(song->title);
  g_free(song->asset_path);
  g_free(song->original_path);
  *song = (SongRecord){0};
}

void song_records_free(SongRecord *songs, size_t count) {
  for (size_t i = 0; i < count; i++) {
    song_record_clear(&songs[i]);
  }
  g_free(songs);
}

/* ---- letters ---------------------------------------------------------- */

static bool song_exists(sqlite3 *h, const char *id, bool *exists) {
  sqlite3_stmt *st = prepare(h, "SELECT 1 FROM songs WHERE id = ?");
  if (st == NULL) {
    return false;
  }
  bool ok = bind_text(st, 1, id);
  if (ok) {
    const int rc = sqlite3_step(st);
    ok = (rc == SQLITE_ROW || rc == SQLITE_DONE);
    *exists = (rc == SQLITE_ROW);
  }
  sqlite3_finalize(st);
  return ok;
}

bool db_save_letters(Db *db, const char *song_id, const LyricBuffer *lb) {
  g_return_val_if_fail(db != NULL && song_id != NULL && lb != NULL, false);
  sqlite3 *h = db->h;

  if (!exec(h, "BEGIN IMMEDIATE")) {
    return false;
  }
  bool exists = false;
  bool ok = song_exists(h, song_id, &exists);
  if (ok && !exists) {
    g_printerr("[db] cannot save letters: unknown song %s\n", song_id);
    ok = false;
  }

  if (ok) {
    sqlite3_stmt *del = prepare(h, "DELETE FROM letters WHERE song_id = ?");
    ok = (del != NULL) && bind_text(del, 1, song_id) &&
         sqlite3_step(del) == SQLITE_DONE;
    sqlite3_finalize(del);
  }

  sqlite3_stmt *ins = NULL;
  if (ok) {
    ins = prepare(h, "INSERT INTO letters (song_id, idx, codepoint,"
                     " raw_time_ms, corrected_time_ms) VALUES (?, ?, ?, ?, ?)");
    ok = (ins != NULL);
  }
  for (size_t i = 0; ok && i < lb->len; i++) {
    const TypedChar *c = &lb->items[i];
    ok = bind_text(ins, 1, song_id) &&
         sqlite3_bind_int64(ins, 2, (sqlite3_int64)i) == SQLITE_OK &&
         sqlite3_bind_int64(ins, 3, (sqlite3_int64)c->codepoint) == SQLITE_OK &&
         sqlite3_bind_int64(ins, 4, c->raw_time_ms) == SQLITE_OK &&
         sqlite3_bind_int64(ins, 5, c->corrected_time_ms) == SQLITE_OK &&
         sqlite3_step(ins) == SQLITE_DONE && sqlite3_reset(ins) == SQLITE_OK;
    if (!ok) {
      g_printerr("[db] insert letter %zu failed: %s\n", i, sqlite3_errmsg(h));
    }
  }
  sqlite3_finalize(ins);

  if (!ok) {
    exec(h, "ROLLBACK");
    return false;
  }
  if (!exec(h, "COMMIT")) {
    exec(h, "ROLLBACK");
    return false;
  }
  return true;
}

bool db_load_letters(Db *db, const char *song_id, LyricBuffer *lb) {
  g_return_val_if_fail(db != NULL && song_id != NULL && lb != NULL, false);
  lb_clear(lb);
  sqlite3_stmt *st = prepare(
      db->h, "SELECT codepoint, raw_time_ms, corrected_time_ms FROM letters"
             " WHERE song_id = ? ORDER BY idx");
  if (st == NULL) {
    return false;
  }
  bool ok = bind_text(st, 1, song_id);
  int rc = SQLITE_DONE;
  while (ok && (rc = sqlite3_step(st)) == SQLITE_ROW) {
    ok = lb_push_full(lb, (uint32_t)sqlite3_column_int64(st, 0),
                      sqlite3_column_int64(st, 1), sqlite3_column_int64(st, 2));
  }
  if (ok && rc != SQLITE_DONE) {
    g_printerr("[db] load letters failed: %s\n", sqlite3_errmsg(db->h));
    ok = false;
  }
  sqlite3_finalize(st);
  if (!ok) {
    lb_clear(lb);
    return false;
  }
  /* The mode lives on the song, so the caller does not have to remember it
   * when reloading a take. */
  bool coroll = false;
  if (db_song_coroll(db, song_id, &coroll)) {
    lb->coroll = coroll;
  }
  return true;
}

/* ---- CoRoll mode ----------------------------------------------------- */

bool db_song_coroll(Db *db, const char *song_id, bool *out) {
  g_return_val_if_fail(db != NULL && song_id != NULL && out != NULL, false);
  *out = false;
  sqlite3_stmt *st =
      prepare(db->h, "SELECT coroll FROM songs WHERE id = ?");
  if (st == NULL) {
    return false;
  }
  bool ok = bind_text(st, 1, song_id);
  if (ok) {
    const int rc = sqlite3_step(st);
    if (rc == SQLITE_ROW) {
      *out = sqlite3_column_int(st, 0) != 0;
    } else if (rc != SQLITE_DONE) {
      ok = false;
    }
  }
  sqlite3_finalize(st);
  return ok;
}

bool db_set_song_coroll(Db *db, const char *song_id, bool coroll) {
  g_return_val_if_fail(db != NULL && song_id != NULL, false);
  sqlite3_stmt *st =
      prepare(db->h, "UPDATE songs SET coroll = ? WHERE id = ?");
  if (st == NULL) {
    return false;
  }
  bool ok = sqlite3_bind_int(st, 1, coroll ? 1 : 0) == SQLITE_OK &&
            bind_text(st, 2, song_id) &&
            sqlite3_step(st) == SQLITE_DONE;
  sqlite3_finalize(st);
  return ok;
}

/* ---- settings -------------------------------------------------------- */

bool db_load_settings(Db *db, LyrollSettings *out) {
  g_return_val_if_fail(db != NULL && out != NULL, false);
  *out = settings_defaults();

  sqlite3_stmt *st =
      prepare(db->h, "SELECT timing_offset_ms, lyric_max_lines,"
                     " editor_font_size, default_rate, view_font_size,"
                     " view_max_lines, sidebar_width, seek_step_ms,"
                     " autosave_seconds, granularity, practice_loop,"
                     " follow_playhead, phone_viewer"
                     " FROM settings WHERE id = 1");
  if (st == NULL) {
    return false;
  }

  LyrollSettings s = settings_defaults();
  const int rc = sqlite3_step(st);
  if (rc == SQLITE_ROW) {
    s.timing_offset_ms = sqlite3_column_int64(st, 0);
    s.lyric_max_lines = (size_t)sqlite3_column_int64(st, 1);
    s.editor_font_size = sqlite3_column_double(st, 2);
    s.default_rate = sqlite3_column_double(st, 3);
    s.view_font_size = sqlite3_column_double(st, 4);
    s.view_max_lines = (size_t)sqlite3_column_int64(st, 5);
    s.sidebar_width = (int)sqlite3_column_int64(st, 6);
    s.seek_step_ms = sqlite3_column_int64(st, 7);
    s.autosave_seconds = (int)sqlite3_column_int64(st, 8);
    s.granularity = (LyrollGranularity)sqlite3_column_int64(st, 9);
    s.practice_loop = sqlite3_column_int64(st, 10) != 0;
    s.follow_playhead = sqlite3_column_int64(st, 11) != 0;
    s.phone_viewer = sqlite3_column_int64(st, 12) != 0;
  } else if (rc != SQLITE_DONE) {
    sqlite3_finalize(st);
    return false;
  }
  sqlite3_finalize(st);

  /* A hand-edited or truncated file must not produce a broken UI. */
  (void)settings_clamp(&s);
  *out = s;
  return true;
}

bool db_save_settings(Db *db, const LyrollSettings *settings) {
  g_return_val_if_fail(db != NULL && settings != NULL, false);
  LyrollSettings s = *settings;
  (void)settings_clamp(&s);

  sqlite3_stmt *st =
      prepare(db->h, "INSERT INTO settings (id, timing_offset_ms,"
                     " lyric_max_lines, editor_font_size, default_rate,"
                     " view_font_size, view_max_lines, sidebar_width,"
                     " seek_step_ms, autosave_seconds, granularity,"
                     " practice_loop, follow_playhead, phone_viewer)"
                     " VALUES (1, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"
                     " ON CONFLICT(id) DO UPDATE SET"
                     " timing_offset_ms = excluded.timing_offset_ms,"
                     " lyric_max_lines = excluded.lyric_max_lines,"
                     " editor_font_size = excluded.editor_font_size,"
                     " default_rate = excluded.default_rate,"
                     " view_font_size = excluded.view_font_size,"
                     " view_max_lines = excluded.view_max_lines,"
                     " sidebar_width = excluded.sidebar_width,"
                     " seek_step_ms = excluded.seek_step_ms,"
                     " autosave_seconds = excluded.autosave_seconds,"
                     " granularity = excluded.granularity,"
                     " practice_loop = excluded.practice_loop,"
                     " follow_playhead = excluded.follow_playhead,"
                     " phone_viewer = excluded.phone_viewer");
  if (st == NULL) {
    return false;
  }

  bool ok = sqlite3_bind_int64(st, 1, s.timing_offset_ms) == SQLITE_OK &&
            sqlite3_bind_int64(st, 2, (sqlite3_int64)s.lyric_max_lines) ==
                SQLITE_OK &&
            sqlite3_bind_double(st, 3, s.editor_font_size) == SQLITE_OK &&
            sqlite3_bind_double(st, 4, s.default_rate) == SQLITE_OK &&
            sqlite3_bind_double(st, 5, s.view_font_size) == SQLITE_OK &&
            sqlite3_bind_int64(st, 6, (sqlite3_int64)s.view_max_lines) ==
                SQLITE_OK &&
            sqlite3_bind_int64(st, 7, s.sidebar_width) == SQLITE_OK &&
            sqlite3_bind_int64(st, 8, s.seek_step_ms) == SQLITE_OK &&
            sqlite3_bind_int64(st, 9, s.autosave_seconds) == SQLITE_OK &&
            sqlite3_bind_int64(st, 10, (sqlite3_int64)s.granularity) ==
                SQLITE_OK &&
            sqlite3_bind_int64(st, 11, s.practice_loop ? 1 : 0) == SQLITE_OK &&
            sqlite3_bind_int64(st, 12, s.follow_playhead ? 1 : 0) == SQLITE_OK &&
            sqlite3_bind_int64(st, 13, s.phone_viewer ? 1 : 0) == SQLITE_OK;
  if (ok) {
    ok = sqlite3_step(st) == SQLITE_DONE;
  }
  sqlite3_finalize(st);
  return ok;
}

bool db_update_song_audio(Db *db, const char *id,
                          const char *original_path,
                          LyrollTimeMs duration_ms) {
  g_return_val_if_fail(db != NULL && id != NULL, false);
  sqlite3_stmt *st = prepare(db->h, "UPDATE songs SET original_path = ?,"
                                     " duration_ms = ? WHERE id = ?");
  if (st == NULL) {
    return false;
  }
  bool ok = bind_text(st, 1, original_path) &&
            sqlite3_bind_int64(st, 2, duration_ms) == SQLITE_OK &&
            bind_text(st, 3, id);
  if (ok && sqlite3_step(st) != SQLITE_DONE) {
    g_printerr("[db] update song audio failed: %s\n", sqlite3_errmsg(db->h));
    ok = false;
  }
  sqlite3_finalize(st);
  return ok;
}
