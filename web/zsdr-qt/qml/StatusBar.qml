// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import ZsdrQt

// The status line at the bottom of the window: one field per figure (red when it signals loss), then the message of
// the page. It is as high as its lines; a long text wraps.
Rectangle {
    id: root
    color: "#18181c"
    implicitHeight: fields.height + 8

    Flow {
        id: fields
        x: 8
        y: 4
        width: parent.width - 16
        spacing: 0   // the fields carry their own right padding: a Flow has one spacing for both directions
        // First: what the user can act on comes before the figures.
        Text {
            objectName: "perfWarning"
            visible: text !== ""
            text: Bridge.perfWarning
            color: "#ff6666"
            font.pixelSize: 12
            font.family: "monospace"
            width: Math.min(implicitWidth, fields.width)   // a long text wraps instead of leaving the window
            wrapMode: Text.Wrap
            rightPadding: 14
        }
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
            width: Math.min(implicitWidth, fields.width)   // a long text wraps instead of leaving the window
            wrapMode: Text.Wrap
            rightPadding: 14
        }
    }
}
