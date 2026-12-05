#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "util/types.h"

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

/* Flushing accurate seek to ms, keeping the current rate. */
bool audio_seek_ms(Audio *a, LyrollTimeMs ms);

/* Raw position from the pipeline, in ms; LYROLL_TIME_UNKNOWN right after a
 * flushing seek (about 200 ms). It is SONG time at any rate (see
 * docs/SPIKE-gstreamer-position.md). */
LyrollTimeMs audio_position_ms(Audio *a);

/* Song time that is always usable: the last valid position, or the seek
 * target right after a seek. Never LYROLL_TIME_UNKNOWN. Updated by
 * audio_position_ms() and by the tick. */
LyrollTimeMs audio_song_ms(const Audio *a);

/* Track length in ms, or LYROLL_TIME_UNKNOWN. */
LyrollTimeMs audio_duration_ms(Audio *a);

/* Called every interval from the GLib main loop (default context). Each
 * tick drains the bus (audio_poll) and refreshes the song time first.
 * position_valid is false while the pipeline cannot report a position;
 * song_ms is then the last good value. Pass fn == NULL or interval_ms == 0
 * to stop. Replaces any previous tick. Runs on the main thread. */
typedef void (*AudioTickFn)(LyrollTimeMs song_ms, bool position_valid,
                            void *user_data);
void audio_set_tick(Audio *a, unsigned interval_ms, AudioTickFn fn,
                    void *user_data);

/* Drain bus messages (errors, EOS). Call once per frame from the main loop. */
void audio_poll(Audio *a);
bool audio_at_eos(const Audio *a);
const char *audio_error(const Audio *a); /* NULL if none */
