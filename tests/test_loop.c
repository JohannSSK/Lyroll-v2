/* The practice loop's rule: when does the playhead wrap, and to where. */
#include <assert.h>
#include <stdio.h>

#include "core/loop.h"

static void test_none_is_inert(void) {
  const PracticeLoop l = loop_none();
  assert(!l.active);
  assert(!loop_finished(&l, 999999)); /* nothing set, nothing wraps */
  assert(!loop_contains(&l, 10));
  assert(loop_length(&l) == 0);
  assert(loop_restart_to(&l) == 0);
  /* A NULL loop is as inert as an unset one. */
  assert(!loop_finished(NULL, 10));
  assert(!loop_contains(NULL, 10));
}

/* The whole point: a phrase set once keeps repeating without another key. */
static void test_finished_exactly_at_end(void) {
  const PracticeLoop l = loop_set(1000, 3000);
  assert(l.active);
  assert(loop_length(&l) == 2000);

  assert(!loop_finished(&l, 1000)); /* at the start, not finished */
  assert(!loop_finished(&l, 2999));
  assert(loop_finished(&l, 3000)); /* exactly the end: wrap */
  assert(loop_finished(&l, 5000)); /* past it, e.g. after a seek: wrap */

  assert(loop_restart_to(&l) == 1000);
}

/* Pausing before the passage must not be mistaken for finishing it. */
static void test_before_start_never_finished(void) {
  const PracticeLoop l = loop_set(5000, 7000);
  assert(!loop_finished(&l, 0));
  assert(!loop_finished(&l, 4999));
  /* A seek before the loop and then play should run into it, not skip it. */
  assert(!loop_finished(&l, 100));
}

/* A zero-length loop would restart on every tick and never advance, so the
 * minimum is enforced on both ways of setting one. */
static void test_minimum_length(void) {
  const PracticeLoop same = loop_set(2000, 2000);
  assert(loop_length(&same) == LOOP_MIN_LENGTH_MS);
  assert(same.start_ms == 2000);
  assert(same.end_ms == 2100);

  const PracticeLoop backwards = loop_set(2000, 1500);
  assert(loop_length(&backwards) == LOOP_MIN_LENGTH_MS);

  /* Negative start clamps to zero rather than seeking before the song. */
  const PracticeLoop clamp = loop_set(-500, 500);
  assert(clamp.start_ms == 0);
  assert(clamp.end_ms == 500);
}

/* "Loop around here": what one key press does. */
static void test_around(void) {
  const PracticeLoop l = loop_around(10000, 4000);
  assert(l.start_ms == 8000);
  assert(l.end_ms == 12000);
  assert(loop_contains(&l, 8000));
  assert(!loop_contains(&l, 12000)); /* end is exclusive */
  assert(loop_contains(&l, 11999));

  /* Near the start, the window runs from zero instead of before it. */
  const PracticeLoop early = loop_around(500, 4000);
  assert(early.start_ms == 0);
  assert(early.end_ms == 4000);

  /* A silly length still produces a usable loop. */
  const PracticeLoop tiny = loop_around(1000, 0);
  assert(loop_length(&tiny) == LOOP_MIN_LENGTH_MS);
}

static void test_contains(void) {
  const PracticeLoop l = loop_set(1000, 2000);
  assert(loop_contains(&l, 1000));
  assert(loop_contains(&l, 1500));
  assert(!loop_contains(&l, 999));
  assert(!loop_contains(&l, 2000));
}

int main(void) {
  test_none_is_inert();
  test_finished_exactly_at_end();
  test_before_start_never_finished();
  test_minimum_length();
  test_around();
  test_contains();
  printf("ok\n");
  return 0;
}
