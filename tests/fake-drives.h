/* fake-drives.h - a GMount and a GVolume made by the tests (GIO's
 * interfaces, the few methods the program uses), for test-drives.c and the
 * window test. Unmount and eject succeed at once and are noted in
 * fake_asked. Included by one file of each test only. */
#include <gio/gio.h>

#include "drives.h"

/* ---- a fake mount --------------------------------------------------------- */

typedef struct { GObject parent; gchar *name, *root; GVolume *volume;
                 gboolean eject, unmount; } FakeMount;
typedef struct { GObjectClass parent; } FakeMountClass;
static void fake_mount_iface (GMountIface *iface);
G_DEFINE_TYPE_WITH_CODE (FakeMount, fake_mount, G_TYPE_OBJECT,
                         G_IMPLEMENT_INTERFACE (G_TYPE_MOUNT, fake_mount_iface))

static void fake_mount_init (FakeMount *m) { }
static void fake_mount_class_init (FakeMountClass *k) { }
static GFile *m_root (GMount *m) { return g_file_new_for_path (((FakeMount *) m)->root); }
static gchar *m_name (GMount *m) { return g_strdup (((FakeMount *) m)->name); }
static GIcon *m_icon (GMount *m) { return g_themed_icon_new ("drive-removable-media"); }
static gchar *m_uuid (GMount *m) { return NULL; }
static GVolume *m_volume (GMount *m)
{
  GVolume *v = ((FakeMount *) m)->volume;
  return v != NULL ? g_object_ref (v) : NULL;
}
static GDrive *m_drive (GMount *m) { return NULL; }
static gboolean m_can_unmount (GMount *m) { return ((FakeMount *) m)->unmount; }
static gboolean m_can_eject (GMount *m) { return ((FakeMount *) m)->eject; }

/* What was asked of the fakes: "unmount NAME" and "eject NAME", in order. */
static GString *fake_asked;

static void
m_unmount (GMount *m, GMountUnmountFlags flags, GMountOperation *op,
           GCancellable *cancel, GAsyncReadyCallback cb, gpointer data)
{
  GTask *t = g_task_new (m, cancel, cb, data);

  if (fake_asked == NULL)
    fake_asked = g_string_new (NULL);
  g_string_append_printf (fake_asked, "unmount %s;", ((FakeMount *) m)->name);
  g_task_return_boolean (t, TRUE);
  g_object_unref (t);
}

static void
m_eject (GMount *m, GMountUnmountFlags flags, GMountOperation *op,
         GCancellable *cancel, GAsyncReadyCallback cb, gpointer data)
{
  GTask *t = g_task_new (m, cancel, cb, data);

  if (fake_asked == NULL)
    fake_asked = g_string_new (NULL);
  g_string_append_printf (fake_asked, "eject %s;", ((FakeMount *) m)->name);
  g_task_return_boolean (t, TRUE);
  g_object_unref (t);
}

static gboolean
m_finish (GMount *m, GAsyncResult *r, GError **error)
{
  return g_task_propagate_boolean (G_TASK (r), error);
}

static void
fake_mount_iface (GMountIface *iface)
{
  iface->get_root = m_root;
  iface->get_name = m_name;
  iface->get_icon = m_icon;
  iface->get_uuid = m_uuid;
  iface->get_volume = m_volume;
  iface->get_drive = m_drive;
  iface->can_unmount = m_can_unmount;
  iface->can_eject = m_can_eject;
  iface->unmount_with_operation = m_unmount;
  iface->unmount_with_operation_finish = m_finish;
  iface->eject_with_operation = m_eject;
  iface->eject_with_operation_finish = m_finish;
}

static GMount *
fake_mount (const gchar *name, const gchar *root, gboolean eject)
{
  FakeMount *m = g_object_new (fake_mount_get_type (), NULL);

  m->name = g_strdup (name);
  m->root = g_strdup (root);
  m->eject = eject;
  m->unmount = TRUE;
  return G_MOUNT (m);
}

/* ---- a fake disk: only its name ------------------------------------------- */

typedef struct { GObject parent; gchar *name; } FakeDisk;
typedef struct { GObjectClass parent; } FakeDiskClass;
static void fake_disk_iface (GDriveIface *iface);
G_DEFINE_TYPE_WITH_CODE (FakeDisk, fake_disk, G_TYPE_OBJECT,
                         G_IMPLEMENT_INTERFACE (G_TYPE_DRIVE, fake_disk_iface))

static void fake_disk_init (FakeDisk *d) { }
static void fake_disk_class_init (FakeDiskClass *k) { }
static gchar *d_name (GDrive *d) { return g_strdup (((FakeDisk *) d)->name); }
static void fake_disk_iface (GDriveIface *iface) { iface->get_name = d_name; }

