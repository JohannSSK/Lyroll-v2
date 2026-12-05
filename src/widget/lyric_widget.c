#include "widget/lyric_widget.h"

#include "ui/lyric_render.h"

/* Build-time detect of the layer-shell library. It is not required: without
 * it the widget is a plain always-on-top window. see meson.build. */
#if LYROLL_HAVE_LAYER_SHELL
#include <gtk4-layer-shell.h>
#endif

struct LyricWidget {
  GtkApplication *app; /* borrowed */
  /* Owned. GtkWindow is a GtkWidget and starts with its floating reference
   * sunk, but it is NOT owned by us until we add a ref: closing the window
   * would then finalise it and leave this pointer dangling. We hold one ref
   * for the life of the LyricWidget and drop it in lyric_widget_free(). */
  GtkWindow *window;
  LyricRender *render;
  Audio *audio; /* borrowed; NULL stops following */
  guint tick_id;
  double font_size;
  size_t max_lines;
};

#define FOLLOW_TICK_MS 33

static void position_surface(LyricWidget *self) {
#if LYROLL_HAVE_LAYER_SHELL
  if (gtk4_layer_shell_is_supported()) {
    gtk4_layer_shell_init_for_window(GTK_WINDOW(self->window));
    gtk_layer_set_layer(GTK_WINDOW(self->window),
                        GTK_LAYER_SHELL_LAYER_OVERLAY);
    /* Display-only: never takes input or keyboard focus. */
    gtk_layer_set_keyboard_mode(GTK_WINDOW(self->window),
                                GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_anchor(GTK_WINDOW(self->window),
                         GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_margin(GTK_WINDOW(self->window), GTK_LAYER_SHELL_EDGE_BOTTOM,
                         80);
    gtk_window_set_default_size(GTK_WINDOW(self->window), 1100, 200);
    return;
  }
#endif
  /* Fallback: a frameless, always-on-top window that still never wants
   * focus. On a compositor without layer-shell this is the closest quiet
   * "widget" a normal window can be. */
  gtk_window_set_decorated(GTK_WINDOW(self->window), FALSE);
  gtk_window_set_default_size(GTK_WINDOW(self->window), 1100, 200);
}

static gboolean on_tick(gpointer user_data) {
  LyricWidget *self = user_data;
  if (self->audio == NULL) {
    return G_SOURCE_CONTINUE;
  }
  /* The tick only refreshes song time; the buffer is pushed by the owner. */
  lyric_render_set_song_time(self->render, audio_song_ms(self->audio));
  return G_SOURCE_CONTINUE;
}

LyricWidget *lyric_widget_new(GtkApplication *app) {
  g_return_val_if_fail(GTK_IS_APPLICATION(app), NULL);
  LyricWidget *self = g_new0(LyricWidget, 1);
  self->app = app;
  self->font_size = 40.0;
  self->max_lines = 2;

  self->render = lyric_render_new();
  LyricViewParams params = lyric_view_default_params();
  params.max_lines = self->max_lines;
  lyric_render_set_params(self->render, &params);
  lyric_render_set_font_size(self->render, self->font_size);
  lyric_render_set_empty_text(self->render, "No song playing");

  self->window = GTK_WINDOW(gtk_application_window_new(app));
  /* A display surface is closed far more often than the app is; closing it
   * must hide it, not destroy it, or every later show would touch a dead
   * window. hide-on-close does exactly that and keeps the widget alive. */
  gtk_window_set_hide_on_close(self->window, TRUE);
  /* Own it explicitly so the pointer stays valid if the window is destroyed
   * by other means (compositor, gtk_window_destroy elsewhere). */
  g_object_ref_sink(self->window);
  gtk_window_set_title(GTK_WINDOW(self->window), "Lyroll lyrics");
  gtk_window_set_child(GTK_WINDOW(self->window),
                       lyric_render_widget(self->render));
  /* Display-only: the surface never takes keyboard focus. */
  gtk_widget_set_focusable(GTK_WIDGET(self->window), FALSE);
  position_surface(self);

  return self;
}

void lyric_widget_free(LyricWidget *self) {
  if (self == NULL) {
    return;
  }
  if (self->tick_id != 0) {
    g_source_remove(self->tick_id);
    self->tick_id = 0;
  }
  if (self->window != NULL) {
    /* Remove it from the application's window list, then release our ref.
     * gtk_window_destroy() is the supported way to do the first half. */
    gtk_window_destroy(self->window);
    g_clear_object(&self->window);
  }
  lyric_render_free(self->render);
  g_free(self);
}

bool lyric_widget_has_layer_shell(void) {
#if LYROLL_HAVE_LAYER_SHELL
  return true;
#else
  return false;
#endif
}

void lyric_widget_set_buffer(LyricWidget *self, const LyricBuffer *lb) {
  g_return_if_fail(self != NULL);
  if (lb == NULL) {
    return;
  }
  lyric_render_set_buffer(self->render, lb);
}

void lyric_widget_follow(LyricWidget *self, Audio *audio) {
  g_return_if_fail(self != NULL);
  self->audio = audio;
  if (audio != NULL && self->tick_id == 0) {
    self->tick_id = g_timeout_add(FOLLOW_TICK_MS, on_tick, self);
  } else if (audio == NULL && self->tick_id != 0) {
    g_source_remove(self->tick_id);
    self->tick_id = 0;
  }
}

/* The window can be gone (app shutting down, compositor closing the surface)
 * while the widget object is still referenced. Every entry point checks. */
static bool have_window(const LyricWidget *self) {
  return self != NULL && self->window != NULL && GTK_IS_WINDOW(self->window);
}

void lyric_widget_show(LyricWidget *self) {
  if (!have_window(self)) {
    return;
  }
  gtk_window_present(self->window);
}

void lyric_widget_hide(LyricWidget *self) {
  if (!have_window(self)) {
    return;
  }
  gtk_widget_set_visible(GTK_WIDGET(self->window), FALSE);
}

void lyric_widget_toggle(LyricWidget *self) {
  if (!have_window(self)) {
    return;
  }
  if (lyric_widget_is_visible(self)) {
    lyric_widget_hide(self);
  } else {
    lyric_widget_show(self);
  }
}

bool lyric_widget_is_visible(const LyricWidget *self) {
  if (!have_window(self)) {
    return false;
  }
  /* Ask the window, not the flag: the user can close the surface directly,
   * and a stale flag would then make the next toggle hide an already-hidden
   * window instead of bringing it back. */
  return gtk_widget_get_visible(GTK_WIDGET(self->window));
}

void lyric_widget_set_font_size(LyricWidget *self, double points) {
  g_return_if_fail(self != NULL);
  self->font_size = points;
  lyric_render_set_font_size(self->render, points);
}

void lyric_widget_set_max_lines(LyricWidget *self, size_t lines) {
  g_return_if_fail(self != NULL);
  self->max_lines = lines;
  LyricViewParams params = lyric_view_default_params();
  params.max_lines = lines;
  lyric_render_set_params(self->render, &params);
}
