pragma Singleton
import QtQuick
// Stub: there is no System Settings / KCM host in the browser build.
// DesktopEditMode.qml and the activity manager import org.kde.kcmutils
// only to open settings pages; without this module Desktop.qml fails
// to load at all (Error Starting Plasma, 2026-12-10).
QtObject {
    function openSystemSettings() {}
    function open() {}
}
