#pragma once

#include <stdbool.h>
#include <stdint.h>

/* GStreamer wrapper. No GStreamer types leak through this header, so the
 * UI code (Raylib now, GTK later) never includes gst headers. */

typedef struct Audio Audio;

Audio *audio_new(void);
void audio_free(Audio *a);

/* Load a file and preroll (PAUSED). Returns false on failure. */
bool audio_open(Audio *a, const char *path);

bool audio_play(Audio *a);
bool audio_pause(Audio *a);
bool audio_is_playing(const Audio *a);

/* Flushing seek to the current position carrying the new rate. */
bool audio_set_rate(Audio *a, double rate);
double audio_get_rate(const Audio *a);

/* Position as reported by GStreamer, in ms. -1 if unavailable.
 * The spike must confirm whether this is song time or wall-clock time. */
int64_t audio_position_ms(Audio *a);

/* Drain bus messages (errors, EOS). Call once per frame from the main loop. */
void audio_poll(Audio *a);
bool audio_at_eos(const Audio *a);
const char *audio_error(const Audio *a); /* NULL if none */
