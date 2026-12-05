#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/lyric_buffer.h"
#include "util/types.h"

/* Layout maths for showing typed lyrics while the song plays.
 *
 * Pure C on purpose (no GTK): the UI feeds in the buffer plus its UTF-8 and
 * gets back which lines to draw and which byte spans are revealed and
 * highlighted. Keeping it here means replay rendering is unit-testable
 * without a display, and every renderer can use the same layout result.
 *
 * Text model: letters live in one LyricBuffer; '\n' starts a new line. */

/* A byte range [start_byte, end_byte) into the buffer's UTF-8 string. */
typedef struct {
  size_t start_byte;
  size_t end_byte;
} LyricSpan;

typedef struct {
  /* Lines to draw, in stored order. A line excludes its '\n'. */
  LyricSpan *lines;
  size_t line_count;
  /* Index of the first line in `lines` within the whole song (for scrolling
   * indicators and debugging). */
  size_t first_line;
  /* Whole-song line count, including lines scrolled out of view. */
  size_t total_lines;
  /* Prefix of the text that has been sung at this time. Everything outside
   * this span is not revealed yet and is drawn dimmed. */
  LyricSpan revealed;
  /* The letter (or word/line) being sung right now. Empty when nothing has
   * been revealed yet. */
  LyricSpan highlight;
  /* Index of the highlighted letter in the buffer, or (size_t)-1. */
  size_t highlight_index;
  /* True once every stored character is revealed. */
  bool complete;
  /* Future text is omitted from line parts in progressive view mode. */
  bool reveal_only;
  /* Index of the first character of the first visible line within the whole
   * text. Zero unless earlier lines have scrolled out of view. */
  size_t first_char;
  /* Characters typed so far. For a CoRoll take the text is never a prefix, so
   * this is what the renderer uses to decide what to paint over the ghost
   * text. For normal mode it equals the revealed character count. */
  size_t revealed_chars;
} LyricView;

/* Non-overlapping drawing pieces for a single line. If a word highlight
 * extends past the revealed prefix, its unrevealed characters belong to the
 * highlight instead of being drawn a second time as pending text. */
typedef struct {
  LyricSpan before;
  LyricSpan highlight;
  LyricSpan after;
  LyricSpan pending;
  bool has_highlight;
} LyricLineParts;

typedef struct {
  /* Lines kept on screen; the current line scrolls into the last slot. */
  size_t max_lines;
  /* What the highlight covers. v1 authors and replays letters. */
  LyrollGranularity granularity;
  /* Progressive mode hides pending text and lines after the current line. */
  bool reveal_only;
  /* Scroll the view so the line being sung is the last one visible. Off keeps
   * the first line anchored, which is easier to read along with by eye. */
  bool follow_playhead;
} LyricViewParams;

LyricViewParams lyric_view_default_params(void);

/* Fills view for song time t_ms.
 *
 * `utf8` must be the UTF-8 of the whole buffer (lb_to_utf8()). The view owns
 * its line array; release it with lyric_view_clear() (safe on a zeroed
 * view). Returns false only on invalid arguments or out of memory. */
bool lyric_view_build(const LyricBuffer *lb, const char *utf8,
                      LyrollTimeMs t_ms, const LyricViewParams *params,
                      LyricView *view);

/* Split one displayed line into revealed prefix, highlight, revealed suffix,
 * and pending suffix without overlapping byte ranges. */
LyricLineParts lyric_view_line_parts(const LyricView *view, LyricSpan line);

void lyric_view_clear(LyricView *view);

/* Byte length of the UTF-8 encoding of the first n_chars code points of
 * `utf8`. Stops at the NUL. Malformed bytes count as one character. */
size_t lyric_view_bytes_for_chars(const char *utf8, size_t n_chars);

/* 0-based line number containing stored character `char_index`, or 0 when
 * the buffer is empty. Used to decide the scroll position. */
size_t lyric_view_line_of_char(const LyricBuffer *lb, size_t char_index);

/* Where the typing caret goes for character `typed` of a CoRoll take, given
 * the visible lines. A line owns the '\n' that ends it, so once the Enter is
 * typed the caret belongs to the start of the next line; forgetting that put
 * the caret on the wrong line at every line break. */
typedef struct {
  bool on_this_line;      /* the caret belongs to this line */
  size_t typed_on_line;   /* how many of its characters are typed */
  bool ends_with_newline; /* the next character after this line is '\n' */
} LyricCaretLine;

LyricCaretLine lyric_view_caret_line(const LyricView *view, size_t line_index,
                                     size_t typed, const char *utf8);

/* Left edge for a block of lines laid out together, so a short line (a
 * freshly started one, say) begins where the others do instead of being
 * centred on its own width. `widest` is the widest line in the block. */
double lyric_view_block_x(double width, double widest);
