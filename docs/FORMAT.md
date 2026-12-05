# Data format (schema version 3)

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
| `coroll` | 1 when the song is performed in CoRoll, 0 otherwise |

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

## CoRoll takes
A CoRoll song stores its letters in the same `letters` table as any other
song. A take is a typing test: the `.lrc` supplies the words, drawn as faint
ghost text, and the user types over them at their own pace.

- The text is the `.lrc`'s. Only the **time of each key press** is stored, as
  `raw_time_ms` and `corrected_time_ms`.
- Every character is taken in order, including the `'\n'` between lines, so
  Enter is typed like any other key. Backspace or plain Left un-types the last
  character; Alt+Left un-types the previous word and adjacent whitespace.
- Ordinary key presses or plain Right advance one character. Alt+Right completes
  the rest of the current word, or skips intervening whitespace and completes
  the next word; those characters share the current song time. A take that
  stops halfway stores exactly what was entered.
- If typing outlives the song, the remainder collapses to the song's end, so
  the result never runs past the audio. Typing ahead of the audio keeps the
  real (earlier) times, so a fast typist is stored at their own pace.
- The stored buffer is the typed prefix, so its length grows as the user types.
  `songs.coroll` marks it, and a reopened take still renders as ghost text.

The `.lrc` itself is not copied into the library: it is read once and the
words become the take's text. Re-importing the same `.lrc` and typing again
replaces the take.

## settings
One row, always `id = 1`; the table is a singleton so there is no ambiguity
about which row wins.

| column | meaning | range |
|---|---|---|
| `timing_offset_ms` | shifts letter appearance (positive earlier, negative later) | -5000 … 5000 |
| `lyric_max_lines` | lines kept on screen in the editor | 1 … 8 |
| `editor_font_size` | lyric text size in the editor, points | 8 … 96 |
| `default_rate` | playback rate a song starts at | 0.25 … 2.0 |

A missing row means "first run": the app uses its built-in defaults and does
not write anything until the user applies the settings page. Values outside
the ranges (a hand-edited file, a truncated write) are clamped on load and
written back. The settings page is the only writer during normal use.

## Edit policy (current behaviour, NOT a final decision)
The saved data is the final text only. Backspace discards the deleted
letter's timing; retyped letters get new times from the current song
position. New typing always appends, so `idx` order is not necessarily time
order. Whether to keep edit history is still open.

## Migration
Migrations are cumulative steps applied inside one transaction, so a file at
any earlier version is carried forward to the current one.

| from | to | what happens |
|---|---|---|
| 0 | 1 | `songs` and `letters` created. The prototype's single `letters` table (keyed by file path) is renamed to `letters_prototype`, kept but never read. |
| 1 | 2 | `settings` created. Songs and letters are untouched. |
| 2 | 3 | `songs.coroll` added, defaulting to 0, so every existing song stays in normal mode. |

`user_version` 0 is either a new file or the prototype database. A database
with a newer `user_version` than the program knows is refused, not modified.
