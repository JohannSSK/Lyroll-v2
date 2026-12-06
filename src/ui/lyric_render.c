#include "ui/lyric_render.h"

#include <stdlib.h>
#include <string.h>

#define HIGHLIGHT_PAD_PX 3.0
#define FULLSCREEN_TOP_GUTTER 88.0
#define FULLSCREEN_BOTTOM_GUTTER 92.0
#define FULLSCREEN_MIN_FONT_PT 8.0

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
  LyrollTimeMs duration_ms;
  double font_size; /* points; <= 0 keeps the default */
  bool fullscreen;
  bool playing;
  char *track_title;
  /* Writing view: only the typed text is drawn, as if it were being written.
   * No ghost text, no caret, no highlight. */
  bool writing;
  PangoFontDescription *font;
  PangoFontDescription *hud_font;
  PangoFontDescription *hud_title_font;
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

static double fullscreen_margin(int width) {
  double margin = (double)width * 0.055;
  if (margin < 24.0) {
    margin = 24.0;
  }
  if (margin > 96.0) {
    margin = 96.0;
  }
  return margin;
}

/* Keep lyric space proportional on compact displays instead of reserving the
 * full desktop HUD gutters when the fullscreen canvas is short. */
static double fullscreen_top_gutter(int height) {
  double gutter = (double)height * 0.22;
  if (gutter < 28.0) {
    gutter = 28.0;
  } else if (gutter > FULLSCREEN_TOP_GUTTER) {
    gutter = FULLSCREEN_TOP_GUTTER;
  }
  return gutter;
}

static double fullscreen_bottom_gutter(int height) {
  const bool compact_hud = height >= 150;
  const double minimum = compact_hud ? 40.0 : 16.0;
  const double maximum = compact_hud ? FULLSCREEN_BOTTOM_GUTTER : 40.0;
  double gutter = (double)height * 0.23;
  if (gutter < minimum) {
    gutter = minimum;
  } else if (gutter > maximum) {
    gutter = maximum;
  }
  return gutter;
}

static size_t fullscreen_active_line(const LyricRender *self) {
  if (self->view.line_count == 0) {
    return 0;
  }
  const size_t absolute_line =
      lyric_view_line_of_char(&self->buffer, self->view.revealed_chars);
  size_t local_line = absolute_line > self->view.first_line
                          ? absolute_line - self->view.first_line
                          : 0;
  if (local_line >= self->view.line_count) {
    local_line = self->view.line_count - 1;
  }
  return local_line;
}

static size_t fullscreen_line_capacity(PangoLayout *layout,
                                      PangoFontDescription *font,
                                      double content_height) {
  PangoFontDescription *minimum = pango_font_description_copy(font);
  pango_font_description_set_absolute_size(
      minimum, FULLSCREEN_MIN_FONT_PT * PANGO_SCALE);
  pango_layout_set_font_description(layout, minimum);
  pango_layout_set_text(layout, "Ag", -1);
  PangoRectangle probe;
  pango_layout_get_pixel_extents(layout, NULL, &probe);
  pango_font_description_free(minimum);

  const double line_height = (double)probe.height * 1.55;
  pango_layout_set_font_description(layout, font);
  if (line_height < 1.0) {
    return 1;
  }
  const size_t capacity = (size_t)(content_height / line_height);
  return capacity > 0 ? capacity : 1;
}

static void draw_background(cairo_t *cr, int width, int height,
                            bool fullscreen) {
  if (!fullscreen) {
    cairo_set_source_rgb(cr, PALETTE.background[0], PALETTE.background[1],
                         PALETTE.background[2]);
    cairo_paint(cr);
    return;
  }

  cairo_pattern_t *base = cairo_pattern_create_linear(0.0, 0.0, 0.0,
                                                       (double)height);
  cairo_pattern_add_color_stop_rgb(base, 0.0, 0.025, 0.032, 0.055);
  cairo_pattern_add_color_stop_rgb(base, 0.52, 0.055, 0.067, 0.108);
  cairo_pattern_add_color_stop_rgb(base, 1.0, 0.018, 0.025, 0.045);
  cairo_set_source(cr, base);
  cairo_paint(cr);
  cairo_pattern_destroy(base);

  const double cx = (double)width * 0.5;
  const double cy = (double)height * 0.43;
  double radius = (double)width;
  if ((double)height > radius) {
    radius = (double)height;
  }
  cairo_pattern_t *glow =
      cairo_pattern_create_radial(cx, cy, 0.0, cx, cy, radius * 0.72);
  cairo_pattern_add_color_stop_rgba(glow, 0.0, 0.78, 0.48, 0.22, 0.11);
  cairo_pattern_add_color_stop_rgba(glow, 1.0, 0.78, 0.48, 0.22, 0.0);
  cairo_set_source(cr, glow);
  cairo_paint(cr);
  cairo_pattern_destroy(glow);
}

