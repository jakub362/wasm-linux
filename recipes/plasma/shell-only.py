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

# Register the linked-in plugins explicitly (static-link.sh): an unreferenced
# static initializer can be dropped by --gc-sections, and then KPackage finds
# no Plasma/Shell structure and the shell never loads. And with no
# kactivitymanagerd here (plasma-activities is the client library only), tell
# ShellCorona not to abort the shell load waiting for it, as upstream's own
# autotests do.
edit("shell/main.cpp", [
    ("int main(int argc, char *argv[])\n{",
     "extern void wlRegisterStaticPlugins();\n\nint main(int argc, char *argv[])\n{"),
    ("    QApplication app(argc, argv);\n",
     "    QApplication app(argc, argv);\n"
     "    wlRegisterStaticPlugins();\n"
     "    app.setProperty(\"org.kde.KActivities.core.disableAutostart\", true);\n"),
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
# Linking every static library in pulls in duplicate global logging
# category() definitions (e.g. KF6KIOWidgets vs kuriikwsfiltereng_private,
# CI #21); the first definition wins, which is fine for a logging category.
target_link_options(plasmashell PRIVATE -Wl,--allow-multiple-definition)
''')
