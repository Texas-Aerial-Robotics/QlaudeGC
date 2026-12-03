import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

// Vehicle health sidebar. Created once by TarPlugin::createRootWindow on top of the main window content, on the
// right edge (left of the Claude sidebar when that is open). Per vehicle: network (ping, monitor session, ROS,
// the vehicle's Wi-Fi), expected topics with measured rates, systemd services, disk/CPU/temperature, and every
// topic on the domain. Data comes from TarHealthMonitor (tarHealth.monitors).
Rectangle {
    id:             panel
    anchors.top:    parent.top
    anchors.bottom: parent.bottom
    anchors.right:  parent.right
    anchors.topMargin:   ScreenTools.toolbarHeight
    anchors.rightMargin: tarAssistant.panelVisible ? _assistantWidth : 0
    width:          Math.max(_minWidth, Math.min(tarHealth.panelWidth, parent.width * 0.5))
    visible:        tarHealth.panelVisible
    z:              1000
    color:          qgcPal.window

    readonly property real _margin:     ScreenTools.defaultFontPixelWidth
    readonly property real _minWidth:   ScreenTools.defaultFontPixelWidth * 36
    readonly property real _dotSize:    ScreenTools.defaultFontPixelHeight * 0.6
    // Same formula as AssistantPanel.qml, so the two sidebars sit side by side.
    readonly property real _assistantWidth: Math.max(ScreenTools.defaultFontPixelWidth * 32,
                                                     Math.min(tarAssistant.panelWidth, parent.width * 0.7))
    property bool   _showSettings:  false
    property double _now:           Date.now()

    QGCPalette { id: qgcPal; colorGroupEnabled: true }

    Timer {
        interval:   1000
        running:    panel.visible
        repeat:     true
        onTriggered: panel._now = Date.now()
    }

    function levelColor(level) {
        switch (level) {
        case 0: return qgcPal.colorGreen
        case 1: return qgcPal.colorOrange
        case 2: return qgcPal.colorRed
        case 4: return qgcPal.colorBlue
        default: return qgcPal.colorGrey
        }
    }

    // Text colour: only warnings and problems are coloured, the dot carries the rest.
    function textColor(level) {
        switch (level) {
        case 1: return qgcPal.colorOrange
        case 2: return qgcPal.colorRed
        case 3: return qgcPal.colorGrey
        default: return qgcPal.text
        }
    }

    function ageText(ms) {
        if (ms <= 0) {
            return ""
        }
        var s = Math.max(0, Math.round((_now - ms) / 1000))
        return s < 60 ? qsTr("%1 s ago").arg(s) : qsTr("%1 min ago").arg(Math.floor(s / 60))
    }

    function hzText(hz) {
        return hz < 0 ? "" : (hz < 10 ? hz.toFixed(1) : hz.toFixed(0)) + " Hz"
    }

    // Swallow mouse/wheel events so the map underneath doesn't pan
    MouseArea {
        anchors.fill:       parent
        acceptedButtons:    Qt.AllButtons
        onWheel:            (wheel) => wheel.accepted = true
    }

    // Left border + resize handle
    Rectangle {
        anchors.left:   parent.left
        anchors.top:    parent.top
        anchors.bottom: parent.bottom
        width:          1
        color:          qgcPal.groupBorder
    }
    MouseArea {
        anchors.left:   parent.left
        anchors.top:    parent.top
        anchors.bottom: parent.bottom
        width:          ScreenTools.defaultFontPixelWidth
        cursorShape:    Qt.SizeHorCursor
        z:              1
        property real _startX
        property real _startWidth
        onPressed:      (mouse) => { _startX = mapToGlobal(mouse.x, 0).x; _startWidth = panel.width }
        onPositionChanged: (mouse) => {
            if (pressed) {
                tarHealth.panelWidth = Math.max(panel._minWidth, _startWidth + (_startX - mapToGlobal(mouse.x, 0).x))
            }
        }
    }

    ColumnLayout {
        anchors.fill:       parent
        anchors.margins:    _margin
        spacing:            _margin / 2

        // ---- Header ----
        RowLayout {
            Layout.fillWidth:   true
            spacing:            _margin

            QGCLabel {
                Layout.fillWidth:   true
                text:               qsTr("Vehicle Health")
                font.bold:          true
                font.pointSize:     ScreenTools.mediumFontPointSize
            }
            QGCButton {
                text:       _showSettings ? qsTr("Done") : qsTr("Settings")
                onClicked:  _showSettings = !_showSettings
            }
            QGCButton {
                text:       "✕"
                onClicked:  tarHealth.panelVisible = false
            }
        }

        QGCLabel {
            Layout.fillWidth:   true
            text:               qsTr("Ground station: %1").arg(tarHealth.network.modeText)
            wrapMode:           Text.WordWrap
            font.pointSize:     ScreenTools.smallFontPointSize
            color:              qgcPal.colorGrey
        }

        Rectangle {
            Layout.fillWidth:   true
            height:             1
            color:              qgcPal.groupBorder
        }

        QGCFlickable {
            id:                 flick
            Layout.fillWidth:   true
            Layout.fillHeight:  true
            contentHeight:      content.height
            clip:               true

            Column {
                id:         content
                width:      flick.width - _margin
                spacing:    _margin

                Repeater {
                    model: tarHealth.monitors

                    ColumnLayout {
                        width:      content.width
                        spacing:    0

                        // The vehicle's TarHealthMonitor and (for the shared ssh/ROS settings) its bag recorder.
                        property var m: modelData
                        property var r: modelData.recorder

                        // ---- Status ----
                        ColumnLayout {
                            id:                 vehicle
                            Layout.fillWidth:   true
                            visible:            !_showSettings
                            spacing:            _margin / 3

                            property bool   _showDiscovered: m.vehicleId === "ugv"
                            property bool   _showPingGraph:  false

                            // Title: dot, name, summary, armed
                            RowLayout {
                                Layout.fillWidth:   true
                                spacing:            _margin / 2

                                Rectangle {
                                    width:  ScreenTools.defaultFontPixelHeight * 0.9
                                    height: width
                                    radius: width / 2
                                    color:  levelColor(m.level)
                                }
                                QGCLabel {
                                    text:           m.label
                                    font.bold:      true
                                    font.pointSize: ScreenTools.mediumFontPointSize
                                }
                                QGCLabel {
                                    Layout.fillWidth:   true
                                    text:               m.summary
                                    color:              textColor(m.level)
                                    elide:              Text.ElideRight
                                }
                                Rectangle {
                                    visible:        m.armed === 1
                                    color:          qgcPal.colorRed
                                    radius:         ScreenTools.defaultFontPixelHeight / 6
                                    implicitWidth:  armedLabel.implicitWidth + _margin
                                    implicitHeight: armedLabel.implicitHeight
                                    QGCLabel {
                                        id:                 armedLabel
                                        anchors.centerIn:   parent
                                        text:               qsTr("ARMED")
                                        color:              "white"
                                        font.bold:          true
                                        font.pointSize:     ScreenTools.smallFontPointSize
                                    }
                                }
                            }

                            // All problems when there is more than one
                            Repeater {
                                model: m.problems.length > 1 ? m.problems : []
                                QGCLabel {
                                    Layout.fillWidth:       true
                                    Layout.leftMargin:      _margin
                                    text:                   "• " + modelData
                                    wrapMode:               Text.WordWrap
                                    font.pointSize:         ScreenTools.smallFontPointSize
                                    color:                  m.level === 2 ? qgcPal.colorRed : qgcPal.colorOrange
                                }
                            }

                            // ---- Network ----
                            QGCLabel { text: qsTr("Network"); font.bold: true; Layout.topMargin: _margin / 2 }
                            GridLayout {
                                Layout.fillWidth:   true
                                columns:            3
                                columnSpacing:      _margin / 2
                                rowSpacing:         0

                                Rectangle { width: _dotSize; height: width; radius: width / 2; color: levelColor(m.pingLevel) }
                                QGCLabel { text: qsTr("Ping"); font.pointSize: ScreenTools.smallFontPointSize }
                                QGCLabel {
                                    Layout.fillWidth:   true
                                    text:               m.address + "  " + m.pingText
                                    color:              textColor(m.pingLevel)
                                    elide:              Text.ElideRight
                                    font.pointSize:     ScreenTools.smallFontPointSize
                                }

                                // Ping history: round trip per ping over the last 30 min, lost pings in red
                                ColumnLayout {
                                    id:                     pingGraph
                                    Layout.columnSpan:      3
                                    Layout.fillWidth:       true
                                    Layout.leftMargin:      _dotSize + _margin / 2
                                    spacing:                0
                                    visible:                m.pingTimes.length > 0

                                    property var stats: {
                                        var rtts = m.pingRtts
                                        var times = m.pingTimes
                                        var s = { max: -1, maxT: 0, sum: 0, ok: 0, lost: 0, recentLost: 0 }
                                        // The average is rolling over the last pingAvgWindowMs, not the whole history
                                        var avgFrom = times.length > 0 ? times[times.length - 1] - pingAvgWindowMs : 0
                                        for (var i = 0; i < rtts.length; i++) {
                                            if (rtts[i] < 0) {
                                                s.lost++
                                                if (times[i] > avgFrom) {
                                                    s.recentLost++
                                                }
                                            } else {
                                                if (times[i] > avgFrom) {
                                                    s.ok++
                                                    s.sum += rtts[i]
                                                }
                                                if (rtts[i] > s.max) {
                                                    s.max = rtts[i]
                                                    s.maxT = times[i]
                                                }
                                            }
                                        }
                                        s.span = times.length > 1 ? times[times.length - 1] - times[0] : 0
                                        return s
                                    }
                                    property int hoverIndex: -1
                                    readonly property real pingAvgWindowMs: 60000

                                    function spanText(ms) {
                                        var s = Math.round(ms / 1000)
                                        return s < 120 ? qsTr("%1 s").arg(s) : qsTr("%1 min").arg(Math.round(s / 60))
                                    }

                                    QGCLabel {
                                        Layout.fillWidth:   true
                                        text:               (vehicle._showPingGraph ? "▾ " : "▸ ")
                                                            + qsTr("History %1").arg(pingGraph.spanText(pingGraph.stats.span))
                                                            + (pingGraph.stats.max >= 0
                                                               ? qsTr(": max %1 ms (%2)").arg(pingGraph.stats.max.toFixed(0))
                                                                     .arg(ageText(pingGraph.stats.maxT))
                                                               : "")
                                                            + (pingGraph.stats.ok > 0
                                                               ? qsTr(", 1 min avg %1 ms").arg((pingGraph.stats.sum / pingGraph.stats.ok).toFixed(0))
                                                               : "")
                                                            + qsTr(", %1 lost").arg(pingGraph.stats.lost)
                                        // Orange only for the last minute (loss or a high average); old spikes stay in the graph
                                        color:              pingGraph.stats.recentLost > 0 || (pingGraph.stats.ok > 0 && pingGraph.stats.sum / pingGraph.stats.ok > m.pingWarnMs)
                                                            ? qgcPal.colorOrange : qgcPal.text
                                        elide:              Text.ElideRight
                                        font.pointSize:     ScreenTools.smallFontPointSize
                                        QGCMouseArea {
                                            anchors.fill:   parent
                                            onClicked:      vehicle._showPingGraph = !vehicle._showPingGraph
                                        }
                                    }

                                    Item {
                                        Layout.fillWidth:       true
                                        Layout.preferredHeight: ScreenTools.defaultFontPixelHeight * 5
                                        visible:                vehicle._showPingGraph

                                        Canvas {
                                            id:             pingCanvas
                                            anchors.fill:   parent

                                            property real yMax: {
                                                var top = Math.max(100, pingGraph.stats.max * 1.1)
                                                var step = top <= 200 ? 50 : (top <= 1000 ? 250 : 1000)
                                                return Math.ceil(top / step) * step
                                            }

                                            function xOf(t, t0, t1) {
                                                return t1 > t0 ? (t - t0) / (t1 - t0) * (width - 1) : width - 1
                                            }

                                            onPaint: {
                                                var ctx = getContext("2d")
                                                ctx.reset()
                                                ctx.fillStyle = qgcPal.windowShade
                                                ctx.fillRect(0, 0, width, height)
                                                var times = m.pingTimes
                                                var rtts = m.pingRtts
                                                if (times.length === 0) {
                                                    return
                                                }
                                                var t0 = times[0]
                                                var t1 = times[times.length - 1]
                                                // One column per pixel: worst round trip, and whether any ping was lost
                                                var cols = Math.max(1, Math.floor(width))
                                                var worst = new Array(cols).fill(-1)
                                                var lost = new Array(cols).fill(false)
                                                for (var i = 0; i < times.length; i++) {
                                                    var c = Math.min(cols - 1, Math.max(0, Math.round(xOf(times[i], t0, t1))))
                                                    if (rtts[i] < 0) {
                                                        lost[c] = true
                                                    } else {
                                                        worst[c] = Math.max(worst[c], rtts[i])
                                                    }
                                                }
                                                // Fill the pixels between sparse samples with the previous value
                                                var prev = -1
                                                var gapLimit = Math.max(2, (cols / Math.max(1, times.length)) * 2)
                                                var sinceSample = 0
                                                for (var k = 0; k < cols; k++) {
                                                    if (worst[k] >= 0 || lost[k]) {
                                                        prev = worst[k]
                                                        sinceSample = 0
                                                    } else if (prev >= 0 && ++sinceSample <= gapLimit) {
                                                        worst[k] = prev
                                                    }
                                                }
                                                for (var x = 0; x < cols; x++) {
                                                    if (lost[x]) {
                                                        ctx.fillStyle = qgcPal.colorRed
                                                        ctx.fillRect(x, 0, 1, height)
                                                    } else if (worst[x] >= 0) {
                                                        var h = Math.max(1, Math.min(1, worst[x] / yMax) * height)
                                                        ctx.fillStyle = worst[x] > m.pingWarnMs ? qgcPal.colorOrange : qgcPal.colorGreen
                                                        ctx.fillRect(x, height - h, 1, h)
                                                    }
                                                }
                                                // Warning threshold
                                                if (m.pingWarnMs < yMax) {
                                                    var wy = Math.round(height - m.pingWarnMs / yMax * height) + 0.5
                                                    ctx.strokeStyle = qgcPal.colorOrange
                                                    ctx.lineWidth = 1
                                                    ctx.setLineDash([3, 3])
                                                    ctx.beginPath()
                                                    ctx.moveTo(0, wy)
                                                    ctx.lineTo(width, wy)
                                                    ctx.stroke()
                                                    ctx.setLineDash([])
                                                }
                                                if (pingGraph.hoverIndex >= 0 && pingGraph.hoverIndex < times.length) {
                                                    var hx = Math.round(xOf(times[pingGraph.hoverIndex], t0, t1)) + 0.5
                                                    ctx.strokeStyle = qgcPal.text
                                                    ctx.beginPath()
                                                    ctx.moveTo(hx, 0)
                                                    ctx.lineTo(hx, height)
                                                    ctx.stroke()
                                                }
                                                ctx.strokeStyle = qgcPal.groupBorder
                                                ctx.strokeRect(0.5, 0.5, width - 1, height - 1)
                                            }

                                            onWidthChanged:  requestPaint()
                                            onHeightChanged: requestPaint()
                                            onVisibleChanged: if (visible) requestPaint()
                                            Connections {
                                                target:                 m
                                                function onPingHistoryChanged() { if (pingCanvas.visible) pingCanvas.requestPaint() }
                                            }
                                            Connections {
                                                target:                 pingGraph
                                                function onHoverIndexChanged() { pingCanvas.requestPaint() }
                                            }
                                        }

                                        QGCLabel {
                                            anchors.left:       parent.left
                                            anchors.top:        parent.top
                                            anchors.margins:    2
                                            text:               qsTr("%1 ms").arg(pingCanvas.yMax)
                                            color:              qgcPal.colorGrey
                                            font.pointSize:     ScreenTools.smallFontPointSize
                                        }

                                        // Hovered ping: time and round trip
                                        QGCLabel {
                                            anchors.right:      parent.right
                                            anchors.top:        parent.top
                                            anchors.margins:    2
                                            visible:            pingGraph.hoverIndex >= 0 && pingGraph.hoverIndex < m.pingTimes.length
                                            text: {
                                                if (!visible) {
                                                    return ""
                                                }
                                                var rtt = m.pingRtts[pingGraph.hoverIndex]
                                                return Qt.formatTime(new Date(m.pingTimes[pingGraph.hoverIndex]), "hh:mm:ss") + "  "
                                                        + (rtt < 0 ? qsTr("lost") : qsTr("%1 ms").arg(rtt.toFixed(0)))
                                            }
                                            color:              m.pingRtts[pingGraph.hoverIndex] < 0 ? qgcPal.colorRed : qgcPal.text
                                            font.pointSize:     ScreenTools.smallFontPointSize
                                        }

                                        MouseArea {
                                            anchors.fill:       parent
                                            hoverEnabled:       true
                                            onExited:           pingGraph.hoverIndex = -1
                                            onPositionChanged: (mouse) => {
                                                var times = m.pingTimes
                                                if (times.length === 0) {
                                                    pingGraph.hoverIndex = -1
                                                    return
                                                }
                                                var t0 = times[0]
                                                var t1 = times[times.length - 1]
                                                var t = t0 + (t1 - t0) * Math.max(0, Math.min(1, mouse.x / Math.max(1, width - 1)))
                                                var lo = 0
                                                var hi = times.length - 1
                                                while (lo < hi) {
                                                    var mid = (lo + hi) >> 1
                                                    if (times[mid] < t) {
                                                        lo = mid + 1
                                                    } else {
                                                        hi = mid
                                                    }
                                                }
                                                if (lo > 0 && t - times[lo - 1] < times[lo] - t) {
                                                    lo--
                                                }
                                                pingGraph.hoverIndex = lo
                                            }
                                        }
                                    }

                                    RowLayout {
                                        Layout.fillWidth:   true
                                        visible:            vehicle._showPingGraph
                                        QGCLabel {
                                            text:           qsTr("-%1").arg(pingGraph.spanText(pingGraph.stats.span))
                                            color:          qgcPal.colorGrey
                                            font.pointSize: ScreenTools.smallFontPointSize
                                        }
                                        Item { Layout.fillWidth: true }
                                        QGCLabel {
                                            text:           qsTr("now")
                                            color:          qgcPal.colorGrey
                                            font.pointSize: ScreenTools.smallFontPointSize
                                        }
                                    }
                                }

                                Rectangle { width: _dotSize; height: width; radius: width / 2; color: levelColor(m.sshLevel) }
                                QGCLabel { text: qsTr("Monitor"); font.pointSize: ScreenTools.smallFontPointSize }
                                QGCLabel {
                                    Layout.fillWidth:   true
                                    text:               m.sshText + (!m.fresh && m.lastReportMs > 0 ? qsTr(" (last report %1)").arg(ageText(m.lastReportMs)) : "")
                                    color:              textColor(m.sshLevel)
                                    wrapMode:           Text.WordWrap
                                    font.pointSize:     ScreenTools.smallFontPointSize
                                }

                                Rectangle { width: _dotSize; height: width; radius: width / 2; color: levelColor(m.fresh ? m.rosLevel : 3); visible: m.rosText !== "" }
                                QGCLabel { text: qsTr("ROS"); font.pointSize: ScreenTools.smallFontPointSize; visible: m.rosText !== "" }
                                QGCLabel {
                                    Layout.fillWidth:   true
                                    visible:            m.rosText !== ""
                                    text:               m.rosText
                                    color:              textColor(m.fresh ? m.rosLevel : 3)
                                    wrapMode:           Text.WordWrap
                                    font.pointSize:     ScreenTools.smallFontPointSize
                                }

                            }
                            Repeater {
                                model: m.wifi

                                RowLayout {
                                    Layout.fillWidth:   true
                                    spacing:            _margin / 2
                                    Rectangle { width: _dotSize; height: width; radius: width / 2; color: levelColor(modelData.connected ? modelData.signalLevel : 3) }
                                    QGCLabel { text: qsTr("Wi-Fi"); font.pointSize: ScreenTools.smallFontPointSize }
                                    QGCLabel {
                                        Layout.fillWidth:   true
                                        text:               modelData.ssid + (modelData.signal !== "" ? "  " + modelData.signal : "")
                                                            + (modelData.ip !== "" ? "  " + modelData.ip : "")
                                        color:              textColor(modelData.connected ? modelData.signalLevel : 1)
                                        elide:              Text.ElideRight
                                        font.pointSize:     ScreenTools.smallFontPointSize
                                    }
                                }
                            }

                            // ---- Topics ----
                            QGCLabel { text: qsTr("Topics"); font.bold: true; Layout.topMargin: _margin / 2; visible: m.topics.length > 0 }
                            GridLayout {
                                Layout.fillWidth:   true
                                columns:            3
                                columnSpacing:      _margin / 2
                                rowSpacing:         0

                                Repeater {
                                    model: m.topics

                                    Rectangle {
                                        Layout.row:     index
                                        Layout.column:  0
                                        width:          _dotSize
                                        height:         width
                                        radius:         width / 2
                                        color:          levelColor(modelData.level)
                                    }
                                }
                                Repeater {
                                    model: m.topics

                                    QGCLabel {
                                        Layout.row:         index
                                        Layout.column:      1
                                        Layout.fillWidth:   true
                                        text:               modelData.name
                                        elide:              Text.ElideMiddle
                                        font.pointSize:     ScreenTools.smallFontPointSize
                                        font.family:        ScreenTools.fixedFontFamily

                                        QGCMouseArea {
                                            anchors.fill:   parent
                                            hoverEnabled:   true
                                            ToolTip.visible: containsMouse
                                            ToolTip.text:   modelData.name + "\n" + (modelData.type || qsTr("(not on the graph)"))
                                                            + (modelData.publishers >= 0 ? "\n" + qsTr("%1 publisher(s)").arg(modelData.publishers) : "")
                                                            + (modelData.expected !== "" ? "\n" + qsTr("expected %1").arg(modelData.expected) : "")
                                        }
                                    }
                                }
                                Repeater {
                                    model: m.topics

                                    QGCLabel {
                                        Layout.row:         index
                                        Layout.column:      2
                                        Layout.alignment:   Qt.AlignRight
                                        text:               modelData.text + (modelData.level === 0 && modelData.expected !== "" ? " / " + modelData.expected : "")
                                        color:              textColor(modelData.level)
                                        font.pointSize:     ScreenTools.smallFontPointSize
                                    }
                                }
                            }

                            // ---- Services ----
                            QGCLabel { text: qsTr("Services"); font.bold: true; Layout.topMargin: _margin / 2; visible: m.services.length > 0 }
                            Repeater {
                                model: m.services

                                RowLayout {
                                    Layout.fillWidth:   true
                                    spacing:            _margin / 2
                                    Rectangle { width: _dotSize; height: width; radius: width / 2; color: levelColor(modelData.level) }
                                    QGCLabel {
                                        Layout.fillWidth:   true
                                        text:               modelData.name
                                        elide:              Text.ElideRight
                                        font.pointSize:     ScreenTools.smallFontPointSize
                                        font.family:        ScreenTools.fixedFontFamily
                                    }
                                    QGCLabel {
                                        text:               modelData.text
                                        color:              textColor(modelData.level)
                                        font.pointSize:     ScreenTools.smallFontPointSize
                                    }
                                }
                            }

                            // ---- SLAM restart: greyed out while armed (the map is cleared and the pose resets) ----
                            RowLayout {
                                id:                 slamRow
                                Layout.fillWidth:   true
                                Layout.topMargin:   _margin / 2
                                visible:            m.slamName !== ""
                                spacing:            _margin / 2

                                property bool confirming: false
                                readonly property bool allowed: m.slamRestartAllowed
                                onAllowedChanged:   if (!allowed) confirming = false

                                QGCButton {
                                    visible:    !slamRow.confirming
                                    text:       m.slamRestartBusy ? qsTr("Restarting %1...").arg(m.slamName) : qsTr("Restart %1").arg(m.slamName)
                                    enabled:    slamRow.allowed
                                    onClicked:  slamRow.confirming = true
                                }
                                QGCLabel {
                                    visible:            !slamRow.confirming && m.armed === 1
                                    Layout.fillWidth:   true
                                    text:               qsTr("Disarm to restart")
                                    font.pointSize:     ScreenTools.smallFontPointSize
                                    elide:              Text.ElideRight
                                }
                                QGCLabel {
                                    visible:            slamRow.confirming
                                    Layout.fillWidth:   true
                                    text:               (m.armed === 0 ? qsTr("Clears the map and resets the pose to the origin.")
                                                                       : qsTr("Arming state unknown. Clears the map and resets the pose to the origin."))
                                    color:              m.armed === 0 ? qgcPal.text : qgcPal.colorOrange
                                    wrapMode:           Text.WordWrap
                                    font.pointSize:     ScreenTools.smallFontPointSize
                                }
                                QGCButton {
                                    visible:    slamRow.confirming
                                    text:       qsTr("Restart")
                                    enabled:    slamRow.allowed
                                    onClicked:  {
                                        slamRow.confirming = false
                                        m.restartSlam()
                                    }
                                }
                                QGCButton {
                                    visible:    slamRow.confirming
                                    text:       qsTr("Cancel")
                                    onClicked:  slamRow.confirming = false
                                }
                            }
                            QGCLabel {
                                Layout.fillWidth:   true
                                visible:            m.slamRestartMessage !== "" && !m.slamRestartBusy
                                text:               m.slamRestartMessage
                                color:              m.slamRestartFailed ? qgcPal.colorRed : qgcPal.text
                                wrapMode:           Text.WordWrap
                                font.pointSize:     ScreenTools.smallFontPointSize
                            }

                            // ---- System ----
                            QGCLabel { text: qsTr("System"); font.bold: true; Layout.topMargin: _margin / 2; visible: m.system.hostname !== undefined && m.system.hostname !== "" }
                            Repeater {
                                model: [
                                    { label: qsTr("Disk"),     text: m.system.diskText ? m.system.diskText + "  " + (m.system.diskPath || "") : "", level: m.system.diskLevel },
                                    { label: qsTr("CPU"),      text: m.system.cpuText || "",   level: m.system.cpuLevel },
                                    { label: qsTr("Temp"),     text: m.system.tempText || "",  level: m.system.tempLevel },
                                    { label: qsTr("Memory"),   text: m.system.memText || "",   level: m.system.memLevel },
                                    { label: qsTr("Uptime"),   text: m.system.uptimeText ? m.system.uptimeText + " (" + m.system.hostname + ")" : "", level: -1 },
                                    { label: qsTr("Monitor"),  text: m.system.monitorCpuText || "", level: -1 },
                                ]

                                RowLayout {
                                    Layout.fillWidth:   true
                                    visible:            modelData.text !== ""
                                    spacing:            _margin / 2
                                    Rectangle {
                                        width:      _dotSize
                                        height:     width
                                        radius:     width / 2
                                        color:      modelData.level === undefined || modelData.level < 0 ? "transparent" : levelColor(modelData.level)
                                    }
                                    QGCLabel {
                                        Layout.preferredWidth:  ScreenTools.defaultFontPixelWidth * 7
                                        text:                   modelData.label
                                        font.pointSize:         ScreenTools.smallFontPointSize
                                    }
                                    QGCLabel {
                                        Layout.fillWidth:   true
                                        text:               modelData.text
                                        color:              modelData.level === undefined || modelData.level < 0 ? qgcPal.text : textColor(modelData.level)
                                        elide:              Text.ElideRight
                                        font.pointSize:     ScreenTools.smallFontPointSize
                                    }
                                }
                            }

                            // ---- Discovered topics ----
                            QGCLabel {
                                Layout.topMargin:   _margin / 2
                                visible:            m.discovered.length > 0
                                text:               (vehicle._showDiscovered ? "▾ " : "▸ ") + qsTr("All topics on the domain (%1)").arg(m.discovered.length)
                                font.bold:          true
                                QGCMouseArea {
                                    anchors.fill:   parent
                                    onClicked:      vehicle._showDiscovered = !vehicle._showDiscovered
                                }
                            }
                            Repeater {
                                model: vehicle._showDiscovered ? m.discovered : []

                                RowLayout {
                                    Layout.fillWidth:   true
                                    spacing:            _margin / 2
                                    QGCLabel {
                                        Layout.fillWidth:   true
                                        text:               modelData.name
                                        elide:              Text.ElideMiddle
                                        color:              modelData.publishers > 0 ? qgcPal.text : qgcPal.colorGrey
                                        font.pointSize:     ScreenTools.smallFontPointSize
                                        font.family:        ScreenTools.fixedFontFamily
                                        font.bold:          modelData.expected

                                        QGCMouseArea {
                                            anchors.fill:       parent
                                            hoverEnabled:       true
                                            ToolTip.visible:    containsMouse
                                            ToolTip.text:       modelData.name + "\n" + modelData.type
                                        }
                                    }
                                    QGCLabel {
                                        text:               (modelData.hz >= 0 ? hzText(modelData.hz) + "  " : "")
                                                            + (modelData.publishers === 1 ? qsTr("1 pub") : qsTr("%1 pubs").arg(modelData.publishers))
                                        color:              modelData.publishers > 0 ? qgcPal.text : qgcPal.colorGrey
                                        font.pointSize:     ScreenTools.smallFontPointSize
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth:   true
                                Layout.topMargin:   _margin / 2
                                height:             1
                                color:              qgcPal.groupBorder
                            }
                        }

                        // ---- Settings ----
                        ColumnLayout {
                            Layout.fillWidth:   true
                            visible:            _showSettings
                            spacing:            _margin / 2

                            QGCLabel {
                                text:           qsTr("%1 Settings").arg(m.label)
                                font.bold:      true
                                font.pointSize: ScreenTools.mediumFontPointSize
                            }

                            QGCCheckBox {
                                text:       qsTr("Monitor this vehicle (ping + ssh session to %1)").arg(m.host)
                                checked:    m.enabled
                                onClicked:  m.enabled = checked
                            }

                            QGCLabel {
                                Layout.fillWidth:   true
                                text:               qsTr("Expected topics: <topic> <expected Hz> [tolerance %] [info] [presence]. Green at or above expected minus tolerance, orange below, red when there is no publisher or nothing arrives. info = shown, never a problem; presence = publisher check only (no subscription). Camera images and maps are never subscribed to.")
                                wrapMode:           Text.WordWrap
                                font.pointSize:     ScreenTools.smallFontPointSize
                                color:              qgcPal.colorGrey
                            }
                            ScrollView {
                                Layout.fillWidth:       true
                                Layout.preferredHeight: ScreenTools.defaultFontPixelHeight * 10
                                clip:                   true

                                TextArea {
                                    id:             topicsArea
                                    text:           m.topicsText
                                    wrapMode:       TextEdit.NoWrap
                                    selectByMouse:  true
                                    color:          qgcPal.text
                                    font.family:    ScreenTools.fixedFontFamily
                                    font.pointSize: ScreenTools.smallFontPointSize
                                    background:     Rectangle { color: qgcPal.windowShade }
                                }
                            }
                            RowLayout {
                                QGCButton {
                                    text:       qsTr("Apply Topics")
                                    enabled:    topicsArea.text !== m.topicsText
                                    onClicked:  m.topicsText = topicsArea.text
                                }
                                QGCButton {
                                    text:       qsTr("Revert")
                                    enabled:    topicsArea.text !== m.topicsText
                                    onClicked:  topicsArea.text = m.topicsText
                                }
                            }
                            Repeater {
                                model: m.topicsErrors
                                QGCLabel {
                                    Layout.fillWidth:   true
                                    text:               modelData
                                    color:              qgcPal.colorOrange
                                    wrapMode:           Text.WordWrap
                                    font.pointSize:     ScreenTools.smallFontPointSize
                                }
                            }

                            QGCLabel { text: qsTr("systemd services (space-separated)") }
                            QGCTextField {
                                Layout.fillWidth:   true
                                text:               m.servicesText
                                placeholderText:    qsTr("none")
                                onEditingFinished:  m.servicesText = text
                            }

                            QGCCheckBox {
                                text:       qsTr("Measure the rate of every lightweight topic on the domain")
                                checked:    m.measureDiscovered
                                onClicked:  m.measureDiscovered = checked
                            }

                            QGCLabel {
                                Layout.fillWidth:   true
                                Layout.topMargin:   _margin / 2
                                text:               qsTr("Shared with the Bag recorder for %1:").arg(m.label)
                                font.bold:          true
                            }
                            GridLayout {
                                Layout.fillWidth:   true
                                columns:            2
                                visible:            r !== null

                                QGCLabel { text: qsTr("ssh key") }
                                QGCTextField {
                                    Layout.fillWidth:   true
                                    text:               r ? r.sshKey : ""
                                    placeholderText:    qsTr("default keys")
                                    onEditingFinished:  r.sshKey = text
                                }
                                QGCLabel { text: qsTr("ROS_DOMAIN_ID") }
                                QGCTextField {
                                    Layout.fillWidth:   true
                                    text:               r ? r.domainId : ""
                                    numericValuesOnly:  true
                                    onEditingFinished:  r.domainId = text
                                }
                                QGCLabel { text: qsTr("Setup scripts") }
                                QGCTextField {
                                    Layout.fillWidth:   true
                                    text:               r ? r.setupScript : ""
                                    onEditingFinished:  r.setupScript = text
                                }
                                QGCLabel { text: qsTr("Bag folder (disk)") }
                                QGCTextField {
                                    Layout.fillWidth:   true
                                    text:               r ? r.bagFolder : ""
                                    onEditingFinished:  r.bagFolder = text
                                }
                            }

                            RowLayout {
                                QGCButton {
                                    text:       qsTr("Restore Defaults")
                                    onClicked:  {
                                        m.restoreDefaults()
                                        topicsArea.text = m.topicsText
                                    }
                                }
                                QGCButton {
                                    text:       qsTr("Restart Monitor")
                                    onClicked:  m.restart()
                                }
                            }

                            QGCLabel { text: qsTr("Log"); font.bold: true }
                            QGCFlickable {
                                Layout.fillWidth:       true
                                Layout.preferredHeight: ScreenTools.defaultFontPixelHeight * 6
                                contentHeight:          logText.height
                                clip:                   true

                                Component.onCompleted: contentY = Math.max(0, contentHeight - height)

                                QGCLabel {
                                    id:             logText
                                    width:          parent.width
                                    text:           m.log.length > 0 ? m.log.join("\n") : qsTr("Nothing yet")
                                    font.family:    ScreenTools.fixedFontFamily
                                    font.pointSize: ScreenTools.smallFontPointSize
                                    wrapMode:       Text.WrapAnywhere
                                }
                            }

                            Rectangle {
                                Layout.fillWidth:   true
                                height:             1
                                color:              qgcPal.groupBorder
                            }
                        }
                    }
                }
            }
        }
    }
}
