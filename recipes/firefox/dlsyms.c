/*
 * What Firefox looks up with dlsym(RTLD_DEFAULT) in GTK and its libraries, which are linked into the program here
 * (pkgtools/rt/dlfcn.c). dlsym() finds nothing else.
 */
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H
#include FT_LCD_FILTER_H
#include <gdk/gdkwayland.h>
#include <gio/gunixfdlist.h>
#include <gtk/gtk.h>
#include <wayland-client.h>

#define F(name) { #name, (void *)name }

const struct { const char *name; void *addr; } __wl_dlsym_table[] = {
	F(FT_Done_MM_Var),
	F(FT_Get_MM_Var),
	F(FT_Get_Var_Design_Coordinates),
	F(FT_Library_SetLcdFilter),
	F(FT_Set_Var_Design_Coordinates),
	F(cairo_surface_set_device_scale),
	F(g_log_set_writer_func),
	F(g_log_writer_default),
	F(g_unix_fd_list_append),
	F(g_unix_fd_list_new),
	F(g_unix_fd_list_new_from_array),
	F(gdk_device_get_seat),
	F(gdk_display_get_monitor),
	F(gdk_display_get_monitor_at_window),
	F(gdk_event_is_scroll_stop_event),
	F(gdk_monitor_get_refresh_rate),
	F(gdk_seat_ungrab),
	F(gdk_wayland_display_get_type),
	F(gdk_wayland_display_prefers_ssd),
	F(gdk_wayland_monitor_get_wl_output),
	F(gdk_wayland_window_add_frame_callback_surface),
	F(gdk_wayland_window_export_handle),
	F(gdk_wayland_window_remove_frame_callback_surface),
	F(gdk_wayland_window_set_application_id),
	F(gdk_wayland_window_unexport_handle),
	F(gdk_window_fullscreen_on_monitor),
	F(gdk_window_move_to_rect),
	F(gtk_drag_cancel),
	F(gtk_file_filter_to_gvariant),
	F(gtk_menu_popup_at_rect),
	F(gtk_paper_size_new_from_ipp),
	F(gtk_settings_reset_property),
	F(gtk_style_context_set_scale),
	F(gtk_style_context_to_string),
	F(gtk_widget_class_get_css_name),
	F(gtk_widget_path_iter_get_object_name),
	F(gtk_widget_path_iter_set_object_name),
	F(gtk_widget_path_to_string),
	F(wl_display_connect),
	F(wl_display_disconnect),
	F(wl_display_roundtrip),
	{ "wl_fixes_interface", (void *)&wl_fixes_interface },
	{ 0, 0 }
};