static void draw_hud_text(cairo_t *cr, PangoLayout *layout,
                          PangoFontDescription *font, const char *text,
                          double x, double y, double width,
                          PangoAlignment alignment, const double color[3],
                          double alpha) {
  pango_layout_set_font_description(layout, font);
  pango_layout_set_width(layout, (int)(width * PANGO_SCALE));
  pango_layout_set_height(layout, -1);
  pango_layout_set_single_paragraph_mode(layout, TRUE);
  pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
  pango_layout_set_alignment(layout, alignment);
  pango_layout_set_text(layout, text != NULL ? text : "", -1);
  cairo_set_source_rgba(cr, color[0], color[1], color[2], alpha);
  cairo_move_to(cr, x, y);
  pango_cairo_show_layout(cr, layout);
}

static char *format_time(LyrollTimeMs time_ms) {
  if (time_ms < 0) {
    return g_strdup("--:--");
  }
  const long long total_seconds = (long long)(time_ms / 1000);
  return g_strdup_printf("%lld:%02lld", total_seconds / 60,
                         total_seconds % 60);
}

static void draw_fullscreen_hud(LyricRender *self, cairo_t *cr,
                                PangoLayout *layout, int width, int height,
                                double margin) {
  static const double WHITE[3] = {0.93, 0.94, 0.97};
  static const double SOFT[3] = {0.66, 0.70, 0.78};
  static const double ACCENT[3] = {0.98, 0.74, 0.30};

  const bool full_hud = height > 300;
  const bool show_footer = height >= 150;
  const double top_y = full_hud ? 28.0 : (height >= 100 ? 8.0 : 3.0);
  const double footer_y = full_hud ? (double)height - 39.0
                                   : (double)height - 34.0;
  const double right_slot = width >= 560 ? 112.0 : 100.0;
  const double title_x = margin + 92.0;
  double title_width = (double)width - title_x - margin - right_slot;
  if (title_width < 0.0) {
    title_width = 0.0;
  }

  draw_hud_text(cr, layout, self->hud_title_font, "LYROLL", margin, top_y,
                76.0, PANGO_ALIGN_LEFT, ACCENT, 0.95);
  draw_hud_text(cr, layout, self->hud_title_font,
                self->track_title != NULL ? self->track_title : "",
                title_x, top_y, title_width, PANGO_ALIGN_CENTER, WHITE, 0.88);

  const char *transport = self->playing ? "PLAYING" : "PAUSED";
  const double status_x = (double)width - margin - 78.0;
  cairo_set_source_rgba(cr, ACCENT[0], ACCENT[1], ACCENT[2],
                        self->playing ? 0.95 : 0.42);
  cairo_arc(cr, status_x - 11.0, top_y + 7.0, 3.0, 0.0, 6.283185307179586);
  cairo_fill(cr);
  draw_hud_text(cr, layout, self->hud_font, transport, status_x, top_y,
                78.0, PANGO_ALIGN_RIGHT, SOFT, 0.9);

  const double bar_x = margin;
  const double bar_width = (double)width - margin * 2.0;
  const double bar_y = full_hud ? (double)height - 62.0
                                : (double)height - (show_footer ? 9.0 : 6.0);
  double progress = 0.0;
  if (self->duration_ms > 0) {
    progress = (double)self->t_ms / (double)self->duration_ms;
    if (progress < 0.0) {
      progress = 0.0;
    } else if (progress > 1.0) {
      progress = 1.0;
    }
  }
  cairo_set_line_width(cr, 2.0);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_source_rgba(cr, WHITE[0], WHITE[1], WHITE[2], 0.13);
  cairo_move_to(cr, bar_x, bar_y);
  cairo_line_to(cr, bar_x + bar_width, bar_y);
  cairo_stroke(cr);
  if (self->duration_ms > 0) {
    cairo_set_source_rgba(cr, ACCENT[0], ACCENT[1], ACCENT[2], 0.92);
    cairo_move_to(cr, bar_x, bar_y);
    cairo_line_to(cr, bar_x + bar_width * progress, bar_y);
    cairo_stroke(cr);
    cairo_arc(cr, bar_x + bar_width * progress, bar_y, 3.2, 0.0,
              6.283185307179586);
    cairo_fill(cr);
  }

  if (show_footer) {
    char *current = format_time(self->t_ms);
    char *total = self->duration_ms > 0 ? format_time(self->duration_ms)
                                        : g_strdup("--:--");
    char *clock = g_strdup_printf("%s  /  %s", current, total);
    draw_hud_text(cr, layout, self->hud_font, clock, margin, footer_y, 125.0,
                  PANGO_ALIGN_LEFT, SOFT, 0.86);
    g_free(clock);
    g_free(total);
    g_free(current);

    if (full_hud && width >= 700 && self->view.total_lines > 0) {
      size_t current_line =
          lyric_view_line_of_char(&self->buffer, self->view.revealed_chars);
      if (current_line >= self->view.total_lines) {
        current_line = self->view.total_lines - 1;
      }
      char *line = g_strdup_printf("LINE %02zu / %02zu", current_line + 1,
                                   self->view.total_lines);
      draw_hud_text(cr, layout, self->hud_font, line,
                    ((double)width - 120.0) * 0.5, footer_y, 120.0,
                    PANGO_ALIGN_CENTER, SOFT, 0.68);
      g_free(line);
    }

    const char *hint = width >= 700
                           ? "ESC  EXIT  ·  CTRL+SPACE  PLAY / PAUSE"
                           : "ESC  EXIT";
    const double hint_width = width >= 700 ? 230.0 : 80.0;
    draw_hud_text(cr, layout, self->hud_font, hint,
                  (double)width - margin - hint_width, footer_y, hint_width,
                  PANGO_ALIGN_RIGHT, SOFT, 0.72);
  }

  pango_layout_set_font_description(layout, self->font);
  pango_layout_set_width(layout, -1);
  pango_layout_set_height(layout, 0);
  pango_layout_set_single_paragraph_mode(layout, FALSE);
  pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_NONE);
  pango_layout_set_alignment(layout, PANGO_ALIGN_LEFT);
  pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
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

