// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Material

// Material pads a TextField by 16 px on both sides: too wide for a frequency or a dB limit, so 8 px.
// A number box as a type=number input steps: ArrowUp, ArrowDown and the wheel over the focused box
// step it (the C++ side knows the step and the limits).
TextField {
    signal stepped(int direction)   // positive: up
    leftPadding: 8
    rightPadding: 8
    implicitHeight: 32
    Keys.onUpPressed: stepped(1)
    Keys.onDownPressed: stepped(-1)
    WheelHandler {
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        enabled: parent.activeFocus
        // A horizontal swipe (angleDelta.y 0) is no step.
        onWheel: (event) => { if (event.angleDelta.y !== 0) parent.stepped(event.angleDelta.y > 0 ? 1 : -1); }
    }
}
