#undef NDEBUG /* asserts must stay active in every build type */

/* CoRoll: fixed text, performed timing.
 *
 * The rules under test:
 *   - every press places exactly one character, at the time it was pressed;
 *   - presses before a line's stamp are ignored, so text never arrives early;
 *   - characters nobody presses are filled at the end of their window, so a
 *     half-finished take still lines up with the song;
 *   - the text itself never changes, no matter what is typed. */

#include "core/coroll.h"
#include "core/lrc.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *SRC = "[00:10.00]ab\n"
                         "[00:20.00]cd\n";

static void begin(CoRoll *cr, Lrc *lrc) {
  assert(lrc_parse(SRC, lrc));
  assert(coroll_begin(cr, lrc));
}

static char *text_of(const CoRoll *cr) {
  LyricBuffer out;
  lb_init(&out);
  assert(coroll_result(cr, &out));
  char *s = lb_to_utf8(&out);
  lb_free(&out);
  return s;
}

/* The words are the LRC's from the very first frame: nothing is typed. */
static void test_text_is_fixed(void) {
  Lrc lrc;
  CoRoll cr;
  begin(&cr, &lrc);
  assert(cr.char_count == 5); /* a b \n c d */
  char *s = text_of(&cr);
  assert(strcmp(s, "ab\ncd") == 0);
  free(s);
  coroll_free(&cr);
  lrc_free(&lrc);
}

/* A press inside a line's window places the next character there. */
static void test_press_places_one_character(void) {
  Lrc lrc;
  CoRoll cr;
  begin(&cr, &lrc);

  CoRollPress hit;
  assert(coroll_press(&cr, 10500, &hit));
  assert(hit.index == 0);
  assert(hit.line == 0);
  assert(hit.time_ms == 10500);
  assert(cr.buffer.items[0].corrected_time_ms == 10500);
  /* The rest is untouched: the buffer keeps its anchors until placed. */
  assert(cr.buffer.items[1].corrected_time_ms == 10000);

  assert(coroll_press(&cr, 11000, NULL));
  assert(cr.buffer.items[1].corrected_time_ms == 11000);

  const CoRollTally t = coroll_tally(&cr);
  assert(t.pressed == 2);
  assert(t.filled == 0);

  coroll_free(&cr);
  lrc_free(&lrc);
}

/* Presses before a line's stamp are ignored: the words must not show early. */
static void test_press_before_window_ignored(void) {
  Lrc lrc;
  CoRoll cr;
  begin(&cr, &lrc);

  assert(!coroll_press(&cr, 5000, NULL));
  assert(!coroll_press(&cr, 9999, NULL));
  assert(cr.cursor == 0);
  assert(coroll_next_opens_at(&cr) == 10000);

  assert(coroll_press(&cr, 10000, NULL));
  assert(cr.cursor == 1);

  coroll_free(&cr);
  lrc_free(&lrc);
}

/* Characters nobody pressed are filled at the end of their window, so the
 * next line still starts on time. */
static void test_unpressed_text_is_filled(void) {
  Lrc lrc;
  CoRoll cr;
  begin(&cr, &lrc);

  assert(coroll_press(&cr, 12000, NULL));
  /* Cross the 20 s boundary: the rest of line 0 closes out at 20000, and the
   * take is still open because line 1 has not been reached. */
  /* Nothing is due until the window that started at 20000 actually closes. */
  assert(!coroll_advance(&cr, 19999));

  /* At 20000 the rest of line 0 fills at 20000, and line 1's window is now
   * the open one: still not complete. */
  assert(coroll_advance(&cr, 20000));
  assert(cr.buffer.items[0].corrected_time_ms == 12000);
  assert(cr.buffer.items[1].corrected_time_ms == 20000); /* filled */
  assert(cr.buffer.items[2].corrected_time_ms == 20000); /* the newline */
  /* The newline belongs to line 0, which has a window end; line 1's first
   * letter is the open one now, so the cursor is on it. */
  assert(cr.cursor == 3);
  assert(!cr.complete);

  /* The last line has no following stamp, so it stays performable until the
   * take is finished explicitly. */
  assert(coroll_finish(&cr, 25000));
  assert(cr.complete);
  /* The newline was already overdue at 20000, so only the last line moves. */
  assert(cr.buffer.items[2].corrected_time_ms == 20000);
  assert(cr.buffer.items[3].corrected_time_ms == 25000);
  assert(cr.buffer.items[4].corrected_time_ms == 25000);

  const CoRollTally t = coroll_tally(&cr);
  assert(t.pressed == 1);
  assert(t.filled == 4); /* every other character, including the newline */

  coroll_free(&cr);
  lrc_free(&lrc);
}

/* Every character placed completes the take. */
static void test_completion(void) {
  Lrc lrc;
  CoRoll cr;
  begin(&cr, &lrc);

  /* Two presses place line 0. The next press at the boundary first catches
   * up: the overdue characters of line 0 (the newline) fill at 20000, and the
   * press itself lands on line 1's first letter. */
  assert(coroll_press(&cr, 10100, NULL));
  assert(coroll_press(&cr, 10200, NULL));
  assert(coroll_press(&cr, 20000, NULL));
  assert(cr.buffer.items[2].corrected_time_ms == 20000); /* newline filled */
  assert(cr.buffer.items[3].corrected_time_ms == 20000); /* pressed */
  assert(coroll_press(&cr, 20100, NULL));
  assert(cr.complete);
  assert(!coroll_press(&cr, 30000, NULL)); /* nothing left to place */
  coroll_free(&cr);
  lrc_free(&lrc);
}

