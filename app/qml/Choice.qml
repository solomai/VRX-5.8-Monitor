// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Templates as T

// A drop-down list: when there are many options or there will be more. Segmented shows a few short ones better
T.AbstractButton {
    id: c
    property var options: []
    property int current: -1
    signal chosen(int index)
    implicitHeight: Theme.control
    implicitWidth: 200
    focusPolicy: Qt.TabFocus; hoverEnabled: true
    text: options[current] || ""
    Accessible.role: Accessible.ComboBox
    Accessible.name: text
    onClicked: list.open()
    Keys.onDownPressed: list.open()
    background: Rectangle {
        radius: Theme.radius
        color: c.hovered || c.pressed || list.visible ? Theme.hover : Theme.raised
        border.color: c.visualFocus ? Theme.accent : "transparent"; border.width: 2
    }
    contentItem: Item {
        Label { x: 14; width: arrow.x - x - 8; elide: Text.ElideRight; text: c.text; anchors.verticalCenter: parent.verticalCenter }
        Glyph { id: arrow; icon: list.visible ? "chevron-up" : "chevron-down"; size: 16; color: Theme.muted; anchors.right: parent.right; anchors.rightMargin: 12; anchors.verticalCenter: parent.verticalCenter }
    }

    T.Popup {
        id: list
        property bool up: false            // little room below, opens upward
        property real room: 0
        y: up ? -height - 4 : c.height + 4
        width: c.width; height: Math.min(view.contentHeight + 2 * padding, room)
        padding: 4; margins: 8
        modal: true; dim: false; focus: true   // keys and presses outside the list do not reach the window
        closePolicy: T.Popup.CloseOnEscape | T.Popup.CloseOnPressOutside
        onAboutToShow: {
            const top = c.mapToItem(null, 0, 0).y, below = c.Window.height - top - c.height - 12
            up = view.contentHeight + 2 * padding > below && top > below
            room = up ? top - 12 : below
            view.currentIndex = c.current
            view.positionViewAtIndex(c.current, ListView.Contain)
        }
        function take(index) { close(); if (index >= 0 && index !== c.current) c.chosen(index) }
        background: Rectangle { radius: Theme.radius; color: Theme.raised; border.color: Theme.line }
        contentItem: ListView {
            id: view
            clip: true; focus: true
            boundsBehavior: Flickable.StopAtBounds
            model: c.options
            Keys.onReturnPressed: list.take(currentIndex)
            Keys.onEnterPressed: list.take(currentIndex)
            Keys.onSpacePressed: list.take(currentIndex)
            delegate: T.AbstractButton {
                id: o
                required property int index
                required property string modelData
                readonly property bool on: index === c.current
                text: modelData
                width: ListView.view.width; height: Theme.control - 4
                focusPolicy: Qt.NoFocus; hoverEnabled: true
                Accessible.role: Accessible.ListItem
                Accessible.name: text
                onHoveredChanged: if (hovered) view.currentIndex = index
                onClicked: list.take(index)
                background: Rectangle { radius: 6; color: o.ListView.isCurrentItem || o.pressed ? Theme.hover : "transparent" }
                contentItem: Item {
                    Label { x: 10; width: tick.x - x - 8; elide: Text.ElideRight; text: o.text; font.weight: o.on ? Font.DemiBold : Font.Normal; anchors.verticalCenter: parent.verticalCenter }
                    Glyph { id: tick; visible: o.on; icon: "check"; size: 16; color: Theme.accent; anchors.right: parent.right; anchors.rightMargin: 8; anchors.verticalCenter: parent.verticalCenter }
                }
            }
        }
    }
}
