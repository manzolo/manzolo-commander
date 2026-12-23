/* archive-list.c - see archive-list.h. */
#include "archive-list.h"

#include <archive.h>
#include <archive_entry.h>

#include "../plugin-i18n.h"

static void
item_free (gpointer data)
{
  ArchiveItem *item = data;

  g_free (item->name);
  g_free (item);
}

void
archive_listing_free (ArchiveListing *listing)
{
  if (listing == NULL)
    return;
  g_ptr_array_unref (listing->items);
  g_free (listing->format);
  g_free (listing);
}

ArchiveListing *
archive_list (const gchar *path, guint max_items, guint max_entries,
              GCancellable *cancellable, GError **error)
{
  struct archive       *a = archive_read_new ();
  struct archive_entry *entry;
  ArchiveListing       *listing;
  guint                 seen = 0;
  int                   r;

  archive_read_support_filter_all (a);
  archive_read_support_format_all (a);
  if (archive_read_open_filename (a, path, 64 * 1024) != ARCHIVE_OK)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "%s",
                   archive_error_string (a) != NULL
                       ? archive_error_string (a)
                       : _("Not an archive"));
      archive_read_free (a);
      return NULL;
    }

  listing = g_new0 (ArchiveListing, 1);
  listing->items = g_ptr_array_new_with_free_func (item_free);
  while ((r = archive_read_next_header (a, &entry)) == ARCHIVE_OK ||
         r == ARCHIVE_WARN)
    {
      gboolean is_dir = archive_entry_filetype (entry) == AE_IFDIR;
      const gchar *name = archive_entry_pathname_utf8 (entry);

      if (name == NULL)
        name = archive_entry_pathname (entry);
      if (listing->format == NULL && archive_format_name (a) != NULL)
        listing->format = g_strdup (archive_format_name (a));
      if (g_cancellable_set_error_if_cancelled (cancellable, error))
        {
          archive_listing_free (listing);
          archive_read_free (a);
          return NULL;
        }
      if (seen++ >= max_entries)
        {
          listing->incomplete = TRUE;
          break;
        }
      if (is_dir)
        listing->dirs++;
      else
        {
          listing->files++;
          listing->size += (guint64) MAX (archive_entry_size (entry), 0);
        }
      if (listing->items->len < max_items)
        {
          ArchiveItem *item = g_new0 (ArchiveItem, 1);

          item->name = g_strdup (name != NULL ? name : "?");
          item->size = (guint64) MAX (archive_entry_size (entry), 0);
          item->is_dir = is_dir;
          g_ptr_array_add (listing->items, item);
        }
      /* Only the headers: the data is skipped, not unpacked to memory.
       * A file cut short shows here. */
      if (archive_read_data_skip (a) == ARCHIVE_FATAL)
        {
          listing->incomplete = TRUE;
          break;
        }
    }
  if (r == ARCHIVE_FATAL && seen == 0)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "%s",
                   archive_error_string (a) != NULL
                       ? archive_error_string (a)
                       : _("The archive cannot be read"));
      archive_listing_free (listing);
      archive_read_free (a);
      return NULL;
    }
  /* A damaged end still leaves what was read worth showing. */
  if (r == ARCHIVE_FATAL)
    listing->incomplete = TRUE;
  archive_read_free (a);
  return listing;
}
