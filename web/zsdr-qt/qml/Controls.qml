// SPDX-License-Identifier: GPL-3.0-or-later
// The control bars of controls.js: tuning (frequency, step, preset, rate, gain, start and stop, reconnect) and the
// display bar (FFT, window, row reduction, rows per second, dB range, colors, pause, band toggles). The state
// lives in Bridge.controls and Bridge.
import QtQuick
import QtQuick.Controls.Material
import ZsdrQt

Column {
    id: root
    readonly property var model: Bridge.controls
    readonly property int rowHeight: 32
    spacing: 4
    enabled: model.ready

    function valueIndex(box, value) {
        return box.indexOfValue(value);
    }

    Row {
        spacing: 6
        height: root.rowHeight

        Label { text: "Frequency"; color: "#dddddd"; anchors.verticalCenter: parent.verticalCenter }
        TextField {
            leftPadding: 8   // Material sets none: the first digit would sit at the edge and clip
            rightPadding: 8
            id: freq
            objectName: "freq"
            height: root.rowHeight
            width: 104
            // No validator: tuneTo() clamps an out of range value, as controls.js does.
            // parseFloat reads "." as the decimal point in every locale.
            text: root.model.freqMhz.toFixed(3)
            onEditingFinished: {
                root.model.tuneTo(parseFloat(text));
                text = root.model.freqMhz.toFixed(3);   // text that is no number goes back to the frequency
            }
            Connections {
                target: root.model
                function onFreqChanged() { freq.text = root.model.freqMhz.toFixed(3); }
            }
        }
        Label { text: "MHz"; color: "#dddddd"; anchors.verticalCenter: parent.verticalCenter }
        Button {
            topInset: 0   // Material insets a button by 6 px: with 32 px rows it would look flat
            bottomInset: 0
            objectName: "freqDown"
            leftPadding: 0   // a 32 px button: the default padding would elide the sign
            rightPadding: 0
            height: root.rowHeight
            text: "-"
            width: 32
            onClicked: root.model.stepTune(-1)
        }
        Button {
            topInset: 0
            bottomInset: 0
            objectName: "freqUp"
            leftPadding: 0   // a 32 px button: the default padding would elide the sign
            rightPadding: 0
            height: root.rowHeight
            text: "+"
            width: 32
            onClicked: root.model.stepTune(1)
        }
        ComboBox {
            objectName: "step"
            height: root.rowHeight
            width: 120
            model: root.model.steps
            textRole: "text"
            valueRole: "value"
            // The steps never change, so the binding must wait for the model to fill the box (count).
            currentIndex: count > 0 ? indexOfValue(root.model.stepMhz) : -1
            onActivated: root.model.stepMhz = currentValue
        }
        ComboBox {
            objectName: "preset"
            height: root.rowHeight
            width: 130
            model: root.model.presets
            textRole: "text"
            valueRole: "value"
            displayText: "Preset"
            currentIndex: -1
            onActivated: (index) => { root.model.tunePreset(index); currentIndex = -1; }
        }
        ComboBox {
            objectName: "rate"
            height: root.rowHeight
            width: 140
            model: root.model.rates
            textRole: "text"
            valueRole: "value"
            currentIndex: indexOfValue(root.model.rate)
            onActivated: root.model.selectRate(currentValue)
        }
        ComboBox {
            objectName: "gain"
            height: root.rowHeight
            width: 90
            model: root.model.gains
            textRole: "text"
            valueRole: "value"
            currentIndex: indexOfValue(root.model.gain)
            onActivated: root.model.selectGain(currentValue)
        }
        Button {
            topInset: 0
            bottomInset: 0
            objectName: "startStop"
            height: root.rowHeight
            text: root.model.running ? "Stop" : "Start"
            onClicked: root.model.toggleRunning()
        }
        Button {
            topInset: 0
            bottomInset: 0
            objectName: "reconnect"
            height: root.rowHeight
            text: "Reconnect"
            visible: root.model.reconnectVisible
            onClicked: root.model.reconnect()
        }
    }

    function dbRangeTexts() {
        dbMin.text = String(root.model.dbMin);
        dbMax.text = String(root.model.dbMax);
    }

    component Caption: Label {
        color: "#dddddd"
        anchors.verticalCenter: parent.verticalCenter
    }

    // The display bar of index.html on two rows: they are 32 px each, so the plots start at a fixed height (the
    // page tests count on it).
    Column {
        spacing: 4

        Row {
            spacing: 6
            height: root.rowHeight

            Row {
                height: root.rowHeight
                Caption { text: root.model.boardName; color: "#999999" }
            }
            Row {
                id: fftRow
                spacing: 6
                height: root.rowHeight
                Caption { text: "FFT" }
                ComboBox {
                    objectName: "fft"
                    height: root.rowHeight
                    width: 100
                    model: root.model.fftSizes
                    textRole: "text"
                    valueRole: "value"
                    currentIndex: count > 0 ? indexOfValue(root.model.fftSize) : -1
                    onActivated: root.model.selectFftSize(currentValue)
                }
            }
            Row {
                id: windowRow
                spacing: 6
                height: root.rowHeight
                Caption { text: "Window" }
                ComboBox {
                    objectName: "window"
                    height: root.rowHeight
                    width: 170
                    model: root.model.windows
                    textRole: "text"
                    valueRole: "value"
                    currentIndex: count > 0 ? indexOfValue(root.model.window) : -1
                    onActivated: root.model.selectWindow(currentValue)
                }
            }
            Row {
                id: reductionRow
                spacing: 6
                height: root.rowHeight
                Caption { text: "Row shows" }
                ComboBox {
                    objectName: "reduction"
                    height: root.rowHeight
                    width: 90
                    model: root.model.reductions
                    textRole: "text"
                    valueRole: "value"
                    currentIndex: count > 0 ? indexOfValue(root.model.reduction) : -1
                    onActivated: root.model.selectReduction(currentValue)
                }
            }
            Row {
                id: rowsRow
                spacing: 6
                height: root.rowHeight
                Caption { text: "Rows/s" }
                ComboBox {
                    objectName: "rowsPerS"
                    height: root.rowHeight
                    width: 80
                    model: root.model.rowsPerSOptions
                    textRole: "text"
                    valueRole: "value"
                    currentIndex: count > 0 ? indexOfValue(root.model.rowsPerS) : -1
                    onActivated: root.model.selectRowsPerS(currentValue)
                }
            }
        }

        Row {
            spacing: 6
            height: root.rowHeight

            Row {
                id: dbRow
                spacing: 6
                height: root.rowHeight
                Caption { text: "dB" }
                TextField {
                    leftPadding: 8
                    rightPadding: 8
                    id: dbMin
                    objectName: "dbMin"
                    height: root.rowHeight
                    width: 74
                    text: String(root.model.dbMin)
                    onEditingFinished: root.model.setDbRange(parseFloat(text), root.model.dbMax)
                }
                Caption { text: "to" }
                TextField {
                    leftPadding: 8
                    rightPadding: 8
                    id: dbMax
                    objectName: "dbMax"
                    height: root.rowHeight
                    width: 74
                    text: String(root.model.dbMax)
                    onEditingFinished: root.model.setDbRange(root.model.dbMin, parseFloat(text))
                }
                Button {
                    objectName: "autoDb"
                    topInset: 0
                    bottomInset: 0
                    height: root.rowHeight
                    text: "Auto"
                    onClicked: root.model.autoDb()
                }
            }
            Row {
                id: colorsRow
                spacing: 6
                height: root.rowHeight
                Caption { text: "Colors" }
                ComboBox {
                    objectName: "colormap"
                    height: root.rowHeight
                    width: 110
                    model: Bridge.colormaps
                    currentIndex: count > 0 ? find(Bridge.colormap) : -1
                    onActivated: Bridge.colormap = currentText
                }
            }
            Button {
                topInset: 0
                bottomInset: 0
                objectName: "pause"
                height: root.rowHeight
                text: Bridge.paused ? "Resume" : "Pause"
                onClicked: Bridge.paused = !Bridge.paused
            }
            CheckBox {
                objectName: "bandWifi"
                height: root.rowHeight
                text: "WiFi"
                checked: root.model.bandWifi
                onToggled: root.model.setBand("wifi", checked)
                palette.windowText: "#dddddd"
            }
            CheckBox {
                objectName: "bandBle"
                height: root.rowHeight
                text: "BLE"
                checked: root.model.bandBle
                onToggled: root.model.setBand("ble", checked)
                palette.windowText: "#dddddd"
            }
            CheckBox {
                objectName: "bandZigbee"
                height: root.rowHeight
                text: "802.15.4"
                checked: root.model.bandZigbee
                onToggled: root.model.setBand("zigbee", checked)
                palette.windowText: "#dddddd"
            }
        }
        Connections {
            target: root.model
            function onDbRangeChanged() { dbRangeTexts(); }
            function onDbRangeRejected() { dbRangeTexts(); }
        }
    }
}
