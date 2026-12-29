// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Layouts

// Six items: channel, auto search, screenshot, recording, full screen, settings
Rectangle {
    id: bar
    property bool tall: false          // portrait window: two rows
    color: Theme.surface
    implicitHeight: tall ? 2 * Theme.control + 24 : Theme.control + 16

    component ChannelButton: Btn {
        id: chb
        readonly property bool known: Store.channel !== "" && !Store.adapterProblem
        implicitWidth: 172
        enabled: !Store.adapterProblem
        lit: Store.mapOpen
        Accessible.name: qsTr("Channel") + " " + Store.channel
        tip: qsTr("Channels (C)")
        onClicked: Store.mapOpen ? Store.back() : Store.openMap(0)
        contentItem: Item {
            Label { visible: !chb.known; x: 14; anchors.verticalCenter: parent.verticalCenter; text: qsTr("Channel"); color: chb.ink }
            Row {
                visible: chb.known
                x: 14; anchors.verticalCenter: parent.verticalCenter; spacing: 10
                Bars { value: Store.bars; on: Store.weakShown ? Theme.warn : Theme.ok; anchors.verticalCenter: parent.verticalCenter }
                Label { text: Store.channel; font.weight: Font.DemiBold; color: chb.ink; anchors.verticalCenter: parent.verticalCenter }
                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    text: Store.weakShown ? qsTr("weak") : Store.mhz + " MHz"
                    digits: true; font.pixelSize: Theme.small; font.weight: Store.weakShown ? Font.DemiBold : Font.Normal
                    color: Store.weakShown ? Theme.warn : Theme.muted
                }
            }
            Glyph { anchors.right: parent.right; anchors.rightMargin: 12; anchors.verticalCenter: parent.verticalCenter; size: 16; icon: Store.mapOpen ? "chevron-down" : "chevron-up"; color: chb.enabled ? Theme.muted : Theme.off }
        }
    }
    component AutoButton: Btn {
        id: ab
        readonly property bool paused: Core.search && (Core.recording || Store.mapOpen)
        enabled: !Store.adapterProblem
        filled: Store.searching
        lit: Core.search && !Store.searching
        glyph: Store.searching ? "" : "search"
        text: Store.searching ? "" : paused ? qsTr("Auto search, paused") : qsTr("Auto search")
        tip: Store.searching ? qsTr("Stop (A)") : qsTr("Auto search (A)")
        Accessible.name: Store.searching ? qsTr("Stop") : text
        implicitWidth: contentItem.implicitWidth + 28
        onClicked: Store.toggleSearch()
        extra: [
            Rectangle { visible: Store.searching; width: 12; height: 12; radius: 2; color: Theme.bg; anchors.verticalCenter: parent.verticalCenter },
            Label { visible: Store.searching; text: qsTr("Stop"); color: Theme.bg; font.weight: Font.DemiBold },
            Label { visible: Core.searchIn >= 0 && !ab.paused; width: 34; horizontalAlignment: Text.AlignRight; digits: true; text: qsTr("%1 s").arg(Core.searchIn); color: Theme.accent; font.weight: Font.DemiBold }
        ]
    }
    component ShotButton: Btn { enabled: Store.live; quiet: true; glyph: "camera"; tip: qsTr("Screenshot (S)"); onClicked: Store.shot() }
    component RecButton: Btn {
        id: rb
        enabled: Store.canRecord
        quiet: !Core.recording
        fill: Core.recording ? Theme.recDim : quiet ? "transparent" : Theme.raised
        implicitWidth: contentItem.implicitWidth + 28
        tip: Core.recording ? qsTr("Stop recording (R)") : qsTr("Record (R)")
        Accessible.name: tip
        onClicked: Store.toggleRecord()
        extra: [
            Rectangle { width: 12; height: 12; radius: Core.recording ? 2 : 6; color: rb.enabled ? Theme.rec : "#6B4448"; anchors.verticalCenter: parent.verticalCenter },
            Label { digits: true; text: Core.recording ? Store.clock(Core.recordSeconds) : qsTr("Record"); color: rb.ink; font.weight: Core.recording ? Font.DemiBold : Font.Normal }
        ]
    }
    component FullButton: Btn {
        quiet: true; glyph: Store.fullscreen ? "minimize" : "maximize"
        tip: Store.fullscreen ? qsTr("Exit full screen (Esc)") : qsTr("Full screen (F11)").replace("F11", Qt.platform.os === "osx" ? "F" : "F11")   // macOS itself takes F11
        onClicked: Store.fullscreen = !Store.fullscreen
    }
    component SetButton: Btn {
        quiet: !Store.panel; lit: Store.panel; glyph: "settings-2"; tip: qsTr("Settings")
        onClicked: Store.togglePanel()
        Rectangle {   // something is wrong, and how many
            visible: Store.notices.length > 0
            x: parent.width / 2 + 3; y: parent.height / 2 - 18; width: 18; height: 18; radius: 9
            color: Theme.warn; border.color: Theme.surface; border.width: 2
            Label { anchors.centerIn: parent; font.pixelSize: 11; font.weight: Font.DemiBold; color: Theme.bg; text: Store.notices.length > 1 ? Store.notices.length : "!" }
        }
    }

    // landscape: one row
    Row {
        visible: !bar.tall
        x: 8; anchors.verticalCenter: parent.verticalCenter; spacing: 8
        ChannelButton {}
        AutoButton {}
    }
    Row {
        visible: !bar.tall
        anchors.right: parent.right; anchors.rightMargin: 8; anchors.verticalCenter: parent.verticalCenter; spacing: 8
        ShotButton {}
        RecButton {}
        FullButton {}
        SetButton {}
    }

    // portrait: two rows, larger buttons for a finger
    ColumnLayout {
        visible: bar.tall
        anchors.fill: parent; anchors.margins: 8; spacing: 8
        RowLayout {
            spacing: 8
            ChannelButton { Layout.fillWidth: true; Layout.preferredWidth: 10 }
            AutoButton { Layout.fillWidth: true; Layout.preferredWidth: 10 }
        }
        RowLayout {
            spacing: 8
            ShotButton { quiet: false; Layout.fillWidth: true; Layout.preferredWidth: 10 }
            RecButton { quiet: false; Layout.fillWidth: true; Layout.preferredWidth: 20 }
            FullButton { quiet: false; Layout.fillWidth: true; Layout.preferredWidth: 10 }
            SetButton { quiet: false; Layout.fillWidth: true; Layout.preferredWidth: 10 }
        }
    }
}
