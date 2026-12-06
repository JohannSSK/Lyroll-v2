#pragma once

#include <stdbool.h>

/* scaletempo settings for one playback rate. Pure C with no GStreamer, so the
 * table can be tested without a sound device.
 *
 * scaletempo changes speed by repeating and blending short chunks of audio.
 * The defaults (30 ms stride, 0.2 overlap, 14 ms search) suit near-normal
 * speed. At slow rates each chunk is repeated more, and the blend shows as
 * warble and smeared consonants. A longer search finds a better blend point,
 * and more overlap smooths the join, at some cost in smearing.
 *
 * These values are starting points, not measured results. They must be tuned
 * by ear (see docs/SPIKE-gstreamer-position.md for the test approach). */

typedef struct {
  unsigned stride_ms; /* scaletempo "stride": 1..5000 */
  double overlap;     /* scaletempo "overlap": 0..1 */
  unsigned search_ms; /* scaletempo "search": 0..500 */
} StretchParams;

StretchParams stretch_params_for_rate(double rate);
