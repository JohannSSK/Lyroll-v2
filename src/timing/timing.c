#include "timing/timing.h"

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
