/* winshell.c - see winshell.h. */
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>

#include "winshell.h"

#include "i18n.h"

gboolean
mc_shell_open_recycle_bin (GError **error)
{
  if ((INT_PTR) ShellExecuteW (NULL, L"open", L"shell:RecycleBinFolder", NULL,
                               NULL, SW_SHOWNORMAL) > 32)
    return TRUE;
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                       _("Windows did not open the Recycle Bin"));
  return FALSE;
}

static void
id_free (gpointer id)
{
  ILFree (id);
}

gboolean
mc_shell_properties (GPtrArray *paths, GError **error)
{
  GPtrArray   *ids = g_ptr_array_new_with_free_func (id_free);
  GPtrArray   *children = g_ptr_array_new ();
  ITEMIDLIST  *folder = NULL;
  IDataObject *data = NULL;
  HRESULT      result = E_FAIL;
  guint        i;

  for (i = 0; i < paths->len; i++)
    {
      gunichar2  *path = g_utf8_to_utf16 (paths->pdata[i], -1, NULL, NULL, NULL);
      ITEMIDLIST *id = NULL;

      result = path != NULL ? SHParseDisplayName ((LPCWSTR) path, NULL, &id, 0,
                                                  NULL)
                            : E_INVALIDARG;
      g_free (path);
      if (FAILED (result))
        break;
      g_ptr_array_add (ids, id);
      g_ptr_array_add (children, ILFindLastID (id));
    }
  if (SUCCEEDED (result) && ids->len > 0)
    {
      folder = ILClone (ids->pdata[0]);
      ILRemoveLastID (folder);
      result = SHCreateDataObject (folder, children->len,
                                   (PCUITEMID_CHILD_ARRAY) children->pdata,
                                   NULL, &IID_IDataObject, (void **) &data);
      /* It opens a window of Windows, and does not wait for it. */
      if (SUCCEEDED (result))
        {
          result = SHMultiFileProperties (data, 0);
          IDataObject_Release (data);
        }
      ILFree (folder);
    }
  g_ptr_array_unref (children);
  g_ptr_array_unref (ids);
  if (SUCCEEDED (result))
    return TRUE;
  {
    gchar *why = g_win32_error_message (HRESULT_CODE (result));

    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                 _("Windows did not open its Properties: %s"), why);
    g_free (why);
  }
  return FALSE;
}
