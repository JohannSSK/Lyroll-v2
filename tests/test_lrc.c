#undef NDEBUG /* asserts must stay active in every build type */

/* LRC parsing: the shapes real .lrc files come in, plus the abuse a hand-made
 * file can contain. The parser must never crash and must never invent text. */

#include "core/lrc.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_basic(void) {
  const char *src = "[00:12.34]hold the note\n"
                    "[00:15.00]until it breaks\n";
  Lrc lrc;
  assert(lrc_parse(src, &lrc));
  assert(lrc.len == 2);
  assert(strcmp(lrc.lines[0].text, "hold the note") == 0);
  assert(lrc.lines[0].time_ms == 12340);
  assert(strcmp(lrc.lines[1].text, "until it breaks") == 0);
  assert(lrc.lines[1].time_ms == 15000);
  assert(lrc_char_count(&lrc) == strlen("hold the note") + 1 +
                                 strlen("until it breaks"));
  lrc_free(&lrc);
}

/* Fractions of one, two and three digits all mean milliseconds. */
static void test_fractions(void) {
  const char *src = "[00:01.5]a\n[00:02.05]b\n[00:03.005]c\n[00:04]d\n";
  Lrc lrc;
  assert(lrc_parse(src, &lrc));
  assert(lrc.len == 4);
  assert(lrc.lines[0].time_ms == 1500);
  assert(lrc.lines[1].time_ms == 2050);
  assert(lrc.lines[2].time_ms == 3005);
  assert(lrc.lines[3].time_ms == 4000);
  lrc_free(&lrc);
}

/* Minutes past 99 and hours-long songs are legal in the wild. */
static void test_long_times(void) {
  Lrc lrc;
  assert(lrc_parse("[123:45.678]x\n", &lrc));
  assert(lrc.len == 1);
  assert(lrc.lines[0].time_ms == 123 * 60000 + 45 * 1000 + 678);
  lrc_free(&lrc);
}

/* One line of text with several stamps is a repeated chorus. */
static void test_multiple_stamps(void) {
  const char *src = "[00:10.00][00:40.00]chorus\n";
  Lrc lrc;
  assert(lrc_parse(src, &lrc));
  assert(lrc.len == 2);
  assert(strcmp(lrc.lines[0].text, "chorus") == 0);
  assert(strcmp(lrc.lines[1].text, "chorus") == 0);
  assert(lrc.lines[0].time_ms == 10000);
  assert(lrc.lines[1].time_ms == 40000);
  lrc_free(&lrc);
}

/* [offset:] shifts everything, including negative values. */
static void test_offset(void) {
  Lrc lrc;
  assert(lrc_parse("[offset:+300]\n[00:10.00]a\n", &lrc));
  assert(lrc.len == 1);
  assert(lrc.lines[0].time_ms == 10300);
  lrc_free(&lrc);

  assert(lrc_parse("[offset:-500]\n[00:10.00]a\n", &lrc));
  assert(lrc.lines[0].time_ms == 9500);
  lrc_free(&lrc);
}

/* Metadata never becomes lyrics. */
static void test_metadata_ignored(void) {
  const char *src = "[ti:Song]\n[ar:Artist]\n[al:Album]\n[by:me]\n"
                    "[00:05.00]real line\n";
  Lrc lrc;
  assert(lrc_parse(src, &lrc));
  assert(lrc.len == 1);
  assert(strcmp(lrc.lines[0].text, "real line") == 0);
  lrc_free(&lrc);
}

/* A wrapped line continues the one above it instead of losing a fragment. */
static void test_wrapped_line(void) {
  const char *src = "[00:05.00]first half\nsecond half\n[00:09.00]next\n";
  Lrc lrc;
  assert(lrc_parse(src, &lrc));
  assert(lrc.len == 2);
  assert(strcmp(lrc.lines[0].text, "first half second half") == 0);
  assert(lrc.lines[0].time_ms == 5000);
  lrc_free(&lrc);
}

/* Files are sorted by time even when they were not written that way. */
static void test_sorted(void) {
  const char *src = "[00:30.00]c\n[00:10.00]a\n[00:20.00]b\n";
  Lrc lrc;
  assert(lrc_parse(src, &lrc));
  assert(lrc.len == 3);
  assert(strcmp(lrc.lines[0].text, "a") == 0);
  assert(strcmp(lrc.lines[1].text, "b") == 0);
  assert(strcmp(lrc.lines[2].text, "c") == 0);
  assert(lrc.lines[0].time_ms == 10000);
  assert(lrc.lines[1].time_ms == 20000);
  assert(lrc.lines[2].time_ms == 30000);
  lrc_free(&lrc);
}

