#undef NDEBUG /* asserts must stay active in every build type */

#include "core/coroll.h"
#include "core/lrc.h"
#include "core/lyric_buffer.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void parse_into(const char *src, Lrc *lrc) {
  lrc_init(lrc);
  assert(lrc_parse(src, lrc));
}

/* The text of the take, as the user sees it. */
static char *take_text(const CoRoll *cr) {
  return lb_to_utf8(&cr->text);
}

static char *typed_text(const CoRoll *cr) {
  LyricBuffer out;
  lb_init(&out);
  assert(coroll_result(cr, &out));
  char *s = lb_to_utf8(&out);
  lb_free(&out);
  return s;
}

/* The take is the whole .lrc text, present from the very start. */
static void test_text_is_fixed_and_present(void) {
  Lrc lrc;
  parse_into("[00:10.00]one two\n[00:20.00]three\n", &lrc);
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));

  char *text = take_text(&cr);
  assert(strcmp(text, "one two\nthree") == 0);
  free(text);
  assert(cr.cursor == 0);
  assert(!cr.complete);
  assert(coroll_line_count(&cr) == 2);
  assert(coroll_line_of_cursor(&cr) == 1);

  /* Nothing is typed yet, so nothing is stored. */
  char *typed = typed_text(&cr);
  assert(strcmp(typed, "") == 0);
  free(typed);

  coroll_free(&cr);
  lrc_free(&lrc);
}

/* The whole point: a press lands whenever it comes. The .lrc times are not
 * gates. Pressing at t=0 works; pressing at t=999999 works. */
static void test_press_any_time(void) {
  Lrc lrc;
  parse_into("[00:10.00]ab\n", &lrc);
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));

  /* Before the line's own stamp, which used to be refused. */
  assert(coroll_press(&cr, 0));
  assert(cr.cursor == 1);
  assert(cr.chars[0].time_ms == 0);

  /* Far after it. */
  assert(coroll_press(&cr, 999999));
  assert(cr.cursor == 2);
  assert(cr.chars[1].time_ms == 999999);
  assert(cr.complete);

  /* Nothing left to type. */
  assert(!coroll_press(&cr, 1000000));

  coroll_free(&cr);
  lrc_free(&lrc);
}

/* The characters come from the file, in file order, never from the keyboard. */
static void test_keys_do_not_decide_the_letters(void) {
  Lrc lrc;
  parse_into("[00:00.00]xyz\n", &lrc);
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));
  /* Presses carry no letter at all; they only say "now". */
  for (int i = 0; i < 3; i++) {
    assert(coroll_press(&cr, 100 * i));
  }
  char *typed = typed_text(&cr);
  assert(strcmp(typed, "xyz") == 0);
  free(typed);
  char *whole = take_text(&cr);
  assert(strcmp(whole, "xyz") == 0);
  free(whole);
  coroll_free(&cr);
  lrc_free(&lrc);
}

/* Alt+Right completes the current word, or skips separators to complete the
 * next one. A word-completion press timestamps its batch at one instant. */
static void test_press_word(void) {
  Lrc lrc;
  parse_into("[00:00.00]hold the\n[00:01.00]line\n", &lrc);
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));

  /* Finish a partially typed word. */
  assert(coroll_press(&cr, 10)); /* h */
  assert(coroll_press(&cr, 20)); /* o */
  assert(coroll_press_word(&cr, 100)); /* ld */
  assert(cr.cursor == 4);
  assert(cr.chars[0].time_ms == 10);
  assert(cr.chars[1].time_ms == 20);
  assert(cr.chars[2].time_ms == 100);
  assert(cr.chars[3].time_ms == 100);

  /* Complete the next word, consuming the intervening space. */
  assert(coroll_press_word(&cr, 200));
  assert(cr.cursor == 8);
  for (size_t i = 4; i < 8; i++) {
    assert(cr.chars[i].time_ms == 200);
  }
  char *typed = typed_text(&cr);
  assert(strcmp(typed, "hold the") == 0);
  free(typed);

  /* Newlines separate words too; the next line is completed in one press. */
  assert(coroll_press_word(&cr, 300));
  assert(cr.complete);
  assert(cr.cursor == cr.text.len);
  for (size_t i = 8; i < cr.text.len; i++) {
    assert(cr.chars[i].time_ms == 300);
  }
  typed = typed_text(&cr);
  assert(strcmp(typed, "hold the\nline") == 0);
  free(typed);
  assert(!coroll_press_word(&cr, 400));

  coroll_free(&cr);
  lrc_free(&lrc);
}