/* The result carries the pressed times, so replay reproduces the take. */
static void test_result_times(void) {
  Lrc lrc;
  CoRoll cr;
  begin(&cr, &lrc);

  assert(coroll_press(&cr, 11000, NULL));
  assert(coroll_press(&cr, 12500, NULL));
  assert(coroll_advance(&cr, 30000)); /* fill the rest */

  LyricBuffer out;
  lb_init(&out);
  assert(coroll_result(&cr, &out));
  assert(out.len == 5);
  assert(out.items[0].corrected_time_ms == 11000);
  assert(out.items[1].corrected_time_ms == 12500);
  assert(out.items[2].corrected_time_ms == 20000); /* newline, filled */
  assert(out.items[3].corrected_time_ms == 20000);
  assert(out.items[4].corrected_time_ms == 20000);
  char *s = lb_to_utf8(&out);
  assert(strcmp(s, "ab\ncd") == 0);
  free(s);
  lb_free(&out);

  coroll_free(&cr);
  lrc_free(&lrc);
}

/* Spamming one key very fast still ends up placing the whole text: the fast
 * presses land inside the open windows and the slow remainder is filled. */
static void test_spam(void) {
  Lrc lrc;
  CoRoll cr;
  begin(&cr, &lrc);

  /* 100 presses over 13 seconds; only presses inside a window count. */
  int placed = 0;
  for (int i = 0; i < 100; i++) {
    const LyrollTimeMs t = 9000 + i * 130;
    if (coroll_press(&cr, t, NULL)) {
      placed++;
    }
  }
  assert(placed > 0);
  assert(cr.cursor <= cr.char_count);
  /* Whatever happened, the text is unchanged. */
  char *s = text_of(&cr);
  assert(strcmp(s, "ab\ncd") == 0);
  free(s);

  coroll_free(&cr);
  lrc_free(&lrc);
}

/* A late press must not drag an old character forward: the missed ones fill
 * at their window end and the press applies to the next open one. */
static void test_late_press_does_not_rewind(void) {
  Lrc lrc;
  CoRoll cr;
  begin(&cr, &lrc);

  /* Nothing pressed during line 0; jump past it and press. */
  assert(coroll_press(&cr, 25000, NULL));
  assert(cr.buffer.items[0].corrected_time_ms == 20000); /* filled */
  assert(cr.buffer.items[3].corrected_time_ms == 25000); /* pressed */

  const CoRollTally t = coroll_tally(&cr);
  assert(t.pressed == 1);
  assert(t.filled == 3);

  coroll_free(&cr);
  lrc_free(&lrc);
}

/* Unicode text counts one character per code point, exactly like the LRC. */
static void test_unicode(void) {
  Lrc lrc;
  assert(lrc_parse("[00:01.00]hé\n", &lrc));
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));
  assert(cr.char_count == 2);
  assert(coroll_press(&cr, 1500, NULL));
  assert(coroll_press(&cr, 1600, NULL));
  assert(cr.complete);

  LyricBuffer out;
  lb_init(&out);
  assert(coroll_result(&cr, &out));
  char *s = lb_to_utf8(&out);
  assert(strcmp(s, "hé") == 0);
  free(s);
  lb_free(&out);
  coroll_free(&cr);
  lrc_free(&lrc);
}

/* A file with no stamps opens everything at time 0: the user performs the
 * whole thing, which is the "no timing information at all" case. */
static void test_untimed(void) {
  Lrc lrc;
  assert(lrc_parse("one\ntwo\n", &lrc));
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));
  assert(coroll_next_opens_at(&cr) == 0);
  assert(coroll_press(&cr, 0, NULL));
  assert(coroll_press(&cr, 500, NULL));
  coroll_free(&cr);
  lrc_free(&lrc);
}

/* coroll_begin refuses nothing quietly: empty input fails and leaves the
 * struct usable. */
static void test_begin_rejects_empty(void) {
  CoRoll cr;
  Lrc empty;
  lrc_init(&empty);
  assert(!coroll_begin(&cr, &empty));
  assert(!coroll_begin(&cr, NULL));
  assert(!coroll_begin(NULL, &empty));
}

/* Two lines sharing one stamp must both be performable; the second line's
 * characters open at the same moment rather than waiting for a later one. */
static void test_shared_stamp(void) {
  Lrc lrc;
  assert(lrc_parse("[00:05.00]ab\n[00:05.00]cd\n", &lrc));
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));
  assert(coroll_press(&cr, 5000, NULL));
  assert(coroll_press(&cr, 5000, NULL));
  assert(coroll_press(&cr, 5000, NULL));
  assert(coroll_press(&cr, 5100, NULL));
  assert(coroll_press(&cr, 5200, NULL));
  assert(cr.complete);
  const CoRollTally t = coroll_tally(&cr);
  assert(t.pressed == 5);
  coroll_free(&cr);
  lrc_free(&lrc);
}

int main(void) {
  test_text_is_fixed();
  test_press_places_one_character();
  test_press_before_window_ignored();
  test_unpressed_text_is_filled();
  test_completion();
  test_result_times();
  test_spam();
  test_late_press_does_not_rewind();
  test_unicode();
  test_untimed();
  test_begin_rejects_empty();
  test_shared_stamp();
  printf("ok\n");
  return 0;
}
