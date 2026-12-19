/* app.h - the application: its actions, its menu bar and its shortcuts. */
#ifndef MANZOLO_COMMANDER_APP_H
#define MANZOLO_COMMANDER_APP_H

#include <gtk/gtk.h>

/* The application, ready for g_application_run(). `flags` are added to the
 * ones it needs (the tests pass G_APPLICATION_NON_UNIQUE). */
GtkApplication *mc_app_new (GApplicationFlags flags);

/* For the programs started from here: the language of the system, not the
 * program's English. Free with g_object_unref() and g_strfreev(). */
GAppLaunchContext *mc_app_launch_context (void);
gchar            **mc_app_child_environ (void);

#endif
