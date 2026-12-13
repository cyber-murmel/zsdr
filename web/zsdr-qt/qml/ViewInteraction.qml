// SPDX-License-Identifier: GPL-3.0-or-later
// Wheel zoom about the cursor, drag pan and double click to tune on a plot, as the stages of axis.js: the view is
// the one of Bridge.axis, which the spectrum, the waterfall, the ticks and the band marks all follow.
import QtQuick
import ZsdrQt

Item {
    id: root

    readonly property int dragThresholdPx: 3
    property double startAtPress: 0

    WheelHandler {
        onWheel: (event) => {
            if (event.angleDelta.y !== 0)
                Bridge.axis.zoomAt(event.x / root.width, event.angleDelta.y > 0)
        }
    }
    DragHandler {
        target: null
        yAxis.enabled: false
        dragThreshold: root.dragThresholdPx
        onActiveChanged: if (active) root.startAtPress = Bridge.axis.viewStart
        onTranslationChanged: if (active) Bridge.axis.dragView(root.startAtPress, translation.x / root.width)
    }
    TapHandler {
        onDoubleTapped: (point) => Bridge.tuneAtFraction(point.position.x / root.width)
    }
}
