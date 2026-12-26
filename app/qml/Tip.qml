// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Controls.Basic as C

C.ToolTip {
    id: tip
    delay: 600
    padding: 8
    contentItem: Label { text: tip.text; font.pixelSize: Theme.small }
    background: Rectangle { color: Theme.raised; radius: 6; border.color: Theme.line }
}
