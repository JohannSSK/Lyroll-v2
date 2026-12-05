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
sqlite = dependency('sqlite3')

# Toolkit-free core: stdlib only. No GTK, GStreamer, SQLite or GLib in here.
core = static_library(
  'lyroll_core',
  'src/core/lyric_buffer.c',
  include_directories: inc,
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
  link_with: core,
)

# Library/import: GLib/GIO + db, no UI.
library_lib = static_library(
  'lyroll_library',
  'src/library/library.c',
  include_directories: inc,
  dependencies: [glib, gio],
  link_with: db_lib,
)

# Audio: GStreamer, no GStreamer types in the header.
audio_lib = static_library(
  'lyroll_audio',
  'src/audio/audio.c',
  include_directories: inc,
  dependencies: [glib, gst],
)

executable(
  'lyroll',
  'src/main.c',
  include_directories: inc,
  dependencies: [gtk, glib],
  link_with: [core, timing, db_lib, library_lib, audio_lib],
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

  test_correction = executable(
    'test_correction',
    'tests/test_correction.c',
    include_directories: inc,
    dependencies: [glib],
    link_with: [core, timing],
  )
  test('correction', test_correction)

  test_db = executable(
    'test_db',
    'tests/test_db.c',
    include_directories: inc,
    dependencies: [glib, sqlite],
    link_with: [core, db_lib],
  )
  test('db', test_db)

  test_library = executable(
    'test_library',
    'tests/test_library.c',
    include_directories: inc,
    dependencies: [glib, gio],
    link_with: [core, db_lib, library_lib],
  )
  test('library', test_library)
endif
