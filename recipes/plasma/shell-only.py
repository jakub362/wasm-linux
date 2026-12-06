"""On top of plasma-workspace's slim.py: build only plasmashell, against the
installed libkworkspace, with everything from static-link.sh linked in."""
import re


def edit(path, pairs):
    with open(path) as f:
        s = f.read()
    for old, new in pairs:
        if isinstance(old, re.Pattern):
            s, n = old.subn(new, s)
        else:
            n = s.count(old)
            s = s.replace(old, new)
        if n == 0:
            raise SystemExit(f"{path}: no match for {old!r}")
    with open(path, "w") as f:
        f.write(s)


edit("CMakeLists.txt", [
    (re.compile(r"\nadd_subdirectory\(libkworkspace\)\n.*\Z", re.S),
     "\nfind_package(LibKWorkspace ${PROJECT_DEP_VERSION} CONFIG REQUIRED)\nadd_subdirectory(shell)\n"),
])

# The package structure plugins are installed by plasma-workspace already
# (and get linked in from there).
edit("shell/CMakeLists.txt", [
    ("add_subdirectory(packageplugins)", ""),
    ("add_subdirectory(kconf_update)", ""),
])

with open("shell/CMakeLists.txt", "a") as f:
    f.write('''
# Wasm Linux: no dlopen(), so every plugin and QML module Plasma loads at
# runtime is linked in and registered (recipes/plasma/static-link.sh).
target_sources(plasmashell PRIVATE "${WL_STATIC_DIR}/static_plugins.cpp")
file(STRINGS "${WL_STATIC_DIR}/static_link.txt" _wl_static_link)
target_link_libraries(plasmashell PRIVATE ${_wl_static_link})
''')
