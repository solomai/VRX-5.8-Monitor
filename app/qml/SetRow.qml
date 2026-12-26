// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Layouts

// A settings row: name, explanation, a control on the right
Item {
    id: r
    property string title
    property string help
    property color helpColor: Theme.muted
    property bool dim: false
    default property alias control: box.data
    Layout.fillWidth: true
    implicitWidth: 280
    implicitHeight: Math.max(Theme.control, texts.implicitHeight + (help ? 14 : 0))
    Column {
        id: texts
        anchors.verticalCenter: parent.verticalCenter
        width: parent.width - box.childrenRect.width - 12
        spacing: 2
        Label { width: parent.width; wrapMode: Text.Wrap; text: r.title; color: r.dim ? Theme.off : Theme.text }
        Label { width: parent.width; wrapMode: Text.Wrap; visible: r.help !== ""; text: r.help; font.pixelSize: Theme.small; color: r.dim ? Theme.off : r.helpColor }
    }
    Item {
        id: box
        anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
        width: childrenRect.width; height: childrenRect.height
    }
}
