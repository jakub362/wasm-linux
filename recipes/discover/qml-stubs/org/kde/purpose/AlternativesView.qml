// Wasm Linux: KDE Purpose (the "Share" framework) is not built; Discover's share dialog gets an empty view.
import QtQuick

Item {
    property string pluginType
    property var inputData
    signal finished(int error, string message)
    function reset() {}
}
