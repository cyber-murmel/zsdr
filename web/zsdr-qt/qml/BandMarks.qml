// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Material
import ZsdrQt

// The channel marks over the spectrum in lanes, overlapping channels staggered, each with its title as a tooltip.
// The plot clips marks at its edges.
Item {
    id: root
    readonly property int laneHeight: 11   // seven lanes end above the noise floor of the default dB range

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
            id: band
            required property var modelData
            x: modelData.left * root.width
            y: modelData.lane * root.laneHeight
            width: (modelData.right - modelData.left) * root.width
            height: root.laneHeight - 1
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
                // In the middle of the visible part: a narrow span shows only the edge of most WiFi channels.
                readonly property real visibleLeft: Math.max(0, -band.x)
                readonly property real visibleRight: Math.min(band.width, root.width - band.x)
                x: (visibleLeft + visibleRight - width) / 2
                anchors.verticalCenter: parent.verticalCenter
                text: parent.modelData.label
                color: "white"
                font.pixelSize: 9
                font.family: "monospace"
            }
        }
    }
}
