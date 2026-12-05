# Building in a locked-down sandbox

This machine has no system GTK, GStreamer or SQLite, no `apt`, and no package
mirror beyond GitHub. Everything Lyroll needs was built from source into a
private prefix. This file records how, so the environment can be rebuilt and so
the project does not silently depend on one sandbox.

`.deps/` holds the recipe and is gitignored: the artifacts are large and
machine-specific.

## The prefix

Dependencies install to a private prefix (here `/tmp/L`, which is ephemeral —
copy it somewhere durable if it matters). `source .deps/env.sh` puts it on the
relevant paths:

    LD_LIBRARY_PATH=$PREFIX/lib
    PATH=$PREFIX/bin:...
    PKG_CONFIG_PATH=$PREFIX/lib/pkgconfig:$PREFIX/share/pkgconfig
    CPPFLAGS=-I$PREFIX/include
    LDFLAGS=-L$PREFIX/lib

`/tmp` does not survive a reboot. After that, `bootstrap.sh` in this directory
rebuilds the whole prefix from GitHub tarballs (about 40 minutes).

## Configure the project against it

`.deps/native.ini` is a Meson native file that points `pkg-config` at the
prefix and adds the include and rpath flags:

    source .deps/env.sh
    meson setup build --native-file .deps/native.ini
    meson compile -C build
    meson test -C build

Without the native file Meson will not find `gtk4`, `gstreamer-1.0` or
`sqlite3`, because nothing is installed system-wide.

## Two things that are easy to get wrong

**GStreamer plugins are static.** The prefix builds GStreamer with static
plugins, so nothing registers itself at run time. `gst_init()` finds plugins
only by looking up a symbol called `gst_init_static_plugins` in the main binary
(see `gst.c:init_static_plugins`), which means the final link needs
`-rdynamic` *and* the plugin registration object:

- `.deps/gst-registrar-init.c` is a generated file that calls
  `GST_PLUGIN_STATIC_REGISTER()` for each plugin we ship. Regenerate it when
  the plugin set changes.
- The prefix's `gstreamer-1.0.pc` carries the whole link recipe in `Libs:`,
  including `-rdynamic`, so a normal `pkg-config --libs gstreamer-1.0` produces
  a binary whose plugins work.

If the app starts but `gst_element_factory_make("filesrc", ...)` returns NULL,
that linkage is the reason. A quick check:

    cc probe.c $(pkg-config --cflags --libs gstreamer-1.0) -o probe
    # probe prints the count of registered element factories

**There is no display server.** GTK is built with the Broadway backend only
(no X11, no Wayland — the Wayland protocol headers were not reachable). To look
at the UI, run the Broadway display server and point GTK at it:

    $PREFIX/bin/gtk4-broadwayd --port=8085 --address=0.0.0.0 :5
    unset XDG_RUNTIME_DIR            # both sides must agree on the socket dir
    GDK_BACKEND=broadway BROADWAY_DISPLAY=:5 ./build/lyroll

Leaving `XDG_RUNTIME_DIR` unset is what makes the client and the daemon agree
on `$HOME/.cache/broadway<N+1>.socket`. With it set, the client looks in the
wrong place and reports "Failed to open display".

Broadway is a GDK *backend*: the app is still a normal GTK application, the
browser only receives the drawing commands. On a machine with a real display
none of this is needed and `./build/lyroll` is an ordinary window.

## What is built, and why these versions

| Component | Version | Note |
| --- | --- | --- |
| GLib | 2.80.5 | Meson |
| pango / cairo / gdk-pixbuf | 1.52.2 / 1.14.2 / 2.42.10 | static; cairo hand-assembled |
| GTK | 4.10.5 | Broadway only; 4.16+ needs sassc |
| GStreamer | 1.22.8 | core + base + good, static plugins |
| mpg123 | master (`ports/cmake`) | mp3 decoder |
| SQLite | 3.55.0 | amalgamation |
| gtk4-layer-shell | not built | optional; widget falls back to a window |

GTK 4.10.5 is deliberate: 4.16 and later require `sassc` and cairo 1.18, and
neither was reachable. Nothing in Lyroll needs a newer API.

## Audio on a machine with no sound card

No ALSA, PulseAudio or JACK headers were available, so the build has no real
audio sink. `autoaudiosink` still plays: GStreamer falls back to `fakesink`,
so the clock advances in real time and the position queries are correct, but
nothing is audible. That is enough to test authoring and replay — which is why
`tests/test_editor.c` can run headless and still verify the timing behaviour.

On a normal machine `autoaudiosink` picks PulseAudio or PipeWire and the app
makes sound with no configuration.
