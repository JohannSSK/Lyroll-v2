#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/lrc.h"
#include "core/lyric_buffer.h"
#include "util/types.h"

/* CoRoll: the text is fixed, the timing is the performance.
 *
 * An .lrc supplies the words and one stamp per line. Each line owns a window
 * from its stamp to the next line's stamp, and every keystroke reveals the
 * next character of the text at the song time it was pressed. Characters the
 * user does not press in time are filled in at the end of their window, so the
 * text always lands with the LRC's structure and a half-finished take is still
 * usable. The presses decide *where inside the window* each character sits.
 *
 * Pure C: no GTK, GStreamer, SQLite or GLib. The editor feeds it song time and
 * key presses; tests drive it with no audio at all. */

/* How one character came to be placed. */
typedef enum {
  COROLL_PENDING = 0, /* not placed yet */
  COROLL_PRESSED,     /* the user pressed a key at that time */
  COROLL_FILLED,      /* nobody pressed in time; placed at the window end */
} CoRollOrigin;

typedef struct {
  /* Every character of the lyric buffer, each with the line it belongs to. */
  size_t *char_line;
  CoRollOrigin *origin; /* parallel to char_line */
  size_t char_count;    /* includes the '\n' separators between lines */

  /* The copied line table, sorted by time. */
  LrcLine *lines;
  size_t line_count;

  /* Next character to place, 0 .. char_count. */
  size_t cursor;

  /* True once every character has been placed. */
  bool complete;

  /* The take, readable at any point. Characters past `cursor` still carry
   * their line's anchor time; callers should only draw up to the cursor. */
  LyricBuffer buffer;
} CoRoll;

/* Prepare a take from parsed LRC text. The line table is copied, so `lrc` may
 * be freed afterwards. Returns false on bad input or out of memory; on failure
 * `cr` is left zeroed. */
bool coroll_begin(CoRoll *cr, const Lrc *lrc);

void coroll_free(CoRoll *cr);

/* Feed song time as it advances. Every character whose window closed before
 * `now_ms` is placed at its window's end, so pausing does not lose a line.
 * The last line has no following stamp, so its window is open-ended: it is
 * only closed by coroll_finish() or by the user completing the text.
 * Returns true when anything was placed. */
bool coroll_advance(CoRoll *cr, LyrollTimeMs now_ms);

/* End of the song (or of the take): place everything still pending at or
 * before `end_ms` and mark the take complete. Returns true if anything was
 * placed. */
bool coroll_finish(CoRoll *cr, LyrollTimeMs end_ms);

/* Where a placed character sits, for a flash or for the status line. */
typedef struct {
  size_t index;      /* index into the buffer */
  size_t line;       /* line it belongs to */
  LyrollTimeMs time_ms;
} CoRollPress;

/* One key press at `now_ms`: place the next character there.
 *
 * A press before the character's window opens is ignored, so text never
 * arrives early. A press after the last character does nothing. Returns true
 * when a character was placed; `revealed` (optional) is filled in. */
bool coroll_press(CoRoll *cr, LyrollTimeMs now_ms, CoRollPress *revealed);

/* Song time at which the next character's window opens, or 0 when the take is
 * complete. Lets the UI say "wait for the line". */
LyrollTimeMs coroll_next_opens_at(const CoRoll *cr);

/* The take so far. `out` is cleared first. Placed characters carry their
 * performance time. Returns false only on out-of-memory. */
bool coroll_result(const CoRoll *cr, LyricBuffer *out);

/* How much of the placed text came from the user. */
typedef struct {
  size_t pressed;
  size_t filled;
} CoRollTally;

CoRollTally coroll_tally(const CoRoll *cr);