static void test_press_word_unicode_space(void) {
  Lrc lrc;
  parse_into("[00:00.00]one\xC2\xA0two\n", &lrc);
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));

  assert(coroll_press_word(&cr, 50));
  assert(cr.cursor == 3);
  char *typed = typed_text(&cr);
  assert(strcmp(typed, "one") == 0);
  free(typed);

  assert(coroll_press_word(&cr, 60));
  assert(cr.complete);
  typed = typed_text(&cr);
  assert(strcmp(typed, "one\xC2\xA0two") == 0);
  free(typed);

  coroll_free(&cr);
  lrc_free(&lrc);
}

/* Enter is part of the text and can be pressed like any other character. */
static void test_enter_is_typed(void) {
  Lrc lrc;
  parse_into("[00:00.00]ab\n[00:05.00]cd\n", &lrc);
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));
  char *text = take_text(&cr);
  assert(strcmp(text, "ab\ncd") == 0);
  free(text);

  assert(coroll_press(&cr, 100)); /* a */
  assert(coroll_press(&cr, 200)); /* b */
  assert(cr.text.items[cr.cursor].codepoint == '\n');
  assert(coroll_press(&cr, 300)); /* the Enter */
  char *typed = typed_text(&cr);
  assert(strcmp(typed, "ab\n") == 0);
  free(typed);
  /* The line counter follows what was typed. */
  assert(coroll_line_of_cursor(&cr) == 2);

  assert(coroll_press(&cr, 400)); /* c */
  assert(!cr.complete);
  assert(coroll_press(&cr, 500)); /* d */
  assert(cr.complete);
  coroll_free(&cr);
  lrc_free(&lrc);
}

/* Without the explicit word-completion shortcut, time passing never fills
 * in text: the take remains exactly the characters that were pressed. */
static void test_no_auto_fill(void) {
  Lrc lrc;
  parse_into("[00:00.00]abcdef\n[00:01.00]ghij\n", &lrc);
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));
  assert(coroll_press(&cr, 500));
  assert(!cr.complete);

  /* Time passing places nothing. */
  for (int t = 0; t < 60000; t += 1000) {
    assert(!coroll_tick(&cr, t));
  }
  assert(cr.cursor == 1);
  char *typed = typed_text(&cr);
  assert(strcmp(typed, "a") == 0);
  free(typed);

  coroll_free(&cr);
  lrc_free(&lrc);
}

/* Backspace takes the last character back, including after completion. */
static void test_backspace(void) {
  Lrc lrc;
  parse_into("[00:00.00]abc\n", &lrc);
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));
  assert(!coroll_backspace(&cr)); /* nothing typed yet */

  assert(coroll_press(&cr, 10));
  assert(coroll_press(&cr, 20));
  assert(coroll_press(&cr, 30));
  assert(cr.complete);

  assert(coroll_backspace(&cr));
  assert(!cr.complete);
  assert(cr.cursor == 2);
  char *typed = typed_text(&cr);
  assert(strcmp(typed, "ab") == 0);
  free(typed);

  /* Typing again lands at the new time. */
  assert(coroll_press(&cr, 77));
  assert(cr.chars[2].time_ms == 77);

  coroll_free(&cr);
  lrc_free(&lrc);
}

/* Word-backspace removes the previous word and its adjoining whitespace. */
static void test_backspace_word(void) {
  Lrc lrc;
  parse_into("[00:00.00]one two three\n", &lrc);
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));
  assert(!coroll_backspace_word(&cr)); /* nothing typed yet */

  assert(coroll_press_word(&cr, 10)); /* one */
  assert(coroll_press_word(&cr, 20)); /* space + two */
  assert(coroll_press(&cr, 30));      /* space before three */
  assert(cr.cursor == 8);

  assert(coroll_backspace_word(&cr));
  assert(!cr.complete);
  assert(cr.cursor == 3);
  char *typed = typed_text(&cr);
  assert(strcmp(typed, "one") == 0);
  free(typed);
  for (size_t i = 3; i < 8; i++) {
    assert(!cr.chars[i].placed);
    assert(cr.chars[i].time_ms == 0);
  }

  /* The next character can be typed again with a fresh timestamp. */
  assert(coroll_press(&cr, 77)); /* separator before two */
  assert(cr.chars[3].time_ms == 77);

  coroll_free(&cr);
  lrc_free(&lrc);
}

/* A take that outlives the song collapses the remainder to the end, so the
 * stored result never runs past the audio and still starts where it should. */
static void test_finish_collapses_to_the_end(void) {
  Lrc lrc;
  parse_into("[00:00.00]abcd\n", &lrc);
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));
  assert(coroll_press(&cr, 100));
  assert(coroll_press(&cr, 200));
  coroll_finish(&cr, 5000);
  assert(cr.complete);
  assert(cr.cursor == 4);
  assert(cr.chars[0].time_ms == 100);
  assert(cr.chars[1].time_ms == 200);
  assert(cr.chars[2].time_ms == 5000);
  assert(cr.chars[3].time_ms == 5000);

  char *typed = typed_text(&cr);
  assert(strcmp(typed, "abcd") == 0);
  free(typed);
  coroll_free(&cr);
  lrc_free(&lrc);
}

