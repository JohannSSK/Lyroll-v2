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

## Playback quality

### Stretch settings depend on the rate, and rate changes ramp

Decision: the scaletempo settings (stride, overlap, search) come from one
table in `src/audio/stretch.c`, keyed on the playback rate. A rate change
ramps the output down over 40 ms, seeks, and ramps back up. The sink chain
gets an `audioresample` before the output, and a `volume` element for the
ramp.

Reason: the defaults suit near-normal speed. At 0.25x and 0.5x the stretch
artefacts are most audible, so slower rates get a longer search and more
overlap. The ramp hides the click from the flushing seek. The resampler gives
the sink a rate it accepts on fixed-rate devices.

Status: the table values are starting points, not measured. They must be tuned
by ear before anyone relies on them. The ramp blocks the main thread for 40 ms
on each rate change while playing; that is a known cost.

Not done: a higher-quality stretch element (rubberband). Its handling of
playback-rate seeks is unconfirmed, and it needs a build of gst-plugins-bad that
the sandbox does not have. Do it after confirming that behaviour.

## Audio: optional elements

Decision: `audioresample` is created with `make_optional_element()` and the
pipeline links through it only when it exists. Every other element stays
required.

Reason: PR #26 added the resampler as a hard requirement, and the code was
merged without ever being built or run. On any GStreamer installation that
does not ship the plugin — a static registry, a minimal embedded build, or a
sandbox whose plugin path is incomplete — `audio_new()` returned NULL and the
whole application failed to start. A playback refinement must never be able to
cause a total outage; without the resampler the sink negotiates the file's own
rate, which is right on most devices.

Verified: this sandbox's GStreamer cannot load `audioresample` at all, so the
failure was reproduced directly (`gst_element_factory_find` returns NULL while
six other pipeline elements resolve). With the fix the app starts, the editor
constructs, and all nine new actions run with no criticals.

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

## Companion viewer

### A second app that only receives and displays

Decision: the phone app (`android/`, "Lyroll Viewer") is a native app that
receives the lyrics of the song playing on the desktop and shows them. It does
not play audio, edit letters, or manage the library. Not a wrapper around a web
page, and not a port of Lyroll.

Reason: the desktop is the only place where typing, timing and playback
happen, so the phone only needs the timeline and the playhead. A read-only
client has a small surface, and cannot corrupt a library.

### Wire format is in docs/PROTOCOL.md, version 1

Decision: JSON over WebSocket, with a version number and a rule that unknown
fields and types are ignored. Both apps follow `docs/PROTOCOL.md`.

### Viewer is off by default and LAN-only

Decision: the desktop listens only when the user turns the viewer on, binds to
the local network, and uses a random token shown as a QR code.

Accepted risk for version 1: traffic is plain `ws://`, so anyone on the same
network can read lyrics and the token. The desktop's settings text must say the
viewer is for trusted networks. Encryption is a later version.

### Phone keeps its own clock between updates

Decision: the desktop sends the playhead about 5 times a second and on every
change. The viewer advances the position with its monotonic clock between
messages, and uses `seq` to discard out-of-order updates.

Reason: smooth display on a slow link, without the desktop sending every frame.

### Defaults chosen before the user confirmed them

Minimum Android version 8.0 (API 26). App name "Lyroll Viewer". Both can change
without touching the protocol.

### Not verified

No code exists yet on either side, so nothing is built or tested. The protocol
is checked only by reading it. Each message needs a test on the desktop side,
and the viewer needs a test against the same fixtures before the protocol is
treated as stable.

### Sharing is a window and a shortcut, not a settings option (for now)

Decision: Ctrl+Shift+V starts or stops sharing. The window shows the pairing code
as a QR code, the pairing text, and whether a phone is connected. Closing the
window stops sharing.

Reason: a settings toggle would need a database schema change and a dialog
change, which cannot be checked without a GTK build. The shortcut keeps the
first version small and makes the pairing code visible when it is needed.

Fixed port 47600, so a saved pairing keeps working. A clash shows an error.

### The remote layer uses POSIX and no GLib

Decision: `src/remote/` uses POSIX sockets, pthreads and a small SHA-1 and
base64 instead of GIO's socket and HTTP pieces. The layering rule for
`util/`, `core/` and `timing/` (stdlib only) is extended to `remote/`, which
also stays free of GTK.

Reason: it builds and runs its end-to-end test with nothing but a C compiler,
so the protocol is checked in CI without the GTK stack. The cost is a small
amount of socket code that GIO would otherwise supply.

### Sharing copies state on each tick, not on each change

Decision: the editor compares a fingerprint of the song (id, title, every letter
and time) with the last one sent, once per 33 ms tick. Any change to the letters
is then sent, with no hook at each edit path.

Reason: the edit paths (typing, backspace, undo, redo, clear, CoRoll, reloads)
are many and easy to miss one of. The fingerprint costs a loop over the letters
per tick, which is small for a song.

### Not verified

The GTK side (editor and app) is written but has not been compiled: the GTK
headers are not in the sandbox. The protocol, server, feed and QR code are
built and tested here. The QR code was checked by decoding it with an
independent decoder (zxing-cpp).
