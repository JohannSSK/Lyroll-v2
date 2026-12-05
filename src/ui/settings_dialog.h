#pragma once

#include <gtk/gtk.h>

#include "settings/settings.h"

/* The settings page: one scrollable page with a section per area of the app.
 *
 * It owns no state beyond its widgets. The caller passes the current values
 * and gets back the edited ones; applying and persisting them is the App's
 * job, so the page can be tested and reused without a database.
 *
 * The page is shown in the main window (see App), not as a modal dialog, so it
 * can be read and edited alongside the lyrics it affects. "settings_dialog_"
 * naming is kept so existing callers and tests keep working. */

typedef struct SettingsDialog SettingsDialog;

/* Called on "Apply" with the edited values. The dialog does not close itself
 * in response, so the callback can reject the values (see
 * settings_dialog_set_error). */
typedef void (*SettingsApplyFn)(void *user_data, const LyrollSettings *values);
/* Cancel takes no values: the caller just leaves the page. */
typedef void (*SettingsCancelFn)(void *user_data);

/* Builds the settings page. It owns no window of its own: take
 * settings_dialog_body() and put it in the main window, where the page can use
 * the full width and height of the window. */
SettingsDialog *settings_dialog_new(const LyrollSettings *current);

void settings_dialog_free(SettingsDialog *dialog);

/* The page's scrollable body alone, for embedding in the main window. The
 * caller owns nothing: the widget stays owned by the page. */
GtkWidget *settings_dialog_body(SettingsDialog *dialog);

/* Put every control back to the defaults shown in the page. Does not apply
 * them; the caller decides when to commit. */
void settings_dialog_reset_defaults(SettingsDialog *dialog);

/* Progress of a settings read-out, for tests: how many controls the page
 * built. Grows when sections are added, so a missing section is caught. */
size_t settings_dialog_control_count(const SettingsDialog *dialog);

/* How many choices the highlight drop-down offers. It must match
 * SETTINGS_GRANULARITY_COUNT: a list built by hand once read past its end and
 * crashed in g_strdup inside GTK. */
size_t settings_dialog_granularity_count(const SettingsDialog *dialog);

void settings_dialog_set_apply_callback(SettingsDialog *dialog,
                                        SettingsApplyFn fn, void *user_data);

/* Called when Cancel is pressed. Without one the page closes its own window
 * (the standalone dialog); the embedded page uses it to go back. */
void settings_dialog_set_cancel_callback(SettingsDialog *dialog,
                                         SettingsCancelFn fn, void *user_data);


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
