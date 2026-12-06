#include "audio/stretch.h"

StretchParams stretch_params_for_rate(double rate) {
  /* Near and above normal speed: scaletempo's own defaults. */
  if (rate >= 0.75) {
    return (StretchParams){.stride_ms = 30, .overlap = 0.2, .search_ms = 14};
  }
  /* Moderately slow (0.5x and 0.66x-ish): longer search and more overlap. */
  if (rate >= 0.5) {
    return (StretchParams){.stride_ms = 25, .overlap = 0.25, .search_ms = 20};
  }
  /* Very slow (0.25x and 0.33x): each chunk repeats the most here, so the
   * blend matters most. */
  return (StretchParams){.stride_ms = 20, .overlap = 0.3, .search_ms = 30};
}