static PangoFontDescription *fullscreen_fit_font(
    LyricRender *self, PangoLayout *layout, int width, double margin,
    double content_height, size_t first_line, size_t line_count) {
  PangoFontDescription *fit = pango_font_description_copy(self->font);
  pango_layout_set_font_description(layout, fit);
  pango_layout_set_width(layout, -1);

  double widest = 0.0;
  for (size_t i = first_line; i < first_line + line_count; i++) {
    const LyricSpan line = self->view.lines[i];
    const double line_width =
        layout_text(layout, self->utf8, line.start_byte, line.end_byte);
    if (line_width > widest) {
      widest = line_width;
    }
  }

  pango_layout_set_text(layout, "Ag", -1);
  PangoRectangle probe;
  pango_layout_get_pixel_extents(layout, NULL, &probe);
  const double line_height = (double)probe.height * 1.55;
  const double available_width = (double)width - margin * 2.0;
  double scale = 1.0;
  if (widest > available_width && widest > 0.0) {
    scale = available_width / widest;
  }
  const double block_height = line_height * (double)line_count;
  if (block_height > content_height && block_height > 0.0) {
    const double vertical_scale = content_height / block_height;
    if (vertical_scale < scale) {
      scale = vertical_scale;
    }
  }
  if (scale < 0.0) {
    scale = 0.0;
  } else if (scale > 1.0) {
    scale = 1.0;
  }

  double points = (double)pango_font_description_get_size(self->font) /
                  (double)PANGO_SCALE * scale;
  if (points < FULLSCREEN_MIN_FONT_PT) {
    points = FULLSCREEN_MIN_FONT_PT;
  }
  pango_font_description_set_absolute_size(fit, points * PANGO_SCALE);
  return fit;
}

