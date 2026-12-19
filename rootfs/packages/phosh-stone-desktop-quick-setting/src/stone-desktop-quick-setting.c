/*
 * A quick setting for stone's external desktop (stone-desktop.service from
 * the stone-desktop package; docs/desktop-convergence.md in stone-droidian).
 *
 * A tap starts or stops the user unit through systemd's user manager on the
 * session bus; the tile follows the unit's ActiveState. Its status page picks
 * the mode, written as mode= to $XDG_CONFIG_HOME/stone/desktop (the file
 * /usr/lib/stone-desktop/stone-desktop reads); while the desktop runs, a new
 * mode restarts it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "phosh-plugin.h"
#include "quick-setting.h"
#include "status-icon.h"
#include "status-page.h"

#include <gio/gio.h>
#include <gtk/gtk.h>
#include <string.h>

#define UNIT        "stone-desktop.service"
#define SD_NAME     "org.freedesktop.systemd1"
#define SD_PATH     "/org/freedesktop/systemd1"
#define SD_MANAGER  "org.freedesktop.systemd1.Manager"
#define SD_UNIT     "org.freedesktop.systemd1.Unit"
#define PROPS       "org.freedesktop.DBus.Properties"

#define STONE_TYPE_DESKTOP_QUICK_SETTING (stone_desktop_quick_setting_get_type ())
G_DECLARE_FINAL_TYPE (StoneDesktopQuickSetting, stone_desktop_quick_setting,
                      STONE, DESKTOP_QUICK_SETTING, PhoshQuickSetting)

struct _StoneDesktopQuickSetting {
  PhoshQuickSetting  parent;

  PhoshStatusIcon   *info;
  PhoshStatusPage   *page;
  GtkWidget         *smooth;
  GtkWidget         *sharp;
  gboolean           setting_mode;   /* updating the buttons ourselves */

  GDBusConnection   *bus;
  char              *unit_path;
  guint              props_id;
  char              *state;          /* the unit's ActiveState */
  GCancellable      *cancel;
};

G_DEFINE_TYPE (StoneDesktopQuickSetting, stone_desktop_quick_setting, PHOSH_TYPE_QUICK_SETTING);


/* ---- the settings file ---- */

static char *
conf_path (void)
{
  return g_build_filename (g_get_user_config_dir (), "stone", "desktop", NULL);
}


/* "smooth" or "sharp", from the settings file */
static const char *
read_mode (void)
{
  g_autofree char *path = conf_path ();
  g_autofree char *text = NULL;
  g_auto (GStrv) lines = NULL;

  if (!g_file_get_contents (path, &text, NULL, NULL))
    return "smooth";
  lines = g_strsplit (text, "\n", -1);
  for (char **l = lines; *l; l++) {
    if (g_str_has_prefix (*l, "mode="))
      return g_strcmp0 (g_strstrip (*l + 5), "sharp") == 0 ? "sharp" : "smooth";
  }
  return "smooth";
}


/* Write mode=, keeping the file's other lines */
static void
write_mode (const char *mode)
{
  g_autofree char *path = conf_path ();
  g_autofree char *dir = g_path_get_dirname (path);
  g_autofree char *text = NULL;
  g_autoptr (GString) out = g_string_new (NULL);
  g_autoptr (GError) error = NULL;

  if (g_file_get_contents (path, &text, NULL, NULL)) {
    g_auto (GStrv) lines = g_strsplit (text, "\n", -1);
    for (char **l = lines; *l; l++) {
      if (**l == '\0' || g_str_has_prefix (*l, "mode="))
        continue;
      g_string_append_printf (out, "%s\n", *l);
    }
  }
  g_string_append_printf (out, "mode=%s\n", mode);

  g_mkdir_with_parents (dir, 0755);
  if (!g_file_set_contents (path, out->str, -1, &error))
    g_warning ("Can't write %s: %s", path, error->message);
}


/* ---- the tile ---- */

static gboolean
is_running (StoneDesktopQuickSetting *self)
{
  return g_strcmp0 (self->state, "active") == 0 ||
         g_strcmp0 (self->state, "activating") == 0 ||
         g_strcmp0 (self->state, "reloading") == 0;
}


static void
update_ui (StoneDesktopQuickSetting *self)
{
  const char *mode = read_mode ();
  g_autofree char *label = NULL;

  /* Short: the tile has room for about eight characters. Running shows as
   * the tile's active state, the mode on its page. */
  if (g_strcmp0 (self->state, "activating") == 0)
    label = g_strdup ("Starting…");
  else if (g_strcmp0 (self->state, "deactivating") == 0)
    label = g_strdup ("Stopping…");
  else
    label = g_strdup ("Desktop");

  phosh_status_icon_set_info (self->info, label);
  phosh_quick_setting_set_active (PHOSH_QUICK_SETTING (self), is_running (self));

  self->setting_mode = TRUE;
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (g_strcmp0 (mode, "sharp") == 0 ?
                                                   self->sharp : self->smooth), TRUE);
  self->setting_mode = FALSE;
}


