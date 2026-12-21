/*
 * A small GTK 3 program (docs/GTK.md): a window with a label, a button that counts clicks, a text field and some
 * other widgets. It prints what happens, so a test can follow it.
 */
#include <gtk/gtk.h>

static int clicks;

static void on_click(GtkButton *b, gpointer label)
{
	(void)b;
	char *s = g_strdup_printf("Kliknięcia: %d", ++clicks);
	gtk_label_set_text(GTK_LABEL(label), s);
	g_print("clicked %d\n", clicks);
	g_free(s);
}

static void on_changed(GtkEditable *e, gpointer d)
{
	(void)d;
	g_print("text: %s\n", gtk_entry_get_text(GTK_ENTRY(e)));
}

static gboolean on_drawn(GtkWidget *w, cairo_t *cr, gpointer d)
{
	static gboolean said;
	(void)w; (void)cr; (void)d;
	if (!said)
		g_print("window drawn\n");
	said = TRUE;
	return FALSE;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (!gtk_init_check(&argc, &argv)) {
		g_printerr("gtktest: no display (start one with: startwl gtktest)\n");
		return 1;
	}
	GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	gtk_window_set_title(GTK_WINDOW(win), "GTK 3 w Wasm Linux");
	gtk_window_set_default_size(GTK_WINDOW(win), 420, 260);
	g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);
	g_signal_connect_after(win, "draw", G_CALLBACK(on_drawn), NULL);

	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_container_set_border_width(GTK_CONTAINER(box), 16);
	gtk_container_add(GTK_CONTAINER(win), box);

	GtkWidget *label = gtk_label_new(NULL);
	gtk_label_set_markup(GTK_LABEL(label), "<big><b>Cześć z GTK 3!</b></big>");
	GtkWidget *button = gtk_button_new_with_label("Kliknij mnie");
	g_signal_connect(button, "clicked", G_CALLBACK(on_click), label);
	GtkWidget *entry = gtk_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "Napisz coś");
	g_signal_connect(entry, "changed", G_CALLBACK(on_changed), NULL);
	GtkWidget *scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1);
	gtk_range_set_value(GTK_RANGE(scale), 40);

	gtk_box_pack_start(GTK_BOX(box), label, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(box), button, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), entry, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), gtk_check_button_new_with_label("Natywny Wasm, bez emulatora"), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), scale, FALSE, FALSE, 0);
	gtk_widget_grab_focus(entry);
	gtk_widget_show_all(win);
	g_print("gtktest: GTK %d.%d.%d\n", gtk_get_major_version(), gtk_get_minor_version(), gtk_get_micro_version());
	gtk_main();
	return 0;
}
