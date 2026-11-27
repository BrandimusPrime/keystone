import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1180
    height: 760
    minimumWidth: 860
    minimumHeight: 560
    visible: true
    title: "Keystone"
    color: "transparent"

    Material.theme: Material.Dark
    Material.accent: theme.accent
    Material.roundedScale: theme.radius

    property bool helpVisible: false
    // Read so dates and numbers repaint when Omarchy's language changes.
    readonly property string language: translator.language

    function amount(value, digits) {
        win.language
        return Number(value).toLocaleString(Qt.locale(), "f", digits)
    }

    function units(value) {
        var abs = Math.abs(Number(value))
        var digits = abs >= 100 ? 1 : abs >= 1 ? 2 : 4
        return win.amount(value, digits)
    }

    function whenText(ms) {
        win.language
        if (!ms)
            return "—"
        return new Date(ms).toLocaleString(Qt.locale(), Locale.ShortFormat)
    }

    function countText(value) {
        win.language
        return Number(value).toLocaleString(Qt.locale(), "f", 0)
    }

    function priceText(value) {
        var abs = Math.abs(Number(value))
        var digits = 2
        if (abs < 1)
            digits = 4
        if (abs < 0.001)
            digits = 6
        if (abs < 0.00001)
            digits = 8
        return win.amount(value, digits)
    }

    function compactUsd(value) {
        win.language
        var n = Number(value)
        var abs = Math.abs(n)
        if (abs >= 1e9)
            return win.amount(n / 1e9, 1) + "B"
        if (abs >= 1e6)
            return win.amount(n / 1e6, 1) + "M"
        if (abs >= 1e3)
            return win.amount(n / 1e3, 1) + "K"
        return win.amount(n, 0)
    }

    function signedMove(value) {
        var n = Number(value)
        var text = win.amount(n, 1) + "%"
        if (n > 0)
            text = "+" + text
        return text
    }

    function dexLine(row) {
        win.language
        var parts = [
            win.priceText(row.price),
            qsTr("Liquidity %1").arg(win.compactUsd(row.liquidity)),
            qsTr("24h volume %1").arg(win.compactUsd(row.volume))
        ]
        if (row.hourKnown)
            parts.push(qsTr("1h %1").arg(win.signedMove(row.hourChange)))
        if (row.dayKnown)
            parts.push(qsTr("24h %1").arg(win.signedMove(row.dayChange)))
        return parts.join(" · ")
    }

    function refreshNow() {
        reform.play()
        backend.primaryAction()
    }

    Connections {
        target: backend
        function onLiveReady() { reform.receive() }
    }

    Shortcut { sequence: "?"; context: Qt.ApplicationShortcut; onActivated: win.helpVisible = !win.helpVisible }
    Shortcut { sequence: "Q"; context: Qt.ApplicationShortcut; onActivated: Qt.quit() }
    Shortcut { sequence: "Space"; context: Qt.ApplicationShortcut; onActivated: win.refreshNow() }
    Shortcut { sequence: "R"; context: Qt.ApplicationShortcut; onActivated: win.refreshNow() }
    Shortcut { sequence: "1"; context: Qt.ApplicationShortcut; onActivated: backend.setFilter("") }
    Shortcut { sequence: "2"; context: Qt.ApplicationShortcut; onActivated: backend.setFilter("Long") }
    Shortcut { sequence: "3"; context: Qt.ApplicationShortcut; onActivated: backend.setFilter("Short") }
    Shortcut { sequence: "4"; context: Qt.ApplicationShortcut; onActivated: backend.setAsset("Forex") }
    Shortcut { sequence: "5"; context: Qt.ApplicationShortcut; onActivated: backend.setAsset("Future") }
    Shortcut { sequence: "6"; context: Qt.ApplicationShortcut; onActivated: backend.setAsset("Stock") }
    Shortcut { sequence: "7"; context: Qt.ApplicationShortcut; onActivated: backend.setAsset("Dex") }
    Shortcut { sequence: "0"; context: Qt.ApplicationShortcut; onActivated: backend.setAsset("") }
    Shortcut { sequence: "Left"; context: Qt.ApplicationShortcut; onActivated: backend.previousMarket() }
    Shortcut { sequence: "Right"; context: Qt.ApplicationShortcut; onActivated: backend.nextMarket() }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true

        // The slab is only partly opaque so the compositor can blur the
        // desktop through it. Panels sit on top as thinner glass.
        Rectangle {
            anchors.fill: parent
            color: Qt.rgba(0.05, 0.06, 0.08, 0.62)
            border.color: Qt.rgba(1, 1, 1, 0.22)
            border.width: 1

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 1
                color: Qt.rgba(1, 1, 1, 0.45)
            }
        }

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 28
            spacing: 16

            RowLayout {
                Layout.fillWidth: true
                spacing: 12

                Label {
                    text: "Keystone"
                    color: theme.accent
                    font.pixelSize: 13
                    font.letterSpacing: 1.6
                    Layout.alignment: Qt.AlignVCenter
                }

                Item { Layout.fillWidth: true }

                Rectangle {
                    id: refresh
                    property bool hovered: false
                    property bool hot: backend.busy || reform.running
                    Layout.alignment: Qt.AlignVCenter
                    Layout.preferredHeight: 32
                    Layout.preferredWidth: refreshRow.implicitWidth + 22
                    radius: Math.min(theme.radius, 16)
                    color: hot ? theme.accent : (hovered ? Qt.rgba(1, 1, 1, 0.1) : Qt.rgba(1, 1, 1, 0.06))
                    border.color: hot ? Qt.rgba(1, 1, 1, 0.28) : (hovered ? theme.accent : Qt.rgba(1, 1, 1, 0.16))
                    border.width: 1

                    Behavior on color {
                        ColorAnimation { duration: 160 }
                    }

                    Row {
                        id: refreshRow
                        anchors.centerIn: parent
                        spacing: 8

                        Rectangle {
                            width: 7
                            height: 7
                            radius: 3.5
                            anchors.verticalCenter: parent.verticalCenter
                            color: refresh.hot ? theme.accentForeground : theme.accent
                            SequentialAnimation on opacity {
                                loops: Animation.Infinite
                                running: true
                                NumberAnimation { to: 0.35; duration: refresh.hot ? 380 : 1100 }
                                NumberAnimation { to: 1; duration: refresh.hot ? 380 : 1100 }
                            }
                        }

                        Label {
                            text: qsTr("Refresh")
                            color: refresh.hot ? theme.accentForeground : "#f4f6ff"
                            font.pixelSize: 13
                            font.letterSpacing: 0.4
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onContainsMouseChanged: refresh.hovered = containsMouse
                        onClicked: win.refreshNow()
                    }
                }
            }

            Item {
                id: board
                Layout.fillWidth: true
                Layout.fillHeight: true

                ColumnLayout {
                    id: boardBody
                    anchors.fill: parent
                    spacing: 16

            RowLayout {
                Layout.fillWidth: true
                spacing: 18

                ColumnLayout {
                    spacing: 4
                    Layout.fillWidth: true

                    Label {
                        text: win.countText(backend.signalCount)
                        color: "#f4f6ff"
                        font.pixelSize: 42
                        font.weight: Font.Medium
                    }

                    Label {
                        text: qsTr("%n signals", "", backend.signalCount)
                        color: "#c5c9e2"
                        font.pixelSize: 14
                    }

                    Label {
                        text: qsTr("%1 long · %2 short").arg(win.countText(backend.longCount)).arg(win.countText(backend.shortCount))
                        color: "#f4f6ff"
                        font.pixelSize: 14
                    }

                    Label {
                        text: win.amount(backend.longNotional, 0) + " / " + win.amount(backend.shortNotional, 0)
                        color: "#9aa0bd"
                        font.pixelSize: 13
                        visible: backend.longNotional > 0 || backend.shortNotional > 0
                    }

                    Label {
                        text: qsTr("As of %1").arg(win.whenText(backend.asOfMs))
                        color: "#9aa0bd"
                        font.pixelSize: 13
                    }
                }

                ColumnLayout {
                    spacing: 4
                    Layout.alignment: Qt.AlignTop

                    Label {
                        text: backend.feed
                        color: theme.accent
                        font.pixelSize: 13
                    }
                    Label {
                        text: backend.activity !== "" ? backend.activity
                              : (backend.marketId === "" ? qsTr("All markets") : backend.venueLabel(backend.marketId))
                        color: "#f4f6ff"
                        font.pixelSize: 18
                    }
                    Label {
                        text: backend.cadence + " · " + backend.barSize
                        color: "#c5c9e2"
                        font.pixelSize: 13
                    }
                    Label {
                        text: qsTr("Hold %1").arg(backend.holdText) + " · " + qsTr("Look back %1").arg(backend.horizonText)
                        color: theme.accent
                        font.pixelSize: 13
                    }
                    Label {
                        text: backend.chunkTotal > 0
                              ? qsTr("%1–%2 of %3").arg(win.countText(backend.chunkFrom)).arg(win.countText(backend.chunkTo)).arg(win.countText(backend.chunkTotal))
                              : (backend.busy ? qsTr("Every instrument") : qsTr("%n instruments", "", backend.seen))
                        color: "#9aa0bd"
                        font.pixelSize: 13
                        visible: backend.chunkTotal > 0 || backend.busy || backend.seen > 0
                    }
                    Label {
                        text: qsTr("Next pass %1").arg(win.whenText(backend.nextMs))
                        color: "#9aa0bd"
                        font.pixelSize: 13
                    }
                }
            }

            Overview {
                Layout.fillWidth: true
                Layout.preferredHeight: 136
            }

            Money {
                Layout.fillWidth: true
                Layout.preferredHeight: implicitHeight
            }

            Flow {
                Layout.fillWidth: true
                spacing: 8
                SideChip {
                    label: qsTr("All")
                    selected: backend.filter === ""
                    onPicked: backend.setFilter("")
                }
                SideChip {
                    label: qsTr("Long")
                    selected: backend.filter === "Long"
                    onPicked: backend.setFilter("Long")
                }
                SideChip {
                    label: qsTr("Short")
                    selected: backend.filter === "Short"
                    onPicked: backend.setFilter("Short")
                }
                SideChip {
                    label: qsTr("Forex")
                    selected: backend.assetId === "Forex"
                    onPicked: backend.setAsset(backend.assetId === "Forex" ? "" : "Forex")
                }
                SideChip {
                    label: qsTr("Futures")
                    selected: backend.assetId === "Future"
                    onPicked: backend.setAsset(backend.assetId === "Future" ? "" : "Future")
                }
                SideChip {
                    label: qsTr("Stocks")
                    selected: backend.assetId === "Stock"
                    onPicked: backend.setAsset(backend.assetId === "Stock" ? "" : "Stock")
                }
                SideChip {
                    label: qsTr("Dex")
                    selected: backend.assetId === "Dex"
                    onPicked: backend.setAsset(backend.assetId === "Dex" ? "" : "Dex")
                }
                SideChip {
                    label: qsTr("All markets")
                    selected: backend.marketId === ""
                    onPicked: backend.setMarket("")
                }
                Repeater {
                    model: backend.markets
                    delegate: SideChip {
                        required property string modelData
                        label: backend.venueLabel(modelData)
                        selected: backend.marketId === modelData
                        onPicked: backend.setMarket(modelData)
                    }
                }
            }

            Label {
                text: backend.status
                color: "#ffb4c4"
                font.pixelSize: 14
                wrapMode: Text.Wrap
                Layout.fillWidth: true
                visible: backend.status !== ""
            }

            Label {
                text: backend.note
                color: "#c5c9e2"
                font.pixelSize: 13
                wrapMode: Text.Wrap
                Layout.fillWidth: true
                visible: backend.note !== ""
            }

            ListView {
                id: list
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 8
                model: backend.rows
                boundsBehavior: Flickable.StopAtBounds

                delegate: Item {
                    width: list.width
                    height: body.implicitHeight + 20
                    required property var modelData

                    Rectangle {
                        anchors.fill: parent
                        radius: Math.min(theme.radius, 12)
                        color: Qt.rgba(1, 1, 1, 0.05)
                        border.color: Qt.rgba(1, 1, 1, 0.12)
                        border.width: 1
                    }

                    ColumnLayout {
                        id: body
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 10
                        spacing: 2

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Label {
                                text: modelData.side === "Long" ? qsTr("Long") : qsTr("Short")
                                color: modelData.side === "Long" ? theme.accent : "#9ec7ff"
                                font.pixelSize: 14
                                font.weight: Font.Medium
                                Layout.preferredWidth: 58
                            }
                            Label {
                                text: modelData.symbol
                                color: "#f4f6ff"
                                font.pixelSize: 16
                                font.weight: Font.Medium
                                elide: Text.ElideRight
                                Layout.maximumWidth: 180
                            }
                            Label {
                                text: modelData.product
                                color: "#9aa0bd"
                                font.pixelSize: 13
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                            }
                            Label {
                                text: modelData.snapshot ? win.amount(modelData.strength, 1) + "%" : win.amount(modelData.strength, 1)
                                color: "#f4f6ff"
                                font.pixelSize: 15
                                font.weight: Font.Medium
                            }
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 3
                            radius: 2
                            color: Qt.rgba(1, 1, 1, 0.08)
                            Rectangle {
                                width: Math.max(4, parent.width * Math.min(1, Number(modelData.relative)))
                                height: parent.height
                                radius: 2
                                color: modelData.side === "Long" ? theme.accent : "#9ec7ff"
                            }
                        }
                        Label {
                            text: modelData.session !== ""
                                  ? modelData.venue + " · " + modelData.platform + " · " + modelData.session
                                  : modelData.venue + " · " + modelData.platform
                            color: "#d5d9ee"
                            font.pixelSize: 13
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                        }
                        Label {
                            text: modelData.snapshot
                                  ? win.dexLine(modelData)
                                  : win.priceText(modelData.price) + " · " + qsTr("%1 units").arg(win.units(modelData.units)) + " · " + win.amount(modelData.notional, 0)
                            color: "#f4f6ff"
                            font.pixelSize: 13
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                        }
                    }
                }

                Label {
                    anchors.centerIn: parent
                    visible: list.count === 0 && !backend.busy
                    text: qsTr("No signal on this pass")
                    color: "#9aa0bd"
                    font.pixelSize: 16
                }
            }

            Label {
                text: qsTr("No signal: %1").arg(backend.quiet)
                color: "#9aa0bd"
                font.pixelSize: 12
                Layout.fillWidth: true
                elide: Text.ElideRight
                visible: backend.quiet !== ""
            }

                }

                Reform {
                    id: reform
                    anchors.fill: parent
                    sourceItem: boardBody
                }
            }

            Label {
                text: qsTr("Signals only. Keystone does not send orders.")
                color: "#9aa0bd"
                font.pixelSize: 12
            }
        }

        Rectangle {
            anchors.fill: parent
            visible: win.helpVisible
            color: Qt.rgba(0.04, 0.05, 0.07, 0.72)

            Rectangle {
                anchors.centerIn: parent
                width: Math.min(parent.width - 80, 520)
                height: helpColumn.implicitHeight + 40
                radius: theme.radius
                color: Qt.rgba(0.10, 0.11, 0.14, 0.88)
                border.color: Qt.rgba(1, 1, 1, 0.2)
                border.width: 1

                Column {
                    id: helpColumn
                    anchors.centerIn: parent
                    width: parent.width - 40
                    spacing: 10

                    Label {
                        text: qsTr("Shortcuts")
                        color: theme.accent
                        font.pixelSize: 16
                    }
                    Label { text: qsTr("Space scans now"); color: "#f4f6ff"; font.pixelSize: 14 }
                    Label { text: qsTr("Refresh fetches the live book"); color: "#f4f6ff"; font.pixelSize: 14 }
                    Label { text: qsTr("1–3 filters the side"); color: "#f4f6ff"; font.pixelSize: 14 }
                    Label { text: qsTr("4–6 filters forex, futures, and stocks"); color: "#f4f6ff"; font.pixelSize: 14; wrapMode: Text.Wrap; width: parent.width }
                    Label { text: qsTr("7 filters DexScreener"); color: "#f4f6ff"; font.pixelSize: 14; wrapMode: Text.Wrap; width: parent.width }
                    Label { text: qsTr("The band is direction by asset class"); color: "#f4f6ff"; font.pixelSize: 14; wrapMode: Text.Wrap; width: parent.width }
                    Label { text: qsTr("A class corner opens its sources"); color: "#f4f6ff"; font.pixelSize: 14; wrapMode: Text.Wrap; width: parent.width }
                    Label { text: qsTr("The money band is the H.6 stock of money, not a map onto a trade"); color: "#f4f6ff"; font.pixelSize: 14; wrapMode: Text.Wrap; width: parent.width }
                    Label { text: qsTr("0 clears that filter"); color: "#f4f6ff"; font.pixelSize: 14 }
                    Label { text: qsTr("Left and Right change the market"); color: "#f4f6ff"; font.pixelSize: 14 }
                    Label { text: qsTr("The check runs on this machine every minute"); color: "#f4f6ff"; font.pixelSize: 14; wrapMode: Text.Wrap; width: parent.width }
                    Label { text: qsTr("Hold is how long the signal stays"); color: "#f4f6ff"; font.pixelSize: 14; wrapMode: Text.Wrap; width: parent.width }
                    Label { text: qsTr("Q quits"); color: "#f4f6ff"; font.pixelSize: 14 }
                    Label { text: "?"; color: "#9aa0bd"; font.pixelSize: 14 }
                }
            }

            TapHandler { onTapped: win.helpVisible = false }
        }
    }
}
