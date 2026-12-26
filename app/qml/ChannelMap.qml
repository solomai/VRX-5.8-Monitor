// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Layouts

// Map of all 48 channels. Scans constantly while open
FocusScope {
    id: map
    property bool full: false          // over the whole area
    readonly property bool tall: height > width
    readonly property bool low: height < 420
    readonly property real pad: full ? (tall ? 8 : 14) : 22
    readonly property real head: low ? 47 : 64
    readonly property real foot: low ? 0 : tall ? 44 : 44
    readonly property real label: tall ? 0 : low ? 66 : 78
    readonly property real gap: full ? 4 : 6
    property int cursor: -1
    readonly property int count: Core.found.filter(s => s.kind !== "wifi").length
    readonly property string heard: Core.scanPasses > 0 || count > 0 ? qsTr("%n transmitter(s)", "", count) : ""   // zero is not known until the end of the first pass

    Rectangle { anchors.fill: parent; color: Theme.surface; radius: map.full ? 0 : 12; border.color: map.full ? "transparent" : Theme.line }
    MouseArea { anchors.fill: parent }   // do not let presses through to under the map

    onVisibleChanged: { cursor = -1; focus = false; if (visible) forceActiveFocus() }
    Keys.enabled: visible
    Keys.onPressed: e => {
        const step = { [Qt.Key_Left]: [-1, 0], [Qt.Key_Right]: [1, 0], [Qt.Key_Up]: [0, -1], [Qt.Key_Down]: [0, 1] }[e.key]
        if (Store.mapView === 0 && step) {
            const at = map.cursor < 0 ? Store.current : map.cursor
            let band = Math.floor(at / 8), ch = at % 8
            const dx = map.tall ? step[1] : step[0], dy = map.tall ? step[0] : step[1]
            ch = Math.min(7, Math.max(0, ch + dx)); band = Math.min(5, Math.max(0, band + dy))
            map.cursor = band * 8 + ch; e.accepted = true
        } else if ((e.key === Qt.Key_Return || e.key === Qt.Key_Enter) && map.cursor >= 0) {
            Store.pick(map.cursor); e.accepted = true
        }
    }

    RowLayout {
        id: header
        x: map.pad; width: parent.width - map.pad - (map.full ? 4 : 8); height: map.head
        spacing: map.tall ? 8 : 14
        Segmented {
            implicitWidth: map.tall ? 160 : 190; implicitHeight: map.low ? 34 : 36
            options: [qsTr("Channels"), qsTr("Spectrum")]
            current: Store.mapView
            onChosen: i => Store.mapView = i
        }
        Label { Layout.fillWidth: true; elide: Text.ElideRight; font.pixelSize: Theme.small; color: Theme.muted; text: map.heard }
        Legend { visible: map.low && Store.mapView === 0; gap: 11 }
        Btn { quiet: true; glyph: "x"; tip: qsTr("Close (Esc)"); implicitHeight: 40; implicitWidth: 40; onClicked: Store.back() }
    }

    Sweep {
        id: sweep
        readonly property real mhz: Core.scanMhz
        property real shownMhz: 0
        x: map.pad; y: map.head - (map.low ? 5 : 8); width: parent.width - 2 * map.pad
        onMhzChanged: { glideMhz.stop(); if (mhz > shownMhz) glideMhz.start(); else shownMhz = mhz }
        NumberAnimation { id: glideMhz; target: sweep; property: "shownMhz"; to: sweep.mhz; duration: 60 }
        // Above a single graph the right edge stands exactly above its cursor
        Binding on head { when: chart.item && !map.tall; value: chart.item ? chart.item.px(sweep.shownMhz) + 2 : 0 }
    }

    Item {   // channels
        id: grid
        visible: Store.mapView === 0
        readonly property real names: map.tall ? 22 : 0
        x: map.pad; y: map.head + names
        width: parent.width - 2 * map.pad
        height: parent.height - y - map.foot - (map.low ? 8 : 0)
        readonly property int cols: map.tall ? 6 : 8
        readonly property int rows: map.tall ? 8 : 6
        readonly property real cw: (width - map.label - (cols - 1) * map.gap) / cols
        readonly property real ch: Math.min(76, (height - (rows - 1) * map.gap) / rows)
        Repeater {
            model: Store.bands
            Label {
                required property string modelData
                required property int index
                text: modelData; color: Theme.muted; font.pixelSize: Theme.small
                fontSizeMode: Text.HorizontalFit; minimumPixelSize: 10
                x: map.tall ? index * (grid.cw + map.gap) : 0
                y: map.tall ? -20 : index * (grid.ch + map.gap)
                width: map.tall ? grid.cw : map.label - 6; height: map.tall ? 16 : grid.ch
                horizontalAlignment: map.tall ? Text.AlignHCenter : Text.AlignLeft; verticalAlignment: Text.AlignVCenter
            }
        }
        Repeater {
            model: 48
            MapCell {
                required property int index
                readonly property int band: Math.floor(index / 8)
                readonly property int num: index % 8
                channel: index
                cursor: map.cursor === index
                x: map.label + (map.tall ? band : num) * (grid.cw + map.gap)
                y: (map.tall ? num : band) * (grid.ch + map.gap)
                width: grid.cw; height: grid.ch
            }
        }
    }

    Loader {   // spectrum
        id: chart
        active: Store.mapView === 1 && map.visible
        x: map.pad; y: map.head + 4
        width: parent.width - 2 * map.pad - (map.full && !map.tall ? 4 : 0)
        height: parent.height - y - map.foot - (map.low ? 8 : 0)
        sourceComponent: map.tall ? twoGraphs : oneGraph
    }
    Component { id: oneGraph; Graph { gutter: map.low ? 66 : 84; lane: 20; sweepMhz: sweep.shownMhz } }
    Component {
        id: twoGraphs
        Column {
            id: two
            readonly property real gh: (height - 2 * 24 - 18) / 2
            Label { height: 24; text: "5635–5960 MHz"; font.pixelSize: Theme.small; font.weight: Font.DemiBold }
            Graph { width: parent.width; height: two.gh + 50; gutter: 0; lo: 5635; hi: 5960; rows: [0, 1, 2, 3, 4]; lane: 22; sweepMhz: sweep.shownMhz }
            Item { width: 1; height: 18 }
            Label { height: 24; text: "Lowband, 5340–5635 MHz"; font.pixelSize: Theme.small; font.weight: Font.DemiBold }
            Graph { width: parent.width; height: two.gh - 50; gutter: 0; lo: 5340; hi: 5635; rows: [5]; lane: 22; sweepMhz: sweep.shownMhz }
        }
    }

    RowLayout {
        visible: !map.low
        x: map.pad; width: parent.width - 2 * map.pad; height: map.foot; anchors.bottom: parent.bottom
        spacing: 20
        Legend { visible: Store.mapView === 0; gap: map.tall ? 14 : 20; current: !map.tall && map.width > 700 }
        Label {
            visible: Store.mapView === 1; Layout.fillWidth: map.tall; font.pixelSize: Theme.small; color: Theme.muted; elide: Text.ElideRight
            horizontalAlignment: map.tall ? Text.AlignHCenter : Text.AlignLeft
            text: qsTr("Tap a video signal to go to its channel")
        }
        Item { Layout.fillWidth: true; visible: !map.tall }
        Label { visible: !map.tall; font.pixelSize: Theme.small; text: qsTr("Video is paused while the map is open") }
    }
}
