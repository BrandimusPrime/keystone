import QtQuick

// The live book leaves as pixels and comes back as pixels. The image is a
// grab of the desk, so the pixels are the prints on screen, not a drawn price.
Item {
    id: root
    property Item sourceItem
    readonly property bool running: phase !== "idle"
    enabled: running
    property string phase: "idle"
    property real t: 0
    property bool arrived: false

    function play() {
        if (typeof grabbing !== "undefined" && grabbing)
            return
        if (phase !== "idle" || !sourceItem || sourceItem.width < 8)
            return
        phase = "grabbingOut"
        arrived = false
        failsafe.restart()
        sourceItem.grabToImage(function (result) {
            outShot.source = ""
            outShot.source = result.url
        })
    }

    function receive() {
        if (typeof grabbing !== "undefined" && grabbing)
            return
        if (!sourceItem || sourceItem.width < 8) {
            reveal()
            return
        }
        if (phase === "idle") {
            beginIn()
            return
        }
        arrived = true
        if (phase === "hold")
            beginIn()
    }

    function beginIn() {
        arrived = false
        phase = "grabbingIn"
        failsafe.restart()
        sourceItem.visible = true
        cover.hideSource = true
        settle.start()
    }

    function reveal() {
        clock.stop()
        settle.stop()
        failsafe.stop()
        cover.hideSource = false
        if (sourceItem)
            sourceItem.visible = true
        var again = arrived
        arrived = false
        phase = "idle"
        t = 0
        canvas.requestPaint()
        if (again)
            beginIn()
    }

    ShaderEffectSource {
        id: cover
        anchors.fill: parent
        sourceItem: root.sourceItem
        hideSource: false
        live: false
        visible: false
    }

    Image {
        id: outShot
        visible: false
        cache: false
        onStatusChanged: {
            if (status !== Image.Ready || root.phase !== "grabbingOut")
                return
            root.sourceItem.visible = false
            root.phase = "out"
            root.t = 0
            clock.start()
        }
    }

    Image {
        id: inShot
        visible: false
        cache: false
        onStatusChanged: {
            if (status !== Image.Ready || root.phase !== "grabbingIn")
                return
            root.phase = "in"
            root.t = 0
            clock.start()
        }
    }

    Timer {
        id: settle
        interval: 48
        onTriggered: {
            if (root.phase !== "grabbingIn" || !root.sourceItem)
                return
            root.sourceItem.grabToImage(function (result) {
                inShot.source = ""
                inShot.source = result.url
            })
        }
    }

    Timer {
        id: clock
        interval: 32
        repeat: true
        onTriggered: {
            root.t = Math.min(1, root.t + 0.045)
            canvas.requestPaint()
            if (root.t < 1)
                return
            if (root.phase === "out") {
                root.phase = "hold"
                clock.stop()
                if (root.arrived)
                    root.beginIn()
                return
            }
            if (root.phase === "in")
                root.reveal()
        }
    }

    Timer {
        id: failsafe
        interval: 4000
        onTriggered: {
            if (root.phase !== "idle")
                root.reveal()
        }
    }

    Canvas {
        id: canvas
        anchors.fill: parent
        visible: root.phase === "out" || root.phase === "hold" || root.phase === "in"
        onPaint: {
            var ctx = getContext("2d")
            ctx.clearRect(0, 0, width, height)
            var inbound = root.phase === "in"
            var img = inbound ? inShot : outShot
            if (img.status !== Image.Ready)
                return
            var w = width
            var h = height
            var step = 3
            var travel = root.phase === "hold" ? 1 : root.t
            ctx.fillStyle = theme.accent
            for (var x = 0; x < w; x += step) {
                var stagger = ((x * 13) % 48) / 48
                var local = inbound
                        ? Math.min(1, Math.max(0, (travel - stagger * 0.4) / 0.6))
                        : Math.min(1, Math.max(0, (travel - stagger * 0.28) / 0.72))
                var ease = local * local * (3 - 2 * local)
                var dy = inbound
                        ? (1 - ease) * (-24 - stagger * h)
                        : ease * (h * 0.42 + stagger * 90)
                ctx.globalAlpha = inbound ? Math.min(1, 0.2 + ease) : (1 - ease * 0.92)
                ctx.drawImage(img, x, 0, step, h, x, dy, step, h)
                if (local > 0.02 && local < 0.98) {
                    ctx.globalAlpha = 0.9
                    ctx.fillRect(x, dy, step, 2)
                }
            }
            ctx.globalAlpha = 1
        }
    }
}
