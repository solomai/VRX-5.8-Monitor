// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

Text {
    color: Theme.text
    font.family: Theme.family
    font.pixelSize: Theme.body
    property bool digits: false        // digits of equal width, so a number does not jump
    font.features: digits ? Theme.digits : ({})
    textFormat: Text.PlainText
}
