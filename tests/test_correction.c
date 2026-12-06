#include "core/lyric_buffer.h"
#include "timing/timing.h"

#include <glib.h>

static void test_correct_basic(void) {
  const TimingParams p = {.offset_ms = 150};
  g_assert_cmpint(timing_correct(500, &p), ==, 350);
  g_assert_cmpint(timing_correct(150, &p), ==, 0);
  g_assert_cmpint(timing_correct(100, &p), ==, 0); /* clamped */
  const TimingParams neg = {.offset_ms = -50};
  g_assert_cmpint(timing_correct(500, &neg), ==, 550); /* later */
}

static void test_default(void) {
  const TimingParams p = timing_default_params();
  g_assert_cmpint(p.offset_ms, ==, TIMING_DEFAULT_OFFSET_MS);
}

static void test_apply_keeps_raw_and_does_not_drift(void) {
  LyricBuffer lb;
  lb_init(&lb);
  g_assert_true(lb_push(&lb, 'a', 100));
  g_assert_true(lb_push(&lb, 'b', 500));
  g_assert_true(lb_push(&lb, 'c', 900));

  TimingParams p = {.offset_ms = 150};
  timing_apply(&lb, &p);
  g_assert_cmpint(lb.items[0].corrected_time_ms, ==, 0);
  g_assert_cmpint(lb.items[1].corrected_time_ms, ==, 350);
  g_assert_cmpint(lb.items[1].raw_time_ms, ==, 500);

  /* retune many times: result depends only on raw and the last offset */
  for (int i = 0; i < 100; i++) {
    p.offset_ms = i;
    timing_apply(&lb, &p);
  }
  p.offset_ms = -50;
  timing_apply(&lb, &p);
  g_assert_cmpint(lb.items[1].corrected_time_ms, ==, 550);
  g_assert_cmpint(lb.items[1].raw_time_ms, ==, 500);
  lb_free(&lb);
}

static void test_apply_preserves_order(void) {
  LyricBuffer lb;
  lb_init(&lb);
  for (int i = 0; i < 50; i++) {
    g_assert_true(lb_push(&lb, 'x', i * 37));
  }
  const TimingParams p = {.offset_ms = 400};
  timing_apply(&lb, &p);
  for (size_t i = 1; i < lb.len; i++) {
    g_assert_cmpint(lb.items[i].corrected_time_ms, >=,
                    lb.items[i - 1].corrected_time_ms);
  }
  lb_free(&lb);
}

static void test_reveal_uses_corrected_time(void) {
  LyricBuffer lb;
  lb_init(&lb);
  lb_push(&lb, 'a', 100);
  lb_push(&lb, 'b', 500);
  lb_push(&lb, 'c', 900);
  const TimingParams p = {.offset_ms = 100};
  timing_apply(&lb, &p); /* corrected: 0, 400, 800 */
  g_assert_cmpint(lb_visible_count(&lb, -1), ==, 0);
  g_assert_cmpint(lb_visible_count(&lb, 0), ==, 1);
  g_assert_cmpint(lb_visible_count(&lb, 399), ==, 1);
  g_assert_cmpint(lb_visible_count(&lb, 400), ==, 2);
  g_assert_cmpint(lb_visible_count(&lb, 100000), ==, 3);
  /* seeking back gives the same answer as before */
  g_assert_cmpint(lb_visible_count(&lb, 399), ==, 1);
  lb_free(&lb);
}

static void test_reveal_with_larger_offset(void) {
  LyricBuffer lb;
  lb_init(&lb);
  g_assert_true(lb_push(&lb, 'a', 2000));
  const TimingParams p = {.offset_ms = 1250};
  timing_apply(&lb, &p);

  /* The Settings offset shifts the corrected timestamp consumed by reveal. */
  g_assert_cmpint(lb.items[0].corrected_time_ms, ==, 750);
  g_assert_cmpint(lb_visible_count(&lb, 749), ==, 0);
  g_assert_cmpint(lb_visible_count(&lb, 750), ==, 1);
  lb_free(&lb);
}

static void test_reveal_empty(void) {
  LyricBuffer lb;
  lb_init(&lb);
  g_assert_cmpint(lb_visible_count(&lb, 12345), ==, 0);
  lb_free(&lb);
}

/* ---- nudging one letter ---------------------------------------------- */

static void build_take(LyricBuffer *lb) {
  lb_init(lb);
  /* a at 0, b at 100, c at 200 */
  lb_push_full(lb, 'a', 0, 0);
  lb_push_full(lb, 'b', 100, 100);
  lb_push_full(lb, 'c', 200, 200);
}

