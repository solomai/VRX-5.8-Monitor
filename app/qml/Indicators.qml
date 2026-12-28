// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

// What the user chose to see beside the picture: a column, or a line. A line that does not fit becomes two, by groups.
// Both sizes are known in advance, whichever of them is on the screen: Picture chooses by them
Grid {
    id: f
    property bool column: false
    property real room: 0              // width of the window
    readonly property var signal: [channel, level, standard].filter(i => i.on)
    readonly property var stream: [rate, delay, loss].filter(i => i.on)
    readonly property var all: Store.indicators ? signal.concat(stream) : []
    readonly property int row: 20
    readonly property int gap: 20
    readonly property real columnWidth: all.length ? 32 + Math.max(...all.map(i => i.narrow)) : 0
    function twoLines(room) { return signal.length > 0 && stream.length > 0 && all.reduce((sum, i) => sum + i.wide + gap, -gap) > room - 24 }
    function lineHeight(room) { return all.length ? (twoLines(room) ? 2 : 1) * row + 12 : 0 }

    visible: all.length > 0
    columns: column || twoLines(room) ? 1 : 2
    columnSpacing: gap; rowSpacing: column ? 8 : 0

    component Value: Label {
        id: v
        property bool on: true
        property string widest         // room for it is always kept, so nothing moves when a number changes
        readonly property real narrow: Math.ceil(Math.max(implicitWidth, metrics.advanceWidth))
        readonly property real wide: narrow
        visible: on
        width: narrow; height: f.row
        verticalAlignment: Text.AlignVCenter
        digits: true; color: Theme.muted
        TextMetrics { id: metrics; font: v.font; text: v.widest }
    }
    component Group: Grid {
        property int count
        visible: count > 0
        columns: f.column ? 1 : Math.max(1, count)
        columnSpacing: f.gap; rowSpacing: 8
    }

    Group {
        count: f.signal.length
        Item {
            id: channel
            readonly property bool on: Store.showChannel
            readonly property real narrow: mhz.width
            readonly property real wide: mhz.lead + mhz.width
            visible: on
            width: f.column ? narrow : wide; height: f.column ? 2 * f.row : f.row
            Label {
                id: name
                height: f.row; verticalAlignment: Text.AlignVCenter
                text: Store.channel; font.weight: Font.DemiBold; font.pixelSize: f.column ? Theme.title : Theme.body
            }
            Value {
                id: mhz
                readonly property real lead: Math.ceil(inLine.advanceWidth) + 8   // not name.width: that one depends on the column
                x: f.column ? 0 : lead; y: f.column ? f.row : 0
                text: Store.mhz ? Store.mhz + " MHz" : "–"; widest: "5917 MHz"
                TextMetrics { id: inLine; font.family: Theme.family; font.weight: Font.DemiBold; font.pixelSize: Theme.body; text: Store.channel }
            }
        }
        Item {
            id: level
            readonly property bool on: Store.showLevel
            readonly property real narrow: db.x + db.width
            readonly property real wide: narrow
            visible: on
            width: narrow; height: f.row
            Bars { value: Store.bars; anchors.verticalCenter: parent.verticalCenter }
            Value { id: db; x: 26; text: Store.live ? Math.round(Core.snr) + " dB" : "–"; widest: "30 dB" }
        }
        Value { id: standard; on: Store.showStandard; text: Core.standard || "–"; widest: "NTSC" }
    }
    Group {
        count: f.stream.length
        Value { id: rate; on: Store.showFps; text: Store.live ? Math.round(Core.fieldRate) + " fps" : "–"; widest: "60 fps" }
        Value { id: delay; on: Store.showDelay; text: Store.live ? Math.round(Core.delay) + " ms" : "–"; widest: "30 ms" }
        Value {
            id: loss
            function say(share) { return qsTr("loss %1 %").arg(Number(share).toLocaleString(Qt.locale(Host.language), "f", 1)) }
            on: Store.showLoss; text: Store.live ? say(Core.sourceLoss) : "–"; widest: say(10)
        }
    }
}
