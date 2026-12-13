// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Material
import ZsdrQt

// The channel marks of bands.js over the spectrum: one lane of 14 px per group, each with the title of bands.js as a
// tooltip. The plot clips marks at its edges.
Item {
    id: root

    function fillColor(mark) {
        if (mark.group === "wifi")
            return Qt.rgba(60 / 255, 120 / 255, 1, 0.35);
        if (mark.group === "zigbee")
            return Qt.rgba(230 / 255, 160 / 255, 40 / 255, 0.4);
        return Qt.rgba(60 / 255, 200 / 255, 120 / 255, mark.advertising ? 0.7 : 0.35);
    }

    Repeater {
        model: Bridge.bands.marks
        Rectangle {
            required property var modelData
            x: modelData.left * root.width
            y: modelData.lane * 14
            width: (modelData.right - modelData.left) * root.width
            height: 12
            color: root.fillColor(modelData)
            border.color: Qt.rgba(1, 1, 1, 0.35)
            clip: true

            HoverHandler {
                id: hover
                onHoveredChanged: Bridge.bandTip = hovered ? parent.modelData.title : ""
            }
            ToolTip.visible: hover.hovered
            ToolTip.text: modelData.title

            Text {
                anchors.centerIn: parent
                text: parent.modelData.label
                color: "white"
                font.pixelSize: 9
                font.family: "monospace"
            }
        }
    }
}
