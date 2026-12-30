// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Layouts

// Settings that belong together, in one frame: the name on a strip and, if there is a key, a switch for all of them
Rectangle {
    id: g
    property string key                // in Store
    property string name               // "": no strip
    property string help
    property alias extra: corner.data  // on the right of the strip
    default property alias rows: body.data
    Layout.fillWidth: true
    implicitWidth: 304
    implicitHeight: col.implicitHeight + 2
    color: "transparent"; radius: 12; border.color: Theme.line
    ColumnLayout {
        id: col
        x: 1; y: 1; width: parent.width - 2; spacing: 0
        Rectangle {
            visible: g.name !== ""
            Layout.fillWidth: true
            implicitHeight: Math.max(Theme.control, texts.implicitHeight + 16)
            topLeftRadius: 11; topRightRadius: 11; color: Theme.raised
            Column {
                id: texts
                x: 11; width: corner.x - x - 12; anchors.verticalCenter: parent.verticalCenter; spacing: 2
                Label { width: parent.width; wrapMode: Text.Wrap; text: g.name; font.weight: Font.DemiBold }
                Label { width: parent.width; wrapMode: Text.Wrap; visible: g.help !== ""; text: g.help; font.pixelSize: Theme.small; color: Theme.muted }
            }
            Row {
                id: corner
                anchors.right: parent.right; anchors.rightMargin: g.key === "" ? 3 : 11   // a flat button has 8 of its own
                anchors.verticalCenter: parent.verticalCenter
                Toggle { visible: g.key !== ""; checked: g.key !== "" && Store[g.key]; onToggled: Store[g.key] = checked; Accessible.name: g.name }
            }
        }
        ColumnLayout {   // switched off, the rows keep their own marks
            id: body
            enabled: g.key === "" || Store[g.key]
            Layout.fillWidth: true; Layout.margins: 11; Layout.topMargin: 5; Layout.bottomMargin: 5
            spacing: 0
        }
    }
}
