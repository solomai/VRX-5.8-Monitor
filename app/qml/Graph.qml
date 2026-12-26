// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

// Level above noise in dB, the channels at their frequencies under the graph
Item {
    id: g
    property real lo: 5340
    property real hi: 5960
    property var rows: [0, 1, 2, 3, 4, 5]   // channel bands
    property real gutter: 84           // room for band names
    property real lane: 20
    property real sweepMhz: 0          // to the left the graph has just been updated, to the right it is still the previous pass
    readonly property real plot: Math.max(120, height - 28 - lane * rows.length)
    readonly property real w: width - gutter
    readonly property real k: w / (hi - lo)
    property real span: 40             // dB at the top edge. A nearby transmitter raises it, it is not lowered back: the graph would jump
    readonly property var tones: ({ video: Theme.ok, digital: Theme.digital, wifi: Theme.warn })
    readonly property var found: Core.found.filter(s => s.mhz + s.half > lo && s.mhz - s.half < hi)
    onFoundChanged: {
        for (const s of found) {
            const need = s.top / (1 - 42 / plot)   // a label has to fit above the peak
            if (need > span) span = Math.min(90, 10 * Math.ceil(need / 10))
        }
    }

    function px(f) { return gutter + (f - lo) * k }
    function py(d) { return plot - Math.max(d, 0) * plot / span }
    // The label stands above the peak. If there is already a stronger signal there, it goes even higher
    readonly property var notes: {
        const placed = []
        for (const s of found) {
            const wide = 58, high = 34
            const x = Math.min(Math.max(px(s.mhz) - wide / 2, gutter), width - wide)
            let y = py(s.top) - high - 6
            for (const p of placed) if (Math.abs(p.x - x) < wide - 14 && Math.abs(p.y - y) < high) y = p.y - high
            placed.push({ x: x, y: Math.max(0, y), width: wide, kind: s.kind,
                          title: s.channel >= 0 ? Core.channelNames[s.channel] : "Wi-Fi",
                          text: s.kind === "video" ? qsTr("video") : s.kind === "digital" ? qsTr("digital") : Math.round(2 * s.half) + " MHz" })
        }
        return placed
    }

    Repeater {   // the signal band passes through the channel rows
        model: g.found
        Rectangle {
            required property var modelData
            required property int index
            readonly property real b: Math.min(g.px(modelData.mhz + modelData.half), g.width)
            x: Math.max(g.px(modelData.mhz - modelData.half), g.gutter); width: Math.max(0, b - x); height: g.height
            color: g.tones[modelData.kind]; opacity: index === hit.at ? 0.22 : 0.1
        }
    }
    Repeater {
        model: { const o = []; for (let d = 0; d < g.span; d += g.span > 50 ? 20 : 10) o.push(d); return o }
        Item {
            required property int modelData
            y: Math.round(g.py(modelData)); width: g.width
            Rectangle { x: g.gutter; width: g.w; height: 1; color: Theme.line }
            Label {
                visible: g.gutter > 0 || modelData > 0
                text: modelData + " dB"; font.pixelSize: Theme.small; color: Theme.muted
                x: g.gutter > 0 ? g.gutter - implicitWidth - 10 : 2; y: g.gutter > 0 ? -implicitHeight / 2 : -implicitHeight - 1
            }
        }
    }
    SpectrumPlot {
        x: g.gutter; width: g.w; height: g.plot
        core: Core; lo: g.lo; hi: g.hi; span: g.span
        line: Theme.muted; video: Theme.ok; digital: Theme.digital; wifi: Theme.warn
    }
    Rectangle {   // where exactly the receiver is now
        id: cursor
        visible: g.sweepMhz > g.lo && g.sweepMhz < g.hi
        x: g.px(g.sweepMhz); width: 2; height: g.plot; color: Theme.sweep
        Rectangle {
            anchors.right: parent.left; height: parent.height; width: Math.min(48, cursor.x - g.gutter)
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0; color: Qt.alpha(Theme.sweep, 0) }
                GradientStop { position: 1; color: Qt.alpha(Theme.sweep, 0.2) }
            }
        }
    }
    Repeater {
        model: g.notes
        Column {
            required property var modelData
            x: modelData.x; y: modelData.y; width: modelData.width
            Label { anchors.horizontalCenter: parent.horizontalCenter; text: modelData.title; font.weight: Font.DemiBold }
            Label { anchors.horizontalCenter: parent.horizontalCenter; text: modelData.text; font.pixelSize: Theme.small; color: g.tones[modelData.kind] }
        }
    }
    MouseArea {   // one for the whole graph: signals update more often than a press lasts
        id: hit
        x: g.gutter; width: g.w; height: g.plot; hoverEnabled: true
        function nearest(x) {
            let best = -1, away = 1e9
            g.found.forEach((s, i) => {
                const d = Math.abs(g.px(s.mhz) - g.gutter - x)
                if (s.kind === "video" && d < Math.max(22, s.half * g.k) && d < away) { best = i; away = d }
            })
            return best
        }
        readonly property int at: containsMouse ? nearest(mouseX) : -1
        cursorShape: at >= 0 ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: e => { const i = nearest(e.x); if (i >= 0) Store.pick(g.found[i].channel) }
    }
    Repeater {
        model: { const o = []; for (let f = Math.ceil(g.lo / 100) * 100; f <= g.hi; f += 100) o.push(f); return o }
        Label { required property int modelData; text: modelData + " MHz"; font.pixelSize: Theme.small; color: Theme.muted; x: Math.min(g.px(modelData) - width / 2, g.width - width); y: g.plot + 4 }
    }
    Repeater {
        model: g.rows
        Item {
            id: lane
            required property int modelData    // band
            required property int index
            y: g.plot + 28 + index * g.lane; height: g.lane; width: g.width
            Label { visible: g.gutter > 0; text: Store.bands[lane.modelData]; font.pixelSize: Theme.small; color: Theme.muted; anchors.verticalCenter: parent.verticalCenter }
            Repeater {
                model: 8
                Item {
                    id: tick
                    required property int index
                    readonly property int channel: lane.modelData * 8 + index
                    readonly property var tone: g.tones[Core.kinds[channel]]
                    x: g.px(Core.channelMhz[channel]); height: g.lane
                    Rectangle { visible: Store.current === tick.channel; anchors.centerIn: lab; width: lab.width + 8; height: g.lane - 2; radius: 4; color: Theme.raised; border.color: Theme.accent }
                    Label { id: lab; anchors.verticalCenter: parent.verticalCenter; x: -width / 2; text: Core.channelNames[tick.channel]; font.pixelSize: 11; color: tick.tone || Theme.muted; font.weight: tick.tone ? Font.DemiBold : Font.Normal }
                }
            }
        }
    }
}
