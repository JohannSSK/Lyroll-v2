#include <gtk/gtk.h>

#include "ui/app.h"

#define APP_ID "org.lyroll.Lyroll"

static App *g_app = NULL;
/* `lyroll --settings` opens on the settings page, which is handy from a fresh
 * install when the defaults are all there is to look at. */
static int g_open_settings = 0;

static void on_activate(GtkApplication *app, gpointer user_data) {
  (void)user_data;
  if (g_app != NULL) {
    /* Clicking the running icon again raises the existing window. */
    gtk_window_present(app_window(g_app));
    return;
  }
  g_app = app_new(app);
  if (g_open_settings) {
    g_action_group_activate_action(G_ACTION_GROUP(app), "settings", NULL);
  }
}

static void on_shutdown(GtkApplication *app, gpointer user_data) {
  (void)app;
  (void)user_data;
  app_free(g_app);
  g_app = NULL;
}

static int on_handle_options(GApplication *app, GVariantDict *options,
                             gpointer user_data) {
  (void)app;
  (void)user_data;
  gboolean show_settings = FALSE;
  if (g_variant_dict_lookup(options, "settings", "b", &show_settings)) {
    g_open_settings = show_settings ? 1 : 0;
  }
  /* Let the default processing show the window. */
  return -1;
}

int main(int argc, char **argv) {
  GtkApplication *application =
      gtk_application_new(APP_ID, G_APPLICATION_NON_UNIQUE);
  g_application_add_main_option(G_APPLICATION(application), "settings", 's',
                                G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE,
                                "Open on the settings page", NULL);
  g_signal_connect(application, "activate", G_CALLBACK(on_activate), NULL);
  g_signal_connect(application, "handle-local-options",
                   G_CALLBACK(on_handle_options), NULL);
  g_signal_connect(application, "shutdown", G_CALLBACK(on_shutdown), NULL);
  const int status = g_application_run(G_APPLICATION(application), argc, argv);
  g_object_unref(application);
  return status;
}
