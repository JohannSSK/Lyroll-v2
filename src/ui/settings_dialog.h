#pragma once

#include <gtk/gtk.h>

#include "settings/settings.h"

/* The settings page: a modal dialog with one section per area of the app.
 *
 * It owns no state beyond its widgets. The caller passes the current values
 * and gets back the edited ones; applying and persisting them is the App's
 * job, so the dialog can be tested and reused without a database. */

typedef struct SettingsDialog SettingsDialog;

/* Called on "Apply" with the edited values. The dialog does not close itself
 * in response, so the callback can reject the values (see
 * settings_dialog_set_error). */
typedef void (*SettingsApplyFn)(void *user_data, const LyrollSettings *values);

SettingsDialog *settings_dialog_new(GtkWindow *parent,
                                    const LyrollSettings *current);
void settings_dialog_free(SettingsDialog *dialog);

GtkWidget *settings_dialog_widget(SettingsDialog *dialog);

void settings_dialog_set_apply_callback(SettingsDialog *dialog,
                                        SettingsApplyFn fn, void *user_data);

void settings_dialog_present(SettingsDialog *dialog);

/* Reset every control to `values`, discarding earlier edits. Called on each
 * open so a cancelled edit does not leak into the next one. */
void settings_dialog_set_values(SettingsDialog *dialog,
                                const LyrollSettings *values);

/* Show a message inside the page (a failed save, for instance), or clear it
 * with NULL. */
void settings_dialog_set_error(SettingsDialog *dialog, const char *message);

/* The values currently shown, after clamping to the allowed ranges. */
LyrollSettings settings_dialog_values(const SettingsDialog *dialog);

/* The settings offered for each control, for tests and for the UI to build
 * its ranges from the same places. */
double settings_dialog_rate_steps(double *out, size_t max);
