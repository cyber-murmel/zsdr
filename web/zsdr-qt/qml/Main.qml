// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import ZsdrQt

Window {
    visible: true
    width: 960
    height: 640
    color: "#111111"

    Column {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 0

        Text {
            objectName: "status"
            text: Bridge.status + ", rows " + Bridge.rows
            color: "#dddddd"
            font.pixelSize: 14
        }
        SpectrumItem {
            objectName: "spectrum"
            width: parent.width
            height: 200
            clip: true
        }
        WaterfallItem {
            objectName: "waterfall"
            width: parent.width
            height: 380
            clip: true
        }
    }
}
