#include "ui/lyric_render.h"

#include <stdlib.h>
#include <string.h>

#define HIGHLIGHT_PAD_PX 3.0

/* Colours (sRGB, 0..1). Kept in one place for consistent lyric rendering. */
typedef struct {
  double revealed[3];
  double pending[3];
  double highlight[3];
  double highlight_text[3];
  double background[3];
  double ghost[3];
  double caret[3];
} Palette;

static const Palette PALETTE = {
    .revealed = {0.94, 0.94, 0.96},
    .pending = {0.42, 0.42, 0.48},
    .highlight = {0.98, 0.74, 0.30},
    .highlight_text = {0.08, 0.07, 0.05},
    .background = {0.09, 0.09, 0.11},
    /* The .lrc text the user is typing over: present, but clearly not typed. */
    .ghost = {0.30, 0.31, 0.37},
    /* The character the next key will fill. */
    .caret = {0.98, 0.74, 0.30},
};

struct LyricRender {
  GtkWidget *area;
  LyricBuffer buffer;
  char *utf8;
  char *empty_text;
  LyricView view;
  LyricViewParams params;
  LyrollTimeMs t_ms;
  double font_size; /* points; <= 0 keeps the default */
  /* Writing view: only the typed text is drawn, as if it were being written.
   * No ghost text, no caret, no highlight. */
  bool writing;
  PangoFontDescription *font;
  PangoLayout *layout; /* owned; reused between draws */
};

/* ---- layout ---------------------------------------------------------- */

/* Rebuild the LyricView from buffer + time. Safe to call every draw. */
static void refresh_view(LyricRender *self) {
  lyric_view_clear(&self->view);
  if (self->buffer.len == 0) {
    return;
  }
  if (self->utf8 == NULL) {
    self->utf8 = lb_to_utf8(&self->buffer);
    if (self->utf8 == NULL) {
      return;
    }
  }
  (void)lyric_view_build(&self->buffer, self->utf8, self->t_ms, &self->params,
                         &self->view);
}

static PangoFontDescription *make_font(double points) {
  PangoFontDescription *f = pango_font_description_from_string("Sans");
  const double size = (points > 0.0) ? points : 16.0;
  pango_font_description_set_absolute_size(f, size * PANGO_SCALE);
  return f;
}

/* Point the shared layout at `bytes` and return its pixel width.
 * An empty or inverted range measures as zero: a line that is entirely in the
 * not-yet-revealed part of the song calls this with start > end. */
static double layout_text(PangoLayout *layout, const char *text, size_t start,
                          size_t end) {
  pango_layout_set_text(layout, "", 0);
  if (end <= start) {
    return 0.0;
  }
  char *slice = g_strndup(text + start, end - start);
  pango_layout_set_text(layout, slice, -1);
  g_free(slice);
  PangoRectangle ext;
  pango_layout_get_pixel_extents(layout, NULL, &ext);
  return (double)ext.width;
}

static void show_text(cairo_t *cr, PangoLayout *layout, const char *text,
                      size_t start, size_t end, const double colour[3],
                      double x, double y) {
  if (end <= start) {
    return;
  }
  (void)layout_text(layout, text, start, end);
  cairo_set_source_rgb(cr, colour[0], colour[1], colour[2]);
  cairo_move_to(cr, x, y);
  pango_cairo_show_layout(cr, layout);
}

/* A rounded pill behind the highlight. Returns its width in pixels. */
static double draw_pill(cairo_t *cr, PangoLayout *layout, const char *text,
                        size_t start, size_t end, double x, double y) {
  (void)layout_text(layout, text, start, end);
  PangoRectangle logical;
  pango_layout_get_pixel_extents(layout, NULL, &logical);

  const double pad = HIGHLIGHT_PAD_PX;
  const double radius = 5.0;
  const double bx = x - pad;
  const double by = y + (double)logical.y - 2.0;
  const double bw = (double)logical.width + pad * 2.0;
  const double bh = (double)logical.height + 4.0;

  cairo_new_sub_path(cr);
  cairo_arc(cr, bx + radius, by + radius, radius, G_PI, 1.5 * G_PI);
  cairo_arc(cr, bx + bw - radius, by + radius, radius, 1.5 * G_PI, 2.0 * G_PI);
  cairo_arc(cr, bx + bw - radius, by + bh - radius, radius, 0.0, 0.5 * G_PI);
  cairo_arc(cr, bx + radius, by + bh - radius, radius, 0.5 * G_PI, G_PI);
  cairo_close_path(cr);
  cairo_set_source_rgb(cr, PALETTE.highlight[0], PALETTE.highlight[1],
                       PALETTE.highlight[2]);
  cairo_fill(cr);
  return bw;
}


