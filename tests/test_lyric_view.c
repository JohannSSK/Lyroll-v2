#undef NDEBUG /* asserts must stay active in every build type */

#include "core/lyric_buffer.h"
#include "render/lyric_view.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static void build(LyricBuffer *lb, const char *text) {
  lb_init(lb);
  for (const char *p = text; *p != '\0'; p++) {
    lb_push(lb, (unsigned char)*p, 0);
  }
}

static void set_times(LyricBuffer *lb, int64_t start, int64_t step) {
  for (size_t i = 0; i < lb->len; i++) {
    lb->items[i].corrected_time_ms = start + (int64_t)i * step;
  }
}

static void test_bytes_for_chars(void) {
  assert(lyric_view_bytes_for_chars("", 5) == 0);
  assert(lyric_view_bytes_for_chars("abc", 0) == 0);
  assert(lyric_view_bytes_for_chars("abc", 2) == 2);
  /* 2 + 3 + 4 byte sequences, plus one ASCII character. */
  assert(lyric_view_bytes_for_chars("\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80x",
                                    4) == 10);
  assert(lyric_view_bytes_for_chars("\xC3\xA9", 99) == 2);
}

static void test_line_of_char(void) {
  LyricBuffer lb;
  build(&lb, "one\ntwo\nthree");
  assert(lyric_view_line_of_char(&lb, 0) == 0);
  assert(lyric_view_line_of_char(&lb, 3) == 0); /* the 'o' of "one" */
  assert(lyric_view_line_of_char(&lb, 4) == 1); /* the 't' of "two" */
  assert(lyric_view_line_of_char(&lb, 8) == 2);
  assert(lyric_view_line_of_char(&lb, 99) == 2); /* clamped */
  lb_free(&lb);
}

static void test_nothing_revealed(void) {
  LyricBuffer lb;
  build(&lb, "hello");
  set_times(&lb, 100, 100);
  char *utf8 = lb_to_utf8(&lb);
  LyricView view;
  const LyricViewParams p = lyric_view_default_params();
  assert(lyric_view_build(&lb, utf8, 0, &p, &view));
  assert(!view.reveal_only);
  assert(view.line_count == 1);
  assert(view.lines[0].start_byte == 0 && view.lines[0].end_byte == 5);
  assert(view.revealed.start_byte == 0 && view.revealed.end_byte == 0);
  assert(view.highlight_index == (size_t)-1);
  assert(!view.complete);
  lyric_view_clear(&view);
  free(utf8);
  lb_free(&lb);
}

static void test_partial_and_highlight(void) {
  LyricBuffer lb;
  build(&lb, "hello");
  set_times(&lb, 100, 100); /* h=100 e=200 l=300 l=400 o=500 */
  char *utf8 = lb_to_utf8(&lb);
  LyricView view;
  LyricViewParams p = lyric_view_default_params();
  assert(lyric_view_build(&lb, utf8, 240, &p, &view));
  assert(view.revealed.end_byte == 2); /* "he" */
  assert(view.highlight_index == 1);
  assert(view.highlight.start_byte == 1 && view.highlight.end_byte == 2);
  assert(!view.complete);
  lyric_view_clear(&view);

  /* Word mode widens the highlight to the whole word. */
  build(&lb, "hi there");
  set_times(&lb, 100, 100);
  free(utf8);
  utf8 = lb_to_utf8(&lb);
  p.granularity = LYROLL_GRANULARITY_WORD;
  /* times: h=100 i=200 ' '=300 t=400 h=500 e=600 r=700 e=800.
   * At 250, "hi" is revealed and the last revealed letter is 'i'. */
  assert(lyric_view_build(&lb, utf8, 250, &p, &view));
  assert(view.highlight_index == 1);
  assert(view.highlight.start_byte == 0 && view.highlight.end_byte == 2);
  lyric_view_clear(&view);
  /* At 450 revealed is "hi t": the current letter is 't', and word mode
   * covers the whole stored word "there" (not only its revealed part) so the
   * highlight does not grow a character at a time. */
  assert(lyric_view_build(&lb, utf8, 450, &p, &view));
  assert(view.highlight_index == 3);
  assert(view.highlight.start_byte == 3 && view.highlight.end_byte == 8);
  /* At 850 every letter of "there" is revealed: the same span is current. */
  assert(lyric_view_build(&lb, utf8, 850, &p, &view));
  assert(view.highlight.start_byte == 3 && view.highlight.end_byte == 8);
  lyric_view_clear(&view);
  p.granularity = LYROLL_GRANULARITY_LINE;
  assert(lyric_view_build(&lb, utf8, 500, &p, &view));
  assert(view.highlight.start_byte == 0 && view.highlight.end_byte == 8);
  lyric_view_clear(&view);
  free(utf8);
  lb_free(&lb);
}

