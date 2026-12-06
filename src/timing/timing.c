#include "timing/timing.h"

#include <stdint.h>

TimingParams timing_default_params(void) {
  TimingParams p = {.offset_ms = TIMING_DEFAULT_OFFSET_MS};
  return p;
}

LyrollTimeMs timing_correct(LyrollTimeMs raw_ms, const TimingParams *params) {
  const LyrollTimeMs t = raw_ms - params->offset_ms;
  return (t < 0) ? 0 : t;
}

void timing_apply(LyricBuffer *lb, const TimingParams *params) {
  for (size_t i = 0; i < lb->len; i++) {
    lb->items[i].corrected_time_ms =
        timing_correct(lb->items[i].raw_time_ms, params);
  }
}

/* ---- correcting a letter after the fact ------------------------------ */

bool timing_nudge_letter(LyricBuffer *lb, size_t index, LyrollTimeMs delta_ms) {
  if (lb == NULL || index >= lb->len || delta_ms == 0) {
    return false;
  }
  TypedChar *tc = &lb->items[index];
  LyrollTimeMs target = tc->corrected_time_ms + delta_ms;

  /* Clamp to the neighbours, so the take stays in order. */
  LyrollTimeMs low = 0;
  LyrollTimeMs high = INT64_MAX;
  if (index > 0) {
    low = lb->items[index - 1].corrected_time_ms;
  }
  if (index + 1 < lb->len) {
    high = lb->items[index + 1].corrected_time_ms;
  }
  if (target < low) {
    target = low;
  }
  if (target > high) {
    target = high;
  }
  if (target < 0) {
    target = 0;
  }
  if (target == tc->corrected_time_ms) {
    return false; /* already against the neighbour; nothing to do */
  }
  tc->corrected_time_ms = target;
  return true;
}

bool timing_shift_from(LyricBuffer *lb, size_t index, LyrollTimeMs delta_ms) {
  if (lb == NULL || index >= lb->len || delta_ms == 0) {
    return false;
  }
  bool changed = false;
  for (size_t i = index; i < lb->len; i++) {
    LyrollTimeMs t = lb->items[i].corrected_time_ms + delta_ms;
    if (t < 0) {
      t = 0;
    }
    if (t != lb->items[i].corrected_time_ms) {
      lb->items[i].corrected_time_ms = t;
      changed = true;
    }
  }
  return changed;
}

size_t timing_nearest_letter(const LyricBuffer *lb, LyrollTimeMs t_ms,
                             LyrollTimeMs window_ms) {
  if (lb == NULL || lb->len == 0 || window_ms < 0) {
    return (size_t)-1;
  }
  size_t best = (size_t)-1;
  LyrollTimeMs best_distance = window_ms + 1;
  for (size_t i = 0; i < lb->len; i++) {
    const LyrollTimeMs d = lb->items[i].corrected_time_ms - t_ms;
    const LyrollTimeMs distance = (d < 0) ? -d : d;
    if (distance <= window_ms && distance < best_distance) {
      best = i;
      best_distance = distance;
    }
  }
  return best;
}
