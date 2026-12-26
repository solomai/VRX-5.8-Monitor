// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

// A short message or a warning with one action
Rectangle {
    id: n
    property string glyph
    property color tone: Theme.text
    property string title
    property string action
    property bool plain: false         // in the control bar, without its own background
    signal act()
    readonly property real rest: 24 + 18 + 8 + (n.action !== "" ? act.implicitWidth + 8 : 0)
    implicitWidth: text.implicitWidth + rest
    implicitHeight: Math.max(40, text.implicitHeight + 8)
    radius: Theme.radius
    color: plain ? "transparent" : Theme.surface
    border.color: plain ? "transparent" : Theme.line
    Row {
        x: 12; anchors.verticalCenter: parent.verticalCenter
        spacing: 8
        Glyph { icon: n.glyph; size: 18; color: n.tone; anchors.verticalCenter: parent.verticalCenter }
        Label {
            id: text
            text: n.title; anchors.verticalCenter: parent.verticalCenter
            wrapMode: Text.Wrap; maximumLineCount: 3; elide: Text.ElideRight   // the tip must fit even in a narrow window
            width: Math.max(0, Math.min(implicitWidth, n.width - n.rest))
        }
        Btn {
            id: act
            visible: n.action !== ""; quiet: true; text: n.action; ink: Theme.accent
            implicitHeight: 36
            anchors.verticalCenter: parent.verticalCenter
            onClicked: n.act()
        }
    }
}
