import QtQuick
// Stub: the real org.kde.plasma.private.shell (plasma-workspace
// components/shellprivate) needs KNewStuff/KTextWidgets, which have no
// recipes here, so slim.py drops it. The widget explorer QML imports
// the module unconditionally; without it "Add Widgets" fails to load.
// This stub gives it an empty widget model instead.
QtObject {
    property var containment
    property string provides
    signal shouldClose()
    property QtObject widgetsModel: QtObject {
        property string filterQuery
        property string filterType
        property string searchTerm
    }
    property var widgetsMenuActions: []
    function addApplet(pluginName) {}
    function removeAllInstances(pluginName) {}
    function filterModel() {}
}
