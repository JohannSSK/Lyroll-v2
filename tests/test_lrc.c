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

/* Writing is only useful if what it writes parses back identically. That is
 * the whole contract, so test it against the real parser rather than against
 * an expected string. */
static void test_write_round_trip(void) {
  const LrcOutLine lines[] = {
      {"first line", 0},
      {"second line", 1234},
      {"a longer one here", 61500},
      {"after a minute", 125990},
  };
  const size_t line_count = sizeof lines / sizeof *lines;
  char *text = lrc_write(lines, line_count, NULL);
  assert(text != NULL);

  Lrc back;
  lrc_init(&back);
  assert(lrc_parse(text, &back));
  assert(back.len == line_count);
  for (size_t i = 0; i < line_count; i++) {
    assert(strcmp(back.lines[i].text, lines[i].text) == 0);
    /* Hundredths only: the file cannot hold finer than 10 ms. */
    assert(back.lines[i].time_ms == (lines[i].time_ms / 10) * 10);
  }
  lrc_free(&back);
  free(text);
}

/* A take's timing comes from the buffer, so this is the path the UI uses. */
static void test_write_from_buffer(void) {
  LyricBuffer lb;
  lb_init(&lb);
  assert(lb_push(&lb, 'o', 500));
  assert(lb_push(&lb, 'k', 600));
  assert(lb_push(&lb, '\n', 700));
  assert(lb_push(&lb, 'n', 2000));
  assert(lb_push(&lb, 'o', 2100));

  LrcOutLine *lines = NULL;
  size_t count = 0;
  assert(lrc_lines_from_buffer(&lb, &lines, &count));
  assert(count == 2);
  assert(strcmp(lines[0].text, "ok") == 0);
  assert(lines[0].time_ms == 500);
  assert(strcmp(lines[1].text, "no") == 0);
  assert(lines[1].time_ms == 2000);

  char *text = lrc_write(lines, count, NULL);
  assert(text != NULL);
  assert(strstr(text, "[00:00.50]ok\n") != NULL);
  assert(strstr(text, "[00:02.00]no\n") != NULL);

  free(text);
  lrc_out_lines_free(lines, count);
  lb_free(&lb);
}

/* A take with one line and no trailing Enter still writes that line. */
static void test_write_last_line_without_enter(void) {
  LyricBuffer lb;
  lb_init(&lb);
  assert(lb_push(&lb, 'x', 42));
  LrcOutLine *lines = NULL;
  size_t count = 0;
  assert(lrc_lines_from_buffer(&lb, &lines, &count));
  assert(count == 1);
  assert(strcmp(lines[0].text, "x") == 0);
  assert(lines[0].time_ms == 42);
  lrc_out_lines_free(lines, count);
  lb_free(&lb);
}

/* An empty take writes an empty file rather than NULL: saving nothing is a
 * choice, crashing is not. */
static void test_write_empty(void) {
  char *text = lrc_write(NULL, 0, NULL);
  assert(text != NULL);
  assert(text[0] == '\0');
  free(text);

  LyricBuffer lb;
  lb_init(&lb);
  LrcOutLine *lines = NULL;
  size_t count = 123;
  assert(lrc_lines_from_buffer(&lb, &lines, &count));
  assert(count == 0);
  assert(lines == NULL);
  lrc_out_lines_free(lines, count);
  lb_free(&lb);
}

/* Times are formatted the way the parser reads them, including the widths. */
static void test_format_time(void) {
  char out[LRC_TIME_TEXT_MAX];
  lrc_format_time(out, sizeof out, 0);
  assert(strcmp(out, "[00:00.00]") == 0);
  lrc_format_time(out, sizeof out, 9);
  assert(strcmp(out, "[00:00.00]") == 0); /* no rounding up */
  lrc_format_time(out, sizeof out, 12345);
  assert(strcmp(out, "[00:12.34]") == 0);
  lrc_format_time(out, sizeof out, 600000);
  assert(strcmp(out, "[10:00.00]") == 0);
}

/* Metadata survives a write/parse round trip, and absent tags stay absent
 * instead of being written as empty brackets. */
static void test_write_metadata(void) {
  const LrcOutLine lines[] = {{"a line", 1000}};
  const LrcMeta meta = {.title = "Song", .artist = "Someone", .album = NULL,
                        .author = NULL};
  char *text = lrc_write(lines, 1, &meta);
  assert(text != NULL);
  assert(strstr(text, "[ti:Song]") != NULL);
  assert(strstr(text, "[ar:Someone]") != NULL);
  /* Absent tags are omitted, not written empty. */
  assert(strstr(text, "[al:") == NULL);
  assert(strstr(text, "[by:") == NULL);

  Lrc back;
  lrc_init(&back);
  assert(lrc_parse(text, &back));
  assert(back.meta.title != NULL && strcmp(back.meta.title, "Song") == 0);
  assert(back.meta.artist != NULL && strcmp(back.meta.artist, "Someone") == 0);
  assert(back.meta.album == NULL);
  assert(back.meta.author == NULL);
  assert(back.len == 1);
  assert(strcmp(back.lines[0].text, "a line") == 0);
  lrc_free(&back);
  free(text);

  /* No meta at all writes no header: existing output is unchanged. */
  char *plain = lrc_write(lines, 1, NULL);
  assert(plain != NULL);
  assert(plain[0] == '[' && strstr(plain, "[ti:") == NULL);
  free(plain);
}

/* A newline inside a tag would end the tag and start a lyric line. */
static void test_write_metadata_newlines(void) {
  const LrcOutLine lines[] = {{"x", 0}};
  const LrcMeta meta = {.title = "one\ntwo", .artist = NULL, .album = NULL,
                        .author = NULL};
  char *text = lrc_write(lines, 1, &meta);
  assert(text != NULL);
  assert(strstr(text, "[ti:onetwo]") != NULL);

  Lrc back;
  lrc_init(&back);
  assert(lrc_parse(text, &back));
  /* The newline did not create a phantom lyric line. */
  assert(back.len == 1);
  assert(strcmp(back.lines[0].text, "x") == 0);
  lrc_free(&back);
  free(text);
}

/* Reusing an Lrc means freeing it in between: parse overwrites, it does not
 * know whether the struct it was handed was ever initialised. */
static void test_parse_metadata_twice(void) {
  Lrc lrc;
  assert(lrc_parse("[ti:A]\n[00:01.00]x\n", &lrc));
  assert(lrc.meta.title != NULL && strcmp(lrc.meta.title, "A") == 0);
  lrc_free(&lrc);

  assert(lrc_parse("[ti:B]\n[00:01.00]y\n", &lrc));
  assert(lrc.meta.title != NULL && strcmp(lrc.meta.title, "B") == 0);
  assert(lrc.len == 1);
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
  test_write_round_trip();
  test_write_from_buffer();
  test_write_last_line_without_enter();
  test_write_empty();
  test_format_time();
  test_write_metadata();
  test_write_metadata_newlines();
  test_parse_metadata_twice();
  printf("ok\n");
  return 0;
}
