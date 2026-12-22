# The GTK stack on Wasm Linux

Static libraries for GTK programs, and later for a native Firefox (docs/FIREFOX-NATIVE.md): libpng, libjpeg-turbo,
FreeType, Fontconfig, FriBidi, PCRE2, GLib (with GObject and GIO), HarfBuzz, Cairo, Pango, gdk-pixbuf, ATK and
GTK 3.24 (Wayland only).

**Where they are.** In their own staging tree, `$WL_DEPS/gtk`, not `$WL_DEPS/usr`: Qt and KDE would find them there and
stop using the copies they are tested with. Recipes source `pkgtools/gtk-env.sh` for `wl_gtk_meson`, `wl_gtk_cmake`
and their install functions.

**Function pointer casts.** Wasm traps when a function is called through a pointer of another type. GLib does that by
design: `(GFunc)g_free`, `class_init` functions with one parameter, signal handlers that leave out the parameters they
don't need. Link programs with `WL_FPCAST=1`: `pkgtools/wasm-fpcast.c` then gives every function in the table a wrapper
of one common type (24 integers of 64 bits), in a second table. An indirect call first asks whether the function has
the type it expects (`ref.test`) and calls it as usual; only a call that would trap goes through the wrapper.

- Needs a browser with Wasm GC's `ref.test`: Chrome 119, Firefox 120, Safari 18.2 or later.
- 24 parameters at most, integers and floats only.
- Don't mix it with `dlopen()` plugins: their functions have no wrappers, so only calls with the right type work.
- Binaryen's `fpcast-emu` pass was used before. It converts the arguments of every call and needs many times the
  program's size in memory, too much for a browser.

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
