#pragma once

#include <gtk/gtk.h>

#include "settings/settings.h"

/* The Settings window: its own window, opened from the header bar or with
 * Ctrl+comma. Every control applies immediately. The window keeps its own
 * copy of the settings and reports each change through a callback, so the
 * App decides how to apply and save them. */

typedef struct SettingsWindow SettingsWindow;

typedef void (*SettingsChangedFn)(const AppSettings *settings, void *user_data);

/* Creates the window, hidden, transient for parent. It is deliberately not
 * added to the GtkApplication: a hide-on-close window there would keep the
 * process alive after the main window closes. The owner must call
 * settings_window_free() before the application shuts down. */
SettingsWindow *settings_window_new(GtkWindow *parent,
                                    const AppSettings *initial,
                                    SettingsChangedFn on_changed,
                                    void *user_data);
void settings_window_show(SettingsWindow *self);
void settings_window_free(SettingsWindow *self); /* destroys the window */
