"""Trim plasma-workspace to the Plasma shell and what it needs.

Run in the source tree. Keeps libkworkspace, the shell's QML components,
plasmashell, plasma-windowed, the look-and-feel package, the color and
image wallpapers and three KRunner plugins; leaves out the KCMs, the other
runners and applets, session management,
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
# Since plasma 6.8.4.35 also the panel's default applets and the desktop
# context menu (the whole default layout, not just showdesktop/minimizeall):
# - containmentactions: org.kde.contextmenu (right click on the desktop and
#   panel), org.kde.paste (middle click), switchdesktop/switchwindow/
#   switchactivity/applauncher. Without them plasmashell logged "Cannot
#   load 'plasma/containmentactions/org.kde.contextmenu' into a statically
#   linked Qt library" and right click did nothing.
# - applets: kicker (org.kde.plasma.private.kicker, the backend of
#   plasma-desktop's Kickoff), digital-clock (+ libclock's
#   org.kde.plasma.clock), systemtray (+ libdbusmenuqt), the margins
#   separator. libkmpris is org.kde.plasma.private.mpris (task manager
#   media controls).
# - menu: the XDG applications menu (plasma-applications.menu, the
#   category .directory files) that Kickoff's application list is
#   built from (KServiceGroup).
KEEP = ["libkworkspace", "libtaskmanager", "libdbusmenuqt", "libclock", "libkmpris",
        "components", "shell", "plasma-windowed", "lookandfeel", "wallpapers",
        "containmentactions", "applets", "menu", "runners"]

edit("CMakeLists.txt", [
    # No Qt Location/Positioning here (only the weather and night light parts use them).
    ("Concurrent DBus Location Network Positioning Quick QuickWidgets",
     "Concurrent DBus Network Quick QuickWidgets"),
    (re.compile(r"find_package\(KF6 \$\{KF6_MIN_VERSION\} REQUIRED COMPONENTS.*?OPTIONAL_COMPONENTS DocTools\)", re.S),
     "find_package(KF6 ${KF6_MIN_VERSION} REQUIRED COMPONENTS\n"
     "                    Archive Config CoreAddons Crash DBusAddons Declarative GlobalAccel GuiAddons\n"
     "                    I18n IconThemes IdleTime ItemModels KIO Notifications Package Service Solid\n"
     "                    StatusNotifierItem Svg WidgetsAddons WindowSystem XmlGui ColorScheme\n"
     # kicker (Kickoff's backend): KRunner, KIO file widgets; systemtray: JobWidgets;
     # (digital clock: KF6::I18nLocaleData comes with KF6I18n.)
     "                    Runner JobWidgets)"),
    # PlasmaActivitiesStats stays REQUIRED: kicker and plasma-desktop's task
    # manager link it (recipes/plasma-activities-stats, since 6.8.4.35).
    ("find_package(KWinDBusInterface CONFIG REQUIRED)", "find_package(KWinDBusInterface CONFIG)"),
    # KNightTime stays REQUIRED: the image wallpaper (day/night Breeze
    # wallpapers) links it (recipes/knighttime, since plasma 6.8.4.36).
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

# The image wallpaper (org.kde.image: the Breeze "Next" wallpaper from
# recipes/breeze, any picture) since plasma 6.8.4.36; through .35 it was
# trimmed and the desktop got the plain color wallpaper. Not its helper
# program (plasma-apply-wallpaperimage) or Dolphin's "Set as Wallpaper"
# file action plugin. Static: plasmashell links the plugin's backend
# libraries (imageplugin_static, defaultwallpaper) from usr/lib like
# systemtray_static; every internal static library of the kept tree is
# installed (checked against the build dir 2026-12-13).
edit("wallpapers/image/CMakeLists.txt", [
    # set(_SRCS) + add_executable + target_link_libraries, up to the blank line.
    (re.compile(r"set\(plasma-apply-wallpaperimage_SRCS.*?\n\)\n\n", re.S), ""),
    ("add_subdirectory(wallpaperfileitemactionplugin)\n", ""),
    # KDE_INSTALL_KNSRCDIR comes from KF6NewStuff (not built): "Get New
    # Wallpapers" is not offered.
    ("install(FILES wallpaper.knsrc wallpaper-mobile.knsrc DESTINATION ${KDE_INSTALL_KNSRCDIR})\n", ""),
    ("install(TARGETS plasma-apply-wallpaperimage DESTINATION ${KDE_INSTALL_BINDIR})\n", ""),
])
# KRunner plugins for Kickoff's search: applications (services), URLs and
# paths (locations), shell commands (shell). Not Baloo, bookmarks,
# calculator (Qalculate), sessions, web shortcuts, help, kill. Built, but
# not linked into plasmashell yet (recipes/plasma/static-link.sh: with
# them it stops early in its startup).
open("runners/CMakeLists.txt", "w").write(
    "add_subdirectory(services)\nadd_subdirectory(locations)\nadd_subdirectory(shell)\n")

edit("wallpapers/CMakeLists.txt", [
    ("set_property(TARGET plasma_defaultwallpaper PROPERTY POSITION_INDEPENDENT_CODE ON)\n",
     "set_property(TARGET plasma_defaultwallpaper PROPERTY POSITION_INDEPENDENT_CODE ON)\n"
     "install(TARGETS plasma_defaultwallpaper DESTINATION ${KDE_INSTALL_LIBDIR})\n"),
])
edit("wallpapers/image/plugin/CMakeLists.txt", [
    ("set_property(TARGET plasma_wallpaper_imageplugin_static PROPERTY POSITION_INDEPENDENT_CODE ON)\n",
     "set_property(TARGET plasma_wallpaper_imageplugin_static PROPERTY POSITION_INDEPENDENT_CODE ON)\n"
     "install(TARGETS plasma_wallpaper_imageplugin_static DESTINATION ${KDE_INSTALL_LIBDIR})\n"),
])

# Unused includes from Qt's OpenGL module (Qt here is built without it).
edit("shell/desktopview.cpp", [("#include <QOpenGLShaderProgram>\n", "")])
edit("shell/panelview.cpp", [("#include <QOpenGLContext>\n#include <QOpenGLFunctions>\n", "")])
# Unused include of an X11-only KWindowSystem header (KWindowSystem is built without X11).
edit("shell/desktopview.cpp", [("#include <KStartupInfo>\n", "")])


# --- Panel applets and containment actions (plasma 6.8.4.35) ---------------

# Only the applets the default panel layout uses (plus kicker, Kickoff's
# backend plugin); the others need notifications, PipeWire, KSysGuard, ...
with open("applets/CMakeLists.txt", "w") as f:
    f.write("add_subdirectory(kicker)\n"
            "add_subdirectory(digital-clock)\n"
            "add_subdirectory(systemtray)\n"
            "add_subdirectory(margins-separator)\n")

# Static: systemtray_static and dbusmenuqt are internal static libraries
# that the org.kde.plasma.systemtray archive and its QML plugin reference.
# Upstream they end up inside the plugin .so; here plasmashell links the
# installed archives (recipes/plasma/static-link.sh links every
# usr/lib/lib*.a as a fallback), so install them too.
edit("applets/systemtray/CMakeLists.txt", [
    ("set_property(TARGET systemtray_static PROPERTY POSITION_INDEPENDENT_CODE ON)\n",
     "set_property(TARGET systemtray_static PROPERTY POSITION_INDEPENDENT_CODE ON)\n"
     "install(TARGETS systemtray_static DESTINATION ${KDE_INSTALL_LIBDIR})\n"),
])
edit("libdbusmenuqt/CMakeLists.txt", [
    ("add_subdirectory(test)\n", "install(TARGETS dbusmenuqt DESTINATION ${KDE_INSTALL_LIBDIR})\n"),
])
# libkmpris: the library and its QML module, not the kded module (no KDED here).
edit("libkmpris/CMakeLists.txt", [("add_subdirectory(kded)\n", "")])

# Digital clock without ICU (no ICU recipe; Qt is built without it): ICU
# only localizes the city part of time zone names in the time zone list
# (TimeZonesI18n::i18nCity). Use the IANA id's city ("America/New_York" ->
# "New York") instead.
edit("applets/digital-clock/plugin/CMakeLists.txt", [("        ICU::i18n\n        ICU::uc\n", "")])
edit("applets/digital-clock/plugin/timezonesi18n.h", [
    ("#include <unicode/tznames.h>\n", ""),
    ("    QScopedPointer<icu::TimeZoneNames> m_tzNames;\n", ""),
])
edit("applets/digital-clock/plugin/timezonesi18n.cpp", [
    ("#include <unicode/localebuilder.h>\n", ""),
    (re.compile(r"    if \(!m_tzNames\) \{\n        return timezoneId;\n    \}\n\n    icu::UnicodeString result;.*?\n\}\n", re.S),
     "    // Wasm Linux: no ICU; the IANA id's last part is the city.\n"
     "    QString city = timezoneId.section(QLatin1Char('/'), -1);\n"
     "    city.replace(QLatin1Char('_'), QLatin1Char(' '));\n"
     "    return city.isEmpty() ? timezoneId : city;\n}\n"),
    (re.compile(r"\n    const auto locale = icu::Locale\(.*?\n    \}\n", re.S), "\n"),
])

# kicker includes <KX11Extras> for X11-only calls behind
# KWindowSystem::isPlatformX11(); that header is only generated with
# KWINDOWSYSTEM_X11=ON (same as switcherbackend.cpp in plasma-desktop).
for f in ("applets/kicker/dashboardwindow.cpp", "applets/kicker/windowsystem.cpp"):
    edit(f, [
        ("#include <KX11Extras>\n", ""),
        (re.compile(r"KX11Extras::\w+\([^;]*\);"), "(void)0; /* X11 only (KX11Extras), not built */"),
    ])

# One program, one namespace (6.8.4.35). plasmashell links every plugin
# into one module, and a class defined differently in two plugins is an
# ODR clash: static-link.sh renames the second copy's strong symbols, but
# the vtable is a weak symbol the linker picks once, so objects of one
# class get the other class's virtual functions. The local 6.8.4.35 test
# showed it: the digital clock's TimeZoneUtils singleton answered with
# the time zone selector's TimeZoneUtils metaobject ("Property
# 'sortedTimeZones' of object TimeZoneUtils is not a function"). Rename
# the clashing classes in the code added here (QML names unchanged):
# - digital-clock's TimeZoneUtils (vs components/timezoneselector's),
# - kicker's WheelInterceptor (vs plasma-desktop's folder plugin's),
# - kicker's WindowSystem (vs KWindowSystem's Wayland platform plugin's).
# static-link.sh now fails the build on any other such clash.
def rename_class(files, old, new):
    for f in files:
        edit(f, [(re.compile(r"\b" + old + r"\b"), new)])
    edit(files[0], [("    QML_ELEMENT\n", f"    QML_NAMED_ELEMENT({old})\n")])

edit("applets/digital-clock/plugin/timezonemodel.h", [
    ("class TimeZoneUtils : public QObject\n{\n    Q_OBJECT\n    QML_ELEMENT\n",
     "class DigitalClockTimeZoneUtils : public QObject\n{\n    Q_OBJECT\n    QML_NAMED_ELEMENT(TimeZoneUtils)\n"),
])
edit("applets/digital-clock/plugin/timezonemodel.cpp", [
    ("QStringList TimeZoneUtils::sortedTimeZones", "QStringList DigitalClockTimeZoneUtils::sortedTimeZones"),
])
rename_class(["applets/kicker/wheelinterceptor.h", "applets/kicker/wheelinterceptor.cpp"],
             "WheelInterceptor", "KickerWheelInterceptor")
rename_class(["applets/kicker/windowsystem.h", "applets/kicker/windowsystem.cpp"],
             "WindowSystem", "KickerWindowSystem")

# The applauncher containment action's class AppLauncher clashes with
# plasma-desktop's folder plugin's AppLauncher (the desktop's "open URL"
# singleton) the same way; it is not in the default mouse config, so
# leave it out instead.
edit("containmentactions/CMakeLists.txt", [("add_subdirectory(applauncher)\n", "")])

# systemtray and libkmpris generate OrgFreedesktopDBusPropertiesInterface
# from their copy of org.freedesktop.DBus.Properties.xml; KIOGui
# generates a different class of the same name. Give theirs another name
# (one macro for every source of the two targets, moc output included).
edit("applets/systemtray/CMakeLists.txt", [
    ("set_property(TARGET systemtray_static PROPERTY POSITION_INDEPENDENT_CODE ON)\n",
     "set_property(TARGET systemtray_static PROPERTY POSITION_INDEPENDENT_CODE ON)\n"
     "target_compile_definitions(systemtray_static PUBLIC OrgFreedesktopDBusPropertiesInterface=PwOrgFreedesktopDBusPropertiesInterface)\n"),
])
edit("libkmpris/CMakeLists.txt", [
    ("add_library(kmpris SHARED ${libkmpris_SRCS})\n",
     "add_library(kmpris SHARED ${libkmpris_SRCS})\n"
     "target_compile_definitions(kmpris PRIVATE OrgFreedesktopDBusPropertiesInterface=PwOrgFreedesktopDBusPropertiesInterface)\n"),
])
