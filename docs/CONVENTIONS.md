# Conventions

Written from what the prototype actually did. If code and this file disagree,
fix one of them.

## Language and build
- C17, `warning_level=3`, `werror=true`. GTK headers are pulled in as system
  includes (`include_type: 'system'`) so GTK's own pedantic warnings do not
  break the build.
- Meson + Ninja. `scripts/build.sh`, `run.sh`, `test.sh` wrap them.
- Formatting: `.clang-format` (LLVM style, 2 spaces, 80 columns).

## Naming
- Module prefix on every public symbol: `lb_`, `timing_`, `db_`, `library_`,
  `audio_`. Types are `CamelCase` (`LyricBuffer`, `Db`, `Library`, `Audio`),
  shared vocabulary types are `Lyroll...` (`LyrollTimeMs`).
- Opaque structs in headers; fields live in the `.c`.

## Time
- Time is `LyrollTimeMs` (`int64_t` milliseconds) everywhere. Never a float.
- `LYROLL_TIME_UNKNOWN` (-1) means "no value". Nothing may be timestamped
  with it: use `audio_song_ms()` for a value that is always usable.
- Song time, not wall-clock time. The pipeline position is song time at any
  rate (SPIKE-gstreamer-position.md). Never mix a wall clock into timestamps.

## Layering (dependencies point down)
- `util/`, `core/`, `timing/`: stdlib only. No GTK, GStreamer, SQLite, GLib.
  `core/` must survive every stage unchanged.
- `db/`, `library/`: GLib/GIO (+ SQLite). No UI.
- `audio/`: GStreamer. **No GStreamer types in `audio.h`.**
- `ui/`, `render/`, `widget/`: GTK. Only these include GTK.

## Errors and memory
- Fallible functions return `bool` (or `DbStatus` where "not found" differs
  from "failed"). Check every return code.
- Library-level functions that can fail for reasons the UI should show take
  `GError **`.
- Whoever allocates documents who frees: `g_free` for GLib strings, `free`
  for `lb_to_utf8`. Comments in the header say which.

## SQL
- Prepared statements with bound parameters only. Per connection:
  `PRAGMA foreign_keys = ON`, `PRAGMA journal_mode = WAL`.
- Schema changes bump `PRAGMA user_version` and add a migration step.

## Tests
- `g_test` for anything that links GLib. `core/` tests stay plain `assert`
  so `core/` remains GLib-free.
- Anything touching real audio, a window or relaunch behaviour is verified by
  hand and says so.

## Threads
- GStreamer callbacks run on streaming threads: never touch GTK from them.
  The audio tick runs on the main loop and polls the pipeline.
