// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

// What to show now: a short message matters more than a steady warning
Note {
    id: n
    property real limit: 400
    property bool active: true
    property bool only: false          // only a short message
    property bool steady: false        // only a steady warning
    readonly property bool brief: Store.toast !== null && !steady
    readonly property var warnings: ({   // each: icon, text, action, settings page
        cpu: Store.prerec > 0 && !Core.recording ? ["cpu", qsTr("The processor can't keep up. Turn off pre-recording"), qsTr("Settings"), "root"]
           : Store.carrier ? ["cpu", qsTr("The processor can't keep up. Turn off Weak signal"), qsTr("Settings"), "decoder"]
                           : ["cpu", qsTr("The processor can't keep up. Close other programs"), "", ""],
        loss: ["triangle-alert", qsTr("USB losses %1 %").arg(Math.max(1, Math.round(Core.usbLosingShare))), qsTr("Check the port"), "diagnostics"],
        disk: ["hard-drive", qsTr("Low disk space: enough for %1 min").arg(Math.floor(Core.diskLeft / 60)), Host.folders ? qsTr("Change folder") : "", "root"]
    })
    readonly property var warning: only ? undefined : warnings[Store.notice]
    readonly property bool bad: brief && Store.toast.bad
    visible: active && (brief || warning !== undefined)
    width: Math.min(implicitWidth, limit)
    glyph: brief ? (bad ? "triangle-alert" : "circle-check") : warning ? warning[0] : ""
    tone: brief && !bad ? Theme.ok : Theme.warn
    title: brief ? Store.toast.text : warning ? warning[1] : ""
    action: brief ? (Store.toast.path ? qsTr("Show file") : "") : warning ? warning[2] : ""
    onAct: {
        if (brief) Host.showFile(Store.toast.path)
        else { Store.panel = true; Store.page = warning[3] }
    }
}