G_GNUC_UNUSED static GDrive *
fake_disk (const gchar *name)
{
  FakeDisk *d = g_object_new (fake_disk_get_type (), NULL);

  d->name = g_strdup (name);
  return G_DRIVE (d);
}

/* ---- a fake volume -------------------------------------------------------- */

typedef struct { GObject parent; gchar *name; GMount *mount; gboolean eject;
                 gchar *root;      /* where mounting it puts it */
                 gchar *disk;      /* the disk it is a part of, if that can be powered off */
                 GDrive *drive;    /* the same, as GIO would give it */
               } FakeVolume;
typedef struct { GObjectClass parent; } FakeVolumeClass;
static void fake_volume_iface (GVolumeIface *iface);
G_DEFINE_TYPE_WITH_CODE (FakeVolume, fake_volume, G_TYPE_OBJECT,
                         G_IMPLEMENT_INTERFACE (G_TYPE_VOLUME, fake_volume_iface))

static void fake_volume_init (FakeVolume *v) { }
static void fake_volume_class_init (FakeVolumeClass *k) { }
static gchar *v_name (GVolume *v) { return g_strdup (((FakeVolume *) v)->name); }
static GIcon *v_icon (GVolume *v) { return g_themed_icon_new ("drive-harddisk"); }
static gchar *v_uuid (GVolume *v) { return NULL; }
static GDrive *v_drive (GVolume *v)
{
  GDrive *d = ((FakeVolume *) v)->drive;
  return d != NULL ? g_object_ref (d) : NULL;
}
static GMount *v_mount (GVolume *v)
{
  GMount *m = ((FakeVolume *) v)->mount;
  return m != NULL ? g_object_ref (m) : NULL;
}
static gboolean v_can_mount (GVolume *v) { return TRUE; }
static gboolean v_can_eject (GVolume *v) { return ((FakeVolume *) v)->eject; }

static GMount *fake_mount (const gchar *name, const gchar *root, gboolean eject);

/* Mounting succeeds at once, on the volume's `root`, and is noted. */
static void
v_mount_it (GVolume *v, GMountMountFlags flags, GMountOperation *op,
            GCancellable *cancel, GAsyncReadyCallback cb, gpointer data)
{
  FakeVolume *volume = (FakeVolume *) v;
  GTask      *t = g_task_new (v, cancel, cb, data);

  if (fake_asked == NULL)
    fake_asked = g_string_new (NULL);
  g_string_append_printf (fake_asked, "mount %s;", volume->name);
  if (volume->mount == NULL && volume->root != NULL)
    {
      volume->mount = fake_mount (volume->name, volume->root, FALSE);
      ((FakeMount *) volume->mount)->volume = v;
    }
  g_task_return_boolean (t, volume->mount != NULL);
  g_object_unref (t);
}

static gboolean
v_mount_finish (GVolume *v, GAsyncResult *r, GError **error)
{
  return g_task_propagate_boolean (G_TASK (r), error);
}

/* In place of UDisks2: a volume with a `disk` can be powered off, and so
 * can the others of the same disk. */
static gchar *
fake_power_id (const McDrive *drive)
{
  return drive->volume != NULL
             ? g_strdup (((FakeVolume *) drive->volume)->disk) : NULL;
}

static void
fake_power_off (const gchar *id, GAsyncReadyCallback cb, gpointer data)
{
  GTask *t = g_task_new (NULL, NULL, cb, data);

  if (fake_asked == NULL)
    fake_asked = g_string_new (NULL);
  g_string_append_printf (fake_asked, "power off %s;", id);
  g_task_return_boolean (t, TRUE);
  g_object_unref (t);
}

G_GNUC_UNUSED static const McDrivePower fake_power = { fake_power_id, fake_power_off };

static void
fake_volume_iface (GVolumeIface *iface)
{
  iface->mount_fn = v_mount_it;
  iface->mount_finish = v_mount_finish;
  iface->get_name = v_name;
  iface->get_icon = v_icon;
  iface->get_uuid = v_uuid;
  iface->get_drive = v_drive;
  iface->get_mount = v_mount;
  iface->can_mount = v_can_mount;
  iface->can_eject = v_can_eject;
}

static GVolume *
fake_volume (const gchar *name, GMount *mount, gboolean eject)
{
  FakeVolume *v = g_object_new (fake_volume_get_type (), NULL);

  v->name = g_strdup (name);
  v->mount = mount;
  v->eject = eject;
  if (mount != NULL)
    ((FakeMount *) mount)->volume = G_VOLUME (v);
  return G_VOLUME (v);
}

