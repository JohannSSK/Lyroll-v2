project(
  'lyroll', 'c',
  version: '0.1.0',
  meson_version: '>=1.0',
  license: 'MIT',
  default_options: [
    'c_std=c17',
    'warning_level=3',
    'werror=true',
    'buildtype=debug',
  ],
)

inc = include_directories('src')

glib = dependency('glib-2.0', version: '>=2.76')
gio = dependency('gio-2.0')
# include_type system: GTK's own headers must not trip our -Werror/-Wpedantic.
gtk = dependency('gtk4', version: '>=4.10', include_type: 'system') # GtkFileDialog
gst = dependency('gstreamer-1.0')
# libm is needed by anything using math.h. Do not rely on a static GLib/GTK
# .pc file pulling it in transitively: on a distro build it is not there.
libm = meson.get_compiler('c').find_library('m', required: false)
threads = dependency('threads')
gst_pbutils = dependency('gstreamer-pbutils-1.0')
sqlite = dependency('sqlite3')

# Toolkit-free core: stdlib only. No GTK, GStreamer, SQLite or GLib in here.
core = static_library(
  'lyroll_core',
  'src/core/coroll.c',
  'src/core/edit_history.c',
  'src/core/lines.c',
  'src/core/loop.c',
  'src/core/lrc.c',
  'src/core/lyric_buffer.c',
  'src/core/search.c',
  include_directories: inc,
)

# Lyric layout: pure C layout maths, depends only on core. No GTK.
render_lib = static_library(
  'lyroll_render',
  'src/render/lyric_view.c',
  include_directories: inc,
  link_with: core,
)

# Settings: user-visible values, defaults and bounds. Stdlib only.
settings_lib = static_library(
  'lyroll_settings',
  'src/settings/settings.c',
  include_directories: inc,
  dependencies: [libm],
)

# Timing: raw -> corrected. Pure math, depends only on core.
timing = static_library(
  'lyroll_timing',
  'src/timing/timing.c',
  include_directories: inc,
  link_with: core,
)

# Persistence: SQLite + GLib, no UI.
db_lib = static_library(
  'lyroll_db',
  'src/db/db.c',
  include_directories: inc,
  dependencies: [glib, sqlite],
  link_with: [core, settings_lib],
)

# Library/import: GLib/GIO + db, no UI.
library_lib = static_library(
  'lyroll_library',
  'src/library/library.c',
  include_directories: inc,
  dependencies: [glib, gio, gst, gst_pbutils],
  link_with: db_lib,
)

# Audio: GStreamer, no GStreamer types in the header.
audio_lib = static_library(
  'lyroll_audio',
  ['src/audio/audio.c', 'src/audio/stretch.c'],
  include_directories: inc,
  dependencies: [glib, gst],
)

# GTK layers.
# Phone viewer: protocol, server and feed. Stdlib and POSIX only (no GLib), so
# it builds and is tested without the GTK stack.
remote_lib = static_library(
  'lyroll_remote',
  [
    'src/remote/viewer_proto.c',
    'src/remote/viewer_server.c',
    'src/remote/viewer_feed.c',
  ],
  include_directories: inc,
  dependencies: [threads, libm],
  link_with: core,
)

# QR code generator, vendored from Project Nayuki (MIT). See its README.
qr_inc = include_directories('third_party/qrcodegen')
qr_lib = static_library(
  'qrcodegen',
  'third_party/qrcodegen/qrcodegen.c',
  include_directories: qr_inc,
)

ui_lib = static_library(
  'lyroll_ui',
  [
    'src/ui/app.c',
    'src/ui/editor.c',
    'src/ui/lyric_render.c',
    'src/ui/settings_dialog.c',
    'src/ui/song_list.c',
  ],
  include_directories: [inc, qr_inc],
  dependencies: [gtk, glib, libm, threads],
  link_with: [core, render_lib, timing, settings_lib, db_lib, library_lib,
              audio_lib, remote_lib, qr_lib],
)

executable(
  'lyroll',
  'src/main.c',
  include_directories: inc,
  dependencies: [gtk, glib],
  link_with: [core, render_lib, timing, settings_lib, db_lib, library_lib,
              audio_lib, ui_lib],
  # Dynamic symbols make the crash handler's backtrace readable instead of a
  # list of bare addresses.
  link_args: ['-rdynamic'],
)

