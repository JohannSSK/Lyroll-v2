#pragma once

/* Turns editor state into viewer messages: the letters of the open song, and
 * when a playhead update is due. Pure C, stdlib plus core/, so the rules can be
 * tested without GTK or audio. The editor calls these from the GTK main thread
 * and hands the results to ViewerServer. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/lyric_buffer.h"
#include "remote/viewer_proto.h"

/* Copies the buffer's letters with their corrected times. Each letter's idx is
 * its position in the buffer. *out is malloc'd, free with free(); it may be NULL
 * when *n is 0. */
bool viewer_feed_letters(const LyricBuffer *lb, ViewerLetter **out, size_t *n);

/* Identity of what the viewer should show: song id, title, and every letter
 * with its time. Changes whenever any of them changes, so the editor can ask
 * "has it changed since I last sent it?" once per tick. */
uint64_t viewer_feed_fingerprint(const LyricBuffer *lb, const char *song_id,
                                 const char *title);

/* Playhead send policy (docs/PROTOCOL.md): about every 200 ms while playing,
 * and at once when play or pause, the rate, or the position changes in a way
 * the clock would not explain (a seek). While paused, a change of position is
 * sent at once. */
typedef struct {
  bool sent_once;
  int64_t last_t_ms;
  bool last_playing;
  double last_rate;
  int64_t last_sent_ms;
} ViewerPlayheadFeed;

#define VIEWER_PLAYHEAD_INTERVAL_MS 200
/* A jump larger than this, beyond what the clock predicts, counts as a seek. */
#define VIEWER_SEEK_TOLERANCE_MS 300

/* True when the playhead should be sent now. When it returns true, the feed
 * has recorded this send, so call it once per tick. now_ms must be monotonic. */
bool viewer_feed_playhead_due(ViewerPlayheadFeed *f, int64_t t_ms, bool playing,
                              double rate, int64_t now_ms);
