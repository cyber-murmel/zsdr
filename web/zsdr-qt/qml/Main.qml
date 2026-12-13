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

        Controls {
            objectName: "controls"
            width: parent.width
        }
        // Part C: the status bar, the axes, the band overlay and the readout go around the plots.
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
            clip: true   // the traces start at -200 dB and are drawn outside the item
            dbMin: Bridge.controls.dbMin
            dbMax: Bridge.controls.dbMax
            paused: Bridge.paused
            rowPeriodS: Bridge.rowPeriodS
        }
        WaterfallItem {
            objectName: "waterfall"
            width: parent.width
            height: parent.height - y
            clip: true
            dbMin: Bridge.controls.dbMin
            dbMax: Bridge.controls.dbMax
            paused: Bridge.paused
            colormap: Bridge.colormap
        }
    }
}
