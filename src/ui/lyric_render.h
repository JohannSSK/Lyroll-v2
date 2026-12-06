#pragma once

#include <gtk/gtk.h>

#include "render/lyric_view.h"
#include "util/types.h"

/* Draws the lyric text: revealed letters in the foreground colour, the
 * current letter/word highlighted, unrevealed letters dimmed in the editor and
 * hidden in progressive view mode.
 *
 * The renderer owns a copy of lyric data. The Editor supplies that snapshot,
 * current time and track state; fullscreen adds a restrained progress HUD and
 * fits the lyric type to the available canvas. */

typedef struct LyricRender LyricRender;

LyricRender *lyric_render_new(void);
void lyric_render_free(LyricRender *render);
GtkWidget *lyric_render_widget(LyricRender *render);

/* Replace the lyrics. `lb` is copied; the renderer never touches the
 * Editor's buffer. An empty buffer shows `empty_text`. */
void lyric_render_set_buffer(LyricRender *render, const LyricBuffer *lb);
void lyric_render_set_empty_text(LyricRender *render, const char *text);

/* Current song time drives how much text is visible. */
void lyric_render_set_song_time(LyricRender *render, LyrollTimeMs t_ms);
LyrollTimeMs lyric_render_song_time(const LyricRender *render);

/* Fullscreen context for the immersive stage. `title` is copied. */
void lyric_render_set_fullscreen(LyricRender *render, bool fullscreen);
void lyric_render_set_track_info(LyricRender *render, const char *title,
                                 LyrollTimeMs duration_ms, bool playing);

void lyric_render_set_params(LyricRender *render, const LyricViewParams *p);

/* Text size in points (0 keeps the CSS default). */
void lyric_render_set_font_size(LyricRender *render, double points);

/* Writing view: draw only what has been written, as if the text were being
 * written on screen. The .lrc is not shown underneath, there is no caret and
 * nothing is highlighted. Used by the fullscreen viewer for a CoRoll take. */
void lyric_render_set_writing(LyricRender *render, bool writing);
bool lyric_render_get_writing(const LyricRender *render);

/* Draw the current letter (authoring) or the current word (replay). */
void lyric_render_set_granularity(LyricRender *render,
                                  LyrollGranularity granularity);

/* The most recent layout, for tests and inspection. Returns the internal
 * view; do not free it. */
const LyricView *lyric_render_view(const LyricRender *render);

