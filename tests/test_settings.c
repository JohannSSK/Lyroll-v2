#include "settings/settings.h"

#include <glib.h>
#include <glib/gstdio.h>

static char *make_dir(void) {
  return g_dir_make_tmp("lyroll-settings-XXXXXX", NULL);
}

static void test_defaults_are_in_range(void) {
  AppSettings d = settings_defaults();
  const AppSettings before = d;
  settings_clamp(&d);
  g_assert_cmpfloat(d.default_rate, ==, before.default_rate);
  g_assert_cmpint(d.skip_seconds, ==, before.skip_seconds);
  g_assert_cmpint(d.timing_offset_ms, ==, before.timing_offset_ms);
  g_assert_cmpfloat(d.lyric_font_size, ==, before.lyric_font_size);
  g_assert_cmpint(d.highlight, ==, before.highlight);
  g_assert_true(d.confirm_remove == before.confirm_remove);
  g_assert_cmpint(d.timing_offset_ms, ==, 100); /* matches TIMING_DEFAULT */
}

static void test_clamp_limits(void) {
  AppSettings s = settings_defaults();
  s.skip_seconds = 0;
  s.timing_offset_ms = -9999;
  s.lyric_font_size = 500.0;
  settings_clamp(&s);
  g_assert_cmpint(s.skip_seconds, ==, SETTINGS_SKIP_MIN);
  g_assert_cmpint(s.timing_offset_ms, ==, SETTINGS_OFFSET_MIN);
  g_assert_cmpfloat(s.lyric_font_size, ==, SETTINGS_FONT_MAX);

  s.skip_seconds = 9999;
  s.timing_offset_ms = 9999;
  s.lyric_font_size = 1.0;
  settings_clamp(&s);
  g_assert_cmpint(s.skip_seconds, ==, SETTINGS_SKIP_MAX);
  g_assert_cmpint(s.timing_offset_ms, ==, SETTINGS_OFFSET_MAX);
  g_assert_cmpfloat(s.lyric_font_size, ==, SETTINGS_FONT_MIN);
}

static void test_rate_snaps_to_a_step(void) {
  AppSettings s = settings_defaults();
  s.default_rate = 0.6; /* between 0.5 and 0.75: nearer 0.5 */
  settings_clamp(&s);
  g_assert_cmpfloat(s.default_rate, ==, 0.5);
  s.default_rate = 3.0;
  settings_clamp(&s);
  g_assert_cmpfloat(s.default_rate, ==, 2.0);
}

static void test_bad_highlight_becomes_auto(void) {
  AppSettings s = settings_defaults();
  s.highlight = (SettingsHighlight)42;
  settings_clamp(&s);
  g_assert_cmpint(s.highlight, ==, SETTINGS_HIGHLIGHT_AUTO);
}

static void test_missing_file_gives_defaults(void) {
  char *dir = make_dir();
  char *path = g_build_filename(dir, "nope.ini", NULL);
  AppSettings out = {0};
  GError *err = NULL;
  g_assert_true(settings_load(path, &out, &err));
  g_assert_no_error(err);
  g_assert_cmpint(out.skip_seconds, ==, settings_defaults().skip_seconds);
  g_free(path);
  g_remove(dir);
  g_rmdir(dir);
  g_free(dir);
}

static void test_round_trip(void) {
  char *dir = make_dir();
  char *path = g_build_filename(dir, "sub", "settings.ini", NULL);

  AppSettings in = settings_defaults();
  in.default_rate = 0.75;
  in.skip_seconds = 12;
  in.timing_offset_ms = -40;
  in.lyric_font_size = 30.0;
  in.highlight = SETTINGS_HIGHLIGHT_WORDS;
  in.confirm_remove = false;

  GError *err = NULL;
  g_assert_true(settings_save(&in, path, &err));
  g_assert_no_error(err);

  AppSettings out = {0};
  g_assert_true(settings_load(path, &out, &err));
  g_assert_no_error(err);
  g_assert_cmpfloat(out.default_rate, ==, 0.75);
  g_assert_cmpint(out.skip_seconds, ==, 12);
  g_assert_cmpint(out.timing_offset_ms, ==, -40);
  g_assert_cmpfloat(out.lyric_font_size, ==, 30.0);
  g_assert_cmpint(out.highlight, ==, SETTINGS_HIGHLIGHT_WORDS);
  g_assert_false(out.confirm_remove);

  g_remove(path);
  g_free(path);
  char *sub = g_build_filename(dir, "sub", NULL);
  g_rmdir(sub);
  g_free(sub);
  g_rmdir(dir);
  g_free(dir);
}

static void test_bad_values_fall_back_one_by_one(void) {
  char *dir = make_dir();
  char *path = g_build_filename(dir, "settings.ini", NULL);
  /* Bad skip and highlight, good font size. Each field is judged alone. */
  const char *text =
      "[lyroll]\n"
      "skip-seconds=lots\n"
      "highlight=sideways\n"
      "lyric-font-size=30\n"
      "timing-offset-ms=9999\n";
  g_assert_true(g_file_set_contents(path, text, -1, NULL));

  AppSettings out = {0};
  GError *err = NULL;
  g_assert_true(settings_load(path, &out, &err));
  g_assert_no_error(err);
  g_assert_cmpint(out.skip_seconds, ==, settings_defaults().skip_seconds);
  g_assert_cmpint(out.highlight, ==, SETTINGS_HIGHLIGHT_AUTO);
  g_assert_cmpfloat(out.lyric_font_size, ==, 30.0);
  g_assert_cmpint(out.timing_offset_ms, ==, SETTINGS_OFFSET_MAX);

  g_remove(path);
  g_free(path);
  g_rmdir(dir);
  g_free(dir);
}

static void test_unparseable_file_reports_error(void) {
  char *dir = make_dir();
  char *path = g_build_filename(dir, "settings.ini", NULL);
  g_assert_true(g_file_set_contents(path, "this is not [ini", -1, NULL));

  AppSettings out = {0};
  GError *err = NULL;
  g_assert_false(settings_load(path, &out, &err));
  g_assert_nonnull(err);
  g_clear_error(&err);
  /* The caller still gets usable defaults. */
  g_assert_cmpint(out.skip_seconds, ==, settings_defaults().skip_seconds);

  g_remove(path);
  g_free(path);
  g_rmdir(dir);
  g_free(dir);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/settings/defaults_in_range", test_defaults_are_in_range);
  g_test_add_func("/settings/clamp_limits", test_clamp_limits);
  g_test_add_func("/settings/rate_snaps", test_rate_snaps_to_a_step);
  g_test_add_func("/settings/bad_highlight", test_bad_highlight_becomes_auto);
  g_test_add_func("/settings/missing_file", test_missing_file_gives_defaults);
  g_test_add_func("/settings/round_trip", test_round_trip);
  g_test_add_func("/settings/bad_values", test_bad_values_fall_back_one_by_one);
  g_test_add_func("/settings/unparseable", test_unparseable_file_reports_error);
  return g_test_run();
}
