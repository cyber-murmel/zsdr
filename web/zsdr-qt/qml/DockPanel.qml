// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Material
import QtQuick.Layouts
import ZsdrQt

// One panel of a dock area: a header (title, collapse button, menu; drag it onto an area to move the panel) and
// the controls of the panel. The menu offers the moves of the drag without a pointer drag.
Item {
    id: root
    objectName: "dockPanel_" + name
    required property string name   // "radio" or "view"
    required property string side    // the area the panel sits in
    required property bool tabbed    // the area shows tabs: no collapsing, the header only drags and has the menu
    readonly property string title: name === "radio" ? "Radio" : "View"
    readonly property bool collapsed: !tabbed && Bridge.dock.collapsed.indexOf(name) >= 0
    readonly property string otherSide: side === "left" ? "right" : "left"
    readonly property var otherPanels: side === "left" ? Bridge.dock.rightPanels : Bridge.dock.leftPanels
    readonly property int headerHeight: 32

    implicitHeight: headerHeight + (collapsed ? 0 : body.height + 10)

    Rectangle {
        id: header
        objectName: "dockHeader_" + root.name
        width: parent.width
        height: root.headerHeight
        color: "#2a2a30"

        Label {
            anchors.left: parent.left
            anchors.leftMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            text: root.title
            font.bold: true
            color: "#eeeeee"
        }
        Row {
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter

            ToolButton {
                objectName: "dockCollapse_" + root.name
                visible: !root.tabbed
                text: root.collapsed ? "+" : "-"
                implicitWidth: 32
                implicitHeight: root.headerHeight
                onClicked: Bridge.dock.setCollapsed(root.name, !root.collapsed)
            }
            ToolButton {
                objectName: "dockMenu_" + root.name
                text: "..."
                implicitWidth: 32
                implicitHeight: root.headerHeight
                onClicked: menu.popup(0, height)

                Menu {
                    id: menu
                    MenuItem {
                        objectName: "dockMove_" + root.name
                        text: "Move to " + root.otherSide
                        // After the panels of the other side.
                        onTriggered: Bridge.dock.movePanel(root.name, root.otherSide, root.otherPanels.length)
                    }
                    MenuItem {
                        objectName: "dockMode_" + root.name
                        text: root.tabbed ? "Show panels stacked" : "Show panels as tabs"
                        onTriggered: Bridge.dock.setMode(root.side, root.tabbed ? "stack" : "tabs")
                    }
                    MenuItem {
                        objectName: "dockHideSide_" + root.name
                        text: "Hide side"
                        onTriggered: Bridge.dock.setHidden(root.side, true)
                    }
                }
            }
        }

        DragHandler {
            id: dragHandler
            target: null   // the ghost follows, the panel stays where it is until it is dropped
            cursorShape: Qt.ClosedHandCursor
            onActiveChanged: {
                if (active) {
                    ghost.Drag.start();
                } else {
                    ghost.Drag.drop();   // before the ghost hides: an invisible item drops nothing
                }
                Bridge.dock.dragging = active;
            }
            onCentroidChanged: {
                if (!active)
                    return;
                ghost.x = centroid.scenePosition.x - ghost.width / 2;   // the overlay starts at the window origin
                ghost.y = centroid.scenePosition.y - ghost.height / 2;
            }
        }
    }

    // What follows the pointer: the DropAreas of the dock areas see it through Drag.
    Rectangle {
        id: ghost
        parent: Overlay.overlay
        opacity: dragHandler.active ? 0.8 : 0
        width: 160
        height: root.headerHeight
        color: Material.accent
        z: 1000
        Drag.keys: ["dockPanel"]
        Drag.source: root
        Drag.hotSpot: Qt.point(width / 2, height / 2)

        Label {
            anchors.centerIn: parent
            text: root.title
            font.bold: true
        }
    }

    Item {
        id: body
        y: root.headerHeight + 5
        width: parent.width
        height: loader.item ? loader.item.implicitHeight : 0
        visible: !root.collapsed

        Loader {
            id: loader
            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            sourceComponent: root.name === "radio" ? radioPanel : viewPanel
        }
        Component { id: radioPanel; RadioPanel {} }
        Component { id: viewPanel; ViewPanel {} }
    }
}
