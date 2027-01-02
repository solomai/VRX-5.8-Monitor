// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Layouts

// How smoothly the picture goes and what stops it: the answer first, then how often it has happened since the start
Group {
    id: s
    readonly property var now: Core.smoothness
    readonly property var stutters: now.stutters || [0, 0, 0, 0, 0]   // vrx_cause: USB, the processor, reception, the screen, unknown
    readonly property var lately: now.recent || [0, 0, 0, 0, 0]       // of them in the last minute
    readonly property int minutes: Math.floor((now.watched || 0) / 60)
    readonly property int all: sum(stutters)
    readonly property var causes: [0, 1, 2, 3, 4].filter(c => stutters[c] > 0).sort((a, b) => stutters[b] - stutters[a])
    // Auto search stops the picture for a moment, and it takes another one to appear: that is not the end of it
    readonly property bool watching: Store.live || (Store.searching ? Core.searchAlive : Store.receiving && Core.scan === "" && !Store.noSignal)
    readonly property int losing: Core.cpuLosing ? 1 : Core.usbLosing ? 0 : -1   // all the time: the picture may even move, but with holes
    readonly property bool bad: watching && (losing >= 0 || sum(lately) > 1)
    readonly property int blamed: !bad ? -1 : losing >= 0 ? losing : lately.indexOf(Math.max(...lately))
    readonly property var advice: [qsTr("USB is interrupted. Try another USB 3 port without a hub"), Store.reliefText(), qsTr("Weak reception. Point the antenna at the drone or fly closer"),
                                   qsTr("The screen can't keep up. Close other programs"), qsTr("The cause is unknown. Save the log, it may help to find it")]
    readonly property var names: [qsTr("USB was interrupted"), qsTr("The processor was too slow"), qsTr("Weak reception"), qsTr("The screen was too slow"), qsTr("Unknown cause")]
    function sum(counts) { return counts.reduce((a, b) => a + b, 0) }
    component Line: Rectangle { Layout.fillWidth: true; Layout.topMargin: 6; Layout.bottomMargin: 6; implicitHeight: 1; color: Theme.line }

    visible: (now.watched || 0) >= 1
    name: qsTr("Picture smoothness")
    RowLayout {
        Layout.fillWidth: true; Layout.topMargin: 8; Layout.bottomMargin: 8; spacing: 10
        Glyph {
            Layout.alignment: Qt.AlignTop; Layout.topMargin: 1
            icon: s.bad ? "triangle-alert" : s.watching ? "circle-check" : "antenna"; color: s.bad ? Theme.warn : s.watching ? Theme.ok : Theme.muted
        }
        ColumnLayout {
            Layout.fillWidth: true; spacing: 4
            Label {
                Layout.fillWidth: true; wrapMode: Text.Wrap; font.pixelSize: Theme.title; font.weight: Font.DemiBold
                text: s.bad ? qsTr("The picture stutters") : !s.watching ? qsTr("No picture right now") : s.all ? qsTr("The picture is smooth now") : qsTr("The picture runs smoothly")
            }
            Label {
                visible: text !== ""
                Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.muted; lineHeight: 1.3
                text: s.bad ? s.advice[s.blamed] : s.all ? (s.now.ago < 60 ? qsTr("The last stutter was less than a minute ago") : qsTr("The last stutter was %1 min ago").arg(Math.floor(s.now.ago / 60)))
                            : s.minutes ? qsTr("No stutters in %1 min").arg(s.minutes) : ""
            }
        }
    }
    Btn { visible: s.blamed === 1 && Store.relief !== ""; Layout.fillWidth: true; Layout.bottomMargin: 8; text: qsTr("Settings"); onClicked: Store.help("cpu", Store.reliefPage) }

    Line { visible: s.all > 0 }
    // One cause, and it is named above: the number is enough
    SetRow { id: number; visible: s.bad && s.causes.length === 1 && s.causes[0] === s.blamed; implicitHeight: 32; title: qsTr("Stutters in %1 min").arg(Math.max(1, s.minutes)); Label { digits: true; text: s.all; font.weight: Font.DemiBold } }
    Label {
        visible: s.all > 0 && !number.visible
        Layout.fillWidth: true; Layout.topMargin: 4; Layout.bottomMargin: 4; wrapMode: Text.Wrap; font.pixelSize: Theme.small; font.weight: Font.DemiBold; color: Theme.muted
        text: qsTr("Stuttered %n time(s) in %1 min", "", s.all).arg(Math.max(1, s.minutes))
    }
    Repeater {
        model: number.visible ? [] : s.causes
        ColumnLayout {
            id: cause
            required property int modelData
            Layout.fillWidth: true; Layout.topMargin: 5; Layout.bottomMargin: 7; spacing: 5
            RowLayout {
                Label { Layout.fillWidth: true; wrapMode: Text.Wrap; text: s.names[cause.modelData] }
                Label { digits: true; text: s.stutters[cause.modelData]; font.weight: Font.DemiBold }
            }
            Rectangle {   // the color means nothing: how much of them all
                visible: s.causes.length > 1
                Layout.fillWidth: true; implicitHeight: 4; radius: 2; color: Theme.raised
                Rectangle { width: parent.width * s.stutters[cause.modelData] / s.all; height: 4; radius: 2; color: Theme.muted }
            }
        }
    }
    Line { visible: !number.visible && (spare.visible || gone.visible || missing.visible) }
    SetRow { id: spare; visible: s.now.spare > 0 && s.blamed !== 1; implicitHeight: 32; title: qsTr("Processor headroom"); Label { text: ["", qsTr("none"), qsTr("small"), qsTr("large")][s.now.spare || 0]; font.weight: Font.DemiBold } }
    Label { id: gone; visible: s.now.breaks > 0; Layout.fillWidth: true; Layout.topMargin: 7; Layout.bottomMargin: 7; wrapMode: Text.Wrap; text: qsTr("Reception was lost %n time(s)", "", s.now.breaks || 0) }
    Label { id: missing; visible: Core.recordLost > 0; Layout.fillWidth: true; Layout.topMargin: 7; Layout.bottomMargin: 7; wrapMode: Text.Wrap; text: qsTr("The recording lacks %n frame(s)", "", Core.recordLost) }
}
