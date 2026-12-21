/*
 * Test of the GTK stack's lower half (docs/GTK.md): GObject classes, signals and properties, a GIO async read in
 * a main loop, threads, and Pango text drawn with Cairo into a PNG. Usage: pangotest [out.png]
 */
#include <gio/gio.h>
#include <pango/pangocairo.h>
#include <string.h>

static int fails;
#define CHECK(name, cond) do { int ok_ = !!(cond); if (!ok_) fails++; \
	printf("%s %s\n", ok_ ? "ok  " : "FAIL", name); fflush(stdout); } while (0)

#define T_TYPE_THING (t_thing_get_type())
G_DECLARE_FINAL_TYPE(TThing, t_thing, T, THING, GObject)
struct _TThing { GObject parent; int value; double ratio; };
G_DEFINE_TYPE(TThing, t_thing, G_TYPE_OBJECT)
enum { P_0, P_VALUE, P_RATIO };
static guint sig_poke, sig_mixed;
static int finalized;

static void t_set(GObject *o, guint id, const GValue *v, GParamSpec *ps)
{
	(void)ps;
	if (id == P_VALUE) T_THING(o)->value = g_value_get_int(v);
	else T_THING(o)->ratio = g_value_get_double(v);
}
static void t_get(GObject *o, guint id, GValue *v, GParamSpec *ps)
{
	(void)ps;
	if (id == P_VALUE) g_value_set_int(v, T_THING(o)->value);
	else g_value_set_double(v, T_THING(o)->ratio);
}
static void t_finalize(GObject *o) { finalized++; G_OBJECT_CLASS(t_thing_parent_class)->finalize(o); }
static void t_thing_class_init(TThingClass *c)
{
	GObjectClass *o = G_OBJECT_CLASS(c);
	o->set_property = t_set; o->get_property = t_get; o->finalize = t_finalize;
	g_object_class_install_property(o, P_VALUE, g_param_spec_int("value", NULL, NULL, 0, 100, 7, G_PARAM_READWRITE | G_PARAM_CONSTRUCT));
	g_object_class_install_property(o, P_RATIO, g_param_spec_double("ratio", NULL, NULL, 0, 1, .5, G_PARAM_READWRITE));
	sig_poke = g_signal_new("poke", T_TYPE_THING, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_INT);
	sig_mixed = g_signal_new("mixed", T_TYPE_THING, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_BOOLEAN, 3,
		G_TYPE_DOUBLE, G_TYPE_INT64, G_TYPE_STRING);
}
static void t_thing_init(TThing *t) { t->ratio = .25; }

static int poked, swapped, notified, mixed_ok;
static void on_poke(TThing *t, int n, gpointer d) { (void)t; poked += n + GPOINTER_TO_INT(d); }
static void on_poke_short(TThing *t) { (void)t; poked += 1000; }       /* fewer parameters than the signal: usual in GTK code */
static void on_swapped(gpointer d) { swapped += GPOINTER_TO_INT(d); }
static void on_notify(GObject *o, GParamSpec *ps, gpointer d) { (void)o; (void)d; notified += !strcmp(ps->name, "value"); }
static gboolean on_mixed(TThing *t, double a, gint64 b, const char *s, gpointer d)
{
	(void)t; (void)d;
	mixed_ok = a == 1.5 && b == G_GINT64_CONSTANT(0x123456789a) && !strcmp(s, "txt");
	return TRUE;
}

static GMainLoop *loop;
static char *loaded;
static void on_loaded(GObject *src, GAsyncResult *res, gpointer d)
{
	(void)d;
	g_file_load_contents_finish(G_FILE(src), res, &loaded, NULL, NULL, NULL);
	g_main_loop_quit(loop);
}
static gboolean on_timeout(gpointer d) { (void)d; g_main_loop_quit(loop); return G_SOURCE_REMOVE; }
static gpointer thread_fn(gpointer d) { return GINT_TO_POINTER(GPOINTER_TO_INT(d) * 2); }

