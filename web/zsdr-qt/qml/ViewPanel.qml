// SPDX-License-Identifier: GPL-3.0-or-later
// The View panel: what the plots show (FFT, window, row reduction, rows per second, dB range, colors, pause, band
// toggles). The state lives in Bridge.controls and Bridge.
import QtQuick
import QtQuick.Controls.Material
import QtQuick.Layouts
import ZsdrQt

GridLayout {
    id: root
    readonly property var model: Bridge.controls
    readonly property int rowHeight: 32
    columns: 2
    columnSpacing: 8
    rowSpacing: 6
    enabled: model.ready

    function dbRangeTexts() {
        dbMin.text = String(root.model.dbMin);
        dbMax.text = String(root.model.dbMax);
    }

    Label { text: "FFT"; color: "#dddddd" }
    ComboBox {
        objectName: "fft"
        Layout.fillWidth: true
        implicitHeight: root.rowHeight
        model: root.model.fftSizes
        textRole: "text"
        valueRole: "value"
        currentIndex: count > 0 ? indexOfValue(root.model.fftSize) : -1
        onActivated: root.model.selectFftSize(currentValue)
    }

    Label { text: "Window"; color: "#dddddd" }
    ComboBox {
        objectName: "window"
        Layout.fillWidth: true
        implicitHeight: root.rowHeight
        model: root.model.windows
        textRole: "text"
        valueRole: "value"
        currentIndex: count > 0 ? indexOfValue(root.model.window) : -1
        onActivated: root.model.selectWindow(currentValue)
    }

    Label { text: "Row shows"; color: "#dddddd" }
    ComboBox {
        objectName: "reduction"
        Layout.fillWidth: true
        implicitHeight: root.rowHeight
        model: root.model.reductions
        textRole: "text"
        valueRole: "value"
        currentIndex: count > 0 ? indexOfValue(root.model.reduction) : -1
        onActivated: root.model.selectReduction(currentValue)
    }

    Label { text: "Rows/s"; color: "#dddddd" }
    ComboBox {
        objectName: "rowsPerS"
        Layout.fillWidth: true
        implicitHeight: root.rowHeight
        model: root.model.rowsPerSOptions
        textRole: "text"
        valueRole: "value"
        currentIndex: count > 0 ? indexOfValue(root.model.rowsPerS) : -1
        onActivated: root.model.selectRowsPerS(currentValue)
    }

    Label { text: "dB"; color: "#dddddd" }
    RowLayout {
        Layout.fillWidth: true
        spacing: 6

        RowField {
            id: dbMin
            objectName: "dbMin"
            Layout.fillWidth: true
            Layout.minimumWidth: 40
            text: String(root.model.dbMin)
            onStepped: (direction) =>
                root.model.setDbRange(root.model.steppedDb(parseFloat(text), direction), root.model.dbMax)
            onEditingFinished: root.model.setDbRange(parseFloat(text), root.model.dbMax)
        }
        Label { text: "to"; color: "#dddddd" }
        RowField {
            id: dbMax
            objectName: "dbMax"
            Layout.fillWidth: true
            Layout.minimumWidth: 40
            text: String(root.model.dbMax)
            onStepped: (direction) =>
                root.model.setDbRange(root.model.dbMin, root.model.steppedDb(parseFloat(text), direction))
            onEditingFinished: root.model.setDbRange(root.model.dbMin, parseFloat(text))
        }
    }

    Label { text: "Colors"; color: "#dddddd" }
    ComboBox {
        objectName: "colormap"
        Layout.fillWidth: true
        implicitHeight: root.rowHeight
        model: Bridge.colormaps
        currentIndex: count > 0 ? find(Bridge.colormap) : -1
        onActivated: Bridge.colormap = currentText
    }

    RowLayout {
        Layout.columnSpan: 2
        Layout.fillWidth: true
        spacing: 6

        RowButton {
            objectName: "autoDb"
            Layout.fillWidth: true
            text: "Auto"
            onClicked: root.model.autoDb()
        }
        RowButton {
            objectName: "pause"
            Layout.fillWidth: true
            text: Bridge.paused ? "Resume" : "Pause"
            onClicked: Bridge.paused = !Bridge.paused
        }
    }

    Label { text: "Bands"; color: "#dddddd" }
    Flow {
        Layout.fillWidth: true
        spacing: 0

        CheckBox {
            objectName: "bandWifi"
            height: root.rowHeight
            text: "WiFi"
            checked: root.model.bandWifi
            onToggled: root.model.setBand("wifi", checked)
        }
        CheckBox {
            objectName: "bandBle"
            height: root.rowHeight
            text: "BLE"
            checked: root.model.bandBle
            onToggled: root.model.setBand("ble", checked)
        }
        CheckBox {
            objectName: "bandZigbee"
            height: root.rowHeight
            text: "802.15.4"
            checked: root.model.bandZigbee
            onToggled: root.model.setBand("zigbee", checked)
        }
    }

    Connections {
        target: root.model
        function onDbRangeChanged() { dbRangeTexts(); }
        function onDbRangeRejected() { dbRangeTexts(); }
    }
}
