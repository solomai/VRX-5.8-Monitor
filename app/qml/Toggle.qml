// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Templates as T

T.Switch {
    id: s
    implicitWidth: 44; implicitHeight: 44
    focusPolicy: Qt.TabFocus
    indicator: Rectangle {
        x: s.width - width; anchors.verticalCenter: parent.verticalCenter
        width: 40; height: 24; radius: 12
        color: !s.enabled ? Theme.raised : s.checked ? Theme.accent : Theme.track
        Rectangle {
            x: s.checked ? parent.width - width - 3 : 3; y: 3
            width: 18; height: 18; radius: 9
            color: !s.enabled ? Theme.off : s.checked ? Theme.bg : Theme.text
            Behavior on x { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        }
        Rectangle {
            anchors.fill: parent; anchors.margins: -3; radius: 15
            visible: s.visualFocus; color: "transparent"; border.color: Theme.accent; border.width: 2
        }
    }
}
