import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

Rectangle {
    id: chipRoot
    property string label
    property bool selected
    signal picked()

    width: chip.implicitWidth + 22
    height: 32
    radius: Math.min(theme.radius, 16)
    color: selected ? theme.accent : Qt.rgba(1, 1, 1, 0.06)
    border.color: selected ? Qt.rgba(1, 1, 1, 0.28) : Qt.rgba(1, 1, 1, 0.16)
    border.width: 1
    opacity: selected ? 0.92 : 1

    Material.theme: Material.Dark
    Material.accent: theme.accent
    Material.roundedScale: theme.radius

    Label {
        id: chip
        anchors.centerIn: parent
        text: label
        color: selected ? theme.accentForeground : "#d5d9ee"
        font.pixelSize: 13
    }

    TapHandler {
        onTapped: chipRoot.picked()
    }
}
