/* example.c - a complete plugin for Manzolo Commander, to start from.
 *
 * It adds one entry to the context menu: "Calcola SHA-256", which shows the
 * checksum of the selected files. Only GLib is needed.
 *
 * Build it on its own with:
 *
 *   cc -shared -fPIC example.c -o example.so \
 *      -I<manzolo-commander>/include $(pkg-config --cflags --libs gtk+-3.0)
 *
 * and copy example.so in ~/.local/lib/manzolo-commander/plugins/.
 */
#include <mc-plugin.h>

static const McHostApi *host;

/* The entry is offered when the selection is made of files only. */
static gboolean
sha256_applies (const McSelection *selection, gpointer user_data)
{
  guint i;

  for (i = 0; i < selection->n_entries; i++)
    if (selection->entries[i]->is_dir)
      return FALSE;
  return selection->n_entries > 0;
}

/* The checksum of a file, as hexadecimal text; NULL and `error` if the file
 * cannot be read. */
static gchar *
sha256_of (const gchar *uri, GError **error)
{
  GFile            *file = g_file_new_for_uri (uri);
  GFileInputStream *stream = g_file_read (file, NULL, error);
  GChecksum        *checksum;
  guchar            buffer[64 * 1024];
  gssize            n;
  gchar            *result = NULL;

  g_object_unref (file);
  if (stream == NULL)
    return NULL;

  checksum = g_checksum_new (G_CHECKSUM_SHA256);
  while ((n = g_input_stream_read (G_INPUT_STREAM (stream), buffer,
                                   sizeof buffer, NULL, error)) > 0)
    g_checksum_update (checksum, buffer, n);
  if (n == 0)
    result = g_strdup (g_checksum_get_string (checksum));

  g_checksum_free (checksum);
  g_object_unref (stream);
  return result;
}

static void
sha256_activate (const McSelection *selection, gpointer user_data)
{
  GString *text = g_string_new (NULL);
  guint    i;

  for (i = 0; i < selection->n_entries; i++)
    {
      const McEntry *entry = selection->entries[i];
      GError        *error = NULL;
      gchar         *sum = sha256_of (entry->uri, &error);

      g_string_append_printf (text, "%s\n%s\n\n", entry->name,
                              sum != NULL ? sum : error->message);
      g_clear_error (&error);
      g_free (sum);
    }
  host->show_message (selection->window, "SHA-256", text->str);
  g_string_free (text, TRUE);
}

/* Static: what is registered must stay valid for as long as the program
 * runs. */
static const McAction sha256_action = {
  .id = "example.sha256",
  .label = "Calcola SHA-256",
  .applies = sha256_applies,
  .activate = sha256_activate,
};

MC_PLUGIN_DEFINE ("example", "Somma di controllo SHA-256 dei file", "1.0")
{
  host = host_api;
  host->register_action (&sha256_action);
  return TRUE;
}
