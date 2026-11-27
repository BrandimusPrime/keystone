import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The Federal Reserve H.6 stock of US money. Month bars are the change in
// each pocket. They are not a map of dollars into a trade.
Item {
    id: root

    readonly property var book: backend.money
    readonly property bool open: book && (book.ready === true || book.down === true)
    visible: open
    implicitHeight: open ? body.implicitHeight + 16 : 0

    readonly property real peak: {
        var parts = book && book.parts ? book.parts : []
        var maxAbs = 0
        for (var i = 0; i < parts.length; ++i)
            maxAbs = Math.max(maxAbs, Math.abs(Number(parts[i].month)))
        return maxAbs > 0 ? maxAbs : 1
    }

    function flow(billions) {
        win.language
        var n = Number(billions)
        var body = Math.abs(n).toLocaleString(Qt.locale(), "f", 1)
        if (n > 0)
            return "+" + body
        if (n < 0)
            return "−" + body
        return body
    }

    function trillions(billions) {
        win.language
        return (Number(billions) / 1000).toLocaleString(Qt.locale(), "f", 3) + "T"
    }

    function whenText(iso) {
        win.language
        if (!iso || String(iso).length < 7)
            return ""
        var parts = String(iso).split("-")
        // QML's monthName is 0-based. The H.6 period is a calendar month, so
        // slice it. A Date would shift October into September in this timezone.
        return Qt.locale().monthName(Number(parts[1]) - 1, Locale.LongFormat) + " " + parts[0]
    }

    Rectangle {
        anchors.fill: parent
        radius: Math.min(theme.radius, 14)
        color: Qt.rgba(1, 1, 1, 0.045)
        border.color: Qt.rgba(1, 1, 1, 0.14)
        border.width: 1
    }

    ColumnLayout {
        id: body
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 8
        spacing: 3

        Label {
            visible: root.book && root.book.down === true && root.book.ready !== true
            text: qsTr("H.6 did not answer.")
            color: "#c5c9e2"
            font.pixelSize: 13
            Layout.fillWidth: true
        }

        RowLayout {
            visible: root.book && root.book.ready === true
            Layout.fillWidth: true
            spacing: 10

            Label {
                text: "M2"
                color: theme.accent
                font.pixelSize: 11
                font.letterSpacing: 1.8
            }
            Label {
                text: root.trillions(root.book.level)
                color: "#f4f6ff"
                font.pixelSize: 18
                font.weight: Font.Medium
            }
            Label {
                text: root.whenText(root.book.asOf)
                color: "#9aa0bd"
                font.pixelSize: 12
                Layout.fillWidth: true
                elide: Text.ElideRight
            }
            Label {
                text: qsTr("%1B this month").arg(root.flow(root.book.month))
                color: Number(root.book.month) < 0 ? "#9ec7ff" : theme.accent
                font.pixelSize: 12
            }
            Label {
                visible: root.book.yearKnown === true
                text: qsTr("%1B this year").arg(root.flow(root.book.year))
                color: Number(root.book.year) < 0 ? "#9ec7ff" : "#c5c9e2"
                font.pixelSize: 12
            }
        }

        Repeater {
            model: root.book && root.book.ready === true ? root.book.parts : 0

            delegate: RowLayout {
                id: row
                required property var modelData
                Layout.fillWidth: true
                spacing: 8

                Label {
                    text: row.modelData.name
                    color: "#c5c9e2"
                    font.pixelSize: 12
                    Layout.preferredWidth: 148
                    elide: Text.ElideRight
                }

                Item {
                    id: track
                    Layout.fillWidth: true
                    Layout.preferredHeight: 8

                    Rectangle {
                        anchors.fill: parent
                        radius: 2
                        color: Qt.rgba(1, 1, 1, 0.08)
                    }

                    Rectangle {
                        property real mag: Math.min(1, Math.abs(Number(row.modelData.month)) / root.peak)
                        property bool up: Number(row.modelData.month) >= 0
                        width: mag > 0 ? Math.max(2, track.width * 0.5 * mag) : 0
                        height: parent.height
                        radius: 2
                        color: up ? theme.accent : "#9ec7ff"
                        x: up ? track.width / 2 : track.width / 2 - width
                    }

                    Rectangle {
                        width: 1
                        height: parent.height
                        x: parent.width / 2
                        color: Qt.rgba(1, 1, 1, 0.28)
                    }
                }

                Label {
                    text: root.flow(row.modelData.month) + "B"
                    color: Number(row.modelData.month) < 0 ? "#9ec7ff" : "#f4f6ff"
                    font.pixelSize: 12
                    Layout.preferredWidth: 72
                    horizontalAlignment: Text.AlignRight
                }
                Label {
                    visible: row.modelData.yearKnown === true
                    text: qsTr("%1B yr").arg(root.flow(row.modelData.year))
                    color: Number(row.modelData.year) < 0 ? "#9ec7ff" : "#9aa0bd"
                    font.pixelSize: 12
                    Layout.preferredWidth: 108
                    horizontalAlignment: Text.AlignRight
                }
            }
        }

        Label {
            visible: root.book && root.book.ready === true
            text: qsTr("Month changes in these pockets add to the change in M2, apart from rounding. H.6 leaves IRA and Keogh accounts out of M2. This is the stock of money, not a map onto a trade.")
            color: "#9aa0bd"
            font.pixelSize: 11
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
    }
}
