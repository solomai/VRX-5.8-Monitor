// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

// A warning by its name or, without a name, the short message
Note {
    id: n
    property string warning
    readonly property var warnings: ({   // each: icon, text, action, settings page
        cpu: Store.prerec > 0 && !Core.recording ? ["cpu", qsTr("The processor can't keep up. Turn off pre-recording"), qsTr("Settings"), "root"]
           : Store.filters && Store.carrier ? ["cpu", qsTr("The processor can't keep up. Turn off the “Weak signal” filter"), qsTr("Settings"), "decoder"]
                           : ["cpu", qsTr("The processor can't keep up. Close other programs"), "", ""],
        loss: ["triangle-alert", qsTr("USB losses %1 %").arg(Math.max(1, Math.round(Core.usbLosingShare))), qsTr("Check the port"), "diagnostics"],
        disk: ["hard-drive", qsTr("Low disk space. Enough for %1 min").arg(Math.floor(Core.diskLeft / 60)), Host.folders ? qsTr("Change folder") : "", "root"]
    })
    readonly property var now: warnings[warning]
    readonly property var toast: now ? null : Store.toast
    readonly property bool bad: now !== undefined || toast !== null && toast.bad
    glyph: now ? now[0] : bad ? "triangle-alert" : "circle-check"
    tone: bad ? Theme.warn : Theme.ok
    text: now ? now[1] : toast ? toast.text : ""
    action: now ? (listed && now[3] === Store.page ? "" : now[2]) : toast && toast.path ? qsTr("Show file") : ""   // no way to where we already are
    onAct: {
        if (now) Store.help(warning, now[3])
        else Host.showFile(toast.path)
    }
}
