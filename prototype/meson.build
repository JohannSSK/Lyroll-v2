project(
  'lyroll', 'c',
  version: '0.1.0',
  default_options: [
    'c_std=c17',
    'warning_level=3',
    'werror=true',
    'buildtype=debug',
  ],
)

deps = [
  dependency('raylib'),
  dependency('gstreamer-1.0'),
  dependency('glib-2.0'),
]

executable(
  'lyroll-proto',
  'src/main.c',
  'src/audio/audio.c',
  include_directories: include_directories('src'),
  dependencies: deps,
)
