// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Material
import ZsdrQt

Window {
    id: root
    visible: true
    width: 960
    height: 640
    color: "#111111"
    Material.theme: Material.Dark
    Material.accent: Material.Indigo

    readonly property int axisWidth: 40
    readonly property int spectrumHeight: 200
    readonly property int xAxisHeight: 22
    readonly property int readoutMaxWidth: 190

    Component.onCompleted: Bridge.attachWindow(root)

    // The axis follows the dB range and the display settings of the controls; the frequency comes from C++.
    Binding { target: Bridge.axis; property: "dbMin"; value: Bridge.controls.dbMin }
    Binding { target: Bridge.axis; property: "dbMax"; value: Bridge.controls.dbMax }

    Column {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 0

        Controls {
            objectName: "controls"
            width: parent.width
        }
        StatusBar {
            objectName: "status"
            width: parent.width
        }
        Item {
            id: plots
            objectName: "plots"
            width: parent.width
            height: parent.height - y

            AxisLabels {
                objectName: "yAxis"
                width: root.axisWidth
                height: root.spectrumHeight
                vertical: true
                ticks: Bridge.axis.yTicks
            }
            Item {
                id: spectrumStage
                x: root.axisWidth
                width: parent.width - root.axisWidth
                height: root.spectrumHeight
                clip: true   // the traces start at -200 dB and are drawn outside the item

                SpectrumItem {
                    objectName: "spectrum"
                    anchors.fill: parent
                    dbMin: Bridge.controls.dbMin
                    dbMax: Bridge.controls.dbMax
                    viewStart: Bridge.axis.viewStart
                    viewEnd: Bridge.axis.viewEnd
                    gridX: Bridge.axis.gridX
                    gridY: Bridge.axis.gridY
                    paused: Bridge.paused
                    rowPeriodS: Bridge.rowPeriodS
                }
                BandMarks {
                    objectName: "bands"
                    anchors.fill: parent
                }
                HoverHandler {
                    cursorShape: Qt.CrossCursor
                    onPointChanged: Bridge.readout = hovered
                        ? Bridge.spectrumReadoutAt(point.position.x / spectrumStage.width,
                                                   point.position.y / spectrumStage.height) : ""
                    onHoveredChanged: if (!hovered) Bridge.readout = ""
                }
                ViewInteraction { anchors.fill: parent }
            }
            Item {
                id: waterfallStage
                x: root.axisWidth
                y: root.spectrumHeight
                width: parent.width - root.axisWidth
                height: parent.height - root.spectrumHeight - root.xAxisHeight
                clip: true

                WaterfallItem {
                    objectName: "waterfall"
                    anchors.fill: parent
                    dbMin: Bridge.controls.dbMin
                    dbMax: Bridge.controls.dbMax
                    viewStart: Bridge.axis.viewStart
                    viewEnd: Bridge.axis.viewEnd
                    paused: Bridge.paused
                    colormap: Bridge.colormap
                    useMean: Bridge.controls.reduction === "mean"
                }
                HoverHandler {
                    cursorShape: Qt.CrossCursor
                    onPointChanged: Bridge.readout = hovered
                        ? Bridge.waterfallReadoutAt(point.position.x / waterfallStage.width,
                                                    Math.floor(point.position.y * root.devicePixelRatio)) : ""
                    onHoveredChanged: if (!hovered) Bridge.readout = ""
                }
                ViewInteraction { anchors.fill: parent }
            }
            AxisLabels {
                objectName: "xAxis"
                x: root.axisWidth
                y: parent.height - root.xAxisHeight
                width: parent.width - root.axisWidth
                height: root.xAxisHeight
                ticks: Bridge.axis.xTicks
            }
            Rectangle {
                objectName: "readout"
                visible: Bridge.readout !== ""
                x: Math.min(pointer.point.position.x + 12, plots.width - root.readoutMaxWidth)
                y: pointer.point.position.y + 12
                width: readoutText.width + 12
                height: readoutText.height + 4
                color: Qt.rgba(0, 0, 0, 0.8)

                Text {
                    id: readoutText
                    anchors.centerIn: parent
                    text: Bridge.readout
                    color: "white"
                    font.pixelSize: 12
                    font.family: "monospace"
                }
            }
            HoverHandler { id: pointer }   // the cursor position in the plots, for the readout
        }
    }
}