/* A CoRoll line, drawn the way a typing test is: the whole line sits there as
 * faint ghost text, and the characters typed so far are painted over it in
 * solid colour. `typed_here` is how many characters of this line have been
 * typed. The caret is drawn separately, at the current character. */
static void draw_coroll_line(cairo_t *cr, PangoLayout *layout, const char *text,
                             size_t start_byte, size_t end_byte,
                             size_t typed_here, double x, double y) {
  /* Ghost first: the words the user is typing over. */
  show_text(cr, layout, text, start_byte, end_byte, PALETTE.ghost, x, y);
  if (typed_here == 0) {
    return;
  }
  /* Byte offset just past the last typed character of this line. */
  size_t cut = start_byte;
  size_t seen = 0;
  while (cut < end_byte && seen < typed_here) {
    cut++;
    while (cut < end_byte && ((unsigned char)text[cut] & 0xC0) == 0x80) {
      cut++;
    }
    seen++;
  }
  show_text(cr, layout, text, start_byte, cut, PALETTE.revealed, x, y);
}

/* Width in pixels of the single UTF-8 character starting at `at_byte`. */
static double char_width(PangoLayout *layout, const char *text, size_t at_byte,
                         size_t end_byte) {
  if (at_byte >= end_byte) {
    return 8.0; /* nothing left to measure: a caret-sized default */
  }
  size_t next = at_byte + 1;
  while (next < end_byte && ((unsigned char)text[next] & 0xC0) == 0x80) {
    next++;
  }
  return layout_text(layout, text, at_byte, next);
}

/* The caret: a small underline under the character about to be typed, or at
 * the end of the text when everything is done. */
static void draw_caret(cairo_t *cr, PangoLayout *layout, const char *text,
                       size_t start_byte, size_t end_byte, size_t at_byte,
                       double x, double y) {
  const double offset = layout_text(layout, text, start_byte, at_byte);
  double width = char_width(layout, text, at_byte, end_byte);
  if (width < 3.0) {
    width = 3.0;
  }
  pango_layout_set_text(layout, "Ag", -1);
  PangoRectangle probe;
  pango_layout_get_pixel_extents(layout, NULL, &probe);
  const double h = (double)probe.height;
  cairo_set_source_rgb(cr, PALETTE.caret[0], PALETTE.caret[1],
                       PALETTE.caret[2]);
  /* Positive width only: a negative rectangle draws leftwards and shows up as
   * a stray mark before the caret. */
  cairo_rectangle(cr, x + offset, y + h * 0.92, width, 2.0);
  cairo_fill(cr);
}

/* Draw the non-overlapping pieces prepared by lyric_view_line_parts(). */
static void draw_line(cairo_t *cr, PangoLayout *layout, const char *text,
                      LyricLineParts parts, double x, double y) {
  double cursor = x;
  show_text(cr, layout, text, parts.before.start_byte, parts.before.end_byte,
            PALETTE.revealed, cursor, y);
  cursor += layout_text(layout, text, parts.before.start_byte,
                        parts.before.end_byte);

  if (parts.has_highlight) {
    /* Leave room after the previous glyph, then inset text in the pill. */
    const double text_x = cursor + HIGHLIGHT_PAD_PX;
    const double pill_w = draw_pill(cr, layout, text,
                                    parts.highlight.start_byte,
                                    parts.highlight.end_byte, text_x, y);
    cairo_set_source_rgb(cr, PALETTE.highlight_text[0],
                         PALETTE.highlight_text[1], PALETTE.highlight_text[2]);
    cairo_move_to(cr, text_x, y);
    pango_cairo_show_layout(cr, layout);
    cursor += pill_w;

    show_text(cr, layout, text, parts.after.start_byte, parts.after.end_byte,
              PALETTE.revealed, cursor, y);
    cursor += layout_text(layout, text, parts.after.start_byte,
                          parts.after.end_byte);
  }

  show_text(cr, layout, text, parts.pending.start_byte,
            parts.pending.end_byte, PALETTE.pending, cursor, y);
}


