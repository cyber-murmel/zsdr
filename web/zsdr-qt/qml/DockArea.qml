// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Material
import QtQuick.Layouts
import ZsdrQt

// A dock area on one side of the plots. It shows its panels stacked or as tabs, collapses to a strip with a show
// button when hidden, takes no width when it has no panel (but offers a drop strip while a panel is dragged), and
// takes the panels dropped on it.
Item {
    id: root
    required property string side   // "left" or "right"
    readonly property var panels: side === "left" ? Bridge.dock.leftPanels : Bridge.dock.rightPanels
    readonly property string mode: side === "left" ? Bridge.dock.leftMode : Bridge.dock.rightMode
    readonly property string current: side === "left" ? Bridge.dock.leftCurrent : Bridge.dock.rightCurrent
    readonly property bool areaHidden: side === "left" ? Bridge.dock.leftHidden : Bridge.dock.rightHidden
    readonly property bool tabbed: mode === "tabs"
    readonly property int panelWidth: 320
    readonly property int stripWidth: 24

    Layout.fillHeight: true
    Layout.preferredWidth: areaHidden ? stripWidth
        : panels.length > 0 ? panelWidth : (Bridge.dock.dragging ? 40 : 0)
    visible: Layout.preferredWidth > 0
    clip: true

    Rectangle {
        anchors.fill: parent
        color: "#18181c"
        border.color: dropArea.containsDrag ? Material.accent : "#333338"
        border.width: dropArea.containsDrag ? 2 : 1
    }

    // The index of a drop among the other panels: those above (stacked) or left of (tabs) the drop point stay
    // before it.
    function dropIndex(point, dragged) {
        let index = 0;
        for (let i = 0; i < panels.length; i++) {
            if (panels[i] === dragged)
                continue;
            const before = tabbed
                ? tabBar.itemAt(i).mapToItem(root, tabBar.itemAt(i).width / 2, 0).x < point.x
                : panelRepeater.itemAt(i).mapToItem(root, 0, panelRepeater.itemAt(i).height / 2).y < point.y;
            if (before)
                index++;
        }
        return index;
    }

    DropArea {
        id: dropArea
        objectName: "dockDrop_" + root.side
        anchors.fill: parent
        keys: ["dockPanel"]
        onDropped: (drop) => {
            const dragged = drop.source.name;
            Bridge.dock.movePanel(dragged, root.side, root.dropIndex(Qt.point(drop.x, drop.y), dragged));
            drop.accept();
        }
    }

    component HideButton: ToolButton {
        objectName: "dockHide_" + root.side
        implicitWidth: root.stripWidth
        implicitHeight: 28
        padding: 0
        text: root.side === "left" ? "<" : ">"
        onClicked: Bridge.dock.setHidden(root.side, true)
    }

    ToolButton {
        objectName: "dockShow_" + root.side
        visible: root.areaHidden
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        implicitWidth: root.stripWidth
        implicitHeight: 32
        padding: 0
        text: root.side === "left" ? ">" : "<"
        onClicked: Bridge.dock.setHidden(root.side, false)
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 1
        spacing: 0
        visible: !root.areaHidden && root.panels.length > 0

        // The hide button sits on the inner edge of the area, next to the plots.
        RowLayout {
            spacing: 0
            Layout.fillWidth: true

            HideButton { visible: root.side === "right" }
            TabBar {
                id: tabBar
                objectName: "dockTabs_" + root.side
                Layout.fillWidth: true
                visible: root.tabbed
                // A click on a tab sets the current panel; the list model behind it is rebuilt on every layout
                // change, which resets the tab bar to its first tab, so the index follows the layout through a
                // Binding.
                Binding {
                    target: tabBar
                    property: "currentIndex"
                    value: Math.max(0, root.panels.indexOf(root.current))
                }
                Repeater {
                    model: root.panels
                    TabButton {
                        required property string modelData
                        objectName: "dockTab_" + modelData
                        text: modelData === "radio" ? "Radio" : "View"
                        implicitHeight: 28
                        onClicked: Bridge.dock.setCurrent(root.side, modelData)
                    }
                }
            }
            Item { Layout.fillWidth: true; visible: !root.tabbed }
            HideButton { visible: root.side === "left" }
        }

        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            rightPadding: 8   // the scroll bar lies in it, not over the header buttons
            contentWidth: availableWidth
            clip: true

            Column {
                width: parent.width
                spacing: 6

                Repeater {
                    id: panelRepeater
                    model: root.panels
                    DockPanel {
                        required property string modelData
                        name: modelData
                        side: root.side
                        tabbed: root.tabbed
                        width: parent.width
                        visible: !root.tabbed || modelData === root.current
                    }
                }
            }
        }
    }
}
