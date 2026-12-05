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

## Widget / layer-shell

### Layer-shell is per-output

A layer-shell surface belongs to one monitor. "Show the widget" needs a
decision: current monitor, a chosen one, or all. Start with current/focused.

### Layer-shell does not work on GNOME Wayland

gtk4-layer-shell supports wlroots-based compositors (Hyprland, Sway) and
some others, but not GNOME's Mutter. Not a problem on Hyprland, but it is
the reason Libadwaita and this app are a bad mix (see DECISIONS.md).

### Layer-shell + keyboard

A display-only lyric widget should not take keyboard focus. Set keyboard
interactivity mode to none on the surface. All typing happens in the main
window.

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
