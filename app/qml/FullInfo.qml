// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

// Recording and weak reception in full screen: on the black bars, and if there are none, on an opaque strip at the bottom
Item {
    id: f
    property var pic
    property real lift: 0              // so they do not hide under the control bar
    readonly property bool sides: pic.freeRight >= 96
    readonly property bool plate: !sides && pic.freeBottom < 72

    Connections { target: Store; function onWeakShownChanged() { if (Store.weakShown) Store.got(() => Store.channel + " " + qsTr("weak")) } }

    Column {
        visible: !f.plate && Store.weakShown
        x: 20; anchors.bottom: parent.bottom; anchors.bottomMargin: 20 + f.lift
        spacing: 4
        Label { text: Store.channel; font.pixelSize: Theme.title; font.weight: Font.DemiBold }
        Label { text: qsTr("weak"); font.pixelSize: Theme.small; font.weight: Font.DemiBold; color: Theme.warn }
        Bars { value: Store.bars; on: Theme.warn }
    }
    Row {
        visible: !f.plate && Core.recording
        anchors.right: parent.right; anchors.rightMargin: 20; y: 20
        spacing: 8
        Rectangle { width: 12; height: 12; radius: 2; color: Theme.rec; anchors.verticalCenter: parent.verticalCenter }
        Label { digits: true; text: Store.clock(Core.recordSeconds); font.weight: Font.DemiBold }
    }
    Rectangle {
        visible: f.plate && (Core.recording || Store.weakShown)
        anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: parent.bottom; anchors.bottomMargin: 12 + f.lift
        width: tag.width + 24; height: 32; radius: Theme.radius; color: Theme.surface
        Row {
            id: tag
            x: 12; anchors.verticalCenter: parent.verticalCenter; spacing: 8
            Bars { visible: Store.weakShown; value: Store.bars; on: Theme.warn; anchors.verticalCenter: parent.verticalCenter }
            Label { visible: Store.weakShown; text: Store.channel + " " + qsTr("weak"); color: Theme.warn; font.weight: Font.DemiBold }
            Rectangle { visible: Core.recording; width: 12; height: 12; radius: 2; color: Theme.rec; anchors.verticalCenter: parent.verticalCenter }
            Label { visible: Core.recording; digits: true; text: Store.clock(Core.recordSeconds); font.weight: Font.DemiBold }
        }
    }
}
