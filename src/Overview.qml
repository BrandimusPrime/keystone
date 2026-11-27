import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Direction of the whole book, by asset class. The first pass falls in as
// glyphs, then the line types. Later passes only retype the line.
Item {
    id: root
    implicitHeight: 136

    readonly property string bank: "ｱｲｳｴｵｶｷｸｹｺｻｼｽｾｿﾀﾁﾂﾃﾄﾅﾆﾇﾈﾉ0123456789↑↓·"
    property string target: ""
    property string line: ""
    property int shown: 0
    property int rainTicks: 0
    property bool raining: false
    property bool typing: false
    property bool played: false
    property bool caretOn: true

    function glyph() {
        return bank.charAt(Math.floor(Math.random() * bank.length))
    }

    function phrase(row) {
        if (row.direction === "Quiet")
            return qsTr("%1 quiet").arg(row.name)
        if (row.direction === "Flat")
            return qsTr("%1 split · %2").arg(row.name).arg(row.lead)
        if (row.direction === "Long")
            return qsTr("%1 up · %2").arg(row.name).arg(row.lead)
        return qsTr("%1 down · %2").arg(row.name).arg(row.lead)
    }

    function boardNote(row) {
        var prints = row.sources ? row.sources.length : 0
        var board = row.reading ? row.reading.length : 0
        if (row.id === "Stock") {
            if (board > 0)
                return ""
            return row.articlesDown ? qsTr("Nasdaq did not answer.") : qsTr("Looking at Nasdaq.")
        }
        if (row.id === "Dex")
            return prints > 0 ? qsTr("The names above are the DexScreener book.") : ""
        if (prints > 0)
            return qsTr("CME's quote board did not answer.")
        return qsTr("CME did not answer. No prices are filled in.")
    }

    readonly property string liveTrend: {
        win.language
        var rows = backend.classes
        var parts = []
        for (var i = 0; i < rows.length; ++i)
            parts.push(phrase(rows[i]))
        return parts.join("    ")
    }

    function follow(text) {
        if (!text)
            return
        if (grabbing) {
            target = text
            raining = false
            typing = false
            shown = text.length
            line = text
            played = true
            return
        }
        if (text === target && !raining && !typing && line === text)
            return
        target = text
        if (!played) {
            played = true
            raining = true
            typing = false
            rainTicks = 0
            shown = 0
            line = ""
            rain.seed()
            return
        }
        if (raining)
            return
        typing = true
        shown = 0
        line = glyph()
    }

    function tick() {
        if (raining) {
            rain.step()
            rainTicks += 1
            if (rainTicks >= 18) {
                raining = false
                typing = target.length > 0
                shown = 0
                line = typing ? glyph() : target
            }
            return
        }
        if (!typing)
            return
        if (shown < target.length) {
            shown += 1
            line = target.slice(0, shown) + (shown < target.length ? glyph() : "")
        } else {
            typing = false
            line = target
        }
    }

    Component.onCompleted: follow(liveTrend)
    onLiveTrendChanged: follow(liveTrend)
    onWidthChanged: {
        if (raining)
            rain.seed()
    }

    Timer {
        interval: 42
        repeat: true
        running: root.raining || root.typing
        onTriggered: root.tick()
    }

    Timer {
        interval: 520
        repeat: true
        running: !root.raining && root.target.length > 0
        onTriggered: root.caretOn = !root.caretOn
    }

    Rectangle {
        anchors.fill: parent
        radius: Math.min(theme.radius, 14)
        color: root.raining ? Qt.rgba(0.02, 0.07, 0.04, 0.55) : Qt.rgba(1, 1, 1, 0.045)
        border.color: root.raining ? Qt.rgba(0.55, 1, 0.72, 0.35) : Qt.rgba(1, 1, 1, 0.14)
        border.width: 1

        Behavior on color {
            ColorAnimation { duration: 360 }
        }
    }

    Canvas {
        id: rain
        anchors.fill: parent
        anchors.margins: 1
        visible: root.raining
        property var cols: []

        function seed() {
            var list = []
            var gap = 15
            var count = Math.max(8, Math.floor(width / gap))
            for (var i = 0; i < count; ++i) {
                var glyphs = []
                for (var j = 0; j < 6; ++j)
                    glyphs.push(root.glyph())
                list.push({ x: 6 + i * gap, y: Math.random() * Math.max(height, 40), glyphs: glyphs })
            }
            cols = list
            requestPaint()
        }

        function step() {
            if (!cols || cols.length === 0 || width < 8)
                seed()
            if (!cols)
                return
            for (var i = 0; i < cols.length; ++i) {
                var col = cols[i]
                col.y += 13
                if (col.y - col.glyphs.length * 13 > height)
                    col.y = 12
                col.glyphs.unshift(root.glyph())
                if (col.glyphs.length > 7)
                    col.glyphs.pop()
            }
            requestPaint()
        }

        onPaint: {
            var ctx = getContext("2d")
            ctx.clearRect(0, 0, width, height)
            ctx.font = "13px monospace"
            if (!cols)
                return
            for (var i = 0; i < cols.length; ++i) {
                var col = cols[i]
                for (var j = 0; j < col.glyphs.length; ++j) {
                    var gy = col.y - j * 13
                    if (gy < 8 || gy > height - 2)
                        continue
                    if (j === 0)
                        ctx.fillStyle = theme.accent
                    else
                        ctx.fillStyle = Qt.rgba(0.55, 0.95, 0.7, Math.max(0.05, 0.62 - j * 0.1))
                    ctx.fillText(col.glyphs[j], col.x, gy)
                }
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: 12
        anchors.rightMargin: 12
        anchors.topMargin: 8
        anchors.bottomMargin: 8
        spacing: 6

        Label {
            text: qsTr("Overview")
            color: root.raining ? "#b7ffd2" : theme.accent
            font.pixelSize: 11
            font.letterSpacing: 1.8
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 8
            opacity: root.raining ? 0 : 1

            Behavior on opacity {
                NumberAnimation { duration: 280 }
            }

            Repeater {
                model: backend.classes

                delegate: Rectangle {
                    id: cell
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    radius: Math.min(theme.radius, 10)
                    color: hover.hovered ? Qt.rgba(1, 1, 1, 0.07) : Qt.rgba(1, 1, 1, 0.035)
                    border.width: 1
                    border.color: backend.assetId === modelData.id ? theme.accent : Qt.rgba(1, 1, 1, 0.1)

                    function openAt() {
                        var point = cell.mapToItem(Overlay.overlay, 0, cell.height + 4)
                        var wide = Overlay.overlay.width
                        var tall = Overlay.overlay.height
                        menu.x = Math.max(8, Math.min(point.x, wide - menu.width - 8))
                        menu.y = point.y + menu.height > tall - 8
                                ? Math.max(8, point.y - cell.height - menu.height - 8)
                                : Math.max(8, point.y)
                        menu.open()
                    }

                    HoverHandler { id: hover }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: function (mouse) {
                            if (mouse.x > cell.width - 28 && mouse.y < 26)
                                cell.openAt()
                            else
                                backend.setAsset(backend.assetId === cell.modelData.id ? "" : cell.modelData.id)
                        }
                    }

                    Timer {
                        id: openTimer
                        interval: 240
                        repeat: false
                        onTriggered: cell.openAt()
                    }

                    Component.onCompleted: {
                        if (openSources === cell.modelData.id)
                            openTimer.start()
                    }

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 2

                        RowLayout {
                            Layout.fillWidth: true
                            Label {
                                text: cell.modelData.name
                                color: "#9aa0bd"
                                font.pixelSize: 11
                                font.letterSpacing: 1.1
                                font.capitalization: Font.AllUppercase
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                            }
                            Label {
                                text: cell.modelData.direction === "Long" ? "▲"
                                      : cell.modelData.direction === "Short" ? "▼"
                                      : cell.modelData.direction === "Flat" ? "◆" : "·"
                                color: cell.modelData.direction === "Long" ? theme.accent
                                       : cell.modelData.direction === "Short" ? "#9ec7ff" : "#9aa0bd"
                                font.pixelSize: 13
                            }
                            Label {
                                text: "▾"
                                color: menu.opened ? theme.accent : "#9aa0bd"
                                font.pixelSize: 12
                            }
                        }

                        Label {
                            text: (cell.modelData.direction === "Long" ? qsTr("Up")
                                   : cell.modelData.direction === "Short" ? qsTr("Down")
                                   : cell.modelData.direction === "Flat" ? qsTr("Split")
                                   : qsTr("Quiet"))
                                  + (cell.modelData.lead ? " · " + cell.modelData.lead : "")
                            color: "#f4f6ff"
                            font.pixelSize: 13
                            font.weight: Font.Medium
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                        }

                        Label {
                            text: cell.modelData.direction === "Quiet" ? "—"
                                  : win.countText(cell.modelData.longs) + "↑  " + win.countText(cell.modelData.shorts) + "↓"
                            color: "#9aa0bd"
                            font.pixelSize: 11
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.topMargin: 2
                            implicitHeight: 3
                            radius: 2
                            color: Qt.rgba(1, 1, 1, 0.08)

                            Rectangle {
                                property real bias: Math.max(-1, Math.min(1, Number(cell.modelData.bias)))
                                width: Math.abs(bias) * parent.width / 2
                                height: parent.height
                                x: bias >= 0 ? parent.width / 2 : parent.width / 2 - width
                                radius: 2
                                color: bias > 0 ? theme.accent : bias < 0 ? "#9ec7ff" : "transparent"
                            }
                        }
                    }

                    Popup {
                        id: menu
                        parent: Overlay.overlay
                        modal: false
                        padding: 10
                        width: 340
                        height: Math.min(460, sheet.implicitHeight + 28)
                        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

                        background: Rectangle {
                            color: Qt.rgba(0.09, 0.10, 0.13, 1)
                            radius: Math.min(theme.radius, 12)
                            border.color: Qt.rgba(1, 1, 1, 0.18)
                            border.width: 1
                        }

                        Flickable {
                            anchors.fill: parent
                            contentWidth: width
                            contentHeight: sheet.implicitHeight
                            clip: true
                            flickableDirection: Flickable.VerticalFlick
                            boundsBehavior: Flickable.StopAtBounds

                            Column {
                                id: sheet
                                width: parent.width
                                spacing: 6
                                bottomPadding: 8

                                Label {
                                    text: cell.modelData.name
                                    color: theme.accent
                                    font.pixelSize: 11
                                    font.letterSpacing: 1.4
                                }

                                Label {
                                    text: cell.modelData.homeTitle
                                    color: "#f4f6ff"
                                    font.pixelSize: 13
                                    font.underline: true
                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: Qt.openUrlExternally(cell.modelData.home)
                                    }
                                }

                                Label {
                                    width: sheet.width
                                    text: qsTr("The side is the count of these prints.")
                                    color: "#9aa0bd"
                                    font.pixelSize: 11
                                    wrapMode: Text.Wrap
                                }

                                Label {
                                    visible: !cell.modelData.sources || cell.modelData.sources.length === 0
                                    text: qsTr("No counted name on this pass.")
                                    color: "#9aa0bd"
                                    font.pixelSize: 12
                                }

                                Repeater {
                                    model: cell.modelData.sources

                                    delegate: Row {
                                        id: sourceRow
                                        required property var modelData
                                        width: sheet.width
                                        spacing: 6

                                        Label {
                                            width: 14
                                            text: sourceRow.modelData.side === "Long" ? "▲" : "▼"
                                            color: sourceRow.modelData.side === "Long" ? theme.accent : "#9ec7ff"
                                            font.pixelSize: 12
                                        }
                                        Label {
                                            width: 78
                                            text: sourceRow.modelData.symbol
                                            color: "#f4f6ff"
                                            font.pixelSize: 12
                                            elide: Text.ElideRight
                                        }
                                        Label {
                                            width: 70
                                            text: sourceRow.modelData.snapshot ? win.amount(sourceRow.modelData.figure, 1) + "%" : win.amount(sourceRow.modelData.figure, 1)
                                            color: "#c5c9e2"
                                            font.pixelSize: 12
                                            horizontalAlignment: Text.AlignRight
                                        }
                                        Label {
                                            width: Math.max(40, sheet.width - 180)
                                            text: sourceRow.modelData.url ? String(sourceRow.modelData.url).replace("https://", "") : "—"
                                            color: sourceRow.modelData.url ? theme.accent : "#9aa0bd"
                                            font.pixelSize: 11
                                            font.underline: sourceRow.modelData.url !== ""
                                            elide: Text.ElideRight
                                            MouseArea {
                                                anchors.fill: parent
                                                enabled: sourceRow.modelData.url !== ""
                                                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                                onClicked: Qt.openUrlExternally(sourceRow.modelData.url)
                                            }
                                        }
                                    }
                                }

                                Label {
                                    visible: cell.modelData.more > 0
                                    text: qsTr("%n more counted", "", cell.modelData.more)
                                    color: "#9aa0bd"
                                    font.pixelSize: 11
                                }

                                Label {
                                    visible: cell.modelData.id === "Stock"
                                    text: qsTr("Nasdaq dollar volume")
                                    color: theme.accent
                                    font.pixelSize: 11
                                    font.letterSpacing: 1.4
                                    topPadding: 4
                                }

                                Label {
                                    width: sheet.width
                                    visible: String(cell.modelData.boardAsOf || "").length > 0
                                    text: cell.modelData.boardAsOf || ""
                                    color: "#9aa0bd"
                                    font.pixelSize: 11
                                    wrapMode: Text.Wrap
                                }

                                Label {
                                    width: sheet.width
                                    visible: root.boardNote(cell.modelData).length > 0
                                    text: root.boardNote(cell.modelData)
                                    color: "#9aa0bd"
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }

                                Repeater {
                                    model: cell.modelData.reading

                                    delegate: Label {
                                        id: article
                                        required property var modelData
                                        width: sheet.width
                                        text: article.modelData.title
                                        color: "#d5d9ee"
                                        font.pixelSize: 12
                                        font.underline: true
                                        wrapMode: Text.Wrap
                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: Qt.openUrlExternally(article.modelData.url)
                                        }
                                    }
                                }

                                Label {
                                    width: sheet.width
                                    text: qsTr("A venue figure is not a signal and does not change the side.")
                                    color: "#9aa0bd"
                                    font.pixelSize: 11
                                    wrapMode: Text.Wrap
                                }
                            }
                        }
                    }
                }
            }
        }

        Label {
            Layout.fillWidth: true
            visible: !root.raining
            text: root.line + (root.caretOn && root.target.length > 0 ? "█" : "")
            color: "#d7ffe8"
            font.family: "monospace"
            font.pixelSize: 12
            elide: Text.ElideRight
        }
    }
}