static void
set_state (StoneDesktopQuickSetting *self, const char *state)
{
  g_free (self->state);
  self->state = g_strdup (state);
  update_ui (self);
}


static void
on_unit_call_done (GObject *source, GAsyncResult *res, gpointer user_data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) ret = NULL;

  ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), res, &error);
  if (!ret && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    g_warning ("%s: %s", (const char *) user_data, error->message);
}


/* StartUnit, StopUnit or RestartUnit */
static void
unit_call (StoneDesktopQuickSetting *self, const char *method)
{
  if (!self->bus)
    return;
  g_dbus_connection_call (self->bus, SD_NAME, SD_PATH, SD_MANAGER, method,
                          g_variant_new ("(ss)", UNIT, "replace"),
                          G_VARIANT_TYPE ("(o)"), G_DBUS_CALL_FLAGS_NONE, -1,
                          self->cancel, on_unit_call_done, (gpointer) method);
}


static void
on_clicked (StoneDesktopQuickSetting *self)
{
  unit_call (self, is_running (self) ? "StopUnit" : "StartUnit");
}


static void
on_mode_toggled (GtkToggleButton *button, StoneDesktopQuickSetting *self)
{
  const char *mode;

  if (self->setting_mode || !gtk_toggle_button_get_active (button))
    return;

  mode = GTK_WIDGET (button) == self->sharp ? "sharp" : "smooth";
  if (g_strcmp0 (mode, read_mode ()) == 0)
    return;

  write_mode (mode);
  /* the mode applies when the desktop starts */
  if (is_running (self))
    unit_call (self, "RestartUnit");
  update_ui (self);
}


/* ---- following the unit ---- */

static void
on_props_changed (GDBusConnection *bus, const char *sender, const char *path,
                  const char *iface, const char *signal, GVariant *params, gpointer user_data)
{
  StoneDesktopQuickSetting *self = STONE_DESKTOP_QUICK_SETTING (user_data);
  const char *changed_iface = NULL;
  g_autoptr (GVariant) changed = NULL;
  const char *state = NULL;

  g_variant_get (params, "(&s@a{sv}@as)", &changed_iface, &changed, NULL);
  if (g_strcmp0 (changed_iface, SD_UNIT) != 0)
    return;
  if (g_variant_lookup (changed, "ActiveState", "&s", &state))
    set_state (self, state);
}


static void
on_get_state_done (GObject *source, GAsyncResult *res, gpointer user_data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) ret = NULL;
  g_autoptr (GVariant) value = NULL;
  StoneDesktopQuickSetting *self;

  ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), res, &error);
  if (!ret) {
    if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
      g_warning ("ActiveState: %s", error->message);
    return;
  }
  self = STONE_DESKTOP_QUICK_SETTING (user_data);
  g_variant_get (ret, "(v)", &value);
  set_state (self, g_variant_get_string (value, NULL));
}


static void
on_load_unit_done (GObject *source, GAsyncResult *res, gpointer user_data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) ret = NULL;
  StoneDesktopQuickSetting *self;

  ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), res, &error);
  if (!ret) {
    if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
      g_warning ("LoadUnit %s: %s", UNIT, error->message);
    return;
  }
  self = STONE_DESKTOP_QUICK_SETTING (user_data);
  g_variant_get (ret, "(o)", &self->unit_path);

  self->props_id = g_dbus_connection_signal_subscribe (self->bus, SD_NAME, PROPS,
                                                       "PropertiesChanged", self->unit_path,
                                                       SD_UNIT, G_DBUS_SIGNAL_FLAGS_NONE,
                                                       on_props_changed, self, NULL);
  g_dbus_connection_call (self->bus, SD_NAME, self->unit_path, PROPS, "Get",
                          g_variant_new ("(ss)", SD_UNIT, "ActiveState"),
                          G_VARIANT_TYPE ("(v)"), G_DBUS_CALL_FLAGS_NONE, -1,
                          self->cancel, on_get_state_done, self);
}


