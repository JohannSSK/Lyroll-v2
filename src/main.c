/* SA_RESETHAND, and backtrace() on some libcs, are POSIX/GNU extensions. */
#define _GNU_SOURCE

#include <gtk/gtk.h>

#include <dlfcn.h>
#include <execinfo.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ui/app.h"

#define APP_ID "org.lyroll.Lyroll"

/* A crashed GUI would otherwise vanish without a word: the terminal shows only
 * "terminated by signal SIGSEGV". Print a backtrace first, on stderr, so the
 * fault can be reported and fixed. */
static void on_fatal_signal(int signal_number) {
  static const char message[] =
      "\nlyroll crashed. Backtrace (innermost first):\n";
  (void)!write(STDERR_FILENO, message, sizeof message - 1);

  void *frames[64];
  const int count = backtrace(frames, (int)G_N_ELEMENTS(frames));
  char **symbols = backtrace_symbols(frames, count);
  for (int i = 0; i < count; i++) {
    char line[512];
    Dl_info info = {0};
    if (dladdr(frames[i], &info) != 0 && info.dli_sname != NULL) {
      const ptrdiff_t offset =
          (const char *)frames[i] - (const char *)info.dli_saddr;
      g_snprintf(line, sizeof line, "  %d %s (%s+0x%tx) [%p]\n", i,
                 info.dli_fname != NULL ? info.dli_fname : "?", info.dli_sname,
                 offset, frames[i]);
    } else if (symbols != NULL && symbols[i] != NULL) {
      g_snprintf(line, sizeof line, "  %d %s\n", i, symbols[i]);
    } else {
      g_snprintf(line, sizeof line, "  %d [%p]\n", i, frames[i]);
    }
    (void)!write(STDERR_FILENO, line, strlen(line));
  }
  free(symbols);

  /* Static functions have no dynamic symbol, so their frames print as bare
   * offsets from the object base. scripts/where.sh turns those into file:line
   * with addr2line. */
  for (int i = 0; i < count; i++) {
    Dl_info info = {0};
    if (dladdr(frames[i], &info) == 0 || info.dli_fbase == NULL) {
      continue;
    }
    char line[160];
    g_snprintf(line, sizeof line,
               "  offset %d: 0x%tx (add to the object base above)\n", i,
               (ptrdiff_t)((uintptr_t)frames[i] - (uintptr_t)info.dli_fbase));
    (void)!write(STDERR_FILENO, line, strlen(line));
  }
  _exit(128 + signal_number);
}

static void install_crash_handler(void) {
  const int signals[] = {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL};
  for (size_t i = 0; i < G_N_ELEMENTS(signals); i++) {
    struct sigaction action = {0};
    action.sa_handler = on_fatal_signal;
    sigemptyset(&action.sa_mask);
    /* SA_RESETHAND: a fault inside the handler must not loop forever. */
    action.sa_flags = SA_RESETHAND;
    (void)sigaction(signals[i], &action, NULL);
  }
}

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
  install_crash_handler();
  /* Default flags, not NON_UNIQUE: one process owns the session, and a second
   * launch asks the running one to raise its window. */
  GtkApplication *application =
      gtk_application_new(APP_ID, G_APPLICATION_DEFAULT_FLAGS);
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
