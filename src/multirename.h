/* multirename.h - new names for many files at once, made from rules: first
 * the plan, to be looked at, then the renaming. No GTK here. */
#ifndef MANZOLO_COMMANDER_MULTIRENAME_H
#define MANZOLO_COMMANDER_MULTIRENAME_H

#include "vfs.h"

typedef enum { MC_CASE_KEEP, MC_CASE_LOWER, MC_CASE_UPPER } McCase;

typedef struct {
  /* The name and the extension, with what changes from file to file in
   * brackets: [N] the name it has, [N2-5] some of its letters (from the
   * second to the fifth; [N2-]: to the last), [E] the extension, [C] the
   * counter, [D] the date it was modified, 2026-12-23, and [T] the time,
   * 18-30-05. No extension at all leaves out its dot. A folder has none:
   * its name is all [N]. */
  const gchar *name;
  const gchar *extension;
  /* Then this is replaced in the whole name, wherever it is; as a regular
   * expression, `replace` may use \1, \2... NULL or empty: nothing. */
  const gchar *find;
  const gchar *replace;
  gboolean     regex;
  gboolean     match_case;
  McCase       letters;
  gint         start;           /* of the counter */
  gint         step;
  guint        digits;          /* 3: 001, 002... */
} McRenameRules;

typedef struct {
  gchar   *from;
  gchar   *to;
  gchar   *problem;             /* why it cannot be, or NULL */
  gboolean done;                /* mc_rename_apply() renamed it */
  gchar   *left_as;             /* stopped half way: the name of passage it
                                 * was left with, or NULL */
} McRenameStep;

/* One McRenameStep* for each of `entries` (McEntry*), in that order; a name
 * that does not change is a step without a problem. `folder` are the entries
 * of the folder they are in. NULL if the rules are wrong (a regular
 * expression that is not one). */
GPtrArray *mc_rename_plan (const GPtrArray *entries, const GPtrArray *folder,
                           const McRenameRules *rules, GError **error);

/* How many of them change something, and how many have a problem. */
void mc_rename_count (const GPtrArray *steps, guint *changes,
                      guint *problems);

/* Renames, in `folder_uri`. Names can go round among the files (a to b, b to
 * a). All or nothing: at the first that fails the others take their names
 * back, and FALSE is returned with the error. A step stays marked as done
 * after that only if going back failed as well. */
gboolean mc_rename_apply (const gchar *folder_uri, GPtrArray *steps,
                          GError **error);

/* The steps that take back those done, and those left half way. */
GPtrArray *mc_rename_reverse (const GPtrArray *steps);

/* The steps still to do after mc_rename_apply() failed: without those of
 * files that are not in the folder any more. */
GPtrArray *mc_rename_remaining (const gchar *folder_uri,
                                const GPtrArray *steps);

#endif
