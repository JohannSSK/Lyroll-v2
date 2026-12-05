#include "ui/lyric_render.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Colours (sRGB, 0..1). Kept in one place so the window and the display
 * widget agree. */
typedef struct {
  double revealed[3];
  double pending[3];
  double highlight[3];
  double highlight_text[3];
  double background[3];
} Palette;

static const Palette PALETTE = {
    .revealed = {0.94, 0.94, 0.96},
    .pending = {0.42, 0.42, 0.48},
    .highlight = {0.98, 0.74, 0.30},
    .highlight_text = {0.08, 0.07, 0.05},
    .background = {0.09, 0.09, 0.11},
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

  const double pad = 3.0;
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

/* Draw one line split into: revealed before the highlight, the highlighted
 * pill + its text, revealed after it, then the not-yet-sung remainder.
 *
 * Every boundary is clamped to this line, so a line that sits entirely in the
 * not-yet-sung part of the song is drawn fully dimmed and never repeats bytes
 * from an earlier line. */
static void draw_line(cairo_t *cr, PangoLayout *layout, const char *text,
                      LyricSpan line, size_t revealed_end,
                      LyricSpan highlight, bool has_highlight, double x,
                      double y) {
  if (line.end_byte <= line.start_byte) {
    return;
  }
  const size_t line_end = line.end_byte;

  /* The part of this line that has been sung. */
  size_t rev_end = revealed_end;
  if (rev_end > line_end) {
    rev_end = line_end;
  }
  if (rev_end < line.start_byte) {
    rev_end = line.start_byte;
  }

  /* The highlight, if it falls on this line. */
  bool hl_here = has_highlight && highlight.start_byte >= line.start_byte &&
                 highlight.start_byte < line_end;
  size_t hl_start = hl_here ? highlight.start_byte : 0;
  size_t hl_end = hl_here ? highlight.end_byte : 0;
  if (hl_end > line_end) {
    hl_end = line_end;
  }
  /* A highlight that is not fully revealed yet would show unsung letters. */
  if (hl_start < line.start_byte || hl_end <= hl_start || hl_start > rev_end) {
    hl_here = false;
  }

  double cursor = x;

  /* Revealed letters before the highlight. */
  const size_t before_end = hl_here ? hl_start : rev_end;
  show_text(cr, layout, text, line.start_byte, before_end, PALETTE.revealed,
            cursor, y);
  cursor += layout_text(layout, text, line.start_byte, before_end);

  if (hl_here) {
    const double pill_w = draw_pill(cr, layout, text, hl_start, hl_end,
                                    cursor, y);
    /* The pill spans the text plus its padding; the text starts at cursor. */
    cairo_set_source_rgb(cr, PALETTE.highlight_text[0],
                         PALETTE.highlight_text[1], PALETTE.highlight_text[2]);
    cairo_move_to(cr, cursor, y);
    pango_cairo_show_layout(cr, layout);
    cursor += pill_w;

    /* Revealed letters after the highlight. */
    show_text(cr, layout, text, hl_end, rev_end, PALETTE.revealed, cursor, y);
    cursor += layout_text(layout, text, hl_end, rev_end);
  }

  /* Everything from here to the end of the line is still unsung. */
  show_text(cr, layout, text, rev_end, line_end, PALETTE.pending, cursor, y);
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

  for (size_t i = 0; i < self->view.line_count; i++) {
    /* Centre each line horizontally using its full (revealed + pending)
     * width, so text does not jump sideways as letters appear. */
    const LyricSpan line = self->view.lines[i];
    double line_x = margin;
    if (line.end_byte > line.start_byte) {
      const double line_w = layout_text(layout, self->utf8, line.start_byte,
                                        line.end_byte);
      const double avail = (double)width - margin * 2.0;
      if (line_w < avail) {
        line_x = margin + (avail - line_w) * 0.5;
      }
    }
    draw_line(cr, layout, self->utf8, line, self->view.revealed.end_byte,
              self->view.highlight, self->view.highlight_index != (size_t)-1,
              line_x, y);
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
