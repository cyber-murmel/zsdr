// SPDX-License-Identifier: GPL-3.0-or-later
// The control bars of controls.js: tuning (frequency, step, preset, rate, gain, start and stop, reconnect) and the
// dB range of the plots. The state lives in Bridge.controls; the display controls of part C come below.
import QtQuick
import QtQuick.Controls.Basic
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
            id: freq
            objectName: "freq"
            width: 90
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
        Button { objectName: "freqDown"; text: "-"; width: 32; onClicked: root.model.stepTune(-1) }
        Button { objectName: "freqUp"; text: "+"; width: 32; onClicked: root.model.stepTune(1) }
        ComboBox {
            objectName: "step"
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
            width: 140
            model: root.model.rates
            textRole: "text"
            valueRole: "value"
            currentIndex: indexOfValue(root.model.rate)
            onActivated: root.model.selectRate(currentValue)
        }
        ComboBox {
            objectName: "gain"
            width: 90
            model: root.model.gains
            textRole: "text"
            valueRole: "value"
            currentIndex: indexOfValue(root.model.gain)
            onActivated: root.model.selectGain(currentValue)
        }
        Button {
            objectName: "startStop"
            text: root.model.running ? "Stop" : "Start"
            onClicked: root.model.toggleRunning()
        }
        Button {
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

    Row {
        spacing: 6
        height: root.rowHeight

        Label { text: root.model.boardName; color: "#999999"; anchors.verticalCenter: parent.verticalCenter }
        Label { text: "dB"; color: "#dddddd"; anchors.verticalCenter: parent.verticalCenter }
        TextField {
            id: dbMin
            objectName: "dbMin"
            width: 70
            text: String(root.model.dbMin)
            onEditingFinished: root.model.setDbRange(parseFloat(text), root.model.dbMax)
        }
        Label { text: "to"; color: "#dddddd"; anchors.verticalCenter: parent.verticalCenter }
        TextField {
            id: dbMax
            objectName: "dbMax"
            width: 70
            text: String(root.model.dbMax)
            onEditingFinished: root.model.setDbRange(root.model.dbMin, parseFloat(text))
        }
        Button { objectName: "autoDb"; text: "Auto dB"; onClicked: root.model.autoDb() }
        Connections {
            target: root.model
            function onDbRangeChanged() { dbRangeTexts(); }
            function onDbRangeRejected() { dbRangeTexts(); }
        }
    }
}