# Developer tools (not installed, not tests).
executable(
  'lyroll-spike',
  'tools/spike.c',
  include_directories: inc,
  dependencies: [glib, gst],
  link_with: audio_lib,
)

executable(
  'audio_window',
  'tests/audio_window.c',
  include_directories: inc,
  dependencies: [gtk, glib],
  link_with: audio_lib,
)

if get_option('tests')
  test_lyric_buffer = executable(
    'test_lyric_buffer',
    'tests/test_lyric_buffer.c',
    include_directories: inc,
    link_with: core,
  )
  test('lyric_buffer', test_lyric_buffer)

  test_lyric_view = executable(
    'test_lyric_view',
    'tests/test_lyric_view.c',
    include_directories: inc,
    link_with: [core, render_lib],
  )
  test('lyric_view', test_lyric_view)

  test_lrc = executable(
    'test_lrc',
    'tests/test_lrc.c',
    include_directories: inc,
    link_with: [core],
  )
  test('lrc', test_lrc)

  test_edit_history = executable(
    'test_edit_history',
    'tests/test_edit_history.c',
    include_directories: inc,
    link_with: [core],
  )
  test('edit_history', test_edit_history)

  test_lines = executable(
    'test_lines',
    'tests/test_lines.c',
    include_directories: inc,
    link_with: [core],
  )
  test('lines', test_lines)

  test_search = executable(
    'test_search',
    'tests/test_search.c',
    include_directories: inc,
    link_with: [core],
  )
  test('search', test_search)

  test_loop = executable(
    'test_loop',
    'tests/test_loop.c',
    include_directories: inc,
    link_with: [core],
  )
  test('loop', test_loop)

  test_coroll = executable(
    'test_coroll',
    'tests/test_coroll.c',
    include_directories: inc,
    link_with: [core],
  )
  test('coroll', test_coroll)

  test_correction = executable(
    'test_correction',
    'tests/test_correction.c',
    include_directories: inc,
    dependencies: [glib],
    link_with: [core, timing],
  )
  test('correction', test_correction)

  # Pure C table: built from source, no GStreamer needed.
  test_stretch = executable(
    'test_stretch',
    ['tests/test_stretch.c', 'src/audio/stretch.c'],
    include_directories: inc,
  )
  test('stretch', test_stretch)

  # Viewer protocol and server: stdlib + POSIX sockets/threads, no GLib.
  viewer_sources = [
    'src/remote/viewer_proto.c',
    'src/remote/viewer_server.c',
    'src/remote/viewer_feed.c',
    'src/core/lyric_buffer.c',
  ]
  test_viewer = executable(
    'test_viewer',
    ['tests/test_viewer.c'] + viewer_sources,
    include_directories: inc,
    dependencies: [threads, libm],
  )
  test('viewer', test_viewer)

  test_db = executable(
    'test_db',
    'tests/test_db.c',
    include_directories: inc,
    dependencies: [glib, sqlite],
    link_with: [core, settings_lib, db_lib],
  )
  test('db', test_db)

  test_settings = executable(
    'test_settings',
    'tests/test_settings.c',
    include_directories: inc,
    dependencies: [glib, sqlite, libm],
    link_with: [core, settings_lib, db_lib],
  )
  test('settings', test_settings)

  test_library = executable(
    'test_library',
    'tests/test_library.c',
    include_directories: inc,
    dependencies: [glib, gio],
    link_with: [core, settings_lib, db_lib, library_lib],
  )
  test('library', test_library)

  # Full author -> save -> reload -> replay cycle. Needs a display-less GTK
  # build (no window is ever shown) plus GStreamer and SQLite.
  test_editor = executable(
    'test_editor',
    'tests/test_editor.c',
    include_directories: inc,
    dependencies: [gtk, glib, gio, gst, gst_pbutils, sqlite, libm],
    link_with: [core, render_lib, timing, settings_lib, db_lib, library_lib,
                audio_lib, ui_lib],
  )
  # The editor test builds GTK widgets but never shows a window; it accepts any
  # GDK backend, including headless Broadway. Exit code 77 means "no display",
  # which meson reports as a skip rather than a failure.
  editor_env = environment()
  editor_env.set('LYROLL_TEST_ANY_BACKEND', '1')
  test('editor', test_editor, timeout: 120, env: editor_env,
       protocol: 'exitcode')
endif
