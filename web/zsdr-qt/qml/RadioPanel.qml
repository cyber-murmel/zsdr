// SPDX-License-Identifier: GPL-3.0-or-later
// The Radio panel: what tunes the board (frequency, step, preset, rate, gain, start and stop, reconnect). The state
// lives in Bridge.controls.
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

    Label {
        Layout.columnSpan: 2
        text: root.model.boardName
        color: "#999999"
    }

    Label { text: "Frequency"; color: "#dddddd" }
    RowLayout {
        Layout.fillWidth: true
        spacing: 4

        RowField {
            id: freq
            objectName: "freq"
            Layout.fillWidth: true
            Layout.minimumWidth: 40
            // No validator: tuneTo() clamps an out of range value.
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
        Label { text: "MHz"; color: "#dddddd" }
        RowButton {
            objectName: "freqDown"
            leftPadding: 0   // a 32 px button: the default padding would elide the sign
            rightPadding: 0
            text: "-"
            Layout.preferredWidth: 32
            onClicked: root.model.stepTune(-1)
        }
        RowButton {
            objectName: "freqUp"
            leftPadding: 0   // a 32 px button: the default padding would elide the sign
            rightPadding: 0
            text: "+"
            Layout.preferredWidth: 32
            onClicked: root.model.stepTune(1)
        }
    }

    Label { text: "Step"; color: "#dddddd" }
    ComboBox {
        objectName: "step"
        Layout.fillWidth: true
        implicitHeight: root.rowHeight
        model: root.model.steps
        textRole: "text"
        valueRole: "value"
        // The steps never change, so the binding must wait for the model to fill the box (count).
        currentIndex: count > 0 ? indexOfValue(root.model.stepMhz) : -1
        onActivated: root.model.stepMhz = currentValue
    }

    Label { text: "Preset"; color: "#dddddd" }
    ComboBox {
        objectName: "preset"
        Layout.fillWidth: true
        implicitHeight: root.rowHeight
        model: root.model.presets
        textRole: "text"
        valueRole: "value"
        displayText: "Preset"
        currentIndex: -1
        onActivated: (index) => { root.model.tunePreset(index); currentIndex = -1; }
    }

    Label { text: "Rate"; color: "#dddddd" }
    ComboBox {
        objectName: "rate"
        Layout.fillWidth: true
        implicitHeight: root.rowHeight
        model: root.model.rates
        textRole: "text"
        valueRole: "value"
        currentIndex: count > 0 ? indexOfValue(root.model.rate) : -1
        onActivated: root.model.selectRate(currentValue)
    }

    Label { text: "Gain"; color: "#dddddd" }
    ComboBox {
        objectName: "gain"
        Layout.fillWidth: true
        implicitHeight: root.rowHeight
        model: root.model.gains
        textRole: "text"
        valueRole: "value"
        currentIndex: count > 0 ? indexOfValue(root.model.gain) : -1
        onActivated: root.model.selectGain(currentValue)
    }

    RowLayout {
        Layout.columnSpan: 2
        Layout.fillWidth: true
        spacing: 6

        RowButton {
            objectName: "startStop"
            Layout.fillWidth: true
            text: root.model.running ? "Stop" : "Start"
            onClicked: root.model.toggleRunning()
        }
        RowButton {
            objectName: "reconnect"
            Layout.fillWidth: true
            text: "Reconnect"
            visible: root.model.reconnectVisible
            onClicked: root.model.reconnect()
        }
    }
}
