#include <gtk/gtk.h>

#include "ui/app.h"

#define APP_ID "org.lyroll.Lyroll"

static App *g_app = NULL;

static void on_activate(GtkApplication *app, gpointer user_data) {
  (void)user_data;
  if (g_app != NULL) {
    /* Clicking the running icon again raises the existing window. */
    gtk_window_present(app_window(g_app));
    return;
  }
  g_app = app_new(app);
}

static void on_shutdown(GtkApplication *app, gpointer user_data) {
  (void)app;
  (void)user_data;
  app_free(g_app);
  g_app = NULL;
}

int main(int argc, char **argv) {
  GtkApplication *application =
      gtk_application_new(APP_ID, G_APPLICATION_DEFAULT_FLAGS);
  g_signal_connect(application, "activate", G_CALLBACK(on_activate), NULL);
  g_signal_connect(application, "shutdown", G_CALLBACK(on_shutdown), NULL);
  const int status = g_application_run(G_APPLICATION(application), argc, argv);
  g_object_unref(application);
  return status;
}
