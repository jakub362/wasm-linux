"""Trim plasma-workspace to the Plasma shell and what it needs.

Run in the source tree. Keeps libkworkspace, the shell's QML components,
plasmashell, plasma-windowed, the look-and-feel package and the plain color
wallpaper; leaves out the KCMs, runners, applets, session management,
lock screen, Xwayland bits and the rest (and the frameworks only they need).
"""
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


# libtaskmanager: org.kde.plasma.activityswitcher (plasma-desktop) links
# PW::LibTaskManager, and Desktop.qml imports that module, so the shell
# cannot load without it (Error Starting Plasma, 2026-12-10).
KEEP = ["libkworkspace", "libtaskmanager", "components", "shell", "plasma-windowed", "lookandfeel", "wallpapers"]

edit("CMakeLists.txt", [
    # No Qt Location/Positioning here (only the weather and night light parts use them).
    ("Concurrent DBus Location Network Positioning Quick QuickWidgets",
     "Concurrent DBus Network Quick QuickWidgets"),
    (re.compile(r"find_package\(KF6 \$\{KF6_MIN_VERSION\} REQUIRED COMPONENTS.*?OPTIONAL_COMPONENTS DocTools\)", re.S),
     "find_package(KF6 ${KF6_MIN_VERSION} REQUIRED COMPONENTS\n"
     "                    Archive Config CoreAddons Crash DBusAddons Declarative GlobalAccel GuiAddons\n"
     "                    I18n IconThemes IdleTime ItemModels KIO Notifications Package Service Solid\n"
     "                    StatusNotifierItem Svg WidgetsAddons WindowSystem XmlGui ColorScheme)"),
    ("find_package(PlasmaActivitiesStats ${PROJECT_DEP_VERSION} REQUIRED)",
     "find_package(PlasmaActivitiesStats ${PROJECT_DEP_VERSION})"),
    ("find_package(KWinDBusInterface CONFIG REQUIRED)", "find_package(KWinDBusInterface CONFIG)"),
    ("find_package(KNightTime ${PROJECT_DEP_VERSION} CONFIG REQUIRED)", "find_package(KNightTime ${PROJECT_DEP_VERSION} CONFIG)"),
    ("find_package(Union ${PROJECT_DEP_VERSION} CONFIG REQUIRED)", "find_package(Union ${PROJECT_DEP_VERSION} CONFIG)"),
    # Only the kept subdirectories.
    (re.compile(r"\nadd_subdirectory\(login-sessions\).*\Z", re.S),
     "\n" + "".join(f"add_subdirectory({d})\n" for d in KEEP)),
])

# Static: libkworkspace's QML module objects (resources, plugin init) have to
# go into its CMake export set too.
edit("libkworkspace/CMakeLists.txt", [("ecm_finalize_qml_module(kworkspace)",
                                       "ecm_finalize_qml_module(kworkspace EXPORT libkworkspaceLibraryTargets)")])

# Same for libtaskmanager (kept above): without EXPORT, its
# taskmanager_resources_1 object target is not in the
# libtaskmanagerLibraryTargets export set and CMake generate fails
# (CI #59, 2026-12-10), which then also breaks plasma-desktop
# (LibTaskManager not found).
edit("libtaskmanager/CMakeLists.txt", [
    (re.compile(r"ecm_finalize_qml_module\(taskmanager[^)]*\)"),
     "ecm_finalize_qml_module(taskmanager EXPORT libtaskmanagerLibraryTargets)"),
    # Upstream lists no headers in taskmanager_LIB_SRCS and never calls
    # qt_extract_metatypes(), unlike libkworkspace above. With a static
    # QML module that leaves AUTOMOC/qmltyperegistrar without the
    # QML_ELEMENT types (TasksModel, ActivityInfo, ...), and the build
    # fails in libtaskmanager (waylandstartuptasksmodel.cpp.o, CI #63:
    # WindowTasksModel has no appId/setFilterByActivity/...). List the
    # headers and extract metatypes like libkworkspace does.
    ("    screencasting.cpp screencasting.h\n    screencastingrequest.cpp screencastingrequest.h\n)",
     "    screencasting.cpp screencasting.h\n    screencastingrequest.cpp screencastingrequest.h\n"
     "    abstracttasksmodel.h abstracttasksmodeliface.h abstracttasksproxymodeliface.h\n"
     "    abstractwindowtasksmodel.h activityinfo.h concatenatetasksproxymodel.h\n"
     "    flattentaskgroupsproxymodel.h launchertasksmodel.h launchertasksmodel_p.h\n"
     "    startuptasksmodel.h taskfilterproxymodel.h taskgroupingproxymodel.h\n"
     "    tasksmodel.h tasktools.h virtualdesktopinfo.h waylandstartuptasksmodel.h\n"
     "    waylandtasksmodel.h windowtasksmodel.h\n)"),
    # Like libkworkspace, extract metatypes after ecm_add_qml_module().
    ("    DEPENDENCIES QtCore\n)",
     "    DEPENDENCIES QtCore\n)\nqt_extract_metatypes(taskmanager)"),
])

# virtualdesktopinfo.cpp unconditionally includes <KX11Extras> and uses
# QNativeInterface::QX11Application for a leftover X11Info helper that
# nothing calls (the Wayland private class is the only backend left).
# KWindowSystem here is built with KWINDOWSYSTEM_X11=OFF, so KX11Extras
# is not installed and QtGui has no QX11Application: the file cannot
# compile (CI #63/#65 libtaskmanager failures). Drop both.
edit("libtaskmanager/virtualdesktopinfo.cpp", [
    ("#include <KWindowSystem>\n#include <KX11Extras>\n", "#include <KWindowSystem>\n"),
    (re.compile(r"namespace X11Info\n\{.*?\n\}\n\n", re.S), ""),
])

# The widget explorer ("Add Widgets") needs KNewStuff and KTextWidgets; the
# keyboard layout switcher needs KWin's D-Bus interfaces.
edit("components/CMakeLists.txt", [("add_subdirectory(shellprivate)\n", ""), ("add_subdirectory(keyboardlayout)\n", "")])

# The image wallpaper needs KNightTime and the task manager library.
edit("wallpapers/CMakeLists.txt", [("add_subdirectory(image)\n", "")])

# Unused includes from Qt's OpenGL module (Qt here is built without it).
edit("shell/desktopview.cpp", [("#include <QOpenGLShaderProgram>\n", "")])
edit("shell/panelview.cpp", [("#include <QOpenGLContext>\n#include <QOpenGLFunctions>\n", "")])
# Unused include of an X11-only KWindowSystem header (KWindowSystem is built without X11).
edit("shell/desktopview.cpp", [("#include <KStartupInfo>\n", "")])
