#pragma once

#include <gtk/gtk.h>

#include "ui/editor.h"

/* The main window: song list on the left, editor on the right.
 *
 * Everything the user does while authoring happens here; the optional widget
 * (widget/) is display-only. See docs/decisions.md. */

typedef struct App App;

/* Build the main window and everything it owns. Call this from the
 * GtkApplication::activate handler: it creates application windows, which GTK
 * requires to happen after GtkApplication::startup. */
App *app_new(GtkApplication *gtk_app);
void app_free(App *app);

/* The window that was passed to gtk_application_add_window(). Re-presenting
 * it (clicking the running icon again) is handled by GTK. */
GtkWindow *app_window(App *app);

/* Re-read the song list from the database. */
void app_refresh_library(App *app);

/* The editor pane. Exposed for tests and for the widget, which mirrors it. */
Editor *app_editor(App *app);

/* Open one song in the editor and start showing its letters. */
void app_open_song(App *app, const char *song_id);

