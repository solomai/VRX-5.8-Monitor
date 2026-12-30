// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T

// A row of a group with a mark on the left, pressed anywhere. A round mark: one of several
T.AbstractButton {
    id: c
    property string key                // in Store
    property bool on: key !== "" && Store[key]
    property bool round: false
    property string help
    Layout.fillWidth: true
    implicitWidth: 280
    implicitHeight: Math.max(Theme.control, texts.implicitHeight + (help ? 14 : 0))
    focusPolicy: Qt.TabFocus; hoverEnabled: true
    Accessible.role: round ? Accessible.RadioButton : Accessible.CheckBox
    Accessible.name: text; Accessible.description: help
    Accessible.checkable: true; Accessible.checked: on
    onClicked: if (key !== "") Store[key] = !on
    background: Rectangle {
        anchors.fill: parent; anchors.leftMargin: -8; anchors.rightMargin: -8
        radius: Theme.radius; color: c.enabled && (c.hovered || c.pressed) ? Theme.raised : "transparent"
        border.color: c.visualFocus ? Theme.accent : "transparent"; border.width: 2
    }
    contentItem: Item {
        Rectangle {
            id: mark
            anchors.verticalCenter: parent.verticalCenter
            width: 22; height: 22; radius: c.round ? 11 : 6
            color: !c.on ? "transparent" : c.enabled ? Theme.accent : Theme.raised
            border.color: c.enabled ? Theme.track : Theme.raised; border.width: c.on ? 0 : 2
            Glyph { visible: c.on && !c.round; anchors.centerIn: parent; icon: "check"; size: 16; color: c.enabled ? Theme.bg : Theme.off }
            Rectangle { visible: c.on && c.round; anchors.centerIn: parent; width: 8; height: 8; radius: 4; color: c.enabled ? Theme.bg : Theme.off }
        }
        Column {
            id: texts
            x: mark.width + 12; width: parent.width - x; anchors.verticalCenter: parent.verticalCenter; spacing: 2
            Label { width: parent.width; wrapMode: Text.Wrap; text: c.text; color: c.enabled ? Theme.text : Theme.off }
            Label { width: parent.width; wrapMode: Text.Wrap; visible: c.help !== ""; text: c.help; font.pixelSize: Theme.small; color: c.enabled ? Theme.muted : Theme.off }
        }
    }
}