/* Pressing ahead of the audio keeps the real times: a fast typist is stored
 * at the pace they actually typed, not dragged out to the song. */
static void test_types_ahead_of_the_song(void) {
  Lrc lrc;
  parse_into("[00:00.00]abcd\n", &lrc);
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));
  assert(coroll_press(&cr, 100));
  assert(coroll_press(&cr, 150));
  assert(coroll_press(&cr, 200));
  assert(coroll_press(&cr, 250));
  assert(cr.complete);
  coroll_finish(&cr, 60000); /* finishing later must not move them */
  assert(cr.chars[0].time_ms == 100);
  assert(cr.chars[1].time_ms == 150);
  assert(cr.chars[2].time_ms == 200);
  assert(cr.chars[3].time_ms == 250);
  coroll_free(&cr);
  lrc_free(&lrc);
}

/* The stored buffer is the typed prefix with its own times, and reads back
 * through a fresh buffer (what the DB round-trip does). */
static void test_result_round_trip(void) {
  Lrc lrc;
  parse_into("[00:00.00]ab\n[00:03.00]cd\n", &lrc);
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));
  assert(coroll_press(&cr, 40));
  assert(coroll_press(&cr, 80));
  assert(coroll_press(&cr, 120));
  assert(coroll_press(&cr, 160));
  assert(coroll_press(&cr, 200));

  LyricBuffer out;
  lb_init(&out);
  assert(coroll_result(&cr, &out));
  /* "ab\ncd" is five characters: the Enter is one of them. */
  assert(out.len == 5);
  assert(out.items[2].codepoint == '\n');
  assert(out.coroll);
  assert(out.items[0].corrected_time_ms == 40);
  assert(out.items[3].corrected_time_ms == 160);
  assert(out.items[4].corrected_time_ms == 200);

  /* A reopened take re-initialised from those letters keeps the same words. */
  CoRoll again;
  assert(coroll_begin_text(&again, &out));
  char *text = take_text(&again);
  assert(strcmp(text, "ab\ncd") == 0);
  free(text);
  assert(again.cursor == 0);

  coroll_free(&again);
  lb_free(&out);
  coroll_free(&cr);
  lrc_free(&lrc);
}

/* Restarting keeps the words and drops the timing. */
static void test_restart_from_text(void) {
  Lrc lrc;
  parse_into("[00:00.00]two words\n", &lrc);
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));
  assert(coroll_press(&cr, 10));
  assert(coroll_press(&cr, 20));

  CoRoll fresh;
  assert(coroll_begin_text(&fresh, &cr.text));
  assert(fresh.cursor == 0);
  assert(!fresh.complete);
  char *text = take_text(&fresh);
  assert(strcmp(text, "two words") == 0);
  free(text);

  coroll_free(&fresh);
  coroll_free(&cr);
  lrc_free(&lrc);
}

static void test_empty_input_is_refused(void) {
  Lrc lrc;
  lrc_init(&lrc);
  CoRoll cr;
  assert(!coroll_begin(&cr, &lrc));
  assert(!coroll_begin(&cr, NULL));
  LyricBuffer empty;
  lb_init(&empty);
  assert(!coroll_begin_text(&cr, &empty));
  lb_free(&empty);
  lrc_free(&lrc);
}

/* Multi-byte text: the character count is code points, not bytes, and the
 * typed prefix never splits one. */
static void test_utf8_text(void) {
  Lrc lrc;
  parse_into("[00:00.00]é ü\n", &lrc);
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));
  char *text = take_text(&cr);
  assert(strcmp(text, "é ü") == 0);
  free(text);
  /* é, space, ü = 3 code points. */
  assert(cr.text.len == 3);

  assert(coroll_press(&cr, 10));
  char *typed = typed_text(&cr);
  assert(strcmp(typed, "é") == 0);
  free(typed);
  coroll_free(&cr);
  lrc_free(&lrc);
}

/* A take that lands exactly on its anchors scores zero everywhere. */
static void test_report_perfect(void) {
  Lrc lrc;
  lrc_init(&lrc);
  assert(lrc_parse("[00:01.00]ab\n[00:02.00]cd\n", &lrc));
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));

  assert(coroll_press(&cr, 1000)); /* a at its anchor */
  assert(coroll_press(&cr, 1010)); /* b */
  assert(coroll_press(&cr, 1020)); /* Enter */
  assert(coroll_press(&cr, 2000)); /* c at its anchor */
  assert(coroll_press(&cr, 2010)); /* d */

  CoRollReport report;
  assert(coroll_report(&cr, &report));
  assert(report.count == 2);
  assert(report.lines[0].anchor_ms == 1000);
  assert(report.lines[0].drift_ms == 0);
  assert(report.lines[0].char_count == 2);
  assert(report.lines[1].anchor_ms == 2000);
  assert(report.lines[1].drift_ms == 0);
  assert(report.mean_abs_drift_ms == 0);
  coroll_report_free(&report);
  coroll_free(&cr);
  lrc_free(&lrc);
}

