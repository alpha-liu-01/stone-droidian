/*
 * A quick setting that switches the display between 120 Hz and 60 Hz
 * (stone-droidian, docs/roadmap-05-hardware.md item 24).
 *
 * phoc's hwcomposer backend has no way to change the display mode, so the
 * tile asks Qualcomm's composer directly, through
 * /usr/lib/stone/display-mode.py (vendor.display.config IDisplayConfig on
 * hwbinder; it works as the user). The composer switches at its next
 * commit, and the tile redrawing is such a commit. The choice is kept in
 * $XDG_CONFIG_HOME/stone/refresh-rate and applied again when phosh starts.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "phosh-plugin.h"
#include "quick-setting.h"
#include "status-icon.h"

#include <gio/gio.h>
#include <gtk/gtk.h>
#include <stdlib.h>

#define HELPER "/usr/lib/stone/display-mode.py"

#define STONE_TYPE_REFRESH_RATE_QUICK_SETTING (stone_refresh_rate_quick_setting_get_type ())
G_DECLARE_FINAL_TYPE (StoneRefreshRateQuickSetting, stone_refresh_rate_quick_setting,
                      STONE, REFRESH_RATE_QUICK_SETTING, PhoshQuickSetting)

struct _StoneRefreshRateQuickSetting {
  PhoshQuickSetting  parent;

  PhoshStatusIcon   *info;
  int                rate;     /* 60 or 120; 0 while unknown */
  gboolean           busy;
  GCancellable      *cancel;
};

G_DEFINE_TYPE (StoneRefreshRateQuickSetting, stone_refresh_rate_quick_setting,
               PHOSH_TYPE_QUICK_SETTING);


static char *
saved_path (void)
{
  return g_build_filename (g_get_user_config_dir (), "stone", "refresh-rate", NULL);
}


/* The saved choice, or 0 if none */
static int
read_saved (void)
{
  g_autofree char *path = saved_path ();
  g_autofree char *text = NULL;
  int rate;

  if (!g_file_get_contents (path, &text, NULL, NULL))
    return 0;
  rate = atoi (text);
  return (rate == 60 || rate == 120) ? rate : 0;
}


static void
write_saved (int rate)
{
  g_autofree char *path = saved_path ();
  g_autofree char *dir = g_path_get_dirname (path);
  g_autofree char *text = g_strdup_printf ("%d\n", rate);
  g_autoptr (GError) error = NULL;

  g_mkdir_with_parents (dir, 0755);
  if (!g_file_set_contents (path, text, -1, &error))
    g_warning ("Can't save the refresh rate: %s", error->message);
}


static void
update_ui (StoneRefreshRateQuickSetting *self)
{
  g_autofree char *label = NULL;

  if (self->rate)
    label = g_strdup_printf ("%d Hz", self->rate);
  else
    label = g_strdup ("…");

  phosh_status_icon_set_info (self->info, label);
  phosh_status_icon_set_icon_name (self->info, "video-display-symbolic");
  phosh_quick_setting_set_active (PHOSH_QUICK_SETTING (self), self->rate == 120);
  gtk_widget_set_sensitive (GTK_WIDGET (self), !self->busy);
  /* A redraw is the frame at which the composer applies a new mode */
  gtk_widget_queue_draw (GTK_WIDGET (self));
}


/* The rate in the helper's "#<index> <hz> Hz" line, or 0 */
static int
parse_rate (const char *out)
{
  g_auto (GStrv) words = NULL;

  if (out == NULL)
    return 0;
  words = g_strsplit_set (g_strstrip ((char *) out), " \n", -1);
  if (g_strv_length (words) < 2)
    return 0;
  return (int) (g_ascii_strtod (words[1], NULL) + 0.5);
}


typedef void (*HelperDone) (StoneRefreshRateQuickSetting *self, int rate);

typedef struct {
  StoneRefreshRateQuickSetting *self;
  HelperDone                    done;
} HelperCall;


