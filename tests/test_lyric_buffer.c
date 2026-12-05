#undef NDEBUG /* asserts must stay active in every build type */

#include "core/lyric_buffer.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static void test_empty(void) {
  LyricBuffer lb;
  lb_init(&lb);
  char *s = lb_to_utf8(&lb);
  assert(s != NULL && strcmp(s, "") == 0);
  free(s);
  assert(!lb_pop(&lb));
  lb_free(&lb);
}

static void test_push_keeps_times(void) {
  LyricBuffer lb;
  lb_init(&lb);
  assert(lb_push(&lb, 'h', 1000));
  assert(lb_push(&lb, 'i', 1250));
  assert(lb_push(&lb, '\n', 1900));
  assert(lb.len == 3);
  assert(lb.items[0].codepoint == 'h' && lb.items[0].raw_time_ms == 1000);
  assert(lb.items[1].codepoint == 'i' && lb.items[1].raw_time_ms == 1250);
  assert(lb.items[2].codepoint == '\n' && lb.items[2].raw_time_ms == 1900);
  char *s = lb_to_utf8(&lb);
  assert(s != NULL && strcmp(s, "hi\n") == 0);
  free(s);
  lb_free(&lb);
}

static void test_corrected_defaults_to_raw(void) {
  LyricBuffer lb;
  lb_init(&lb);
  lb_push(&lb, 'a', 500);
  assert(lb.items[0].corrected_time_ms == 500);
  lb_push_full(&lb, 'b', 600, 420);
  assert(lb.items[1].raw_time_ms == 600);
  assert(lb.items[1].corrected_time_ms == 420);
  lb_clear(&lb);
  assert(lb.len == 0);
  lb_push(&lb, 'c', 1);
  assert(lb.len == 1 && lb.items[0].codepoint == 'c');
  lb_free(&lb);
}

static void test_pop(void) {
  LyricBuffer lb;
  lb_init(&lb);
  lb_push(&lb, 'a', 10);
  lb_push(&lb, 'b', 20);
  assert(lb_pop(&lb));
  assert(lb.len == 1);
  lb_push(&lb, 'c', 30);
  char *s = lb_to_utf8(&lb);
  assert(s != NULL && strcmp(s, "ac") == 0);
  assert(lb.items[1].raw_time_ms == 30);
  free(s);
  lb_free(&lb);
}

static void test_utf8(void) {
  LyricBuffer lb;
  lb_init(&lb);
  lb_push(&lb, 0xE9, 0);     /* e-acute: C3 A9 */
  lb_push(&lb, 0x20AC, 0);   /* euro: E2 82 AC */
  lb_push(&lb, 0x1F3B5, 0);  /* musical note: F0 9F 8E B5 */
  lb_push(&lb, 0xD800, 0);   /* surrogate: invalid */
  lb_push(&lb, 0x110000, 0); /* out of range: invalid */
  char *s = lb_to_utf8(&lb);
  assert(s != NULL);
  assert(strcmp(s, "\xC3\xA9\xE2\x82\xAC\xF0\x9F\x8E\xB5??") == 0);
  free(s);
  lb_free(&lb);
}

static void test_growth(void) {
  LyricBuffer lb;
  lb_init(&lb);
  for (int i = 0; i < 1000; i++) {
    assert(lb_push(&lb, 'x', (int64_t)i * 10));
  }
  assert(lb.len == 1000);
  assert(lb.items[999].raw_time_ms == 9990);
  assert(lb.items[0].raw_time_ms == 0);
  lb_free(&lb);
  assert(lb.len == 0 && lb.items == NULL);
}

int main(void) {
  test_empty();
  test_push_keeps_times();
  test_corrected_defaults_to_raw();
  test_pop();
  test_utf8();
  test_growth();
  return 0;
}