static void test_word_highlight_does_not_duplicate_suffix(void) {
  LyricBuffer lb;
  build(&lb, "hi there friend");
  set_times(&lb, 100, 100);
  char *utf8 = lb_to_utf8(&lb);
  LyricViewParams params = lyric_view_default_params();
  params.granularity = LYROLL_GRANULARITY_WORD;
  LyricView view;

  /* At 450 ms the 't' is current. Word mode highlights all of "there", but
   * the still-pending word suffix must not also be drawn as pending text. */
  assert(lyric_view_build(&lb, utf8, 450, &params, &view));
  assert(view.revealed.end_byte == 4);
  const LyricLineParts parts =
      lyric_view_line_parts(&view, view.lines[0]);
  assert(parts.has_highlight);
  assert(parts.before.start_byte == 0 && parts.before.end_byte == 3);
  assert(parts.highlight.start_byte == 3 && parts.highlight.end_byte == 8);
  assert(parts.after.start_byte == 8 && parts.after.end_byte == 8);
  assert(parts.pending.start_byte == 8 && parts.pending.end_byte == 15);
  lyric_view_clear(&view);
  free(utf8);
  lb_free(&lb);
}

static void test_word_separators_are_not_highlighted(void) {
  LyricBuffer lb;
  build(&lb, "hi there\nnext");
  set_times(&lb, 100, 100);
  char *utf8 = lb_to_utf8(&lb);
  LyricViewParams params = lyric_view_default_params();
  params.granularity = LYROLL_GRANULARITY_WORD;
  LyricView view;

  /* The current character is the space after "hi". It must not expand into
   * a highlight spanning both neighboring words. */
  assert(lyric_view_build(&lb, utf8, 350, &params, &view));
  assert(view.highlight_index == 2);
  assert(view.highlight.start_byte == 0 && view.highlight.end_byte == 0);
  assert(!lyric_view_line_parts(&view, view.lines[0]).has_highlight);
  lyric_view_clear(&view);

  /* Letter mode also treats a space as spacing, not as a blank highlighted
   * character. */
  params.granularity = LYROLL_GRANULARITY_LETTER;
  assert(lyric_view_build(&lb, utf8, 350, &params, &view));
  assert(view.highlight.start_byte == 0 && view.highlight.end_byte == 0);
  assert(!lyric_view_line_parts(&view, view.lines[0]).has_highlight);
  lyric_view_clear(&view);

  params.granularity = LYROLL_GRANULARITY_WORD;
  /* A revealed newline is a separator too; it must not highlight the prior
   * line or the next one. */
  assert(lyric_view_build(&lb, utf8, 950, &params, &view));
  assert(view.highlight_index == 8);
  assert(view.highlight.start_byte == 0 && view.highlight.end_byte == 0);
  for (size_t i = 0; i < view.line_count; i++) {
    assert(!lyric_view_line_parts(&view, view.lines[i]).has_highlight);
  }
  lyric_view_clear(&view);
  free(utf8);
  lb_free(&lb);
}

static void test_scrolls_to_current_line(void) {
  LyricBuffer lb;
  build(&lb, "a\nb\nc\nd\ne\nf");
  set_times(&lb, 100, 100);
  char *utf8 = lb_to_utf8(&lb);
  LyricView view;
  LyricViewParams p = lyric_view_default_params();
  p.max_lines = 3;

  /* Nothing revealed: first three lines. */
  assert(lyric_view_build(&lb, utf8, 0, &p, &view));
  assert(view.total_lines == 6);
  assert(view.line_count == 3 && view.first_line == 0);
  assert(view.lines[0].start_byte == 0 && view.lines[0].end_byte == 1);
  lyric_view_clear(&view);

  /* Revealed through the 5th line ('e' is char 8, time 900): show c d e. */
  assert(lyric_view_build(&lb, utf8, 900, &p, &view));
  assert(view.line_count == 3 && view.first_line == 2);
  assert(view.lines[2].start_byte == 8 && view.lines[2].end_byte == 9);
  lyric_view_clear(&view);

  /* End of the song: last three lines. */
  assert(lyric_view_build(&lb, utf8, 10000, &p, &view));
  assert(view.complete);
  assert(view.first_line == 3);
  assert(view.lines[2].start_byte == 10 && view.lines[2].end_byte == 11);
  lyric_view_clear(&view);

  free(utf8);
  lb_free(&lb);
}

