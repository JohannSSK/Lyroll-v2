#include "core/edit_history.h"

#include <stdlib.h>
#include <string.h>

/* A linear list of snapshots plus a position, which is easier to reason about
 * than a ring: the states are always states[0 .. count-1], the current one is
 * states[pos], and a new commit truncates everything after `pos`. When the
 * list is full the oldest state is dropped by shifting, which is a memmove of
 * a few dozen pointers: irrelevant next to copying a take. */

static bool buffer_copy(LyricBuffer *dst, const LyricBuffer *src) {
  lb_init(dst);
  dst->coroll = src->coroll;
  if (src->len == 0) {
    return true;
  }
  dst->items = malloc(src->len * sizeof *dst->items);
  if (dst->items == NULL) {
    return false;
  }
  memcpy(dst->items, src->items, src->len * sizeof *dst->items);
  dst->len = src->len;
  dst->cap = src->len;
  return true;
}

static bool buffer_same(const LyricBuffer *a, const LyricBuffer *b) {
  if (a->len != b->len || a->coroll != b->coroll) {
    return false;
  }
  return a->len == 0 ||
         memcmp(a->items, b->items, a->len * sizeof *a->items) == 0;
}

void history_init(EditHistory *h) {
  if (h == NULL) {
    return;
  }
  h->states = NULL;
  h->cap = 0;
  h->count = 0;
  h->pos = 0;
}

void history_free(EditHistory *h) {
  if (h == NULL) {
    return;
  }
  for (size_t i = 0; i < h->count; i++) {
    lb_free(&h->states[i]);
  }
  free(h->states);
  history_init(h);
}

bool history_reset(EditHistory *h, const LyricBuffer *current) {
  if (h == NULL || current == NULL) {
    return false;
  }
  history_free(h);

  h->states = calloc(EDIT_HISTORY_CAP, sizeof *h->states);
  if (h->states == NULL) {
    return false;
  }
  h->cap = EDIT_HISTORY_CAP;

  if (!buffer_copy(&h->states[0], current)) {
    free(h->states);
    history_init(h);
    return false;
  }
  h->count = 1;
  h->pos = 0;
  return true;
}

bool history_commit(EditHistory *h, const LyricBuffer *current) {
  if (h == NULL || current == NULL) {
    return false;
  }
  if (h->states == NULL) {
    return history_reset(h, current);
  }
  if (h->count > 0 && buffer_same(&h->states[h->pos], current)) {
    return true; /* nothing changed: do not fill the list with duplicates */
  }

  /* Committing after an undo abandons the states that were undone. */
  for (size_t i = h->pos + 1; i < h->count; i++) {
    lb_free(&h->states[i]);
  }
  h->count = h->pos + 1;

  if (h->count == h->cap) {
    /* Full: drop the oldest, which nothing can reach any more. */
    lb_free(&h->states[0]);
    memmove(h->states, h->states + 1,
            (h->count - 1) * sizeof *h->states);
    h->count--;
    h->pos--;
    /* The vacated last slot is zeroed by the memmove range, so it must not be
     * freed again. */
    h->states[h->count] = (LyricBuffer){0};
  }

  if (!buffer_copy(&h->states[h->count], current)) {
    /* Leave the history exactly as it was: losing an undo step must never
     * lose the take. */
    h->states[h->count] = (LyricBuffer){0};
    return false;
  }
  h->pos = h->count;
  h->count++;
  return true;
}

bool history_undo(EditHistory *h, LyricBuffer *out) {
  if (h == NULL || out == NULL || !history_can_undo(h)) {
    return false;
  }
  if (!buffer_copy(out, &h->states[h->pos - 1])) {
    return false;
  }
  h->pos--;
  return true;
}

bool history_redo(EditHistory *h, LyricBuffer *out) {
  if (h == NULL || out == NULL || !history_can_redo(h)) {
    return false;
  }
  if (!buffer_copy(out, &h->states[h->pos + 1])) {
    return false;
  }
  h->pos++;
  return true;
}

bool history_can_undo(const EditHistory *h) {
  return h != NULL && h->states != NULL && h->pos > 0;
}

bool history_can_redo(const EditHistory *h) {
  return h != NULL && h->states != NULL && h->pos + 1 < h->count;
}

size_t history_undo_depth(const EditHistory *h) {
  return (h != NULL && h->states != NULL) ? h->pos : 0;
}

size_t history_redo_depth(const EditHistory *h) {
  if (h == NULL || h->states == NULL || h->count == 0) {
    return 0;
  }
  return h->count - 1 - h->pos;
}
