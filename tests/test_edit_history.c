/* Undo and redo over a take. The history stores whole snapshots, so the tests
 * check exactly that: going back restores the earlier buffer, character for
 * character and time for time. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/edit_history.h"

static void type(LyricBuffer *lb, const char *text, long long start_ms) {
  long long t = start_ms;
  for (const char *p = text; *p != '\0'; p++) {
    assert(lb_push(lb, (unsigned char)*p, t));
    t += 10;
  }
}

static void expect_text(const LyricBuffer *lb, const char *want) {
  char *utf8 = lb_to_utf8(lb);
  assert(utf8 != NULL);
  assert(strcmp(utf8, want) == 0);
  free(utf8);
}

static void test_undo_redo_basic(void) {
  LyricBuffer lb;
  lb_init(&lb);
  EditHistory h;
  history_init(&h);
  assert(history_reset(&h, &lb));

  type(&lb, "ab", 100);
  assert(history_commit(&h, &lb));
  type(&lb, "c", 200);
  assert(history_commit(&h, &lb));
  expect_text(&lb, "abc");

  LyricBuffer out;
  assert(history_undo(&h, &out));
  expect_text(&out, "ab");
  lb_free(&out);

  assert(history_undo(&h, &out));
  expect_text(&out, "");
  lb_free(&out);

  /* Nothing older to go back to. */
  assert(!history_undo(&h, &out));

  assert(history_redo(&h, &out));
  expect_text(&out, "ab");
  lb_free(&out);
  assert(history_redo(&h, &out));
  expect_text(&out, "abc");
  lb_free(&out);
  assert(!history_redo(&h, &out));

  history_free(&h);
  lb_free(&lb);
}

/* Undo must restore the timing too: the whole point is that a mistimed
 * keystroke can be taken back, not just its letter. */
static void test_undo_restores_times(void) {
  LyricBuffer lb;
  lb_init(&lb);
  EditHistory h;
  history_init(&h);
  assert(history_reset(&h, &lb));

  assert(lb_push(&lb, 'a', 500));
  assert(history_commit(&h, &lb));
  assert(lb_push(&lb, 'b', 900));
  assert(history_commit(&h, &lb));

  LyricBuffer out;
  assert(history_undo(&h, &out));
  assert(out.len == 1);
  assert(out.items[0].codepoint == 'a');
  assert(out.items[0].raw_time_ms == 500);
  lb_free(&out);

  history_free(&h);
  lb_free(&lb);
}

/* Committing a state that has not changed must not spend an undo step, or
 * every idle repaint would erase the history. */
static void test_duplicate_commit_is_free(void) {
  LyricBuffer lb;
  lb_init(&lb);
  EditHistory h;
  history_init(&h);
  assert(history_reset(&h, &lb));

  type(&lb, "a", 100);
  assert(history_commit(&h, &lb));
  const size_t depth = history_undo_depth(&h);
  for (int i = 0; i < 5; i++) {
    assert(history_commit(&h, &lb));
  }
  assert(history_undo_depth(&h) == depth);
  assert(history_redo_depth(&h) == 0);

  history_free(&h);
  lb_free(&lb);
}

/* A commit after an undo throws away what was undone, like every editor. */
static void test_commit_after_undo_drops_redo(void) {
  LyricBuffer lb;
  lb_init(&lb);
  EditHistory h;
  history_init(&h);
  assert(history_reset(&h, &lb));

  type(&lb, "a", 100);
  assert(history_commit(&h, &lb));
  type(&lb, "b", 200);
  assert(history_commit(&h, &lb));
  assert(history_can_redo(&h) == false);

  LyricBuffer out;
  assert(history_undo(&h, &out));
  lb_free(&out);
  assert(history_can_redo(&h));

  /* New typing from here replaces the abandoned branch. */
  lb_clear(&lb);
  type(&lb, "z", 300);
  assert(history_commit(&h, &lb));
  assert(!history_can_redo(&h));
  assert(history_redo(&h, &out) == false);

  history_free(&h);
  lb_free(&lb);
}

/* Backspace, undo of a backspace, and redo of it. */
static void test_backspace_round_trip(void) {
  LyricBuffer lb;
  lb_init(&lb);
  EditHistory h;
  history_init(&h);
  assert(history_reset(&h, &lb));

  type(&lb, "ab", 100);
  assert(history_commit(&h, &lb));
  assert(lb_pop(&lb));
  assert(history_commit(&h, &lb));
  expect_text(&lb, "a");

  LyricBuffer out;
  assert(history_undo(&h, &out));
  expect_text(&out, "ab");
  lb_free(&out);
  assert(history_redo(&h, &out));
  expect_text(&out, "a");
  lb_free(&out);

  history_free(&h);
  lb_free(&lb);
}

/* The list is bounded: going past the cap drops the oldest states and must
 * not corrupt or leak what is left. */
static void test_capacity_drops_oldest(void) {
  LyricBuffer lb;
  lb_init(&lb);
  EditHistory h;
  history_init(&h);
  assert(history_reset(&h, &lb));

  /* Commit more states than the cap allows. */
  const int extra = (int)EDIT_HISTORY_CAP + 10;
  for (int i = 0; i < extra; i++) {
    assert(lb_push(&lb, 'x', i * 10));
    assert(history_commit(&h, &lb));
  }
  assert(history_undo_depth(&h) <= EDIT_HISTORY_CAP - 1);

  /* Walking all the way back must not crash and must end somewhere valid. */
  size_t steps = 0;
  LyricBuffer out;
  while (history_undo(&h, &out)) {
    steps++;
    assert(out.len <= lb.len);
    assert(out.len > 0);
    lb_free(&out);
  }
  assert(steps > 0);
  assert(steps <= EDIT_HISTORY_CAP - 1);

  /* And forward again to the newest. */
  size_t forward = 0;
  while (history_redo(&h, &out)) {
    forward++;
    lb_free(&out);
  }
  assert(forward == steps);

  history_free(&h);
  lb_free(&lb);
}

/* Clearing everything is undoable: it destroys the most work of any action. */
static void test_clear_is_undoable(void) {
  LyricBuffer lb;
  lb_init(&lb);
  EditHistory h;
  history_init(&h);
  assert(history_reset(&h, &lb));

  type(&lb, "hello", 100);
  assert(history_commit(&h, &lb));
  lb_clear(&lb);
  assert(history_commit(&h, &lb));
  expect_text(&lb, "");

  LyricBuffer out;
  assert(history_undo(&h, &out));
  expect_text(&out, "hello");
  lb_free(&out);

  history_free(&h);
  lb_free(&lb);
}

/* The CoRoll flag travels with the snapshot: reopening an undone state must
 * not turn a take back into normal mode. */
static void test_coroll_flag_survives(void) {
  LyricBuffer lb;
  lb_init(&lb);
  lb.coroll = true;
  EditHistory h;
  history_init(&h);
  assert(history_reset(&h, &lb));

  assert(lb_push(&lb, 'a', 100));
  assert(history_commit(&h, &lb));
  assert(lb_push(&lb, 'b', 200));
  assert(history_commit(&h, &lb));

  LyricBuffer out;
  assert(history_undo(&h, &out));
  assert(out.coroll == true);
  lb_free(&out);

  history_free(&h);
  lb_free(&lb);
}

int main(void) {
  test_undo_redo_basic();
  test_undo_restores_times();
  test_duplicate_commit_is_free();
  test_commit_after_undo_drops_redo();
  test_backspace_round_trip();
  test_capacity_drops_oldest();
  test_clear_is_undoable();
  test_coroll_flag_survives();
  printf("ok\n");
  return 0;
}
