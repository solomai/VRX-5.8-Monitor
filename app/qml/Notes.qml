// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

// A warning by its name or, without a name, the short message
Note {
    id: n
    property string warning
    function about(name) { return ({   // icon, text, action, settings page
        cpu: ["cpu", Store.reliefText(), Store.relief ? qsTr("Settings") : "", Store.reliefPage],
        loss: ["triangle-alert", qsTr("USB losses %1 %").arg(Math.max(1, Math.round(Core.usbLosingShare))), qsTr("Check the port"), "diagnostics"],
        disk: ["hard-drive", qsTr("Low disk space. Enough for %1 min").arg(Math.floor(Core.diskLeft / 60)), Host.folders ? qsTr("Change folder") : "", "root"]
    })[name] }
    readonly property var now: about(warning)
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
