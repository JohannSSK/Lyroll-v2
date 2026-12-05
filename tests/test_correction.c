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
  return g_test_run();
}
