// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import ZsdrQt

Window {
    visible: true
    width: 640
    height: 360
    color: "#101820"

    Column {
        anchors.centerIn: parent
        spacing: 8

        Text {
            objectName: "status"
            anchors.horizontalCenter: parent.horizontalCenter
            text: Bridge.status
            color: "white"
            font.pixelSize: 20
        }
        Text {
            objectName: "rowCounter"
            anchors.horizontalCenter: parent.horizontalCenter
            text: "rows " + Bridge.rows
            color: "#80d0ff"
            font.pixelSize: 32
        }
    }
}
