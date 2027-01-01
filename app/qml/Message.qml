// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

// One message in the middle and no more than one button
Column {
    id: m
    function about(problem) { return ({
        starting: ["usb", qsTr("Starting the adapter"), qsTr("This takes a few seconds"), ""],
        noadapter: ["usb", qsTr("Connect the adapter"), Host.mobile ? qsTr("Plug the RTL8812BU/8822B adapter into the phone. The phone and the converter to USB-C must support USB 3")
                                                                    : qsTr("Plug the RTL8812BU/8822B adapter into a USB 3 port: it is blue or marked SS"), ""],
        driver: ["shield-check", qsTr("Driver needed"), online + qsTr("Once it is installed, RTL8812BU/8822B adapters on this PC will no longer work as Wi-Fi"), Access.busy ? qsTr("Installing…") : qsTr("Install")],
        access: ["lock-keyhole", qsTr("No access to the adapter"), Host.mobile ? qsTr("Allow it in the system window. With the box ticked there, the phone will not ask again") : online + qsTr("Once allowed, RTL8812BU/8822B adapters on this PC will no longer work as Wi-Fi. The system will ask for your password once"), Access.busy ? qsTr("Waiting…") : qsTr("Allow")],
        replug: ["usb", qsTr("Reconnect the adapter"), qsTr("Unplug it for 10 seconds, then plug it in again. If that does not help, restart the PC"), ""],
        usb2: ["usb", qsTr("The adapter runs as USB 2"), Host.mobile ? qsTr("Video needs USB 3, but many USB-A to USB-C converters carry only USB 2. Use one rated for USB 3. Phones that have only USB 2 will not work") : qsTr("Unplug it for 10 seconds, then plug it into a USB 3 port without a hub"), ""],
        busy: ["usb", qsTr("The adapter is busy"), qsTr("Close the other program that receives video through it"), ""],
        broken: ["usb", qsTr("The adapter does not respond"), Host.mobile ? qsTr("Unplug it for 10 seconds, then plug it in again. If that does not help, restart the phone") : qsTr("Unplug it for 10 seconds, then plug it in again. If that does not help, try another USB 3 port"), ""],
        failed: ["triangle-alert", qsTr("Reception has failed"), qsTr("Restart the app"), ""],
        nosignal: ["antenna", qsTr("No signal on %1").arg(Store.channel), qsTr("The picture will return by itself as soon as the signal does"), Core.search ? "" : qsTr("Auto search")],
        digital: ["radio-tower", qsTr("Digital video on %1").arg(Store.channel), qsTr("Only analog video is supported. Choose another channel"), ""],
        restart: ["refresh-cw", qsTr("Restarting"), qsTr("The picture will be back in a moment"), ""]
    })[problem] || ["", "", "", ""] }
    // I3: consent must be deliberate if the network disappears after it
    readonly property string online: Access.network ? qsTr("This PC is connected to the network through this very adapter.") + " " : ""
    readonly property bool permission: Store.problem === "driver" || Store.problem === "access"
    readonly property var now: about(Store.problem)
    property string told              // the title that is already in the log
    Connections { target: Store; function onProblemChanged() { Qt.callLater(m.tell) } }   // may change several times at once
    function tell() {
        const title = now[1]
        if (title && title !== told) Store.got(() => about(Store.problem)[1])
        told = title
    }
    spacing: 8
    Glyph { anchors.horizontalCenter: parent.horizontalCenter; size: 32; icon: m.now[0]; color: Theme.accent }
    Item { width: 1; height: 4 }
    Label { width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap; text: m.now[1]; font.pixelSize: Theme.title; font.weight: Font.DemiBold }
    Label { width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap; text: m.now[2]; color: Theme.muted; lineHeight: 1.35 }
    Item { width: 1; height: 8; visible: go.visible }
    Btn {
        id: go
        anchors.horizontalCenter: parent.horizontalCenter
        enabled: !m.permission || !Access.busy
        filled: enabled
        visible: text !== "" && (!m.permission || Access.able)
        text: m.now[3]
        implicitWidth: Math.max(136, contentItem.implicitWidth + 40)
        onClicked: m.permission ? Access.allow() : Store.toggleSearch()
    }
}