static void
on_helper_done (GObject *source, GAsyncResult *res, gpointer user_data)
{
  HelperCall *call = user_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *out = NULL;
  int rate = 0;

  if (g_subprocess_communicate_utf8_finish (G_SUBPROCESS (source), res, &out, NULL, &error)) {
    if (g_subprocess_get_if_exited (G_SUBPROCESS (source)) &&
        g_subprocess_get_exit_status (G_SUBPROCESS (source)) == 0)
      rate = parse_rate (out);
    else
      g_warning ("%s failed: %s", HELPER, out ? out : "");
  } else if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
    g_object_unref (call->self);
    g_free (call);
    return;
  } else {
    g_warning ("%s: %s", HELPER, error->message);
  }

  call->done (call->self, rate);
  g_object_unref (call->self);
  g_free (call);
}


static void
run_helper (StoneRefreshRateQuickSetting *self, const char *arg1, const char *arg2,
            HelperDone done)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GSubprocess) proc = NULL;
  HelperCall *call;

  proc = g_subprocess_new (G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE,
                           &error, HELPER, arg1, arg2, NULL);
  if (proc == NULL) {
    g_warning ("Can't run %s: %s", HELPER, error->message);
    done (self, 0);
    return;
  }

  call = g_new0 (HelperCall, 1);
  call->self = g_object_ref (self);
  call->done = done;
  g_subprocess_communicate_utf8_async (proc, NULL, self->cancel, on_helper_done, call);
}


static void
on_set_done (StoneRefreshRateQuickSetting *self, int rate)
{
  self->busy = FALSE;
  if (rate)
    self->rate = rate;
  update_ui (self);
}


static void
set_rate (StoneRefreshRateQuickSetting *self, int rate)
{
  self->busy = TRUE;
  update_ui (self);
  run_helper (self, "set", rate == 60 ? "60" : "120", on_set_done);
}


static void
on_get_done (StoneRefreshRateQuickSetting *self, int rate)
{
  int saved = read_saved ();

  self->busy = FALSE;
  self->rate = rate;
  /* Apply the user's choice again: the composer starts at 120 Hz */
  if (rate && saved && saved != rate) {
    g_message ("Refresh rate %d Hz, applying the saved %d Hz", rate, saved);
    set_rate (self, saved);
    return;
  }
  update_ui (self);
}


static void
on_clicked (StoneRefreshRateQuickSetting *self)
{
  int target;

  if (self->busy || self->rate == 0)
    return;

  target = self->rate == 120 ? 60 : 120;
  write_saved (target);
  set_rate (self, target);
}


static void
stone_refresh_rate_quick_setting_dispose (GObject *object)
{
  StoneRefreshRateQuickSetting *self = STONE_REFRESH_RATE_QUICK_SETTING (object);

  g_cancellable_cancel (self->cancel);
  g_clear_object (&self->cancel);

  G_OBJECT_CLASS (stone_refresh_rate_quick_setting_parent_class)->dispose (object);
}


static void
stone_refresh_rate_quick_setting_class_init (StoneRefreshRateQuickSettingClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->dispose = stone_refresh_rate_quick_setting_dispose;
}


static void
stone_refresh_rate_quick_setting_init (StoneRefreshRateQuickSetting *self)
{
  self->cancel = g_cancellable_new ();
  self->info = g_object_new (PHOSH_TYPE_STATUS_ICON,
                             "visible", TRUE,
                             "pixel-size", 16,
                             NULL);
  /* Through the property: phosh does not export
   * phosh_quick_setting_set_status_icon() (its own plugins set it in
   * their UI templates), and a plugin calling it stops phosh at load */
  g_object_set (self, "status-icon", self->info, NULL);
  g_signal_connect_swapped (self, "clicked", G_CALLBACK (on_clicked), self);

  self->busy = TRUE;
  update_ui (self);
  run_helper (self, "get", NULL, on_get_done);
}


char **g_io_phosh_plugin_stone_refresh_rate_quick_setting_query (void);

void
g_io_module_load (GIOModule *module)
{
  g_type_module_use (G_TYPE_MODULE (module));

  g_io_extension_point_implement (PHOSH_PLUGIN_EXTENSION_POINT_QUICK_SETTING_WIDGET,
                                  STONE_TYPE_REFRESH_RATE_QUICK_SETTING,
                                  PLUGIN_NAME,
                                  10);
}


void
g_io_module_unload (GIOModule *module)
{
}


char **
g_io_phosh_plugin_stone_refresh_rate_quick_setting_query (void)
{
  char *extension_points[] = {PHOSH_PLUGIN_EXTENSION_POINT_QUICK_SETTING_WIDGET, NULL};

  return g_strdupv (extension_points);
}
