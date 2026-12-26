// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

// Full-screen metrics: on the black bars, and if there are none, only recording and warnings on an opaque strip at the bottom
Item {
    id: f
    property var pic
    property real lift: 0              // so they do not hide under the control bar
    readonly property bool sides: pic.side >= 96
    readonly property real strip: (pic.height - pic.videoHeight) / 2
    readonly property bool plate: !sides && strip < 72
    readonly property string trouble: ({ cpu: qsTr("Processor losses"), loss: qsTr("USB losses"), disk: qsTr("Disk space") })[Store.notice] || ""
    readonly property string share: Store.notice === "disk" ? qsTr("%1 min").arg(Math.floor(Core.diskLeft / 60)) : Math.max(1, Math.round(Store.notice === "loss" ? Core.usbLosingShare : Core.cpuLoss)) + " %"

    Column {
        visible: !f.plate && Store.live && (Store.indicators || Store.weakShown)
        x: 20; anchors.bottom: parent.bottom; anchors.bottomMargin: 20 + f.lift
        spacing: 4
        Label { text: Store.channel; font.pixelSize: Theme.title; font.weight: Font.DemiBold }
        Label {
            font.pixelSize: Theme.small; font.weight: Store.weakShown ? Font.DemiBold : Font.Normal
            text: Store.weakShown ? qsTr("weak") : Store.mhz + " MHz"
            color: Store.weakShown ? Theme.warn : Theme.muted
        }
        Bars { value: Store.bars; on: Store.weakShown ? Theme.warn : Theme.ok }
    }
    Row {
        visible: !f.plate && Core.recording && Store.indicators
        anchors.right: parent.right; anchors.rightMargin: 20; y: 20
        spacing: 8
        Rectangle { width: 12; height: 12; radius: 2; color: Theme.rec; anchors.verticalCenter: parent.verticalCenter }
        Label { digits: true; text: Store.clock(Core.recordSeconds); font.weight: Font.DemiBold }
    }
    Column {
        visible: !f.plate && f.trouble !== ""
        anchors.right: parent.right; anchors.rightMargin: 20; anchors.bottom: parent.bottom; anchors.bottomMargin: 20 + f.lift
        width: Math.max(96, f.pic.side) - 28
        Label { width: parent.width; horizontalAlignment: Text.AlignRight; wrapMode: Text.Wrap; text: f.trouble; font.pixelSize: Theme.small; color: Theme.warn }
        Label { width: parent.width; horizontalAlignment: Text.AlignRight; text: f.share; font.pixelSize: Theme.title; font.weight: Font.DemiBold; color: Theme.warn; digits: true }
    }
    Rectangle {
        visible: f.plate && (Core.recording || Store.weakShown || f.trouble !== "")
        anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: parent.bottom; anchors.bottomMargin: 12 + f.lift
        width: tag.width + 24; height: 32; radius: Theme.radius; color: Theme.surface
        Row {
            id: tag
            x: 12; anchors.verticalCenter: parent.verticalCenter; spacing: 8
            Bars { visible: Store.weakShown; value: Store.bars; on: Theme.warn; anchors.verticalCenter: parent.verticalCenter }
            Label { visible: Store.weakShown; text: Store.channel + " " + qsTr("weak"); color: Theme.warn; font.weight: Font.DemiBold }
            Rectangle { visible: Core.recording; width: 12; height: 12; radius: 2; color: Theme.rec; anchors.verticalCenter: parent.verticalCenter }
            Label { visible: Core.recording; digits: true; text: Store.clock(Core.recordSeconds); font.weight: Font.DemiBold }
            Glyph { visible: f.trouble !== ""; icon: "triangle-alert"; size: 16; color: Theme.warn; anchors.verticalCenter: parent.verticalCenter }
            Label { visible: f.trouble !== ""; text: f.trouble + " " + f.share; digits: true; color: Theme.warn; font.weight: Font.DemiBold }
        }
    }
}