/* The writing view: the typed text and nothing else. The caret, the ghost text
 * and the highlight all belong to the editor, where you need to see what is
 * left to type. Fullscreen is for watching the words be written, so it draws
 * exactly the characters that exist, and a half-typed line simply ends where
 * the finger stopped.
 *
 * The block is centred on its own current size, so as characters arrive the
 * text grows outward from the middle instead of jumping around. */
static void draw_writing(cairo_t *cr, PangoLayout *layout,
                         const LyricBuffer *lb, const char *utf8, size_t typed,
                         double line_h, int width, int height) {
  if (typed == 0) {
    return;
  }
  /* Split the typed prefix into its lines. */
  size_t line_count = 1;
  for (size_t i = 0; i < typed; i++) {
    if (lb->items[i].codepoint == '\n') {
      line_count++;
    }
  }
  size_t *starts = g_new0(size_t, line_count + 1);
  size_t *ends = g_new0(size_t, line_count + 1);
  size_t line = 0;
  size_t byte = 0;
  starts[0] = 0;
  for (size_t i = 0; i < typed; i++) {
    const size_t next = lyric_view_bytes_for_chars(utf8 + byte, 1);
    if (lb->items[i].codepoint == '\n') {
      ends[line] = byte;
      line++;
      starts[line] = byte + next;
    }
    byte += next;
  }
  ends[line] = byte;

  const double block_h = line_h * (double)(line + 1);
  double y = ((double)height - block_h) * 0.5;
  if (y < 0.0) {
    /* More lines than fit: keep the newest ones, as the editor does. */
    y = (double)height - block_h;
  }
  /* Lines are left-aligned to a block centred as a whole. Centring each line on
   * its own width would float a single character on a freshly started line out
   * to the middle of the screen, which reads as a letter appearing by itself
   * rather than as the start of a line. */
  double widest = 0.0;
  for (size_t i = 0; i <= line; i++) {
    if (ends[i] > starts[i]) {
      const double w = layout_text(layout, utf8, starts[i], ends[i]);
      if (w > widest) {
        widest = w;
      }
    }
  }
  const double block_x = lyric_view_block_x((double)width, widest);
  for (size_t i = 0; i <= line; i++) {
    if (ends[i] > starts[i]) {
      show_text(cr, layout, utf8, starts[i], ends[i], PALETTE.revealed,
                block_x, y);
    }
    y += line_h;
  }
  g_free(starts);
  g_free(ends);
}

