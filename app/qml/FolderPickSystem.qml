// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

// The same as FolderPick, but the system shows the window: on Android the package has no Qt dialogs
Item {
    id: pick
    signal picked(string path)
    function ask(path) { Host.pickFolder(path) }
    Connections { target: Host; function onFolderPicked(path) { pick.picked(path) } }
}
