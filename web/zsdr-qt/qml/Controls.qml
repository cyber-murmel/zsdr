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

    // The groups wrap as the flex-wrap of style.css does: a control never falls off the edge of a narrow window.
    Flow {
        width: root.width
        spacing: 6

        Row {
            spacing: 6
            height: root.rowHeight

            Label { text: "Frequency"; color: "#dddddd"; anchors.verticalCenter: parent.verticalCenter }
            RowField {
                id: freq
                objectName: "freq"
                width: 104
                // No validator: tuneTo() clamps an out of range value, as controls.js does.
                // parseFloat reads "." as the decimal point in every locale.
                text: root.model.freqMhz.toFixed(3)
                onStepped: (direction) => root.model.tuneTo(root.model.steppedFreqMhz(parseFloat(text), direction))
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
            RowButton {
                objectName: "freqDown"
                leftPadding: 0   // a 32 px button: the default padding would elide the sign
                rightPadding: 0
                text: "-"
                width: 32
                onClicked: root.model.stepTune(-1)
            }
            RowButton {
                objectName: "freqUp"
                leftPadding: 0   // a 32 px button: the default padding would elide the sign
                rightPadding: 0
                text: "+"
                width: 32
                onClicked: root.model.stepTune(1)
            }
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
        RowButton {
            objectName: "startStop"
            text: root.model.running ? "Stop" : "Start"
            onClicked: root.model.toggleRunning()
        }
        RowButton {
            objectName: "reconnect"
            text: "Reconnect"
            visible: root.model.reconnectVisible
            onClicked: root.model.reconnect()
        }
    }

    function dbRangeTexts() {
        dbMin.text = String(root.model.dbMin);
        dbMax.text = String(root.model.dbMax);
    }

    // The buttons of the rows are as high as the row. Material insets a button by 6 px at the top and the bottom:
    // with 32 px rows it would look flat.
    component RowButton: Button {
        topInset: 0
        bottomInset: 0
        height: root.rowHeight
    }

    // Material pads a TextField by 16 px on both sides: too wide for a 104 px field of a frequency or a 74 px
    // field of a dB limit, so 8 px.
    // A number box as the type=number input of the JS page: ArrowUp, ArrowDown and the wheel over the focused box
    // step it (the C++ side knows the step and the limits).
    component RowField: TextField {
        signal stepped(int direction)   // positive: up
        leftPadding: 8
        rightPadding: 8
        height: root.rowHeight
        Keys.onUpPressed: stepped(1)
        Keys.onDownPressed: stepped(-1)
        WheelHandler {
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            enabled: parent.activeFocus
            // A horizontal swipe (angleDelta.y 0) is no step.
            onWheel: (event) => { if (event.angleDelta.y !== 0) parent.stepped(event.angleDelta.y > 0 ? 1 : -1); }
        }
    }

    component Caption: Label {
        color: "#dddddd"
        anchors.verticalCenter: parent.verticalCenter
    }

    // The display bar of index.html: two rows of 32 px while the groups fit the width, more when they wrap.
    Column {
        spacing: 4

        Flow {
            width: root.width
            spacing: 6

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

        Flow {
            width: root.width
            spacing: 6

            Row {
                id: dbRow
                spacing: 6
                height: root.rowHeight
                Caption { text: "dB" }
                RowField {
                    id: dbMin
                    objectName: "dbMin"
                    width: 74
                    text: String(root.model.dbMin)
                    onStepped: (direction) =>
                        root.model.setDbRange(root.model.steppedDb(parseFloat(text), direction), root.model.dbMax)
                    onEditingFinished: root.model.setDbRange(parseFloat(text), root.model.dbMax)
                }
                Caption { text: "to" }
                RowField {
                    id: dbMax
                    objectName: "dbMax"
                    width: 74
                    text: String(root.model.dbMax)
                    onStepped: (direction) =>
                        root.model.setDbRange(root.model.dbMin, root.model.steppedDb(parseFloat(text), direction))
                    onEditingFinished: root.model.setDbRange(root.model.dbMin, parseFloat(text))
                }
                RowButton {
                    objectName: "autoDb"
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
            RowButton {
                objectName: "pause"
                text: Bridge.paused ? "Resume" : "Pause"
                onClicked: Bridge.paused = !Bridge.paused
            }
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
}