/* Windows line endings and a UTF-8 BOM must not leak into the text. */
static void test_crlf_and_bom(void) {
  const char *src = "\xEF\xBB\xBF[00:01.00]one\r\n[00:02.00]two\r\n";
  Lrc lrc;
  assert(lrc_parse(src + 3, &lrc)); /* the BOM is stripped by lrc_read_file */
  assert(lrc.len == 2);
  assert(strcmp(lrc.lines[0].text, "one") == 0);
  assert(strcmp(lrc.lines[1].text, "two") == 0);
  lrc_free(&lrc);
}

/* A plain text file with no stamps still parses: every line at time 0, so
 * CoRoll can be used before anyone has timed anything. */
static void test_untimed_text(void) {
  const char *src = "just words\nand more words\n";
  Lrc lrc;
  assert(lrc_parse(src, &lrc));
  assert(lrc.len == 2);
  assert(strcmp(lrc.lines[0].text, "just words") == 0);
  assert(lrc.lines[0].time_ms == 0);
  assert(lrc.lines[1].time_ms == 0);
  lrc_free(&lrc);
}

/* Broken stamps are ordinary text, not a reason to fail the file. */
static void test_broken_stamp_is_text(void) {
  const char *src = "[00:xx.00]not a stamp\n[00:02.00]fine\n";
  Lrc lrc;
  assert(lrc_parse(src, &lrc));
  assert(lrc.len == 2);
  assert(strcmp(lrc.lines[0].text, "[00:xx.00]not a stamp") == 0);
  lrc_free(&lrc);
}

static void test_empty_and_garbage(void) {
  Lrc lrc;
  assert(!lrc_parse("", &lrc));
  assert(lrc.len == 0);
  assert(!lrc_parse("\n\n   \n", &lrc));
  assert(!lrc_parse(NULL, &lrc));
  /* A file of stamps with no text has nothing to perform. */
  assert(!lrc_parse("[00:01.00]\n[00:02.00]\n", &lrc));
  lrc_free(&lrc);
}

/* The flattened buffer is the text, line for line. */
static void test_to_buffer(void) {
  const char *src = "[00:01.00]ab\n[00:02.00]cd\n";
  Lrc lrc;
  assert(lrc_parse(src, &lrc));
  LyricBuffer lb;
  lb_init(&lb);
  assert(lrc_to_buffer(&lrc, NULL, &lb));
  assert(lb.len == 5); /* a b \n c d */
  char *s = lb_to_utf8(&lb);
  assert(strcmp(s, "ab\ncd") == 0);
  free(s);
  assert(lb.items[0].corrected_time_ms == 1000);
  assert(lb.items[1].corrected_time_ms == 1000);
  assert(lb.items[2].corrected_time_ms == 1000); /* the newline */
  assert(lb.items[3].corrected_time_ms == 2000);
  lb_free(&lb);
  lrc_free(&lrc);
}

/* Given explicit times, the buffer uses them instead of the anchors. */
static void test_to_buffer_with_times(void) {
  const char *src = "[00:01.00]ab\n";
  Lrc lrc;
  assert(lrc_parse(src, &lrc));
  const LyrollTimeMs times[] = {10, 20};
  LyricBuffer lb;
  lb_init(&lb);
  assert(lrc_to_buffer(&lrc, times, &lb));
  assert(lb.len == 2);
  assert(lb.items[0].corrected_time_ms == 10);
  assert(lb.items[1].corrected_time_ms == 20);
  lb_free(&lb);
  lrc_free(&lrc);
}

/* Multibyte text counts as one character per code point. */
static void test_unicode_count(void) {
  const char *src = "[00:01.00]héllo\n[00:02.00]世界\n";
  Lrc lrc;
  assert(lrc_parse(src, &lrc));
  /* 5 + 1 + 2 = 8 code points */
  assert(lrc_char_count(&lrc) == 8);
  lrc_free(&lrc);
}

int main(void) {
  test_basic();
  test_fractions();
  test_long_times();
  test_multiple_stamps();
  test_offset();
  test_metadata_ignored();
  test_wrapped_line();
  test_sorted();
  test_crlf_and_bom();
  test_untimed_text();
  test_broken_stamp_is_text();
  test_empty_and_garbage();
  test_to_buffer();
  test_to_buffer_with_times();
  test_unicode_count();
  printf("ok\n");
  return 0;
}
