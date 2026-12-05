# GOTCHAS

Known failure modes and sharp edges for Lyroll. Read this before debugging
anything weird — most of these will bite at least once.

## Audio

### scaletempo + playbin + MP3 may not work

playbin's default MP3 decoder (mpg123) does not always pass rate changes
through to the output stage, so scaletempo in a playbin pipeline can silently
do nothing. Symptom: you set rate 0.5 and the audio stays at 1.0.

Fix: do NOT use playbin. Build the pipeline manually:

    filesrc ! decodebin ! audioconvert ! scaletempo ! audioconvert ! autoaudiosink

(or use playbin's audio-filter property to insert scaletempo explicitly).
Verify at 0.5x that the sound actually slows down before building anything
on top of it.

### Position vs. rate (the big one)

When playback rate != 1.0, GStreamer's reported position may be in
"song time" or in "playback/wall-clock time" depending on pipeline setup.
These are different numbers (at 0.5x, 2 real minutes = 1 song minute).

This decides how timestamps are stored. Run the isolated spike first
(see SPIKE-gstreamer-position.md) and confirm which one you get. If it is
wall-clock time, timestamps must be converted by the rate before storing.

Do not build the UI until this is answered — a wrong choice here means
silently drifting lyrics that only show up after the app is done.

### Duration is unknown right after preroll

`audio_open()` prerolls to PAUSED and then queries the length. Some demuxers
(and the mpg123 path) only answer that query after the pipeline has actually
run, so the first query returns -1 and the song list shows "no duration".

Fix (already in `audio.c`): try once after preroll, then cache the value and
retry lazily from `audio_duration_ms()` until it is known. Never overwrite a
known length with -1. At import time `library_import()` asks
`GstDiscoverer` instead, which reads the container metadata without decoding
and gets it right immediately.

The exception is a stream with no length metadata at all (raw mp3 frames
without a Xing/LAME header): that genuinely has no duration until it plays to
the end. It is not a bug.

### A file that "looks like" an mp3 may have no length

An mp3 written frame-by-frame with no Xing/VBR header has no total-sample
count. `GstDiscoverer` still reports a duration for it (it counts frames), but
`gst_element_query_duration` on the playing pipeline does not. When generating
test fixtures, a WAV has an exact length in its header and avoids the whole
problem.

## Widget / layer-shell

### Layer-shell is per-output

A layer-shell surface belongs to one monitor. "Show the widget" needs a
decision: current monitor, a chosen one, or all. Start with current/focused.

### Layer-shell does not work on GNOME Wayland

gtk4-layer-shell supports wlroots-based compositors (Hyprland, Sway) and
some others, but not GNOME's Mutter. Not a problem on Hyprland, but it is
the reason Libadwaita and this app are a bad mix (see DECISIONS.md).

### The widget must exist without layer-shell

gtk4-layer-shell is optional at build time (`dependency(..., required:
false)`). The widget falls back to an undecorated, always-on-top window that
still never takes focus. Do not make it required: then the app would not build
on GNOME-only systems or on distros that do not package the library.

### Layer-shell + keyboard

A display-only lyric widget should not take keyboard focus. Set keyboard
interactivity mode to none on the surface. All typing happens in the main
window.

## GTK

### GtkWidgetPaintable has nothing to paint when no frame was produced

On a headless backend (Broadway with no browser attached) GTK may never
produce a frame, and `gdk_paintable_snapshot()` then yields an empty node, so
`gsk_renderer_render_texture()` asserts. It is not a bug in the widget tree.
Screenshot the widget through a real client, or render the child widget
directly. Do not add workarounds to the app for this.

### Build-time detect an optional dependency

`dependency('gtk4-layer-shell-0', required: false)` returns a not-found
dependency you can test with `.found()` before adding a `-D` define. Pass the
define through `c_args:` on the library that needs it, not globally.

## Build / tooling

### compile_commands.json is required for clang-tidy

Meson does not emit it by default. Enable it at setup so clang-tidy can
find include paths and flags:

    meson setup build -Dbuildtype=debug

and make sure the compile_commands.json target is on in meson.build.
Without it, clang-tidy produces garbage or nothing.

### build/ must be gitignored from the first commit

If it is not, the first commit drags in hundreds of generated files and
every later diff is polluted. See .gitignore.

### scripts must not call gcc directly

The build/run/test scripts wrap Meson and Ninja. If a script ever contains
a hand-written "gcc ... src/*.c" line, it has drifted into being its own
build system — incremental builds, compile_commands.json, and pkg-config
all break. Meson owns compilation; the script only orchestrates it.

## C / GObject

### Manual refcounting leaks

C means no RAII. Every g_object_new / g_object_ref needs a matching
g_object_unref, and GStreamer objects need gst_object_unref. Leaks will not
crash — they accumulate. Run under valgrind regularly, not once at the end.

### PRAGMA foreign_keys is OFF by default in SQLite

SQLite ignores foreign keys unless you enable them per connection:

    PRAGMA foreign_keys = ON;

Do it in your connection wrapper, every time. Otherwise ON DELETE CASCADE
silently does nothing and deleting a song leaves orphaned lyric rows.

### SQLite integers for timestamps

Store timestamps as integer milliseconds, never floats. Floats accumulate
error and make comparisons across a long song unreliable.

## Data / files

### App owns the files

Imported MP3s are copied into assets/ and the app keeps them. Deleting from
assets/ is destructive — the original may be gone. Make delete explicit and
never auto-delete. Store paths relative to assets/ so the folder is portable.

### File moved or deleted outside the app

The user can delete or move a file in assets/ behind the app's back. On
replay, check the path exists; if not, show a clear error rather than
crashing. GFileMonitor can help, but check at load time regardless.
