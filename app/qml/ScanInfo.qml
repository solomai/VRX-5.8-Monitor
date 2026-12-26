// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

// Transmitter search: on an empty background or as a card over a frozen frame
Rectangle {
    id: s
    property bool card: false
    readonly property bool none: Core.searchEmpty > 0
    readonly property bool pause: Core.searchAlive && !none   // there was a picture, and it will be back in a moment
    color: card ? Theme.surface : "transparent"
    border.color: card ? Theme.line : "transparent"
    radius: 12
    implicitHeight: col.implicitHeight + 40
    Column {
        id: col
        x: 24; y: 20; width: parent.width - 48
        spacing: 8
        Glyph { visible: !s.card; anchors.horizontalCenter: parent.horizontalCenter; size: 32; icon: "search"; color: Theme.accent }
        Item { width: 1; height: 4; visible: !s.card }
        Row {
            spacing: 10
            x: s.card ? 0 : (parent.width - width) / 2
            Glyph { visible: s.card; icon: "search"; color: Theme.accent; anchors.verticalCenter: parent.verticalCenter }
            Label { text: s.pause ? qsTr("Scanning channels") : s.none ? qsTr("No transmitters found") : qsTr("Looking for a transmitter"); font.pixelSize: Theme.title; font.weight: Font.DemiBold }
        }
        Label {
            width: parent.width; wrapMode: Text.Wrap; lineHeight: 1.35
            horizontalAlignment: s.card ? Text.AlignLeft : Text.AlignHCenter
            color: s.card ? Theme.text : Theme.muted
            text: s.pause ? qsTr("The picture has paused and will be back in a moment")
                : s.none ? qsTr("Check that the drone is on and bring it closer. The search goes on") : qsTr("The app will pick the strongest signal")
        }
        Item { width: 1; height: 2 }
        Sweep {
            width: s.card ? parent.width : Math.min(parent.width, 280)
            anchors.horizontalCenter: parent.horizontalCenter
        }
        Label {
            visible: !s.none
            width: parent.width; font.pixelSize: Theme.small; color: Theme.muted
            horizontalAlignment: s.card ? Text.AlignLeft : Text.AlignHCenter
            digits: true
            text: qsTr("Checked %1 of 48 channels").arg(Core.scanChecked)
        }
    }
}
