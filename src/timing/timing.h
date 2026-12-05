#pragma once

#include "core/lyric_buffer.h"
#include "util/types.h"

/* raw (keystroke) time -> corrected (sung) time. Pure math: no GTK,
 * GStreamer, SQLite or GLib. */

typedef struct {
  /* Letters appear this many song-ms EARLIER than they were typed. One knob
   * covers typing lag and audio output latency (they pull in opposite
   * directions); it is tuned by ear. May be negative. */
  LyrollTimeMs offset_ms;
} TimingParams;

#define TIMING_DEFAULT_OFFSET_MS 100

TimingParams timing_default_params(void);

/* corrected = max(0, raw - offset). Monotonic in raw. */
LyrollTimeMs timing_correct(LyrollTimeMs raw_ms, const TimingParams *params);

/* Recompute every corrected_time_ms from raw_time_ms. Raw is never touched,
 * so retuning repeatedly never drifts. */
void timing_apply(LyricBuffer *lb, const TimingParams *params);
