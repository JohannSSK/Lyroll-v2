#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "core/lyric_buffer.h"

/* Undo and redo for a take.
 *
 * A take is a sequence of typed characters, and every correction is itself a
 * change to that sequence: type, backspace, clear, a CoRoll press. Rather than
 * special-casing each one, the history stores whole snapshots of the buffer.
 * A take is at most a song's worth of characters, so a bounded ring of
 * snapshots is cheap and, unlike per-operation inverses, cannot drift out of
 * step with the buffer.
 *
 * Committing the same state twice is a no-op, so a caller can commit after
 * every input without the history filling with duplicates.
 *
 * Pure C: no GTK, GLib, SQLite or GStreamer. */

typedef struct {
  LyricBuffer *states; /* snapshots, oldest first */
  size_t cap;
  size_t count; /* snapshots stored, 1 .. cap */
  size_t pos;   /* which one is current (0 .. count-1) */
} EditHistory;

/* A take long enough to need more than this many undo steps does not exist;
 * when the ring fills, the oldest snapshot is dropped. */
#define EDIT_HISTORY_CAP 64

void history_init(EditHistory *h);
void history_free(EditHistory *h);

/* Drop everything and start from `current`, which is copied. Returns false on
 * out-of-memory; on failure the history is empty and undo/redo do nothing. */
bool history_reset(EditHistory *h, const LyricBuffer *current);

/* Record `current` as the newest state. Returns false on out-of-memory (the
 * history is then left as it was, and the caller should keep going: losing an
 * undo step must never lose the take). */
bool history_commit(EditHistory *h, const LyricBuffer *current);

/* Step back. On success `out` receives the previous state (owned by the
 * caller, free with lb_free) and true is returned. Undo/redo change only the
 * *position* in the ring; nothing is discarded, so redo can walk forward
 * again until a new commit replaces the branch. */
bool history_undo(EditHistory *h, LyricBuffer *out);

/* Step forward again, after one or more undos. */
bool history_redo(EditHistory *h, LyricBuffer *out);

/* Whether an undo/redo would do anything, for greying out the buttons. */
bool history_can_undo(const EditHistory *h);
bool history_can_redo(const EditHistory *h);

/* How many steps back are available, and forward. */
size_t history_undo_depth(const EditHistory *h);
size_t history_redo_depth(const EditHistory *h);
