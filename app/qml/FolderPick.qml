// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Dialogs

FolderDialog {
    id: pick
    signal picked(string path)
    function ask(path) { currentFolder = Host.url(path); open() }
    onAccepted: picked(Host.path(selectedFolder))
}
