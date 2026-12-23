/* utf8-names.h - the names in the archives are UTF-8 whatever the language
 * of the system. */
#ifndef UTF8_NAMES_H
#define UTF8_NAMES_H

#include <glib.h>
#ifdef G_OS_UNIX
#include <langinfo.h>
#include <locale.h>
#endif

/* libarchive goes through the language of the system for the names, and
 * where that is not UTF-8 it loses those with an accent. So for this thread,
 * while it works, it is UTF-8. */
#ifdef G_OS_UNIX
static inline locale_t
utf8_begin (void)
{
  static gsize    once;
  static locale_t utf8;

  if (g_once_init_enter (&once))
    {
      utf8 = newlocale (LC_CTYPE_MASK, "C.UTF-8", (locale_t) 0);
      g_once_init_leave (&once, 1);
    }
  if (utf8 == (locale_t) 0 || g_str_equal (nl_langinfo (CODESET), "UTF-8"))
    return (locale_t) 0;
  return uselocale (utf8);
}

static inline void
utf8_end (locale_t before)
{
  if (before != (locale_t) 0)
    uselocale (before);
}
#define WITH_UTF8(result, call) \
  G_STMT_START { \
    locale_t before_ = utf8_begin (); \
    result = call; \
    utf8_end (before_); \
  } G_STMT_END
#else
#define WITH_UTF8(result, call) result = call
#endif

#endif
