#pragma once

#include "core/lyric_buffer.h"
#include "settings/settings.h"
#include "util/types.h"

#include <stdbool.h>
#include <stddef.h>

/* SQLite persistence: songs + letters. GLib and SQLite, no UI.
 * Schema is documented in docs/FORMAT.md. */

#define DB_SCHEMA_VERSION 5

typedef struct Db Db;

typedef struct {
  char *id;            /* UUID string */
  char *title;         /* shown in the UI */
  char *asset_path;    /* relative to the assets root: "<id>/song.mp3" */
  char *original_path; /* where it was imported from (informational); NULL ok */
  LyrollTimeMs duration_ms; /* 0 if unknown */
  int64_t created_at;       /* unix seconds */
  /* True when the lyrics came from an .lrc through CoRoll: the text is fixed
   * and the take may be out of time order. */
  bool coroll;
} SongRecord;

typedef enum { DB_OK, DB_NOT_FOUND, DB_ERROR } DbStatus;

/* Opens (creating and migrating if needed). NULL on failure. A database
 * from the raster prototype (letters table keyed by file path, user_version
 * 0) is kept: its table is renamed to letters_prototype, not deleted. */
Db *db_open(const char *path);

/* $XDG_DATA_HOME/lyroll/lyroll.db, creating the directory. */
Db *db_open_default(void);
void db_close(Db *db); /* NULL ok */

int db_user_version(Db *db); /* -1 on error */

bool db_insert_song(Db *db, const SongRecord *song);
DbStatus db_get_song(Db *db, const char *id, SongRecord *out);
/* Newest first. Free with song_records_free(). */
bool db_list_songs(Db *db, SongRecord **out, size_t *count);
/* Also deletes the song's letters (ON DELETE CASCADE). */
DbStatus db_delete_song(Db *db, const char *id);

/* Record where a song's audio now comes from and how long it is. Used when the
 * audio is replaced: the id, title, letters and flags are not touched, because
 * they describe the song rather than the file. */
bool db_update_song_audio(Db *db, const char *id,
                          const char *original_path,
                          LyrollTimeMs duration_ms);

void song_record_clear(SongRecord *song);
void song_records_free(SongRecord *songs, size_t count);

/* Replace all letters of a song in one transaction. Fails (and changes
 * nothing) if the song does not exist. */
bool db_save_letters(Db *db, const char *song_id, const LyricBuffer *lb);

/* Clears lb, then fills it. True with an empty buffer if there are none. */
bool db_load_letters(Db *db, const char *song_id, LyricBuffer *lb);

/* The one settings row, or the defaults when this is a first run. Values are
 * clamped on the way out, so the caller always gets a usable config. */
bool db_load_settings(Db *db, LyrollSettings *out);

/* Replace the settings row, clamping first. Returns false on a failed write;
 * the caller keeps what the user saw and reports the failure. */
bool db_save_settings(Db *db, const LyrollSettings *settings);

/* Whether this song is performed in CoRoll (fixed .lrc text, performed
 * timing). False for songs that predate CoRoll. */
bool db_song_coroll(Db *db, const char *song_id, bool *out);

/* Switch a song between normal and CoRoll. The letters are not touched; the
 * caller is responsible for replacing them when the text comes from an .lrc. */
bool db_set_song_coroll(Db *db, const char *song_id, bool coroll);
