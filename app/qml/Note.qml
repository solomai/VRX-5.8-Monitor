// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Layouts

// A message on a plate: an icon, what happened, what to do and one action
Rectangle {
    id: n
    property string glyph
    property color tone: Theme.text
    property string text               // the first sentence says what happened, the rest what to do
    property string action
    property bool listed: false        // in the settings: the whole plate is the button
    readonly property int end: text.indexOf(". ")
    signal act()
    implicitHeight: row.implicitHeight + 20
    radius: 12
    color: listed ? Theme.raised : Theme.surface
    border.color: Theme.line
    MouseArea {   // what lies under the plate must not be pressed through it
        anchors.fill: parent
        Accessible.role: Accessible.Button; Accessible.name: n.text; Accessible.ignored: !n.listed
        onClicked: if (n.listed && n.action !== "") n.act()
    }
    RowLayout {
        id: row
        x: 12; width: parent.width - 16; anchors.verticalCenter: parent.verticalCenter; spacing: 12
        Rectangle {
            implicitWidth: 36; implicitHeight: 36; radius: 18; color: Qt.alpha(n.tone, 0.16)
            Glyph { anchors.centerIn: parent; icon: n.glyph; color: n.tone }
        }
        ColumnLayout {
            Layout.fillWidth: true; Layout.rightMargin: n.action === "" ? 8 : 0; spacing: 3
            Label { Layout.fillWidth: true; wrapMode: Text.Wrap; font.weight: Font.DemiBold; text: n.end < 0 ? n.text : n.text.slice(0, n.end) }
            Label { visible: n.end >= 0; Layout.fillWidth: true; wrapMode: Text.Wrap; font.pixelSize: 13; color: Theme.muted; text: n.text.slice(n.end + 2) }
        }
        Btn { visible: n.action !== "" && !n.listed; quiet: true; text: n.action; ink: Theme.accent; implicitHeight: 40; onClicked: n.act() }
        Glyph { visible: n.action !== "" && n.listed; Layout.rightMargin: 8; icon: "chevron-right"; size: 16; color: Theme.muted }
    }
}
