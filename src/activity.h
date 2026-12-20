/* activity.h - bounded, session-only history; call from the main thread. */
#ifndef MANZOLO_COMMANDER_ACTIVITY_H
#define MANZOLO_COMMANDER_ACTIVITY_H

#include <glib.h>

#define MC_ACTIVITY_LIMIT 200

typedef struct _McActivity McActivity;

McActivity *mc_activity_new   (void);
void        mc_activity_free  (McActivity *activity);
void        mc_activity_add   (McActivity *activity, const gchar *message);
guint       mc_activity_count (const McActivity *activity);
/* Oldest first; borrowed until the next add, NULL outside the history. */
const gchar *mc_activity_get  (const McActivity *activity, guint index);

#endif
