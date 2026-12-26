// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T

T.AbstractButton {
    id: l
    property string value
    Layout.fillWidth: true
    implicitWidth: 280
    implicitHeight: Theme.control
    focusPolicy: Qt.TabFocus; hoverEnabled: true
    Accessible.name: text + " " + value
    background: Rectangle {
        anchors.fill: parent; anchors.leftMargin: -8; anchors.rightMargin: -8
        radius: Theme.radius; color: l.hovered || l.pressed ? Theme.raised : "transparent"
        border.color: l.visualFocus ? Theme.accent : "transparent"; border.width: 2
    }
    contentItem: Item {
        Label { id: name; text: l.text; color: l.enabled ? Theme.text : Theme.off; anchors.verticalCenter: parent.verticalCenter }
        Label { text: l.value; elide: Text.ElideLeft; width: Math.min(implicitWidth, arrow.x - name.width - 18); color: l.enabled ? Theme.muted : Theme.off; anchors.right: arrow.left; anchors.rightMargin: 6; anchors.verticalCenter: parent.verticalCenter }
        Glyph { id: arrow; visible: l.enabled; icon: "chevron-right"; size: 16; color: Theme.muted; anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter }
    }
}
