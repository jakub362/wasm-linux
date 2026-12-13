"""Trim plasma-desktop to the desktop itself.

Run in the source tree. Keeps the desktop shell package (org.kde.plasma.desktop),
the layout templates, the desktop and panel containments, the panel toolbox
and the default panel's applets (Kickoff, pager, task manager/icontasks,
show desktop, minimize all); leaves out the KCMs, runners, the kded modules
and the X11 bits.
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
     "    WidgetsAddons Codecs Package IconThemes XmlGui Svg ColorScheme WindowSystem\n"
     # Task manager (6.8.4.35): KService, KItemModels.
     "    Service ItemModels\n)\n"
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

# The default panel's applets are built since plasma 6.8.4.35: Kickoff (QML;
# its backend is plasma-workspace's kicker plugin), the task manager with
# its icons-only variant icontasks (a metadata-only package whose
# X-Plasma-RootPath is org.kde.plasma.taskmanager) and the pager.
edit("applets/CMakeLists.txt", [
    (re.compile(r"^(plasma_install_package\(activitypager|"
                r"[ \t]*add_subdirectory\((kicker|trash|window-list|"
                r"showActivityManager|kimpanel|keyboardlayout|dwellclicker)\))", re.M), r"# \1"),
])

# Task manager without libksysguard (no recipe) and libnotificationmanager
# (needs Canberra; not built): KSysGuard only finds a window's parent
# process in the same cgroup (Backend::parentPid, used to match a window
# to its launcher; -1 means "no parent", the upstream fallback), and the
# notification settings only gate the launcher badges (upstream defaults:
# badges shown, no do-not-disturb, nothing blacklisted). The jobs model
# only fed KIO job progress into the task buttons.
edit("applets/taskmanager/CMakeLists.txt", [
    ("                      KSysGuard::ProcessCore\n", ""),
    ("                      PW::LibNotificationManager)", "                      )"),
])
edit("applets/taskmanager/backend.cpp", [
    ("#include <processcore/process.h>\n#include <processcore/processes.h>\n", ""),
    (re.compile(r"qint64 Backend::parentPid\(qint64 pid\) const\n\{\n.*?\n    return -1;\n\}\n\nvoid Backend::setupShortcuts", re.S),
     "qint64 Backend::parentPid(qint64 pid) const\n{\n"
     "    // Wasm Linux: no libksysguard (process/cgroup lookup); upstream's fallback.\n"
     "    Q_UNUSED(pid)\n    return -1;\n}\n\nvoid Backend::setupShortcuts"),
])
edit("applets/taskmanager/smartlauncherbackend.h", [
    ("#include <jobsmodel.h>\n", ""),
    ("    // Application Jobs\n    NotificationManager::JobsModel::Ptr m_jobsModel;\n\n", ""),
])
edit("applets/taskmanager/smartlauncherbackend.cpp", [
    ("#include <settings.h>\n", "#include \"wl_notification_settings.h\"\n"),
    ("    , m_jobsModel(nullptr)\n", ""),
    ("    connect(m_settings, &Settings::settingsChanged, this, &Backend::reload);\n", ""),
    ("    if (!m_jobsModel) {\n        m_jobsModel = JobsModel::createJobsModel();\n        m_jobsModel->init();\n    }\n\n", ""),
])
with open("applets/taskmanager/wl_notification_settings.h", "w") as f:
    f.write("""#pragma once
// Wasm Linux: stand-in for libnotificationmanager's Settings (not built),
// with the upstream defaults of the values the task manager reads.
#include <QDateTime>
#include <QObject>
#include <QStringList>

namespace NotificationManager
{
class Settings
{
public:
    explicit Settings(QObject *parent = nullptr)
    {
        Q_UNUSED(parent)
    }
    QStringList badgeBlacklistedApplications() const
    {
        return {};
    }
    bool notificationsInhibitedByApplication() const
    {
        return false;
    }
    QDateTime notificationsInhibitedUntil() const
    {
        return {};
    }
    bool badgesInTaskManager() const
    {
        return true;
    }
};
}
""")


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

# Kickoff's QML imports two modules with no recipe here (6.8.4.35):
# org.kde.plasma.plasma5support (KickoffSingleton.qml: a PowerDevil data
# source, only read to pick a laptop icon for "Computer" in Places) and
# org.kde.kirigamiaddons.components (Header.qml: the user avatar button).
# A failed import fails the whole file, and KickoffSingleton is used by
# every Kickoff page. Replace the data source with an empty object and
# the avatar with a plain icon button (same behavior: opens the users KCM).
edit("applets/kickoff/KickoffSingleton.qml", [
    ("import org.kde.plasma.plasma5support as P5Support\n", ""),
    (re.compile(r"    readonly property P5Support\.DataSource powerManagement: P5Support\.DataSource \{.*?\n    \}\n", re.S),
     "    // Wasm Linux: no Plasma5Support/PowerDevil; PlacesPage reads data[\"PowerDevil\"].\n"
     "    readonly property var powerManagement: ({ data: ({}) })\n"),
])
edit("applets/kickoff/Header.qml", [
    ("import org.kde.kirigamiaddons.components as KirigamiComponents\n", "import QtQuick.Controls as QQC2\n"),
    ("                KirigamiComponents.AvatarButton {\n",
     "                PC3.ToolButton { // Wasm Linux: no KirigamiAddons AvatarButton\n"
     "                    property string name\n"
     "                    property bool cache\n"
     "                    property url source\n"
     "                    icon.name: \"user-identity\"\n"
     "                    display: QQC2.AbstractButton.IconOnly\n"),
])

# backend.h includes the X11-only <netwm.h> (KWindowSystem's NETWM API,
# only installed with KWINDOWSYSTEM_X11=ON) and uses nothing from it.
edit("applets/taskmanager/backend.h", [("#include <netwm.h>\n", "")])

# The task manager's default launchers are System Settings, Discover, the
# preferred file manager and browser; none of them exist here, so the
# panel showed two generic placeholder icons (local test 6.8.4.35).
# Start with no pinned launchers instead.
edit("applets/taskmanager/main.xml", [
    ("<default>applications:systemsettings.desktop,applications:org.kde.discover.desktop,preferred://filemanager,preferred://browser</default>",
     "<default></default>"),
])
