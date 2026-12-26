// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

Row {
    id: l
    property real gap: 20
    property bool current: false
    spacing: gap
    Repeater {
        model: [["video", qsTr("video")], ["near", qsTr("adjacent")], ["digital", qsTr("digital")], ["wifi", "Wi-Fi"]]
        Row {
            required property var modelData
            spacing: 6
            ChannelMark { kind: modelData[0]; value: 3; anchors.verticalCenter: parent.verticalCenter }
            Label { text: modelData[1]; font.pixelSize: Theme.small; color: Theme.muted; anchors.verticalCenter: parent.verticalCenter }
        }
    }
    Row {
        visible: l.current; spacing: 6
        Rectangle { width: 16; height: 14; radius: 4; color: "transparent"; border.color: Theme.accent; border.width: 2; anchors.verticalCenter: parent.verticalCenter }
        Label { text: qsTr("current channel"); font.pixelSize: Theme.small; color: Theme.muted; anchors.verticalCenter: parent.verticalCenter }
    }
}