static void draw_fullscreen_empty(LyricRender *self, cairo_t *cr,
                                  PangoLayout *layout, int width, int height,
                                  double margin) {
  PangoFontDescription *empty_font =
      pango_font_description_copy(self->hud_title_font);
  pango_font_description_set_absolute_size(empty_font, 22.0 * PANGO_SCALE);
  pango_font_description_set_weight(empty_font, PANGO_WEIGHT_MEDIUM);

  const double center_y = (double)height * 0.48;
  static const double WHITE[3] = {0.93, 0.94, 0.97};
  static const double SOFT[3] = {0.66, 0.70, 0.78};
  draw_hud_text(cr, layout, empty_font,
                self->empty_text != NULL ? self->empty_text
                                         : "No lyrics yet.",
                margin, center_y - 24.0, (double)width - margin * 2.0,
                PANGO_ALIGN_CENTER, WHITE, 0.92);
  draw_hud_text(cr, layout, self->hud_font, "ESC  RETURN TO EDITOR",
                margin, center_y + 18.0, (double)width - margin * 2.0,
                PANGO_ALIGN_CENTER, SOFT, 0.74);
  pango_font_description_free(empty_font);

  pango_layout_set_font_description(layout, self->font);
  pango_layout_set_width(layout, -1);
  pango_layout_set_height(layout, 0);
  pango_layout_set_single_paragraph_mode(layout, FALSE);
  pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_NONE);
  pango_layout_set_alignment(layout, PANGO_ALIGN_LEFT);
  pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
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
 * left to type. Fullscreen is for watching the words be written, one line at
 * a time: only the line being typed is drawn, centred on the screen. Earlier
 * lines are not shown, and a half-typed line simply ends where the finger
 * stopped. An empty line (just after Enter) draws nothing. */
static void draw_writing(cairo_t *cr, PangoLayout *layout,
                         const LyricBuffer *lb, const char *utf8, size_t typed,
                         double line_h, int width, double center_y) {
  if (typed == 0) {
    return;
  }
  /* Find where the current line starts: just after the last Enter typed. */
  size_t line_start = 0;
  size_t byte = 0;
  for (size_t i = 0; i < typed; i++) {
    const size_t next = lyric_view_bytes_for_chars(utf8 + byte, 1);
    if (lb->items[i].codepoint == '\n') {
      line_start = byte + next;
    }
    byte += next;
  }
  const size_t line_end = byte;
  if (line_end <= line_start) {
    return;
  }
  const double line_w = layout_text(layout, utf8, line_start, line_end);
  double x = 0.0;
  if (line_w < (double)width) {
    x = ((double)width - line_w) * 0.5;
  }
  const double y = center_y - line_h * 0.5;
  show_text(cr, layout, utf8, line_start, line_end, PALETTE.revealed, x, y);
}

