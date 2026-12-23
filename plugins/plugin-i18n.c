/* plugin-i18n.c - see plugin-i18n.h. */
#include "plugin-i18n.h"

static const gchar *
as_it_is (const gchar *text)
{
  return text;
}

const gchar *(*plugin_translate) (const gchar *text) = as_it_is;
