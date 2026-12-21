# Helpers for the GTK stack recipes (sourced by them; docs/GTK.md).
# The stack lives in its own staging tree, $WL_GTK = $WL_DEPS/gtk, not in $WL_DEPS/usr: Qt and KDE look for
# libpng, freetype, harfbuzz, fontconfig and glib there and would switch away from the copies they are tested with.
# Programs are still configured with --prefix=/usr; only the .pc files say /gtk/usr (pkg-config puts $WL_DEPS in front).
export WL_GTK="$WL_DEPS/gtk"
export WL_GTK_CROSS="$WL_OUT/meson-gtk.ini"
mkdir -p "$WL_GTK/usr/include" "$WL_GTK/usr/lib/pkgconfig"
sed -e "s|'-I$WL_DEPS/usr/include'|'-I$WL_GTK/usr/include', '-I$WL_DEPS/usr/include'|" \
	-e "s|'-L$WL_DEPS/usr/lib'|'-L$WL_GTK/usr/lib', '-L$WL_DEPS/usr/lib'|" \
	-e "s|^pkg_config_libdir = .*|pkg_config_libdir = ['$WL_GTK/usr/lib/pkgconfig', '$WL_GTK/usr/share/pkgconfig', '$WL_DEPS/usr/lib/pkgconfig', '$WL_DEPS/usr/share/pkgconfig']|" \
	-e "s|^pkg-config = .*|&\nglib-compile-resources = '$(command -v glib-compile-resources)'\nglib-compile-schemas = '$(command -v glib-compile-schemas)'\nglib-genmarshal = '$(command -v glib-genmarshal)'\nglib-mkenums = '$(command -v glib-mkenums)'\ngdbus-codegen = '$(command -v gdbus-codegen)'|" \
	"$WL_MESON_CROSS" > "$WL_GTK_CROSS"

# .pc files: prefix=/usr -> /gtk/usr
wl_gtk_fixpc() {
	local f
	for f in "$WL_GTK"/usr/lib/pkgconfig/*.pc "$WL_GTK"/usr/share/pkgconfig/*.pc; do
		[ -f "$f" ] && sed -i -E 's#^((exec_)?prefix|libdir|includedir|datadir|bindir)=/usr#\1=/gtk/usr#' "$f"
	done
	return 0
}
wl_gtk_meson() {
	WL_MESON_CROSS="$WL_GTK_CROSS" wl_meson "$@"
}
wl_gtk_meson_install() {
	wl_meson_install "$WL_GTK" && wl_gtk_fixpc
}
wl_gtk_cmake() {
	wl_cmake -DCMAKE_FIND_ROOT_PATH="$WL_GTK/usr;$WL_DEPS/usr" "$@"
}
wl_gtk_cmake_install() {
	wl_cmake_install "$WL_GTK" && wl_gtk_fixpc
}
export -f wl_gtk_fixpc wl_gtk_meson wl_gtk_meson_install wl_gtk_cmake wl_gtk_cmake_install
