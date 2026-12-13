// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import ZsdrQt

// The status line of the JS page: one field per figure (red when it signals loss), then the message of the page.
Item {
    id: root
    height: 48
    clip: true   // three lines at most, as the layout of Main.qml is fixed

    Flow {
        width: parent.width
        spacing: 0   // the fields carry their own right padding: a Flow has one spacing for both directions
        Repeater {
            model: Bridge.statusFields
            Text {
                required property var modelData
                objectName: "statusField"
                text: modelData.text
                color: modelData.error ? "#ff6666" : "#dddddd"
                font.pixelSize: 12
                font.family: "monospace"
                rightPadding: 14
            }
        }
        Text {
            objectName: "statusMessage"
            text: Bridge.status
            color: "#ff6666"
            font.pixelSize: 12
            font.family: "monospace"
            rightPadding: 14
        }
        // Last: in the clipped 48 px the error message of the page stays before it.
        Text {
            objectName: "perfWarning"
            visible: text !== ""
            text: Bridge.perfWarning
            color: "#ff6666"
            font.pixelSize: 12
            font.family: "monospace"
        }
    }
}