/* Late on one line, early on the other: the mean is of the magnitudes, not
 * of the signed drifts (which would cancel out and read as perfect). */
static void test_report_drift_does_not_cancel(void) {
  Lrc lrc;
  lrc_init(&lrc);
  assert(lrc_parse("[00:01.00]ab\n[00:02.00]cd\n", &lrc));
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));

  assert(coroll_press(&cr, 1200)); /* 200 ms late */
  assert(coroll_press(&cr, 1210));
  assert(coroll_press(&cr, 1220));
  assert(coroll_press(&cr, 1800)); /* 200 ms early */
  assert(coroll_press(&cr, 1810));

  CoRollReport report;
  assert(coroll_report(&cr, &report));
  assert(report.count == 2);
  assert(report.lines[0].drift_ms == 200);
  assert(report.lines[1].drift_ms == -200);
  /* Both are 200 out, so the mean magnitude is 200, not 0. */
  assert(report.mean_abs_drift_ms == 200);
  coroll_report_free(&report);
  coroll_free(&cr);
  lrc_free(&lrc);
}

/* The worst line is reported, so the UI can point at the one to practise. */
static void test_report_worst_line(void) {
  Lrc lrc;
  lrc_init(&lrc);
  assert(lrc_parse("[00:01.00]a\n[00:02.00]b\n[00:03.00]c\n", &lrc));
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));

  /* Text is "a\nb\nc": press 1 is 'a', press 2 the first Enter, press 3
   * line 2's 'b', press 4 the second Enter, press 5 line 3's 'c'. */
  assert(coroll_press(&cr, 1010)); /* 'a', +10 on line 1 */
  assert(coroll_press(&cr, 2000)); /* Enter, on time */
  assert(coroll_press(&cr, 3300)); /* 'b', +1300 on line 2 -- the worst */
  assert(coroll_press(&cr, 3010)); /* Enter */
  assert(coroll_press(&cr, 3010)); /* 'c', +10 on line 3 */

  CoRollReport report;
  assert(coroll_report(&cr, &report));
  assert(report.count == 3);
  assert(report.lines[0].drift_ms == 10);
  assert(report.lines[1].drift_ms == 1300);
  assert(report.lines[2].drift_ms == 10);
  assert(report.worst_line == 1);
  coroll_report_free(&report);
  coroll_free(&cr);
  lrc_free(&lrc);
}

/* A line that was never reached has no timing to judge, so it must not be
 * counted as perfectly on time. */
static void test_report_untyped_lines(void) {
  Lrc lrc;
  lrc_init(&lrc);
  assert(lrc_parse("[00:01.00]ab\n[00:02.00]cd\n", &lrc));
  CoRoll cr;
  assert(coroll_begin(&cr, &lrc));
  assert(coroll_press(&cr, 1000)); /* only line 1 started */

  CoRollReport report;
  assert(coroll_report(&cr, &report));
  assert(report.count == 2);
  assert(report.lines[0].drift_ms == 0);
  /* Line 2 was never typed: report it as unplaced rather than on time. */
  assert(!report.lines[1].typed);
  coroll_report_free(&report);
  coroll_free(&cr);
  lrc_free(&lrc);
}

static void test_format_drift(void) {
  char out[COROLL_DRIFT_TEXT_MAX];
  coroll_format_drift(out, sizeof out, 0);
  assert(strcmp(out, "+0 ms") == 0);
  coroll_format_drift(out, sizeof out, -40);
  assert(strcmp(out, "-40 ms") == 0);
  coroll_format_drift(out, sizeof out, 1200);
  assert(strcmp(out, "+1.2 s") == 0);
  coroll_format_drift(out, sizeof out, -1234);
  assert(strcmp(out, "-1.2 s") == 0);
}

int main(void) {
  test_text_is_fixed_and_present();
  test_press_any_time();
  test_keys_do_not_decide_the_letters();
  test_press_word();
  test_press_word_unicode_space();
  test_enter_is_typed();
  test_no_auto_fill();
  test_backspace();
  test_backspace_word();
  test_finish_collapses_to_the_end();
  test_types_ahead_of_the_song();
  test_result_round_trip();
  test_restart_from_text();
  test_empty_input_is_refused();
  test_utf8_text();
  test_report_perfect();
  test_report_drift_does_not_cancel();
  test_report_worst_line();
  test_report_untyped_lines();
  test_format_drift();
  printf("ok\n");
  return 0;
}
