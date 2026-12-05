#pragma once

#include <stdint.h>

/* Shared vocabulary types. See docs/CONVENTIONS.md. Stdlib only. */

/* Song time in milliseconds. Never a float. */
typedef int64_t LyrollTimeMs;

/* Returned where a time is not available (e.g. position right after a seek). */
#define LYROLL_TIME_UNKNOWN ((LyrollTimeMs) - 1)

/* What one highlight step covers. Letters are the stored unit; words and
 * lines are later views over them. */
typedef enum {
  LYROLL_GRANULARITY_LETTER = 0,
  LYROLL_GRANULARITY_WORD,
  LYROLL_GRANULARITY_LINE,
} LyrollGranularity;
