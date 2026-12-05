#pragma once

#include <gtk/gtk.h>

#include "render/lyric_view.h"
#include "util/types.h"

/* Draws the lyric text: revealed letters in the foreground colour, the
 * current letter/word highlighted, unrevealed letters dimmed.
 *
 * The widget owns no lyric data. The player pushes a snapshot with
 * lyric_render_set_text() and the song time with lyric_render_set_time(); the
 * widget rebuilds the LyricView itself so that memory management stays in one
 * place. It is used identically by the main window and the display widget. */

typedef struct LyricRender LyricRender;

LyricRender *lyric_render_new(void);
void lyric_render_free(LyricRender *render);
GtkWidget *lyric_render_widget(LyricRender *render);

/* Replace the lyrics. `lb` is copied; the widget never touches the player's
 * buffer. An empty buffer shows `empty_text`. */
void lyric_render_set_buffer(LyricRender *render, const LyricBuffer *lb);
void lyric_render_set_empty_text(LyricRender *render, const char *text);

/* Current song time drives how much text is visible. */
void lyric_render_set_song_time(LyricRender *render, LyrollTimeMs t_ms);
LyrollTimeMs lyric_render_song_time(const LyricRender *render);

void lyric_render_set_params(LyricRender *render, const LyricViewParams *p);

/* Text size in points (0 keeps the CSS default). */
void lyric_render_set_font_size(LyricRender *render, double points);

/* Draw the current letter (authoring) or the current word (replay). */
void lyric_render_set_granularity(LyricRender *render,
                                  LyrollGranularity granularity);

/* The most recent layout, for tests and for the widget to mirror. NULL-free:
 * returns the internal view; do not free it. */
const LyricView *lyric_render_view(const LyricRender *render);