int main(int argc, char **argv)
{
	const char *out = argc > 1 ? argv[1] : "/tmp/pangotest.png";
	GList *l = NULL;
	for (int i = 0; i < 5; i++) l = g_list_prepend(l, g_strdup_printf("%d", i));
	l = g_list_sort(l, (GCompareFunc)g_strcmp0);
	CHECK("glib list", !strcmp(l->data, "0"));
	g_list_foreach(l, (GFunc)g_free, NULL);         /* the classic one-argument cast */
	g_list_free(l);
	CHECK("glib regex", g_regex_match_simple("^a+b$", "aaab", 0, 0));
	CHECK("glib thread", GPOINTER_TO_INT(g_thread_join(g_thread_new("t", thread_fn, GINT_TO_POINTER(21)))) == 42);

	TThing *t = g_object_new(T_TYPE_THING, NULL);
	CHECK("gobject init", t && t->value == 7 && t->ratio == .25);
	g_signal_connect(t, "poke", G_CALLBACK(on_poke), GINT_TO_POINTER(3));
	g_signal_connect(t, "notify::value", G_CALLBACK(on_notify), NULL);
	g_object_set(t, "value", 42, "ratio", .75, NULL);
	int v; double r;
	g_object_get(t, "value", &v, "ratio", &r, NULL);
	CHECK("gobject properties", v == 42 && r == .75 && notified == 1);
	g_signal_emit(t, sig_poke, 0, 5);
	CHECK("signal", poked == 8);
	g_signal_connect_swapped(t, "poke", G_CALLBACK(on_swapped), GINT_TO_POINTER(9));
	g_signal_connect(t, "poke", G_CALLBACK(on_poke_short), NULL);
	g_signal_emit(t, sig_poke, 0, 1);
	CHECK("signal, short handlers", poked == 8 + 4 + 1000 && swapped == 9);
	gboolean ret = FALSE;
	g_signal_connect(t, "mixed", G_CALLBACK(on_mixed), NULL);
	g_signal_emit(t, sig_mixed, 0, 1.5, G_GINT64_CONSTANT(0x123456789a), "txt", &ret);
	CHECK("signal, double/int64/return", mixed_ok && ret);
	g_object_unref(t);
	CHECK("gobject finalize", finalized == 1);

	g_file_set_contents("/tmp/pangotest.txt", "async", -1, NULL);
	loop = g_main_loop_new(NULL, FALSE);
	GFile *f = g_file_new_for_path("/tmp/pangotest.txt");
	g_file_load_contents_async(f, NULL, on_loaded, NULL);
	g_timeout_add_seconds(20, on_timeout, NULL);
	g_main_loop_run(loop);
	CHECK("gio async", loaded && !strcmp(loaded, "async"));

	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 360, 120);
	cairo_t *cr = cairo_create(s);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 360, 0);
	cairo_pattern_add_color_stop_rgb(g, 0, .1, .2, .5);
	cairo_pattern_add_color_stop_rgb(g, 1, .5, .1, .4);
	cairo_set_source(cr, g);
	cairo_paint(cr);
	PangoLayout *p = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string("DejaVu Sans 20");
	pango_layout_set_font_description(p, fd);
	pango_layout_set_markup(p, "<b>Pango</b> w <i>Wasm</i>\nzażółć gęślą jaźń", -1);
	int w, h;
	pango_layout_get_pixel_size(p, &w, &h);
	CHECK("pango layout", w > 100 && h > 40 && pango_layout_get_unknown_glyphs_count(p) == 0);
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_move_to(cr, 16, 20);
	pango_cairo_show_layout(cr, p);
	CHECK("cairo png", cairo_surface_write_to_png(s, out) == CAIRO_STATUS_SUCCESS);
	printf(fails ? "pangotest: %d failed\n" : "pangotest: all ok\n", fails);
	return fails != 0;
}
