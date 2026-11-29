import QtQuick

import QGroundControl
import QGroundControl.Controls

// Toolbar indicator for vehicle health: a stethoscope and one dot per vehicle (green OK, orange warning,
// red problem, grey unreachable / no data). Click to show or hide the health sidebar.
Item {
    id:             control
    width:          row.width
    anchors.top:    parent.top
    anchors.bottom: parent.bottom

    property bool showIndicator: true

    QGCPalette { id: qgcPal }

    function levelColor(level) {
        switch (level) {
        case 0: return qgcPal.colorGreen
        case 1: return qgcPal.colorOrange
        case 2: return qgcPal.colorRed
        case 4: return qgcPal.colorBlue
        default: return qgcPal.colorGrey
        }
    }

    Row {
        id:             row
        anchors.top:    parent.top
        anchors.bottom: parent.bottom
        spacing:        ScreenTools.defaultFontPixelWidth / 2

        QGCColoredImage {
            anchors.top:        parent.top
            anchors.bottom:     parent.bottom
            anchors.margins:    ScreenTools.defaultFontPixelHeight / 6
            width:              height
            source:             "/InstrumentValueIcons/stethoscope.svg"
            fillMode:           Image.PreserveAspectFit
            sourceSize.height:  height
            color:              tarHealth.panelVisible ? qgcPal.buttonHighlight : qgcPal.text
        }

        Repeater {
            model: tarHealth.monitors

            Row {
                anchors.top:    parent.top
                anchors.bottom: parent.bottom
                spacing:        ScreenTools.defaultFontPixelWidth / 3

                property var _m: modelData

                Rectangle {
                    id:                     dot
                    anchors.verticalCenter: parent.verticalCenter
                    width:                  ScreenTools.defaultFontPixelHeight * 0.8
                    height:                 width
                    radius:                 width / 2
                    color:                  control.levelColor(_m.level)

                    SequentialAnimation on opacity {
                        running:    _m.level === 2
                        loops:      Animation.Infinite
                        onRunningChanged: if (!running) dot.opacity = 1
                        NumberAnimation { to: 0.3; duration: 500 }
                        NumberAnimation { to: 1.0; duration: 500 }
                    }
                }

                QGCLabel {
                    anchors.verticalCenter: parent.verticalCenter
                    text:                   _m.label
                    color:                  _m.level === 3 ? qgcPal.colorGrey : qgcPal.text
                }
            }
        }
    }

    MouseArea {
        anchors.fill:   parent
        onClicked:      tarHealth.panelVisible = !tarHealth.panelVisible
    }
}