static void on_draw(GtkDrawingArea *area, cairo_t *cr, int width, int height,
                    gpointer user_data) {
  (void)area;
  LyricRender *self = user_data;

  cairo_set_source_rgb(cr, PALETTE.background[0], PALETTE.background[1],
                       PALETTE.background[2]);
  cairo_paint(cr);

  const double margin = 24.0;
  if (self->layout == NULL) {
    self->layout = gtk_widget_create_pango_layout(self->area, NULL);
  }
  PangoLayout *layout = self->layout;
  pango_layout_set_width(layout, -1);
  pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);

  if (self->buffer.len == 0) {
    PangoFontDescription *italic =
        pango_font_description_from_string("Sans Italic");
    pango_font_description_set_absolute_size(italic, 12.0 * PANGO_SCALE);
    pango_layout_set_font_description(layout, italic);
    pango_layout_set_text(
        layout, self->empty_text != NULL ? self->empty_text : "", -1);
    cairo_set_source_rgb(cr, PALETTE.pending[0], PALETTE.pending[1],
                         PALETTE.pending[2]);
    cairo_move_to(cr, margin, margin);
    pango_cairo_show_layout(cr, layout);
    pango_font_description_free(italic);
    if (self->font != NULL) {
      pango_layout_set_font_description(layout, self->font);
    }
    return;
  }

  refresh_view(self);
  if (self->view.lines == NULL || self->view.line_count == 0) {
    return;
  }

  pango_layout_set_font_description(layout, self->font);
  pango_layout_set_text(layout, "Ag", -1);
  PangoRectangle probe;
  pango_layout_get_pixel_extents(layout, NULL, &probe);
  const double line_h = (double)probe.height * 1.55;
  const double block_h = line_h * (double)self->view.line_count;
  /* Centre the block vertically, but never let it drift past the bottom: the
   * newest line stays in view when the song has more lines than fit. Bottom
   * alignment matters because that is where the highlight is. */
  double y = ((double)height - block_h) * 0.5;
  if (y + block_h > (double)height - margin) {
    y = (double)height - margin - block_h;
  }
  if (y < margin) {
    y = margin;
  }

  /* A CoRoll buffer is a typing test: the .lrc text is always on screen as
   * ghost text, and the typed characters are painted over it. Everything is
   * centred on the full line width, so nothing shifts sideways as letters
   * arrive. */
  if (self->buffer.coroll) {
    const size_t typed = self->view.revealed_chars;
    if (self->writing) {
      draw_writing(cr, layout, &self->buffer, self->utf8, typed, line_h,
                   width, height);
      return;
    }
    for (size_t i = 0; i < self->view.line_count; i++) {
      const LyricSpan line = self->view.lines[i];
      const double line_w =
          layout_text(layout, self->utf8, line.start_byte, line.end_byte);
      double line_x = margin;
      const double avail = (double)width - margin * 2.0;
      if (line_w < avail) {
        line_x = margin + (avail - line_w) * 0.5;
      }
      /* Which line the caret is on, and how much of this line is typed. All
       * of it comes from the helper the test drives, so the tested arithmetic
       * is the drawn arithmetic. */
      const LyricCaretLine caret_line =
          lyric_view_caret_line(&self->view, i, typed, self->utf8);
      draw_coroll_line(cr, layout, self->utf8, line.start_byte, line.end_byte,
                       caret_line.typed_on_line, line_x, y);
      /* The caret sits on this line while the cursor is inside it, including
       * at the very end (where the next key is the Enter). */
      if (caret_line.on_this_line) {
        size_t cut = line.start_byte;
        size_t seen = 0;
        while (cut < line.end_byte && seen < caret_line.typed_on_line) {
          cut++;
          while (cut < line.end_byte &&
                 ((unsigned char)self->utf8[cut] & 0xC0) == 0x80) {
            cut++;
          }
          seen++;
        }
        draw_caret(cr, layout, self->utf8, line.start_byte, line.end_byte, cut,
                   line_x, y);
      }
      y += line_h;
    }
    return;
  }

  for (size_t i = 0; i < self->view.line_count; i++) {
    /* Centre using the full line width plus the highlight pill's padding, so
     * text does not jump sideways as letters appear. */
    const LyricSpan line = self->view.lines[i];
    const LyricLineParts parts = lyric_view_line_parts(&self->view, line);
    double line_x = margin;
    if (line.end_byte > line.start_byte) {
      const double line_w = layout_text(layout, self->utf8, line.start_byte,
                                        line.end_byte);
      const double pill_pad =
          parts.has_highlight ? 2.0 * HIGHLIGHT_PAD_PX : 0.0;
      const double content_w = line_w + pill_pad;
      const double avail = (double)width - margin * 2.0;
      if (content_w < avail) {
        line_x = margin + (avail - content_w) * 0.5;
      }
    }
    draw_line(cr, layout, self->utf8, parts, line_x, y);
    y += line_h;
  }
}

/* ---- public API ------------------------------------------------------ */

