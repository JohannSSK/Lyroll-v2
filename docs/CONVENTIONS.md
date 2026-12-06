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
- `render/`: layout maths for the lyric stage. Pure C on top of `core/`; no
  GTK, so the same numbers drive the window and the display widget and can be
  tested headlessly.
- `ui/`, `widget/`: GTK. Only these include GTK.
- `remote/`: the phone viewer's protocol, server and feed. Depends on `core/`
  and on POSIX sockets and threads only. No GTK, no GLib, no SQLite, no
  `ui/` includes, so the server builds and is tested over real sockets without
  the GTK stack. The UI calls into it; it never calls back into the UI. The
  wire format is `docs/PROTOCOL.md`, and the phone app is `android/`.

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
- Anything touching real audio or a window is driven from a test that does not
  need a person: `tests/test_editor.c` imports a generated WAV, authors letters
  through the real `Editor`, saves, reloads and replays. It builds GTK widgets
  but never shows a window, so it runs headlessly; with no GDK display at all
  it exits 77 and meson reports a skip.
- A keystroke stamp may repeat when typing outruns the clock (at 0.25x, song
  time advances a quarter as fast as the keyboard). Tests assert monotonic,
  not strictly increasing.

## Threads
- GStreamer callbacks run on streaming threads: never touch GTK from them.
  The audio tick runs on the main loop and polls the pipeline.
- The audio tick is installed once per editor (`audio_set_tick`) and drives the
  transport, the scrubber and the lyric clock; the display widget runs its own
  small timer for the same purpose so it keeps working if the window closes.
- The phone viewer's server runs its own threads (`src/remote/`). Those threads
  never touch GTK or the editor. The editor publishes from the main loop with
  `viewer_server_publish_song()` and `viewer_server_publish_playhead()`, which
  build the message on the caller's thread and send it under the server's
  mutex. The window polls `viewer_server_has_viewer()` on a timer.
