// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

// A state badge: color is never the only sign. HD: digital video, we do not tell the systems apart
Item {
    id: m
    property string kind
    property int value: 0
    implicitWidth: kind === "video" ? bars.width : kind === "wifi" || kind === "idle" ? 16 : txt.implicitWidth
    implicitHeight: 16
    Bars { id: bars; visible: m.kind === "video"; value: m.value; offColor: "#4E7A68"; anchors.verticalCenter: parent.verticalCenter }
    Glyph { visible: m.kind === "wifi" || m.kind === "idle"; icon: "wifi"; size: 16; color: m.kind === "idle" ? Theme.idle : Theme.warn }
    Label {
        id: txt
        visible: text !== ""; anchors.verticalCenter: parent.verticalCenter
        text: m.kind === "digital" ? "HD" : m.kind === "near" || m.kind === "dnear" ? "≈" : ""
        font.pixelSize: m.kind === "digital" ? 11 : 16; font.weight: Font.DemiBold
        color: m.kind === "near" ? Theme.ok : Theme.digital
    }
}
