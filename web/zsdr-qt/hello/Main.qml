// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

Window {
    visible: true
    width: 320
    height: 240

    Rectangle {
        anchors.fill: parent
        color: "#ff0000"

        Text {
            anchors.centerIn: parent
            text: "zsdr-qt hello"
            color: "white"
            font.pixelSize: 24
        }
    }
}
