// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import ZsdrQt

// The status line of the JS page: one field per figure (red when it signals loss), then the message of the page.
Item {
    id: root
    // Three lines at most keep the plots where the page tests expect them; more fields push the plots down.
    height: Math.max(48, fields.height)

    Flow {
        id: fields
        width: parent.width
        spacing: 0   // the fields carry their own right padding: a Flow has one spacing for both directions
        // First: what the user can act on must not fall into the clipped part of the 48 px.
        Text {
            objectName: "perfWarning"
            visible: text !== ""
            text: Bridge.perfWarning
            color: "#ff6666"
            font.pixelSize: 12
            font.family: "monospace"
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
            rightPadding: 14
        }
    }
}
