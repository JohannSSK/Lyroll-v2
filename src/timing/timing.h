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

/* ---- correcting a letter after the fact ------------------------------ */

/* A take is typed in one pass, so a single mistimed letter used to be
 * unfixable: retyping it re-stamped everything after it with the current
 * audio position. These functions move one letter's time instead, which is a
 * local edit rather than a re-take.
 *
 * Only `corrected_time_ms` moves. `raw_time_ms` stays as the record of what
 * actually happened, per the format's rule that a cache can always be rebuilt
 * from raw. A nudge therefore never destroys the keystroke history. */

/* How far one nudge moves a letter. 10 ms matches the finest resolution an
 * .lrc file can store, so a nudge lands on a value an export can keep. */
#define TIMING_NUDGE_MS 10

/* Move letter `index` of `lb` later (positive delta) or earlier (negative).
 * The result is clamped to 0 and to the neighbouring letters' corrected times,
 * so a nudge can never reorder the take (a letter may share a neighbour's
 * time, which happens naturally when two keys are pressed in one tick).
 *
 * Returns false for an out-of-range index or a zero delta. */
bool timing_nudge_letter(LyricBuffer *lb, size_t index, LyrollTimeMs delta_ms);

/* Move every letter at or after `index` by `delta_ms`, clamped to 0. This is
 * for "the whole rest of the take is early": one edit instead of hundreds. */
bool timing_shift_from(LyricBuffer *lb, size_t index, LyrollTimeMs delta_ms);

/* The letter whose corrected time is nearest `t_ms`, within `window_ms`; or
 * (size_t)-1 when nothing is close enough. Used to decide what a nudge in the
 * lyric view should apply to. */
size_t timing_nearest_letter(const LyricBuffer *lb, LyrollTimeMs t_ms,
                             LyrollTimeMs window_ms);
