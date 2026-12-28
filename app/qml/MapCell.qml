// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Templates as T

// A map cell: name, frequency and channel state
T.AbstractButton {
    id: c
    property int channel               // number
    readonly property string name: Core.channelNames[channel]
    readonly property int mhz: Core.channelMhz[channel]
    property bool cursor: false
    readonly property string kind: Core.kinds[channel]
    readonly property bool done: kind !== ""
    readonly property bool strong: kind === "video" || kind === "digital" || kind === "wifi"
    readonly property bool roomy: width >= 76
    hoverEnabled: true
    focusPolicy: Qt.NoFocus
    Accessible.name: name + ", " + mhz + " MHz"
    onClicked: Store.pick(channel)
    background: Rectangle {
        radius: Theme.radius
        color: !c.done ? (c.hovered ? Theme.raised : "transparent")
             : Qt.lighter({ video: Theme.cellVideo, near: Theme.cellNear, digital: Theme.cellDigital, dnear: Theme.cellDigitalNear, wifi: Theme.cellWifi, idle: Theme.cellIdle }[c.kind] || Theme.raised, c.hovered ? 1.18 : 1)
        border.width: Store.current === c.channel ? 2 : c.done ? 0 : 1
        border.color: Store.current === c.channel ? Theme.accent : Theme.line
        Rectangle { anchors.fill: parent; anchors.margins: -3; radius: Theme.radius + 3; visible: c.cursor; color: "transparent"; border.color: Theme.text; border.width: 2 }
    }
    contentItem: Item {
        Column {
            anchors.left: parent.left; anchors.leftMargin: 8; anchors.verticalCenter: parent.verticalCenter
            spacing: 1
            Label { text: c.name; font.weight: Font.DemiBold; color: c.done ? Theme.text : Theme.muted }
            Label { digits: true; text: c.roomy ? c.mhz + " MHz" : c.mhz; font.pixelSize: Theme.small; color: c.strong ? Theme.text : Theme.muted }
        }
        ChannelMark {
            kind: c.kind; value: Store.levelBars(Core.levels[c.channel])
            anchors.right: parent.right; anchors.rightMargin: 7
            y: c.roomy ? Math.round(parent.height / 2 - 19) : 6
        }
    }
}