static void test_nudge_moves_one_letter(void) {
  LyricBuffer lb;
  build_take(&lb);

  g_assert_true(timing_nudge_letter(&lb, 1, TIMING_NUDGE_MS));
  g_assert_cmpint(lb.items[1].corrected_time_ms, ==, 110);
  /* Only that letter moved. */
  g_assert_cmpint(lb.items[0].corrected_time_ms, ==, 0);
  g_assert_cmpint(lb.items[2].corrected_time_ms, ==, 200);
  /* Raw is untouched: it is the record of the keystroke, not a cache. */
  g_assert_cmpint(lb.items[1].raw_time_ms, ==, 100);

  lb_free(&lb);
}

/* A nudge must never reorder the take: the buffer is drawn in order. */
static void test_nudge_clamps_to_neighbours(void) {
  LyricBuffer lb;
  build_take(&lb);

  /* b cannot overtake c, so 10 nudges of +10 stop at 200, not 200+ */
  for (int i = 0; i < 20; i++) {
    (void)timing_nudge_letter(&lb, 1, TIMING_NUDGE_MS);
  }
  g_assert_cmpint(lb.items[1].corrected_time_ms, ==, 200);
  g_assert_cmpint(lb.items[1].corrected_time_ms,
                  <=, lb.items[2].corrected_time_ms);

  /* And cannot overtake a either. */
  for (int i = 0; i < 50; i++) {
    (void)timing_nudge_letter(&lb, 1, -TIMING_NUDGE_MS);
  }
  g_assert_cmpint(lb.items[1].corrected_time_ms, ==, 0);
  g_assert_cmpint(lb.items[1].corrected_time_ms,
                  >=, lb.items[0].corrected_time_ms);
  lb_free(&lb);
}

static void test_nudge_refuses_bad_input(void) {
  LyricBuffer lb;
  build_take(&lb);
  g_assert_false(timing_nudge_letter(&lb, 3, TIMING_NUDGE_MS));  /* past end */
  g_assert_false(timing_nudge_letter(&lb, 0, 0));               /* no motion */
  g_assert_false(timing_nudge_letter(NULL, 0, 10));
  lb_free(&lb);
}

/* "The rest of the take is early": shift everything from a point onward. */
static void test_shift_from(void) {
  LyricBuffer lb;
  build_take(&lb);
  g_assert_true(timing_shift_from(&lb, 1, -50));
  g_assert_cmpint(lb.items[0].corrected_time_ms, ==, 0);   /* before: same */
  g_assert_cmpint(lb.items[1].corrected_time_ms, ==, 50);
  g_assert_cmpint(lb.items[2].corrected_time_ms, ==, 150);
  /* Raw never moves, so the shift can be undone by shifting back. */
  g_assert_cmpint(lb.items[1].raw_time_ms, ==, 100);
  g_assert_true(timing_shift_from(&lb, 1, 50));
  g_assert_cmpint(lb.items[1].corrected_time_ms, ==, 100);
  lb_free(&lb);

  /* Clamped at zero rather than going negative. */
  LyricBuffer lb2;
  build_take(&lb2);
  g_assert_true(timing_shift_from(&lb2, 0, -1000));
  g_assert_cmpint(lb2.items[0].corrected_time_ms, ==, 0);
  g_assert_cmpint(lb2.items[2].corrected_time_ms, ==, 0);
  lb_free(&lb2);
}

static void test_nearest_letter(void) {
  LyricBuffer lb;
  build_take(&lb); /* 0, 100, 200 */

  g_assert_cmpint(timing_nearest_letter(&lb, 0, 40), ==, 0);
  g_assert_cmpint(timing_nearest_letter(&lb, 95, 40), ==, 1);
  g_assert_cmpint(timing_nearest_letter(&lb, 210, 40), ==, 2);
  /* Nothing within the window is a miss, not an arbitrary pick. */
  g_assert_cmpint(timing_nearest_letter(&lb, 160, 20), ==, (size_t)-1);
  g_assert_cmpint(timing_nearest_letter(&lb, 100, 0), ==, 1);

  lb_free(&lb);
  LyricBuffer empty;
  lb_init(&empty);
  g_assert_cmpint(timing_nearest_letter(&empty, 0, 100), ==, (size_t)-1);
  lb_free(&empty);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/timing/correct_basic", test_correct_basic);
  g_test_add_func("/timing/default", test_default);
  g_test_add_func("/timing/apply_no_drift",
                  test_apply_keeps_raw_and_does_not_drift);
  g_test_add_func("/timing/apply_order", test_apply_preserves_order);
  g_test_add_func("/reveal/uses_corrected", test_reveal_uses_corrected_time);
  g_test_add_func("/reveal/larger_offset", test_reveal_with_larger_offset);
  g_test_add_func("/reveal/empty", test_reveal_empty);
  g_test_add_func("/nudge/one_letter", test_nudge_moves_one_letter);
  g_test_add_func("/nudge/clamps", test_nudge_clamps_to_neighbours);
  g_test_add_func("/nudge/bad_input", test_nudge_refuses_bad_input);
  g_test_add_func("/nudge/shift_from", test_shift_from);
  g_test_add_func("/nudge/nearest", test_nearest_letter);
  return g_test_run();
}
