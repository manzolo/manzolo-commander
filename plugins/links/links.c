/* links.c - "Create Link in the Other Panel…" (or "Here"), in the context
 * menu. */
#include <mc-plugin.h>

#include "links-core.h"

#include "../plugin-i18n.h"

static const McHostApi *host;

typedef struct {
  McSheet   *sheet;
  GtkWidget *name;              /* NULL with more than one */
  GtkWidget *relative;
  gchar     *dir, *folder;
  gchar    **names;
} Ask;

static gchar *
local_path (const gchar *uri)
{
  GFile *file = g_file_new_for_uri (uri);
  gchar *path = g_file_is_native (file) ? g_file_get_path (file) : NULL;

  g_object_unref (file);
  return path;
}

/* Two entries, one at a time: "in the Other Panel" (user_data NULL), or
 * "Here" where the other panel shows this same folder, or is not there
 * (View > One Panel). */
static gboolean
link_applies (const McSelection *selection, gpointer user_data)
{
  gchar   *dir = local_path (selection->directory_uri);
  gchar   *other = host->other_location (selection->window);
  gboolean here = g_strcmp0 (other, selection->directory_uri) == 0;
  gboolean ok = dir != NULL && selection->n_entries > 0 &&
                here == (user_data != NULL);

  g_free (other);
  g_free (dir);
  return ok;
}

/* The links are made here: if they cannot be, the sheet stays and says
 * why. */
static gboolean
make_them (McSheet *sheet, gpointer user_data)
{
  Ask     *ask = user_data;
  GError  *error = NULL;
  gchar   *typed = NULL, *name = NULL;
  gboolean ok = TRUE;

  if (ask->name != NULL)
    {
      typed = g_strstrip (g_strdup (gtk_entry_get_text (GTK_ENTRY (ask->name))));
      name = g_filename_from_utf8 (typed, -1, NULL, NULL, &error);
      ok = name != NULL;
    }
  ok = ok && links_make (ask->dir, (const gchar *const *) ask->names,
                         ask->folder, name,
                         gtk_toggle_button_get_active (
                             GTK_TOGGLE_BUTTON (ask->relative)), &error);
  if (!ok)
    host->sheet_set_note (sheet, error->message, TRUE);
  g_clear_error (&error);
  g_free (name);
  g_free (typed);
  return ok;
}

static void
on_changed (GtkWidget *widget, gpointer user_data)
{
  host->sheet_set_note (user_data, NULL, FALSE);
}

static void
link_activate (const McSelection *selection, gpointer user_data)
{
  Ask        ask = { 0 };
  GPtrArray *names = g_ptr_array_new_with_free_func (g_free);
  gchar     *other = host->other_location (selection->window);
  GtkWidget *where;
  gchar     *title, *shown;
  GtkWindow *window = g_object_ref (selection->window);
  guint      count = selection->n_entries, i;

  ask.dir = local_path (selection->directory_uri);
  ask.folder = other != NULL ? local_path (other) : NULL;
  if (ask.folder == NULL)
    {
      host->show_message (window, _("No link can be made there"),
                          _("The other panel does not show a folder of this "
                            "computer: links are made where it is."));
      goto out;
    }
  for (i = 0; i < count; i++)
    g_ptr_array_add (names, g_strdup (selection->entries[i]->name));
  g_ptr_array_add (names, NULL);
  ask.names = (gchar **) names->pdata;

  if (count == 1)
    {
      gchar *name = g_filename_display_name (ask.names[0]);

      title = g_strdup_printf (_("Link to “%s”"), name);
      g_free (name);
    }
  else
    title = g_strdup_printf (_("Links to %u items"), count);
  ask.sheet = host->sheet_new (window, "link", title);
  g_free (title);
  if (ask.sheet == NULL)
    goto out;

  shown = g_filename_display_name (ask.folder);
  where = gtk_label_new (shown);
  g_free (shown);
  gtk_label_set_xalign (GTK_LABEL (where), 0);
  gtk_label_set_ellipsize (GTK_LABEL (where), PANGO_ELLIPSIZE_MIDDLE);
  host->sheet_add_field (ask.sheet, _("In"), where);
  if (count == 1)
    {
      gchar *free_name = links_suggest_name (ask.folder, ask.names[0]);

      shown = g_filename_display_name (free_name);
      ask.name = host->sheet_add_entry (ask.sheet, _("Name"), shown);
      gtk_widget_set_name (ask.name, "link-name");
      g_signal_connect (ask.name, "changed", G_CALLBACK (on_changed),
                        ask.sheet);
      g_free (shown);
      g_free (free_name);
    }
  ask.relative = gtk_check_button_new_with_mnemonic (
      _("_Relative path: still good if both folders are moved together"));
  gtk_widget_set_name (ask.relative, "link-relative");
  g_signal_connect (ask.relative, "toggled", G_CALLBACK (on_changed),
                    ask.sheet);
  gtk_container_add (GTK_CONTAINER (host->sheet_get_body (ask.sheet)),
                     ask.relative);
  host->sheet_add_answer (ask.sheet, _("Cancel"), GTK_RESPONSE_CANCEL);
  host->sheet_add_answer (ask.sheet, _("Create Link"), GTK_RESPONSE_OK);
  host->sheet_set_check (ask.sheet, make_them, &ask);
  if (host->sheet_run (ask.sheet, ask.name) == GTK_RESPONSE_OK)
    {
      gchar *line;

      shown = g_filename_display_name (ask.folder);
      line = count == 1
                 ? g_strdup_printf (_("Link made in %s"), shown)
                 : g_strdup_printf (_("%u links made in %s"), count, shown);
      host->log_activity (window, line);
      g_free (shown);
      host->refresh_panels ();
      g_free (line);
    }
  host->sheet_free (ask.sheet);
out:
  g_ptr_array_unref (names);
  g_free (ask.dir);
  g_free (ask.folder);
  g_free (other);
  g_object_unref (window);
}

static const McAction action = {
  .id = "links.create",
  .label = N_("Create Link in the Other Panel…"),
  .applies = link_applies,
  .activate = link_activate,
};

static const McAction action_here = {
  .id = "links.create-here",
  .label = N_("Create Link Here…"),
  .applies = link_applies,
  .activate = link_activate,
  .user_data = (gpointer) "here",
};

MC_PLUGIN_DEFINE ("links", N_("Symbolic links to the selected items"), "1.0")
{
  plugin_translate = host_api->translate;
  host = host_api;
  host->register_action (&action);
  host->register_action (&action_here);
  return TRUE;
}