static void
watch_unit (StoneDesktopQuickSetting *self)
{
  g_autoptr (GError) error = NULL;

  self->bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, &error);
  if (!self->bus) {
    g_warning ("Session bus: %s", error->message);
    return;
  }
  /* systemd sends unit signals only to subscribed clients */
  g_dbus_connection_call (self->bus, SD_NAME, SD_PATH, SD_MANAGER, "Subscribe", NULL, NULL,
                          G_DBUS_CALL_FLAGS_NONE, -1, self->cancel, on_unit_call_done,
                          (gpointer) "Subscribe");
  g_dbus_connection_call (self->bus, SD_NAME, SD_PATH, SD_MANAGER, "LoadUnit",
                          g_variant_new ("(s)", UNIT), G_VARIANT_TYPE ("(o)"),
                          G_DBUS_CALL_FLAGS_NONE, -1, self->cancel, on_load_unit_done, self);
}


/* ---- setup ---- */

static GtkWidget *
make_page_content (StoneDesktopQuickSetting *self)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *hint;

  self->smooth = gtk_radio_button_new_with_label (NULL, "Smooth: 1360×768, 120 Hz");
  self->sharp = gtk_radio_button_new_with_label_from_widget (GTK_RADIO_BUTTON (self->smooth),
                                                             "Sharp: 1920×1080, 60 Hz");
  g_signal_connect (self->smooth, "toggled", G_CALLBACK (on_mode_toggled), self);
  g_signal_connect (self->sharp, "toggled", G_CALLBACK (on_mode_toggled), self);

  hint = gtk_label_new ("Connect the PC by USB and open PocketDesk on it. "
                        "A new mode restarts the desktop.");
  gtk_label_set_line_wrap (GTK_LABEL (hint), TRUE);
  gtk_label_set_xalign (GTK_LABEL (hint), 0);
  gtk_style_context_add_class (gtk_widget_get_style_context (hint), "dim-label");

  gtk_container_add (GTK_CONTAINER (box), self->smooth);
  gtk_container_add (GTK_CONTAINER (box), self->sharp);
  gtk_container_add (GTK_CONTAINER (box), hint);
  gtk_container_set_border_width (GTK_CONTAINER (box), 12);
  gtk_widget_show_all (box);
  return box;
}


static void
stone_desktop_quick_setting_dispose (GObject *object)
{
  StoneDesktopQuickSetting *self = STONE_DESKTOP_QUICK_SETTING (object);

  g_cancellable_cancel (self->cancel);
  g_clear_object (&self->cancel);
  if (self->props_id && self->bus) {
    g_dbus_connection_signal_unsubscribe (self->bus, self->props_id);
    self->props_id = 0;
  }
  g_clear_object (&self->bus);
  g_clear_pointer (&self->unit_path, g_free);
  g_clear_pointer (&self->state, g_free);

  G_OBJECT_CLASS (stone_desktop_quick_setting_parent_class)->dispose (object);
}


static void
stone_desktop_quick_setting_class_init (StoneDesktopQuickSettingClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = stone_desktop_quick_setting_dispose;
}


static void
stone_desktop_quick_setting_init (StoneDesktopQuickSetting *self)
{
  self->cancel = g_cancellable_new ();
  self->state = g_strdup ("inactive");

  self->info = g_object_new (PHOSH_TYPE_STATUS_ICON,
                             "visible", TRUE,
                             "pixel-size", 16,
                             NULL);
  phosh_status_icon_set_icon_name (self->info, "video-display-symbolic");
  /* Through the property: phosh does not export
   * phosh_quick_setting_set_status_icon() (see the refresh-rate tile) */
  g_object_set (self, "status-icon", self->info, NULL);

  self->page = phosh_status_page_new ();
  phosh_status_page_set_title (self->page, "External desktop");
  phosh_status_page_set_content (self->page, make_page_content (self));
  /* GTK 3 widgets start hidden; phosh's own pages are visible in their
   * templates. Hidden, the page opened empty. */
  gtk_widget_show (GTK_WIDGET (self->page));
  phosh_quick_setting_set_status_page (PHOSH_QUICK_SETTING (self), self->page);

  g_signal_connect_swapped (self, "clicked", G_CALLBACK (on_clicked), self);

  update_ui (self);
  watch_unit (self);
}


char **g_io_phosh_plugin_stone_desktop_quick_setting_query (void);

void
g_io_module_load (GIOModule *module)
{
  g_type_module_use (G_TYPE_MODULE (module));

  g_io_extension_point_implement (PHOSH_PLUGIN_EXTENSION_POINT_QUICK_SETTING_WIDGET,
                                  STONE_TYPE_DESKTOP_QUICK_SETTING,
                                  PLUGIN_NAME,
                                  10);
}


void
g_io_module_unload (GIOModule *module)
{
}


char **
g_io_phosh_plugin_stone_desktop_quick_setting_query (void)
{
  char *extension_points[] = {PHOSH_PLUGIN_EXTENSION_POINT_QUICK_SETTING_WIDGET, NULL};

  return g_strdupv (extension_points);
}
