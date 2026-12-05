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

/* follow_playhead on slides the window one line at a time; off keeps the page
 * still and jumps a whole screen once the current line would fall off it. */
static void test_follow_playhead_off_pages(void) {
  LyricBuffer lb;
  build(&lb, "a\nb\nc\nd\ne\nf");
  set_times(&lb, 100, 100);
  char *utf8 = lb_to_utf8(&lb);
  LyricView view;
  LyricViewParams p = lyric_view_default_params();
  p.max_lines = 3;

  /* 'd' is current (line 3) with three lines visible. */
  p.follow_playhead = true;
  assert(lyric_view_build(&lb, utf8, 700, &p, &view));
  assert(view.first_line == 1);
  assert(view.lines[0].start_byte == 2); /* 'b' */
  lyric_view_clear(&view);

  p.follow_playhead = false;
  assert(lyric_view_build(&lb, utf8, 700, &p, &view));
  assert(view.first_line == 3);          /* next screen, not one line down */
  assert(view.lines[0].start_byte == 6); /* 'd' */
  assert(view.line_count == 3);
  lyric_view_clear(&view);

  /* Still inside the same screen, nothing moves. */
  p.max_lines = 4;
  assert(lyric_view_build(&lb, utf8, 700, &p, &view));
  assert(view.first_line == 0);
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

/* The caret across a line break. This is the arithmetic the renderer uses to
 * decide which line the caret is on, and it used to skip the newline: after
 * pressing Enter the caret stayed on the finished line, so the user could not
 * see where they were. */
static void test_caret_crosses_line_break(void) {
  LyricBuffer lb;
  build(&lb, "abc\ndef\nghi");
  lb.coroll = true;
  char *utf8 = lb_to_utf8(&lb);
  LyricViewParams params = lyric_view_default_params();
  params.max_lines = 3;
  LyricView view;
  const size_t kCharsPerLine = 3;
  const size_t kLineStride = 4; /* three characters and the newline */

  /* While typing line 1, the caret is on line 1. */
  for (size_t typed = 0; typed <= kCharsPerLine; typed++) {
    assert(lyric_view_build(&lb, utf8, 0, &params, &view));
    const LyricCaretLine l0 = lyric_view_caret_line(&view, 0, typed, utf8);
    assert(l0.on_this_line);
    assert(l0.typed_on_line == typed);
    assert(l0.ends_with_newline);
    /* Line 2 has no caret yet. */
    assert(!lyric_view_caret_line(&view, 1, typed, utf8).on_this_line);
    lyric_view_clear(&view);
  }

  /* The Enter is typed: the cursor has crossed and the caret must move to the
   * start of line 2. This is the case that was broken. */
  {
    const size_t typed = kLineStride;
    assert(lyric_view_build(&lb, utf8, 0, &params, &view));
    const LyricCaretLine l0 = lyric_view_caret_line(&view, 0, typed, utf8);
    assert(!l0.on_this_line); /* the caret has left line 1 */
    const LyricCaretLine l1 = lyric_view_caret_line(&view, 1, typed, utf8);
    assert(l1.on_this_line);   /* and arrived at the start of line 2 */
    assert(l1.typed_on_line == 0);
    lyric_view_clear(&view);
  }

  /* Midway through line 2. */
  {
    const size_t typed = kLineStride + 2;
    assert(lyric_view_build(&lb, utf8, 0, &params, &view));
    assert(!lyric_view_caret_line(&view, 0, typed, utf8).on_this_line);
    const LyricCaretLine l1 = lyric_view_caret_line(&view, 1, typed, utf8);
    assert(l1.on_this_line);
    assert(l1.typed_on_line == 2);
    lyric_view_clear(&view);
  }

  /* Once scrolled, the caret must still land on the right line: earlier lines
  are no longer visible, so their characters must still be counted. */
  {
    const size_t typed = 2 * kLineStride + 1; /* first char of line 3 */
    params.max_lines = 1;
    assert(lyric_view_build(&lb, utf8, 0, &params, &view));
    assert(view.first_line == 2);
    assert(view.first_char == 2 * kLineStride);
    const LyricCaretLine visible =
        lyric_view_caret_line(&view, 0, typed, utf8);
    assert(visible.on_this_line);
    assert(visible.typed_on_line == 1);
    lyric_view_clear(&view);
  }

  free(utf8);
  lb_free(&lb);
}

/* When earlier lines scroll off, the view must say how many characters came
 * before the first visible one; the caret is counted from the start of the
 * whole text. */
static void test_coroll_first_char_when_scrolled(void) {
  LyricBuffer lb;
  build(&lb, "aaa\nbbb\nccc\nddd\neee");
  lb.coroll = true;
  for (size_t i = 0; i < 15; i++) {
    lb.items[i].corrected_time_ms = 10;
  }
  for (size_t i = 15; i < lb.len; i++) {
    lb.items[i].corrected_time_ms = INT64_MAX;
  }
  char *utf8 = lb_to_utf8(&lb);
  LyricViewParams params = lyric_view_default_params();
  params.max_lines = 2;
  LyricView view;
  assert(lyric_view_build(&lb, utf8, 100, &params, &view));
  assert(lyric_view_line_of_char(&lb, view.revealed_chars) == 3);
  assert(view.first_line == 2);
  /* Two scrolled-off lines: 3 characters + 1 newline each. */
  assert(view.first_char == 8);
  lyric_view_clear(&view);

  params.max_lines = 5;
  assert(lyric_view_build(&lb, utf8, 100, &params, &view));
  assert(view.first_char == 0);
  lyric_view_clear(&view);

  free(utf8);
  lb_free(&lb);
}

/* A block of lines is centred as a whole and its lines share a left edge, so a
 * freshly started one-character line begins where the others do. Centring each
 * line on its own width put a lone character in the middle of the screen, which
 * looked like a stray letter appearing by itself. */
static void test_block_shares_left_edge(void) {
  const double width = 900.0;
  /* Widest line 600: the block starts at 150. */
  assert(lyric_view_block_x(width, 600.0) == 150.0);
  /* The short line uses the same edge rather than being centred on its own
   * 20px width, which would be 440. */
  assert(lyric_view_block_x(width, 600.0) != (width - 20.0) * 0.5);
  /* A block wider than the view starts at the edge, never negative. */
  assert(lyric_view_block_x(width, 1200.0) == 0.0);
  /* Empty block sits at the left. */
  assert(lyric_view_block_x(width, 0.0) == width * 0.5);
}


static void test_one_line_shows_only_current(void) {
  LyricBuffer lb;
  build(&lb, "abc\ndef\nghi");
  set_times(&lb, 100, 100);
  char *utf8 = lb_to_utf8(&lb);
  LyricViewParams params = lyric_view_default_params();
  params.max_lines = 1;
  LyricView view;

  /* Progressive fullscreen: typed through the second line, only that line. */
  params.reveal_only = true;
  assert(lyric_view_build(&lb, utf8, 450, &params, &view));
  assert(view.line_count == 1);
  assert(view.first_line == 1);
  assert(view.lines[0].start_byte == 4 && view.lines[0].end_byte == 7);
  lyric_view_clear(&view);

  /* Word mode in fullscreen (no reveal_only): still one line. */
  params.reveal_only = false;
  assert(lyric_view_build(&lb, utf8, 450, &params, &view));
  assert(view.line_count == 1);
  assert(view.first_line == 1);
  assert(view.lines[0].start_byte == 4 && view.lines[0].end_byte == 7);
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
  test_follow_playhead_off_pages();
  test_reveal_only_hides_future_lines();
  test_coroll_with_reveal_only();
  test_caret_crosses_line_break();
  test_coroll_first_char_when_scrolled();
  test_block_shares_left_edge();
  test_one_line_shows_only_current();
  test_empty_buffer();
  test_utf8_lines();
  return 0;
}
