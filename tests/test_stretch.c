#undef NDEBUG /* asserts must stay active in every build type */

#include "audio/stretch.h"

#include <assert.h>

static void check_ranges(double rate) {
  const StretchParams p = stretch_params_for_rate(rate);
  assert(p.stride_ms >= 1 && p.stride_ms <= 5000);
  assert(p.overlap >= 0.0 && p.overlap <= 1.0);
  assert(p.search_ms <= 500);
}

int main(void) {
  /* Every offered rate, and the extremes, must produce values scaletempo
   * accepts. */
  const double rates[] = {0.25, 0.33, 0.5, 0.75, 1.0, 1.25, 1.5, 2.0, 0.01, 9.0};
  for (unsigned i = 0; i < sizeof rates / sizeof rates[0]; i++) {
    check_ranges(rates[i]);
  }

  /* Normal speed keeps scaletempo's defaults. */
  const StretchParams normal = stretch_params_for_rate(1.0);
  assert(normal.stride_ms == 30 && normal.search_ms == 14);

  /* Slower means a longer search and more overlap, never less. */
  const StretchParams half = stretch_params_for_rate(0.5);
  const StretchParams quarter = stretch_params_for_rate(0.25);
  assert(half.search_ms >= normal.search_ms);
  assert(quarter.search_ms >= half.search_ms);
  assert(half.overlap >= normal.overlap);
  assert(quarter.overlap >= half.overlap);
  return 0;
}
