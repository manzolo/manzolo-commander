/* namematch.h - what one types to choose files by name: "report" finds the
 * names that contain it, "*.pdf;*.odt" those of either kind. Upper and lower
 * case are the same; accents count. */
#ifndef MANZOLO_COMMANDER_NAMEMATCH_H
#define MANZOLO_COMMANDER_NAMEMATCH_H

#include <glib.h>

typedef struct _McNameMatch McNameMatch;

/* An empty text matches every name. */
McNameMatch *mc_name_match_new  (const gchar *text);
void         mc_name_match_free (McNameMatch *match);
/* From any thread, on a match nobody is freeing. */
gboolean     mc_name_match_test (const McNameMatch *match, const gchar *name);

#endif