static void on_draw(GtkDrawingArea *area, cairo_t *cr, int width, int height,
                    gpointer user_data) {
  (void)area;
  LyricRender *self = user_data;

  draw_background(cr, width, height, self->fullscreen);
  const double margin = self->fullscreen ? fullscreen_margin(width) : 24.0;
  if (self->layout == NULL) {
    self->layout = gtk_widget_create_pango_layout(self->area, NULL);
  }
  PangoLayout *layout = self->layout;
  pango_layout_set_width(layout, -1);
  pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);

  if (self->buffer.len > 0) {
    refresh_view(self);
  }
  if (self->fullscreen) {
    draw_fullscreen_hud(self, cr, layout, width, height, margin);
  }

  if (self->buffer.len == 0) {
    if (self->fullscreen) {
      draw_fullscreen_empty(self, cr, layout, width, height, margin);
    } else {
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
      pango_layout_set_font_description(layout, self->font);
    }
    return;
  }

  if (self->view.lines == NULL || self->view.line_count == 0) {
    return;
  }

  double content_top =
      self->fullscreen ? fullscreen_top_gutter(height) : margin;
  double content_bottom =
      self->fullscreen
          ? (double)height - fullscreen_bottom_gutter(height)
          : (double)height - margin;
  if (content_bottom <= content_top) {
    content_top = (double)height * 0.15;
    content_bottom = (double)height * 0.85;
  }
  double content_height = content_bottom - content_top;
  if (content_height < 1.0) {
    content_height = 1.0;
  }

  size_t first_visible_line = 0;
  size_t visible_line_count = self->view.line_count;
  if (self->fullscreen) {
    const size_t active_line = fullscreen_active_line(self);
    if (self->buffer.coroll && self->writing) {
      first_visible_line = active_line;
      visible_line_count = 1;
    } else {
      /* On a cramped canvas, keep the active line visible while trimming the
       * requested line window to what fits at the minimum font size. */
      const size_t capacity =
          fullscreen_line_capacity(layout, self->font, content_height);
      if (visible_line_count > capacity) {
        visible_line_count = capacity;
        first_visible_line = active_line + 1 > visible_line_count
                                 ? active_line + 1 - visible_line_count
                                 : 0;
        if (first_visible_line + visible_line_count > self->view.line_count) {
          first_visible_line = self->view.line_count - visible_line_count;
        }
      }
    }
  }

  PangoFontDescription *render_font = NULL;
  if (self->fullscreen) {
    render_font = fullscreen_fit_font(
        self, layout, width, margin, content_height, first_visible_line,
        visible_line_count);
    pango_layout_set_font_description(layout, render_font);
  } else {
    pango_layout_set_font_description(layout, self->font);
  }
  pango_layout_set_text(layout, "Ag", -1);
  PangoRectangle probe;
  pango_layout_get_pixel_extents(layout, NULL, &probe);
  const double line_h = (double)probe.height * 1.55;
  const double block_h = line_h * (double)visible_line_count;
  double y = content_top + (content_height - block_h) * 0.5;
  if (y < content_top) {
    y = content_top;
  }
  const double center_y = content_top + content_height * 0.5;

  /* A CoRoll buffer is a typing test: the .lrc text is always on screen as
   * ghost text, and the typed characters are painted over it. Everything is
   * centred on the full line width, so nothing shifts sideways as letters
   * arrive. */
  if (self->buffer.coroll) {
    const size_t typed = self->view.revealed_chars;
    if (self->writing) {
      draw_writing(cr, layout, &self->buffer, self->utf8, typed, line_h,
                   width, center_y);
      if (render_font != NULL) {
        pango_font_description_free(render_font);
      }
      return;
    }
    for (size_t i = first_visible_line;
         i < first_visible_line + visible_line_count; i++) {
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
    if (render_font != NULL) {
      pango_font_description_free(render_font);
    }
    return;
  }

  for (size_t i = first_visible_line;
       i < first_visible_line + visible_line_count; i++) {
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
  if (render_font != NULL) {
    pango_font_description_free(render_font);
  }
}

/* ---- public API ------------------------------------------------------ */

LyricRender *lyric_render_new(void) {
  LyricRender *self = g_new0(LyricRender, 1);
  lb_init(&self->buffer);
  self->params = lyric_view_default_params();
  self->empty_text = g_strdup("No letters yet. Press Play, then type.");
  self->font = make_font(0.0);
  self->hud_font = make_font(9.5);
  self->hud_title_font = make_font(10.5);
  pango_font_description_set_weight(self->hud_title_font,
                                    PANGO_WEIGHT_SEMIBOLD);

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
  g_free(self->track_title);
  g_clear_object(&self->layout);
  if (self->font != NULL) {
    pango_font_description_free(self->font);
  }
  if (self->hud_font != NULL) {
    pango_font_description_free(self->hud_font);
  }
  if (self->hud_title_font != NULL) {
    pango_font_description_free(self->hud_title_font);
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

void lyric_render_set_fullscreen(LyricRender *self, bool fullscreen) {
  g_return_if_fail(self != NULL);
  if (self->fullscreen == fullscreen) {
    return;
  }
  self->fullscreen = fullscreen;
  gtk_widget_queue_draw(self->area);
}

void lyric_render_set_track_info(LyricRender *self, const char *title,
                                 LyrollTimeMs duration_ms, bool playing) {
  g_return_if_fail(self != NULL);
  bool changed = false;
  if (g_strcmp0(self->track_title, title) != 0) {
    g_free(self->track_title);
    self->track_title = g_strdup(title);
    changed = true;
  }
  if (self->duration_ms != duration_ms || self->playing != playing) {
    self->duration_ms = duration_ms;
    self->playing = playing;
    changed = true;
  }
  if (changed) {
    gtk_widget_queue_draw(self->area);
  }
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