static void test_reveal_only_hides_future_lines(void) {
  LyricBuffer lb;
  build(&lb, "abc\ndef\nghi\njkl");
  set_times(&lb, 100, 100);
  char *utf8 = lb_to_utf8(&lb);
  LyricViewParams params = lyric_view_default_params();
  params.max_lines = 2;
  params.reveal_only = true;
  LyricView view;

  /* At the start, show only the current line rather than blank future lines. */
  assert(lyric_view_build(&lb, utf8, 150, &params, &view));
  assert(view.reveal_only);
  assert(view.line_count == 1 && view.first_line == 0);
  assert(view.lines[0].start_byte == 0 && view.lines[0].end_byte == 3);
  const LyricLineParts parts =
      lyric_view_line_parts(&view, view.lines[0]);
  assert(parts.has_highlight);
  assert(parts.highlight.start_byte == 0 && parts.highlight.end_byte == 1);
  assert(parts.pending.start_byte == 3 && parts.pending.end_byte == 3);
  lyric_view_clear(&view);

  /* At the start of line two, show the previous line and the current one;
   * keep later lyrics out of the fullscreen progressive view. */
  assert(lyric_view_build(&lb, utf8, 450, &params, &view));
  assert(view.line_count == 2 && view.first_line == 0);
  assert(view.lines[0].start_byte == 0 && view.lines[0].end_byte == 3);
  assert(view.lines[1].start_byte == 4 && view.lines[1].end_byte == 7);
  lyric_view_clear(&view);
  free(utf8);
  lb_free(&lb);
}

static void test_empty_buffer(void) {
  LyricBuffer lb;
  lb_init(&lb);
  char *utf8 = lb_to_utf8(&lb);
  LyricView view;
  const LyricViewParams p = lyric_view_default_params();
  assert(lyric_view_build(&lb, utf8, 0, &p, &view));
  assert(view.line_count == 1);
  assert(view.lines[0].start_byte == 0 && view.lines[0].end_byte == 0);
  assert(view.complete);
  lyric_view_clear(&view);
  free(utf8);
  lb_free(&lb);
}

static void test_utf8_lines(void) {
  /* é is two bytes; the highlight must not split the code point. */
  LyricBuffer lb;
  build(&lb, "\xC3\xA9\xC3\xA9x");
  set_times(&lb, 100, 100);
  char *utf8 = lb_to_utf8(&lb);
  LyricView view;
  const LyricViewParams p = lyric_view_default_params();
  assert(lyric_view_build(&lb, utf8, 200, &p, &view));
  assert(view.revealed.end_byte == 4);
  assert(view.highlight.start_byte == 2 && view.highlight.end_byte == 4);
  lyric_view_clear(&view);
  free(utf8);
  lb_free(&lb);
}

/* A CoRoll take viewed fullscreen: the text is not a prefix, so the view must
 * still reveal only what has been performed and keep later lines out of the
 * progressive view. This is the combination the fullscreen key path creates. */
static void test_coroll_with_reveal_only(void) {
  LyricBuffer lb;
  build(&lb, "abc\ndef");
  lb.coroll = true;
  /* Line one performed early, line two performed late: out of time order is
   * normal for a take and must not confuse the view. */
  lb.items[0].corrected_time_ms = 100;
  lb.items[1].corrected_time_ms = 900;
  lb.items[2].corrected_time_ms = 950;
  lb.items[3].corrected_time_ms = 200;
  lb.items[4].corrected_time_ms = 500;
  lb.items[5].corrected_time_ms = 600;
  lb.items[6].corrected_time_ms = 700;
  char *utf8 = lb_to_utf8(&lb);

  LyricViewParams params = lyric_view_default_params();
  params.max_lines = 2;
  params.reveal_only = true;
  LyricView view;

  /* At t=300 only "a" and "d" are due; the count is 2, not a prefix. */
  assert(lyric_view_build(&lb, utf8, 300, &params, &view));
  assert(view.reveal_only);
  assert(!view.complete);
  /* The highlighted character is the most recent one due, which is "d". */
  assert(view.highlight_index == 3);
  lyric_view_clear(&view);

  /* Once everything is due the view reports completion even though the times
   * were not in text order. */
  assert(lyric_view_build(&lb, utf8, 10000, &params, &view));
  assert(view.complete);
  lyric_view_clear(&view);

  free(utf8);
  lb_free(&lb);
}

int main(void) {
  test_bytes_for_chars();
  test_line_of_char();
  test_nothing_revealed();
  test_partial_and_highlight();
  test_word_highlight_does_not_duplicate_suffix();
  test_word_separators_are_not_highlighted();
  test_scrolls_to_current_line();
  test_reveal_only_hides_future_lines();
  test_coroll_with_reveal_only();
  test_empty_buffer();
  test_utf8_lines();
  return 0;
}
