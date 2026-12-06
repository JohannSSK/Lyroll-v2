#pragma once

#include <stdbool.h>

#include "util/types.h"

/* The practice loop: two points in a song, and whether the playhead has run
 * past the end of the passage.
 *
 * Pure C and deliberately dumb: it knows nothing about audio or widgets, so
 * the rule "when do I jump back, and to where" can be tested exactly. The
 * editor asks it this on every tick.
 *
 * Times are song milliseconds. `end_ms` is exclusive: at exactly end_ms the
 * passage is over and the loop restarts. */

typedef struct {
  LyrollTimeMs start_ms;
  LyrollTimeMs end_ms;
  bool active; /* false: no loop set, nothing to restart */
} PracticeLoop;

/* A loop with nothing set. */
PracticeLoop loop_none(void);

/* Set the passage. `end_ms` is clamped to at least `start_ms + min_length`;
 * a zero-length loop would restart every tick and never advance. `start_ms`
 * is clamped to >= 0. Returns the resulting loop, so callers can assign it. */
#define LOOP_MIN_LENGTH_MS 100
PracticeLoop loop_set(LyrollTimeMs start_ms, LyrollTimeMs end_ms);

/* The loop implied by "around here, this long": what pressing a single
 * "loop this" key should do. Length is clamped to the minimum on both sides
 * of `centre_ms`, and the start is never negative. */
PracticeLoop loop_around(LyrollTimeMs centre_ms, LyrollTimeMs length_ms);

/* True when the playhead has reached or passed the end of the passage. A loop
 * that is not active is never finished. */
bool loop_finished(const PracticeLoop *loop, LyrollTimeMs position_ms);

/* Where the playhead goes when the loop is finished: the start. */
LyrollTimeMs loop_restart_to(const PracticeLoop *loop);

/* Length of the passage, 0 when not active. */
LyrollTimeMs loop_length(const PracticeLoop *loop);

/* Whether `t_ms` is inside the passage, for the scrubber's highlight. */
bool loop_contains(const PracticeLoop *loop, LyrollTimeMs t_ms);
