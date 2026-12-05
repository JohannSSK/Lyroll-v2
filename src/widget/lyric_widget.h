#pragma once

#include <gtk/gtk.h>

#include "audio/audio.h"
#include "core/lyric_buffer.h"
#include "render/lyric_view.h"

/* The display-only lyric surface (docs/decisions.md "Widget").
 *
 * It never takes input or keyboard focus and never owns a player: the caller
 * pushes the same LyricBuffer and asks it to follow the Audio's clock. When
 * gtk4-layer-shell is available and the session is a Wayland compositor that
 * supports layer-shell, the surface is placed on the overlay layer anchored to
 * the bottom of the current output. Everywhere else (X11, Broadway, GNOME
 * Mutter) it degrades to an undecorated, always-on-top, skip-taskbar window —
 * the same display-only behaviour without the layer-shell placement. */

typedef struct LyricWidget LyricWidget;

LyricWidget *lyric_widget_new(GtkApplication *app);
void lyric_widget_free(LyricWidget *widget);

/* True when built with libgtk4-layer-shell support. Placement can still fall
 * back at run time, so this is a build feature, not a placement promise. */
bool lyric_widget_has_layer_shell(void);

/* Replace the lyrics and start following the player's clock (NULL stops the
 * follow but keeps the last text). */
void lyric_widget_set_buffer(LyricWidget *widget, const LyricBuffer *lb);
void lyric_widget_follow(LyricWidget *widget, Audio *audio);

void lyric_widget_show(LyricWidget *widget);
void lyric_widget_hide(LyricWidget *widget);
void lyric_widget_toggle(LyricWidget *widget);
bool lyric_widget_is_visible(const LyricWidget *widget);

/* Font size in points for the big display text. */
void lyric_widget_set_font_size(LyricWidget *widget, double points);

/* How many lines the surface shows. */
void lyric_widget_set_max_lines(LyricWidget *widget, size_t lines);
