import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
// Stub base for applet/containment config pages (no KCM host here).
ScrollView {
    property string title
    default property alias content: layout.data
    ColumnLayout { id: layout; width: parent.width }
}
