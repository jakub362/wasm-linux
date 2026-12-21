# The GTK stack on Wasm Linux

Static libraries for GTK programs, and later for a native Firefox (docs/FIREFOX-NATIVE.md): libpng, libjpeg-turbo,
FreeType, Fontconfig, FriBidi, PCRE2, GLib (with GObject and GIO), HarfBuzz, Cairo, Pango, gdk-pixbuf, ATK and
GTK 3.24 (Wayland only).

**Where they are.** In their own staging tree, `$WL_DEPS/gtk`, not `$WL_DEPS/usr`: Qt and KDE would find them there and
stop using the copies they are tested with. Recipes source `pkgtools/gtk-env.sh` for `wl_gtk_meson`, `wl_gtk_cmake`
and their install functions.

**Function pointer casts.** Wasm traps when a function is called through a pointer of another type. GLib does that by
design: `(GFunc)g_free`, `class_init` functions with one parameter, signal handlers that leave out the parameters they
don't need. Link programs with `WL_FPCAST=1` (pkgtools/wasm-cc): Binaryen's `fpcast-emu` pass gives every function in
the table a wrapper of one common type and makes every indirect call use it.

- The program grows by about 7% (pangotest), and indirect calls get slower (not measured yet).
- 24 parameters at most (`WL_FPCAST_ARGS`).
- Don't mix it with `dlopen()` plugins: a plugin is a module of its own and doesn't know the common type.

**libffi.** GObject's generic signal marshaller needs calls with any mix of types. The stack has its own build of
recipes/libffi, which makes them through that common type, so it only works in programs linked with `WL_FPCAST=1`.
It has no closures, so there is no libgirepository.

**At run time** a program needs the package `gtk3` (settings schemas), which brings `fontconfig` (the configuration),
`fonts-dejavu` and `xkb-data`.

**Test:** `pkg install pangotest; pangotest` checks lists, regexes, threads, classes, properties, signals (short handlers,
double and int64 arguments, return values), an asynchronous GIO read, and draws text with Pango and Cairo into a PNG.

`pkg install tinywl gtktest; startwl gtktest` opens a GTK 3 window (label, button, text field, check box, slider);
`test/gtk-test.mjs` runs it in headless Chrome, clicks the button and types into the field.

**Not there:** GTK's command line tools, printing (the file backend is built but not linked in), icon themes other than
the icons GTK carries, SVG icons (they need librsvg, which is Rust), the accessibility bus.
