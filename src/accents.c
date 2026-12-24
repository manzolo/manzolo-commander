/* accents.c - the colours the program can wear. See accents.h. */
#include "accents.h"
#include "i18n.h"

/* All quiet, and all deep enough for white letters (tests/test-settings.c):
 * the strips around the lists are the same colour, much lighter. */
const McAccent mc_accents[] = {
  { "indigo", N_ ("_Indigo"), "#5b62c9" },
  { "ocean", N_ ("_Ocean"), "#2f7592" },
  { "sage", N_ ("_Sage"), "#4d7a5c" },
  { "honey", N_ ("_Honey"), "#8c6a24" },
  { "terracotta", N_ ("_Terracotta"), "#b0573a" },
  { "rose", N_ ("_Rose"), "#ab5070" },
  { "slate", N_ ("S_late"), "#5a6b7b" },
  { "desktop", N_ ("Of the _Desktop's Theme"), NULL },
};

const guint mc_n_accents = G_N_ELEMENTS (mc_accents);

const McAccent *
mc_accent_find (const gchar *id)
{
  guint i;

  for (i = 0; i < mc_n_accents; i++)
    if (g_strcmp0 (id, mc_accents[i].id) == 0)
      return &mc_accents[i];
  return &mc_accents[0];
}
