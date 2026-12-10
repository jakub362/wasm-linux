import QtQuick
import QtQuick.Layouts
// Stub base for applet/containment config pages (no KCM host here).
Item {
    property string title
    default property alias content: layout.data
    ColumnLayout { id: layout; anchors.fill: parent }
}
