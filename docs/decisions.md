# DECISIONS

Why Lyroll is built the way it is. Each entry records the choice and the
reasoning, so these are not re-litigated or accidentally reversed later.
Format is deliberately short: decision, reason, and what was rejected.

## Language and bindings

### C, not C++

Decision: implement in C, calling all libraries through their native C APIs.

Reason: GTK 4, Libadwaita, GStreamer, SQLite, GSettings and gtk4-layer-shell
are all C libraries. C++ would mean either gtkmm (a binding) or writing
C-style C++ around GObject, which fights the grain. C matches the stack.

Rejected: C++ with gtkmm (extra binding layer, two idioms in one codebase);
C++ with raw C APIs (C-style C++ — no real benefit over C here).

### No gtkmm, no hand-written C/C++ boundary

Decision: one language, C. No extern "C" boundary we own.

Reason: every library already ships as a C library. We gain nothing by
writing our own C files for a C++ app to call.

## GUI

### Plain GTK 4, not Libadwaita

Decision: GTK 4 only. Libadwaita is excluded.

Reason: Lyroll targets Hyprland, not GNOME. Libadwaita imposes GNOME
HIG/Adwaita theming and is tied to the GNOME ecosystem; it also does not
work with layer-shell on GNOME Wayland. Plain GTK 4 keeps the app native
to a wlroots compositor.

Rejected: GTK 4 + Libadwaita (GNOME look, wrong integration target).

### C for the GUI, not Rust/Vala/Python

Decision: same language as the rest of the app.

Reason: one toolchain, one build system, no bindings. (See "C, not C++".)

## Audio

### GStreamer as the audio engine

Decision: GStreamer via its C API.

Reason: native to the GTK/GLib stack we already use; scaletempo gives
pitch-preserving slow-down; position queries drive lyric sync. One engine
for playback, speed and timing.

Rejected: libmpv, libVLC (less native to the stack, awkward bindings);
assembling SoundTouch/Rubber Band by hand (more work, more code).

### Manual pipeline, not playbin

Decision: build the pipeline explicitly; do not rely on playbin defaults.

Reason: playbin's MP3 decoder can swallow rate changes so scaletempo does
nothing (see GOTCHAS.md). Explicit pipeline guarantees scaletempo is in
the path.

### gst-libav not in v1

Decision: baseline plugins only.

Reason: v1 imports MP3, which gst-plugins-good already decodes. gst-libav
is the escape hatch the first time a non-MP3 file fails.

## Data

### SQLite for metadata and lyrics

Decision: SQLite via libsqlite3, not sidecar JSON.

Reason: fine-grained letter timestamps mean many rows per song; queries
(current line, words in a line, all letters of a word) are natural in SQL.
One file, transactional, easy backup.

Rejected: sidecar JSON per song (no querying, awkward for letter-level
data, manual consistency with assets/).

### Installed layout, not portable

Decision: database lives in the XDG data dir; assets are app-owned.

Reason: conventional for an installed GTK app; separates app state from
user files. Consistent with the app being installed, not a folder you carry
around.

### Assets are app-owned; imported MP3s are copied in

Decision: on import, the MP3 is copied into assets/ and the app keeps it.

Reason: the app becomes self-contained — deleting or moving the original
does not break it. The user is deliberately importing a song to annotate,
not pointing a player at an existing library, so duplication is acceptable.

Rejected: referencing the user's original file in place (breaks if the file
moves; argues with the self-contained goal). Note: this means deleting from
assets/ is destructive — see GOTCHAS.md.

### UUID for song id

Decision: each imported song gets a UUID (g_uuid_string_random), used as
the folder name and DB key.

Reason: every import is its own annotation session; a UUID is simplest and
collision-free. A content hash would dedupe re-imports of the same file,
but that is not a goal.

Rejected: content hash (dedupe is not wanted; hashing adds work).

### Letter-level timing, words as a view

Decision: letters are the stored unit; word mode is a grouping of letters.

Reason: letter-level was chosen as the v1 target, and word mode is wanted
later. Storing letters and deriving words makes "add word mode" a render
toggle, not a migration. The reverse (store words, derive letters) would
be a schema change plus re-authoring.

### Raw and corrected timestamps both stored

Decision: keep the raw keystroke time AND the corrected sung time.

Reason: the correction heuristic will be tuned repeatedly. Keeping raw
times means re-tuning never requires re-typing all the lyrics.

