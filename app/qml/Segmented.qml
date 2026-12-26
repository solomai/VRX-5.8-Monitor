// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Templates as T

// A switch between several options with one press
Rectangle {
    id: seg
    property var options: []
    property int current: 0
    property bool even: true           // equal width of the options
    property int pad: 20               // option padding, both sides together
    signal chosen(int index)
    implicitHeight: 36
    implicitWidth: row.implicitWidth + 6
    radius: Theme.radius
    color: Theme.bg
    Row {
        id: row
        x: 3; y: 3
        height: parent.height - 6
        Repeater {
            id: rep
            model: seg.options
            T.AbstractButton {
                id: o
                required property int index
                required property var modelData
                readonly property bool on: index === seg.current
                text: String(modelData)
                height: row.height
                implicitWidth: lab.implicitWidth + seg.pad
                width: seg.even ? (seg.width - 6) / seg.options.length : implicitWidth
                focusPolicy: Qt.TabFocus
                hoverEnabled: true
                Accessible.name: text
                onClicked: seg.chosen(index)
                background: Rectangle {
                    radius: 6
                    color: o.on ? Theme.raised : "transparent"
                    border.color: o.visualFocus ? Theme.accent : "transparent"; border.width: 2
                }
                contentItem: Label {
                    id: lab
                    text: o.text
                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                    color: o.on || o.hovered ? Theme.text : Theme.muted
                    font.weight: o.on ? Font.DemiBold : Font.Normal
                }
            }
        }
    }
}
