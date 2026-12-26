// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

// Signal level: four bars
Row {
    id: bars
    property int value: 0
    property color on: Theme.ok
    property color offColor: Theme.track
    property real unit: 1
    spacing: 2 * unit
    height: 14 * unit
    Repeater {
        model: 4
        Rectangle {
            required property int index
            anchors.bottom: parent.bottom
            width: 3 * bars.unit; height: (5 + 3 * index) * bars.unit; radius: 1
            color: index < bars.value ? bars.on : bars.offColor
        }
    }
}
