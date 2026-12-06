/* Line navigation: the numbers a seek-to-line and a next/prev line key need. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "core/lines.h"

static void push_text(LyricBuffer *lb, const char *text, long long start_ms) {
  long long t = start_ms;
  for (const char *p = text; *p != '\0'; p++) {
    assert(lb_push(lb, (unsigned char)*p, t));
    t += 10;
  }
}

static void test_count(void) {
  LyricBuffer lb;
  lb_init(&lb);
  assert(lines_count(&lb) == 0);
  assert(lines_count(NULL) == 0);

  push_text(&lb, "ab", 0);
  assert(lines_count(&lb) == 1);

  push_text(&lb, "\ncd", 100); /* "ab\ncd" */
  assert(lines_count(&lb) == 2);

  /* A trailing newline ends the last line rather than starting an empty one. */
  push_text(&lb, "\n", 200);
  assert(lines_count(&lb) == 2);
  lb_free(&lb);
}

static void test_start_time(void) {
  LyricBuffer lb;
  lb_init(&lb);
  push_text(&lb, "ab", 100);   /* line 0 at 100 */
  push_text(&lb, "\n", 500);
  push_text(&lb, "cd", 1000);  /* line 1 at 1000 */
  push_text(&lb, "\n", 1500);
  push_text(&lb, "ef", 2000);  /* line 2 at 2000 */

  assert(lines_start_time(&lb, 0) == 100);
  assert(lines_start_time(&lb, 1) == 1000);
  assert(lines_start_time(&lb, 2) == 2000);
  /* Out of range clamps to the last line rather than reading past the end. */
  assert(lines_start_time(&lb, 99) == 2000);
  lb_free(&lb);

  LyricBuffer empty;
  lb_init(&empty);
  assert(lines_start_time(&empty, 0) == 0);
  assert(lines_start_time(&empty, 5) == 0);
  lb_free(&empty);
}

/* Seeking to a line should land on the line that is being sung at that time. */
static void test_at_time(void) {
  LyricBuffer lb;
  lb_init(&lb);
  push_text(&lb, "a\n", 100);   /* line 0 at 100 */
  push_text(&lb, "b\n", 1000);  /* line 1 at 1000 */
  push_text(&lb, "c", 2000);    /* line 2 at 2000 */

  assert(lines_at_time(&lb, 0) == 0);    /* before the first line */
  assert(lines_at_time(&lb, 100) == 0);  /* exactly on it */
  assert(lines_at_time(&lb, 999) == 0);
  assert(lines_at_time(&lb, 1000) == 1);
  assert(lines_at_time(&lb, 1500) == 1);
  assert(lines_at_time(&lb, 2000) == 2);
  assert(lines_at_time(&lb, 9999) == 2); /* past the end stays on the last */
  lb_free(&lb);
}

/* A CoRoll take can be out of time order, so looking for the line at a time
 * must not assume the times rise. */
static void test_at_time_out_of_order(void) {
  LyricBuffer lb;
  lb_init(&lb);
  push_text(&lb, "a\n", 5000);  /* line 0, late */
  push_text(&lb, "b\n", 1000);  /* line 1, early */
  push_text(&lb, "c", 3000);    /* line 2 */

  /* At 2000 the lines that have started are 0 (5000? no) and 1 (1000), so
   * the latest start at or before 2000 is line 1. */
  assert(lines_at_time(&lb, 2000) == 1);
  assert(lines_at_time(&lb, 4000) == 2);
  assert(lines_at_time(&lb, 6000) == 0);
  lb_free(&lb);
}

static void test_of_char(void) {
  LyricBuffer lb;
  lb_init(&lb);
  push_text(&lb, "ab\ncd\nef", 0); /* a=0 b=1 \n=2 c=3 d=4 \n=5 e=6 f=7 */
  assert(lines_of_char(&lb, 0) == 0);
  assert(lines_of_char(&lb, 2) == 0); /* the newline belongs to its line */
  assert(lines_of_char(&lb, 3) == 1);
  assert(lines_of_char(&lb, 5) == 1);
  assert(lines_of_char(&lb, 6) == 2);
  assert(lines_of_char(&lb, 99) == 2); /* clamps */
  lb_free(&lb);

  LyricBuffer empty;
  lb_init(&empty);
  assert(lines_of_char(&empty, 0) == 0);
  lb_free(&empty);
}

static void test_first_char(void) {
  LyricBuffer lb;
  lb_init(&lb);
  push_text(&lb, "ab\ncd\nef", 0);
  assert(lines_first_char(&lb, 0) == 0);
  assert(lines_first_char(&lb, 1) == 3);
  assert(lines_first_char(&lb, 2) == 6);
  lb_free(&lb);
}

static void test_step(void) {
  assert(lines_next(0, 3) == 1);
  assert(lines_next(2, 3) == 2); /* stays on the last */
  assert(lines_previous(2, 3) == 1);
  assert(lines_previous(0, 3) == 0); /* stays on the first */
  assert(lines_next(0, 0) == 0);
  assert(lines_previous(0, 0) == 0);
}

int main(void) {
  test_count();
  test_start_time();
  test_at_time();
  test_at_time_out_of_order();
  test_of_char();
  test_first_char();
  test_step();
  printf("ok\n");
  return 0;
}
