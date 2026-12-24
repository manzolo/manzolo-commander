/* sheet.h - a question asked inside the window: a sheet that comes down from
 * the toolbar over the panels, which wait dimmed behind it. In place of a
 * dialog, for what is asked often. */
#ifndef MANZOLO_COMMANDER_SHEET_H
#define MANZOLO_COMMANDER_SHEET_H

#include "mc-plugin.h"         /* McSheet, McSheetCheck */

/* Over what `host` holds. `icon` goes beside the title (may be NULL);
 * `detail` is the small line under it (may be NULL). */
McSheet *mc_sheet_new  (GtkOverlay *host, GtkWidget *icon, const gchar *title,
                        const gchar *detail);
void     mc_sheet_free (McSheet *sheet);

/* The box for what there is to fill in, empty at first. */
GtkWidget *mc_sheet_get_body (McSheet *sheet);

/* The small line under the title. */
void mc_sheet_set_detail (McSheet *sheet, const gchar *detail);

/* A label over a widget, in the body. */
void mc_sheet_add_field (McSheet *sheet, const gchar *label, GtkWidget *field);
/* A line to type in: Enter there is the default answer. */
GtkWidget *mc_sheet_add_entry (McSheet *sheet, const gchar *label,
                               const gchar *text);

/* For a password: what is typed is not seen. With `box`, "Show" is beside it,
 * and `*box` is what to put in the sheet. */
GtkWidget *mc_sheet_password_new (McSheet *sheet, GtkWidget **box);

/* The line beside the answers: something to know, or what is wrong. */
void mc_sheet_set_note (McSheet *sheet, const gchar *text, gboolean problem);

/* The last one added is the default, which Enter gives; one that destroys
 * something is red. GTK_RESPONSE_CANCEL is also what Esc gives. */
void mc_sheet_add_answer (McSheet *sheet, const gchar *label, gint response);
/* Whether the default can be given now. */
void mc_sheet_allow (McSheet *sheet, gboolean allow);
/* The default answer, if it is allowed. */
void mc_sheet_accept (McSheet *sheet);

/* Asked before an answer other than Cancel closes the sheet: FALSE keeps it
 * open, the reason having been told with mc_sheet_set_note(). */
void mc_sheet_set_check (McSheet *sheet, McSheetCheck check,
                         gpointer user_data);

/* How to stop a check that lasts. With it, Cancel (Esc, or closing the
 * window) given meanwhile stops the check and then closes the sheet, unless
 * the check ends well all the same; without it, it is not heard. */
typedef void (*McSheetStop) (gpointer user_data);
void mc_sheet_set_stop (McSheet *sheet, McSheetStop stop, gpointer user_data);

/* Shows it and waits for the answer, the rest of the window out of reach.
 * `focus` gets the keyboard, NULL for the default answer. */
gint mc_sheet_run (McSheet *sheet, GtkWidget *focus);

/* The one waiting for an answer over `host`, or NULL. */
McSheet *mc_sheet_shown (GtkOverlay *host);
/* A key pressed in the window while it is shown: all of them are its own. */
void mc_sheet_key (McSheet *sheet, GdkEventKey *event);
/* As a click on that answer. */
void mc_sheet_respond (McSheet *sheet, gint response);

/* During the check: the answer that was given. */
gint mc_sheet_get_given (McSheet *sheet);

/* For the tests. */
GtkWidget   *mc_sheet_get_widget (McSheet *sheet);
GtkWidget   *mc_sheet_get_answer (McSheet *sheet, gint response);
const gchar *mc_sheet_get_note   (McSheet *sheet);
/* The note, if it tells what is wrong; or NULL. */
const gchar *mc_sheet_get_problem (McSheet *sheet);

#endif
