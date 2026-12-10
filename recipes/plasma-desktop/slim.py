"""Trim plasma-desktop to the desktop itself.

Run in the source tree. Keeps the desktop shell package (org.kde.plasma.desktop),
the layout templates, the desktop and panel containments, the panel toolbox
and the show-desktop and minimize-all applets; leaves out the KCMs, runners,
the launcher and task manager applets (they need more of Plasma), the kded
modules and the X11 bits.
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


def optional(name):
    # find_package(<name> ... REQUIRED) -> without REQUIRED
    return (re.compile(r"(find_package\(" + re.escape(name) + r"\b[^)]*?)\s+REQUIRED\)"), r"\1)")


edit("CMakeLists.txt", [
    (re.compile(r"find_package\(KF6 \$\{KF6_MIN_VERSION\} REQUIRED COMPONENTS.*?\n\)", re.S),
     "find_package(KF6 ${KF6_MIN_VERSION} REQUIRED COMPONENTS\n"
     "    Crash Config I18n KIO Notifications GlobalAccel CoreAddons GuiAddons DBusAddons\n"
     "    WidgetsAddons Codecs Package IconThemes XmlGui Svg ColorScheme WindowSystem\n)\n"
     # Static: Plasma's libraries need these too, and their CMake packages don't find them.
     "find_package(Qt6WaylandClient ${QT_MIN_VERSION} CONFIG REQUIRED)\n"
     "find_package(Qt6WaylandClientPrivate ${QT_MIN_VERSION} REQUIRED NO_MODULE)\n"
     "find_package(Wayland REQUIRED COMPONENTS Client)"),
    optional("Plasma5Support"),
    optional("PlasmaActivitiesStats"),
    optional("PolkitQt6-1"),
    optional("LibKLookAndFeel"),
    optional("LibNotificationManager"),
    # LibTaskManager stays REQUIRED: imports/activitymanager (kept, Desktop.qml
    # imports org.kde.plasma.activityswitcher) links PW::LibTaskManager.
    optional("KWinDBusInterface"),
    optional("ScreenSaverDBusInterface"),
    optional("KRunnerAppDBusInterface"),
    optional("KSysGuard"),
    optional("KF6KDED"),
    ("find_package(XCB REQUIRED COMPONENTS XCB)", "find_package(XCB COMPONENTS XCB)"),
    ("pkg_check_modules(XKBREGISTRY xkbregistry REQUIRED IMPORTED_TARGET)",
     "pkg_check_modules(XKBREGISTRY xkbregistry IMPORTED_TARGET)"),
    (re.compile(r'(set_package_properties\(X11 PROPERTIES.*?TYPE )REQUIRED', re.S), r"\1OPTIONAL"),
    # Only the desktop's own parts.
    (re.compile(r"^([ \t]*add_subdirectory\((runners|kcms|knetattach|attica-kde|"
                r"solid-device-automounter|emojier|kded|kaccess|appiumtests|doc)\))", re.M), r"# \1"),
])

edit("applets/CMakeLists.txt", [
    (re.compile(r"^(plasma_install_package\(activitypager|plasma_install_package\(icontasks|"
                r"[ \t]*add_subdirectory\((kicker|kickoff|trash|taskmanager|window-list|pager|"
                r"showActivityManager|kimpanel|keyboardlayout|dwellclicker)\))", re.M), r"# \1"),
])

# The XKB data location is only for the keyboard settings module (not built);
# xkeyboard-config has no pkg-config file here.
edit("ConfigureChecks.cmake", [
    (re.compile(r"pkg_get_variable\(XKBDIR xkeyboard-config xkb_base\).*?\nendif\(\)\n", re.S),
     'set(XKBDIR "/usr/share/X11/xkb")\ninclude(CheckFunctionExists)\n'),
])

# Panel.qml imports org.kde.plasma.workspace.keyboardlayout only for
# Keyboards.KWinVirtualKeyboard.visible (touchingWindowOrKeyboard). That
# module needs KWin's D-Bus interfaces, which have no recipe here, and
# there is no virtual keyboard in the browser: drop the import and use
# false, rather than fail loading the panel (audit 2026-12-10).
edit("desktoppackage/contents/views/Panel.qml", [
    ("import org.kde.plasma.workspace.keyboardlayout as Keyboards\n", ""),
    ("Keyboards.KWinVirtualKeyboard.visible", "false /* no virtual keyboard */"),
])

# imports/activitymanager/switcherbackend.cpp includes <KWindowInfo> but
# never uses the class. That CamelCase header is only generated with
# KWINDOWSYSTEM_X11=ON; here KWindowSystem is Wayland-only, so the include
# is a fatal error (CI #70). Drop it.
edit("imports/activitymanager/switcherbackend.cpp", [
    ("#include <KWindowInfo>\n", ""),
])
