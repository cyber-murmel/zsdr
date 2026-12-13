// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

// The tick labels of an axis: ticks is [{fraction, text}]. A horizontal axis puts the label's centre at the fraction
// from the left, a vertical one from the bottom, labels right aligned against the plot.
Item {
    id: root
    property var ticks: []
    property bool vertical: false

    Repeater {
        model: root.ticks
        Text {
            required property var modelData
            text: modelData.text
            color: "#999999"
            font.pixelSize: 11
            font.family: "monospace"
            x: root.vertical ? root.width - width - 4 : modelData.fraction * root.width - width / 2
            y: root.vertical ? (1 - modelData.fraction) * root.height - height / 2 : 2
        }
    }
}
