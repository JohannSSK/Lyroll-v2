#include "remote/viewer_feed.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

bool viewer_feed_letters(const LyricBuffer *lb, ViewerLetter **out, size_t *n) {
  *out = NULL;
  *n = 0;
  if (lb == NULL || lb->len == 0) {
    return true;
  }
  ViewerLetter *letters = malloc(lb->len * sizeof *letters);
  if (letters == NULL) {
    return false;
  }
  for (size_t i = 0; i < lb->len; i++) {
    letters[i].idx = (int64_t)i;
    letters[i].cp = lb->items[i].codepoint;
    letters[i].t_ms = lb->items[i].corrected_time_ms;
  }
  *out = letters;
  *n = lb->len;
  return true;
}

static uint64_t fnv_mix(uint64_t h, const void *p, size_t n) {
  const unsigned char *b = p;
  for (size_t i = 0; i < n; i++) {
    h ^= b[i];
    h *= 1099511628211ULL;
  }
  return h;
}

uint64_t viewer_feed_fingerprint(const LyricBuffer *lb, const char *song_id,
                                 const char *title) {
  uint64_t h = 1469598103934665603ULL;
  const char none[] = "";
  const char *id = song_id != NULL ? song_id : none;
  const char *t = title != NULL ? title : none;
  h = fnv_mix(h, id, strlen(id));
  h = fnv_mix(h, "\0", 1);
  h = fnv_mix(h, t, strlen(t));
  h = fnv_mix(h, "\0", 1);
  const size_t n = lb != NULL ? lb->len : 0;
  h = fnv_mix(h, &n, sizeof n);
  for (size_t i = 0; i < n; i++) {
    const uint32_t cp = lb->items[i].codepoint;
    const int64_t t_ms = lb->items[i].corrected_time_ms;
    h = fnv_mix(h, &cp, sizeof cp);
    h = fnv_mix(h, &t_ms, sizeof t_ms);
  }
  return h;
}

bool viewer_feed_playhead_due(ViewerPlayheadFeed *f, int64_t t_ms, bool playing,
                              double rate, int64_t now_ms) {
  bool due = false;
  if (!f->sent_once) {
    due = true;
  } else if (playing != f->last_playing || fabs(rate - f->last_rate) > 1e-9) {
    due = true;
  } else if (!playing) {
    due = t_ms != f->last_t_ms;
  } else {
    const int64_t elapsed = now_ms - f->last_sent_ms;
    if (elapsed >= VIEWER_PLAYHEAD_INTERVAL_MS) {
      due = true;
    } else {
      /* Between sends, the position should be where the clock says. */
      const double expected =
          (double)f->last_t_ms + (double)elapsed * f->last_rate;
      if (fabs((double)t_ms - expected) > VIEWER_SEEK_TOLERANCE_MS) {
        due = true;
      }
    }
  }
  if (due) {
    f->sent_once = true;
    f->last_t_ms = t_ms;
    f->last_playing = playing;
    f->last_rate = rate;
    f->last_sent_ms = now_ms;
  }
  return due;
}