LyricRender *lyric_render_new(void) {
  LyricRender *self = g_new0(LyricRender, 1);
  lb_init(&self->buffer);
  self->params = lyric_view_default_params();
  self->empty_text = g_strdup("No letters yet. Press Play, then type.");
  self->font = make_font(0.0);

  self->area = gtk_drawing_area_new();
  gtk_widget_set_hexpand(self->area, TRUE);
  gtk_widget_set_vexpand(self->area, TRUE);
  gtk_widget_set_size_request(self->area, 320, 160);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(self->area), on_draw, self,
                                 NULL);
  return self;
}

void lyric_render_free(LyricRender *self) {
  if (self == NULL) {
    return;
  }
  lyric_view_clear(&self->view);
  lb_free(&self->buffer);
  g_free(self->utf8);
  g_free(self->empty_text);
  g_clear_object(&self->layout);
  if (self->font != NULL) {
    pango_font_description_free(self->font);
  }
  g_free(self);
}

GtkWidget *lyric_render_widget(LyricRender *self) {
  g_return_val_if_fail(self != NULL, NULL);
  return self->area;
}

void lyric_render_set_buffer(LyricRender *self, const LyricBuffer *lb) {
  g_return_if_fail(self != NULL && lb != NULL);
  lb_clear(&self->buffer);
  for (size_t i = 0; i < lb->len; i++) {
    if (!lb_push_full(&self->buffer, lb->items[i].codepoint,
                      lb->items[i].raw_time_ms,
                      lb->items[i].corrected_time_ms)) {
      break; /* out of memory: show what fits */
    }
  }
  /* The copy must keep the mode: a CoRoll take draws as ghost text, and losing
   * the flag here silently rendered it as an ordinary lyric. */
  self->buffer.coroll = lb->coroll;
  g_free(self->utf8);
  self->utf8 = NULL;
  refresh_view(self);
  gtk_widget_queue_draw(self->area);
}

void lyric_render_set_empty_text(LyricRender *self, const char *text) {
  g_return_if_fail(self != NULL);
  g_free(self->empty_text);
  self->empty_text = g_strdup(text);
  gtk_widget_queue_draw(self->area);
}

void lyric_render_set_song_time(LyricRender *self, LyrollTimeMs t_ms) {
  g_return_if_fail(self != NULL);
  if (t_ms == self->t_ms) {
    return;
  }
  self->t_ms = t_ms;
  /* Rebuild eagerly so callers (and tests) can read the layout without a
   * draw; on_draw rebuilds again only if the inputs changed. */
  refresh_view(self);
  gtk_widget_queue_draw(self->area);
}

LyrollTimeMs lyric_render_song_time(const LyricRender *self) {
  g_return_val_if_fail(self != NULL, 0);
  return self->t_ms;
}

void lyric_render_set_params(LyricRender *self, const LyricViewParams *p) {
  g_return_if_fail(self != NULL && p != NULL);
  self->params = *p;
  refresh_view(self);
  gtk_widget_queue_draw(self->area);
}

void lyric_render_set_font_size(LyricRender *self, double points) {
  g_return_if_fail(self != NULL);
  if (self->font != NULL) {
    pango_font_description_free(self->font);
  }
  self->font = make_font(points);
  gtk_widget_queue_draw(self->area);
}

void lyric_render_set_writing(LyricRender *self, bool writing) {
  g_return_if_fail(self != NULL);
  if (self->writing == writing) {
    return;
  }
  self->writing = writing;
  refresh_view(self);
  gtk_widget_queue_draw(self->area);
}

bool lyric_render_get_writing(const LyricRender *self) {
  g_return_val_if_fail(self != NULL, false);
  return self->writing;
}

void lyric_render_set_granularity(LyricRender *self,
                                  LyrollGranularity granularity) {
  g_return_if_fail(self != NULL);
  self->params.granularity = granularity;
  refresh_view(self);
  gtk_widget_queue_draw(self->area);
}

const LyricView *lyric_render_view(const LyricRender *self) {
  g_return_val_if_fail(self != NULL, NULL);
  return &self->view;
}
