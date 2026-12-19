/* main.c - manzolo-commander, a two-panel file manager. */
#include "app.h"

int
main (int argc, char **argv)
{
  GtkApplication *app = mc_app_new (0);
  int             status = g_application_run (G_APPLICATION (app), argc, argv);

  g_object_unref (app);
  return status;
}
