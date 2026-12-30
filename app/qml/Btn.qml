// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Templates as T

// The app's only button: an icon, a label or both
T.AbstractButton {
    id: b
    property string glyph
    property string tip
    property bool filled: false        // the main action
    property bool quiet: false         // no background until hovered
    property bool lit: false           // a mode that is on
    property color ink: !enabled ? Theme.off : filled ? Theme.bg : Theme.text
    property color fill: filled ? Theme.accent : lit ? Theme.accentDim : quiet ? "transparent" : Theme.raised
    property alias extra: slot.data
    property real radius: Theme.radius

    implicitHeight: Theme.control
    implicitWidth: Math.max(implicitHeight, content.implicitWidth + (text ? 28 : 0))
    focusPolicy: Qt.TabFocus
    hoverEnabled: true
    Accessible.name: text || tip

    background: Rectangle {
        radius: b.radius
        color: !b.enabled || !(b.hovered || b.pressed) ? b.fill
             : b.filled ? Qt.lighter(Theme.accent, b.pressed ? 0.95 : 1.08) : b.lit ? "#26486C" : Theme.hover
        border.color: b.lit ? Theme.accent : "transparent"
        border.width: b.lit ? 1 : 0
        Rectangle {
            anchors.fill: parent; anchors.margins: -3
            visible: b.visualFocus
            color: "transparent"; radius: b.radius + 3
            border.color: Theme.accent; border.width: 2
        }
    }
    contentItem: Item {
        implicitWidth: content.implicitWidth
        Row {
            id: content
            anchors.centerIn: parent
            spacing: 8
            Glyph { visible: b.glyph !== ""; icon: b.glyph; color: b.ink; anchors.verticalCenter: parent.verticalCenter }
            Label { visible: b.text !== ""; text: b.text; color: b.ink; font.weight: b.filled ? Font.DemiBold : Font.Normal; anchors.verticalCenter: parent.verticalCenter }
            Row { id: slot; visible: children.length > 0; spacing: 8; anchors.verticalCenter: parent.verticalCenter }
        }
    }
    Tip { visible: b.hovered && b.tip !== "" && !b.pressed; text: b.tip }
}
