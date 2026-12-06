#include "core/loop.h"

#include <stddef.h>

PracticeLoop loop_none(void) {
  return (PracticeLoop){.start_ms = 0, .end_ms = 0, .active = false};
}

PracticeLoop loop_set(LyrollTimeMs start_ms, LyrollTimeMs end_ms) {
  if (start_ms < 0) {
    start_ms = 0;
  }
  if (end_ms < start_ms + LOOP_MIN_LENGTH_MS) {
    end_ms = start_ms + LOOP_MIN_LENGTH_MS;
  }
  return (PracticeLoop){
      .start_ms = start_ms, .end_ms = end_ms, .active = true};
}

PracticeLoop loop_around(LyrollTimeMs centre_ms, LyrollTimeMs length_ms) {
  if (length_ms < LOOP_MIN_LENGTH_MS) {
    length_ms = LOOP_MIN_LENGTH_MS;
  }
  LyrollTimeMs start = centre_ms - length_ms / 2;
  if (start < 0) {
    start = 0;
  }
  return loop_set(start, start + length_ms);
}

bool loop_finished(const PracticeLoop *loop, LyrollTimeMs position_ms) {
  if (loop == NULL || !loop->active) {
    return false;
  }
  /* A position of unknown (-1) or before the start says nothing about
   * finishing a passage that has not begun. */
  if (position_ms < loop->start_ms) {
    return false;
  }
  return position_ms >= loop->end_ms;
}

LyrollTimeMs loop_restart_to(const PracticeLoop *loop) {
  if (loop == NULL || !loop->active) {
    return 0;
  }
  return loop->start_ms;
}

LyrollTimeMs loop_length(const PracticeLoop *loop) {
  if (loop == NULL || !loop->active) {
    return 0;
  }
  return loop->end_ms - loop->start_ms;
}

bool loop_contains(const PracticeLoop *loop, LyrollTimeMs t_ms) {
  if (loop == NULL || !loop->active) {
    return false;
  }
  return t_ms >= loop->start_ms && t_ms < loop->end_ms;
}
