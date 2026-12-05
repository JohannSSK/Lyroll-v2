# Data format (schema version 1)

Stored in `$XDG_DATA_HOME/lyroll/lyroll.db` (usually
`~/.local/share/lyroll/lyroll.db`). Audio lives in
`$XDG_DATA_HOME/lyroll/assets/<uuid>/song.mp3`.

## songs
| column | meaning |
|---|---|
| `id` | UUID, primary key |
| `title` | file name without extension at import time |
| `asset_path` | relative to the assets root: `<id>/song.mp3` |
| `original_path` | where it was imported from; informational only |
| `duration_ms` | 0 if unknown |
| `created_at` | unix seconds |

## letters
`(song_id, idx)` is the primary key; `song_id` references `songs(id)` with
`ON DELETE CASCADE`.

| column | meaning |
|---|---|
| `idx` | position in the typed text (0-based) |
| `codepoint` | Unicode code point; 10 is Enter |
| `raw_time_ms` | song time of the keystroke. Never changes |
| `corrected_time_ms` | estimated sung time, derived from raw by `timing/` |

`corrected_time_ms` is a cache: it can always be recomputed from
`raw_time_ms`, so the heuristic can be retuned without retyping.

## Edit policy (current behaviour, NOT a final decision)
The saved data is the final text only. Backspace discards the deleted
letter's timing; retyped letters get new times from the current song
position. New typing always appends, so `idx` order is not necessarily time
order. Whether to keep edit history is still open.

## Migration
`user_version` 0 is either a new file or the prototype's single `letters`
table keyed by file path. The prototype table is renamed to
`letters_prototype` (kept, not read). A database with a newer
`user_version` than the program knows is refused, not modified.
