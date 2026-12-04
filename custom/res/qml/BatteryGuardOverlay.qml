import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

// UGV low-battery lockout warning (tarBatteryGuard). Created once by TarPlugin::createRootWindow on top of
// everything. First it covers the whole window and takes all input; "Acknowledge" shrinks it to a flashing
// banner across the top so the UAV can still be operated. The UGV stays locked until its battery recovers.
Item {
    id:             overlay
    anchors.fill:   parent
    z:              3000
    visible:        tarBatteryGuard.locked

    readonly property string _volts: isNaN(tarBatteryGuard.voltage) ? "--" : tarBatteryGuard.voltage.toFixed(1)
    property bool _flash: false

    QGCPalette { id: qgcPal; colorGroupEnabled: true }

    Timer {
        interval:   600
        running:    overlay.visible
        repeat:     true
        onTriggered: overlay._flash = !overlay._flash
    }

    // Full-screen warning
    Rectangle {
        anchors.fill:   parent
        visible:        !tarBatteryGuard.acknowledged
        color:          overlay._flash ? "#F2B00000" : "#F27A0000"

        // Take every click, drag, wheel and hover so nothing underneath can be used.
        MouseArea {
            anchors.fill:       parent
            acceptedButtons:    Qt.AllButtons
            hoverEnabled:       true
            preventStealing:    true
            onWheel:            (wheel) => wheel.accepted = true
        }

        ColumnLayout {
            anchors.centerIn:   parent
            width:              parent.width * 0.9
            spacing:            ScreenTools.defaultFontPixelHeight * 1.5

            QGCLabel {
                Layout.fillWidth:       true
                horizontalAlignment:    Text.AlignHCenter
                text:                   qsTr("UGV BATTERY LOW")
                color:                  "white"
                font.bold:              true
                font.pointSize:         ScreenTools.defaultFontPointSize * 5
            }
            QGCLabel {
                Layout.fillWidth:       true
                horizontalAlignment:    Text.AlignHCenter
                text:                   overlay._volts + " V"
                color:                  "white"
                font.bold:              true
                font.pointSize:         ScreenTools.defaultFontPointSize * 9
            }
            QGCLabel {
                Layout.fillWidth:       true
                horizontalAlignment:    Text.AlignHCenter
                wrapMode:               Text.WordWrap
                text:                   qsTr("At or below %1 V. Charge or swap the UGV battery now.\nThe UGV cannot be armed or commanded from QlaudeGC until the battery recovers.").arg(tarBatteryGuard.lockVolts.toFixed(1))
                color:                  "white"
                font.pointSize:         ScreenTools.defaultFontPointSize * 1.6
            }
            RowLayout {
                Layout.alignment:   Qt.AlignHCenter
                spacing:            ScreenTools.defaultFontPixelWidth * 4

                QGCButton {
                    text:       qsTr("Disarm UGV")
                    visible:    tarBatteryGuard.ugvArmed
                    pointSize:  ScreenTools.defaultFontPointSize * 1.4
                    onClicked:  tarBatteryGuard.disarmUgv()
                }
                QGCButton {
                    text:       qsTr("Acknowledge (UGV stays locked)")
                    pointSize:  ScreenTools.defaultFontPointSize * 1.4
                    onClicked:  tarBatteryGuard.acknowledged = true
                }
            }
        }
    }

    // Banner after acknowledging: still loud, but the rest of the window (the UAV) is usable.
    Rectangle {
        anchors.top:    parent.top
        anchors.left:   parent.left
        anchors.right:  parent.right
        height:         ScreenTools.defaultFontPixelHeight * 4
        visible:        tarBatteryGuard.acknowledged
        color:          overlay._flash ? "#B00000" : "#7A0000"

        MouseArea {
            anchors.fill:   parent
            onClicked:      tarBatteryGuard.acknowledged = false
        }
        QGCLabel {
            anchors.centerIn:   parent
            text:               qsTr("UGV BATTERY LOW: %1 V. UGV LOCKED (disarm only)").arg(overlay._volts)
            color:              "white"
            font.bold:          true
            font.pointSize:     ScreenTools.defaultFontPointSize * 2
        }
    }
}
