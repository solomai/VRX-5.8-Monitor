// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Templates as T

T.Slider {
    id: s
    implicitWidth: 144; implicitHeight: 44
    focusPolicy: Qt.TabFocus
    background: Rectangle {
        x: 0; anchors.verticalCenter: parent.verticalCenter
        width: s.width; height: 4; radius: 2; color: Theme.track
        Rectangle { width: s.visualPosition * (s.width - 18) + 9; height: 4; radius: 2; color: Theme.accent }
    }
    handle: Rectangle {
        x: s.visualPosition * (s.width - width); anchors.verticalCenter: parent.verticalCenter
        width: 18; height: 18; radius: 9; color: Theme.text
        border.color: s.visualFocus ? Theme.accent : "transparent"; border.width: 3
    }
}