### Type-mode authoring

Decision: v1 authoring is type-mode (user types while the song plays
slowed down).

Reason: chosen as the v1 flow. Tap-mode and line anchors are later options
if typing lag is too large (see the timing spike).

### Highlight granularity follows the rate

Decision: while the song plays slowed (authoring) the highlight covers one
letter; at 1x (replay) it covers the whole word. The user can pin either with
the Letters/Words button in the transport.

Reason: the stored unit is a letter, and a letter is what you need to see
while you are placing it. At full speed a letter highlight is gone in under
100 ms, which reads as flicker, so the replay view widens to the word that
contains the current letter. Pinning exists because "the app guesses" is
worse than "the app defaults" when the user disagrees.

Rejected: always letters (unreadable at 1x); always words (no per-letter
feedback while authoring); a preferences dialog for one knob.

### Layout maths live outside the GTK layer

Decision: `render/lyric_view.c` computes the visible text, the scroll
position and the highlighted byte spans from (buffer, song time) alone. The
GTK widgets only draw what it returns.

Reason: the same numbers have to drive two different surfaces (window and
display widget) and both authoring and replay. Keeping the maths GTK-free
means it is unit-tested (`tests/test_lyric_view.c`) and cannot drift between
the two surfaces.

Rejected: each widget computing its own layout.

## Widget

### Two surfaces: main window + layer-shell widget

Decision: one process, a normal GTK window for all interaction, plus an
optional display-only layer-shell surface.

Reason: authoring is focused, interactive work (a window); glancing at
lyrics on replay is display work (a widget). Different jobs, different
surfaces. One process and one player keep them in sync.

### Widget is display-only

Decision: the widget never takes input or keyboard focus.

Reason: typing into a layer-shell surface is bad UX. All authoring happens
in the main window.

### The widget degrades without layer-shell

Decision: the widget uses gtk4-layer-shell when the build has it and the
compositor supports it. Otherwise it is an undecorated, always-on-top,
non-focusable window. In both cases it never takes input.

Reason: layer-shell is a wlroots contract that GNOME's Mutter does not
implement, and the display-only behaviour (glanceable lyrics that do not
steal focus) is worth having even without layer placement. Making the
dependency optional also keeps the build working on machines that do not
package gtk4-layer-shell.

Rejected: hard-requiring gtk4-layer-shell (breaks GNOME and minimal
installs); dropping the widget on those systems (it is a v1 exit criterion).

### One player, shared state

Decision: the main window owns GStreamer; the widget is a view onto the
same state.

Reason: two players would drift apart. One source of truth for position
and current letter.

## Settings

### Preferences in a GKeyFile, not the database

Decision: user preferences live in `$XDG_CONFIG_HOME/lyroll/settings.ini`,
read and written with GKeyFile in `src/settings/`. They are not in SQLite.

Reason: preferences describe the user, not the songs. Keeping them out of the
database means no schema change and no migration, and the file can be
inspected or copied by hand. GKeyFile is GLib only, so the module is
testable headlessly like `db/` and `library/`.

Rejected: a `settings` table (a schema bump for six values, and it ties
preferences to one database file); GSettings (needs a compiled schema
installed before the app runs, which the sandbox build cannot do without
extra steps).

### Settings are a window, applied on change

Decision: a Settings window opened from the header bar or Ctrl+comma. Each
control applies at once and saves at once. There is no OK or Apply button.

Reason: the values are small and reversible, and a Save step is one more thing
to forget. Changes reach the editor through `editor_apply_settings()`.

Rejected: a preferences dialog with Apply (more clicks for no gain).

### The settings window is not an application window

Decision: it is transient for the main window but not added to the
GtkApplication. The App destroys it on shutdown.

Reason: a hide-on-close window that belongs to the application counts as an
application window, so the process would keep running after the main window
closed.

## Scope

### No mp3 fetcher

Decision: the app imports user-provided files only. No search-and-download.

Reason: fetching copyrighted audio is a piracy feature; it makes the
project unshippable (GitHub, distros, Flathub). Dropped deliberately so it
is not re-added later.

### v1 exit criteria

Decision: v1 is done when import -> author letters at 0.25x -> replay at 1x
lands letters on the beat (within tolerance), lyrics persist in SQLite and
reload on launch, and the widget toggles on and shows the current letter.
Everything else (animations, .lrc export, multi-monitor, better time-stretch)
is post-v1.
