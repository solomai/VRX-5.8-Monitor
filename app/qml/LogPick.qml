// SPDX-License-Identifier: GPL-2.0-only
import QtQuick.Dialogs

// System dialog for saving the log
FileDialog {
    id: pick
    signal picked(string path)
    function ask() {
        currentFolder = Host.url(Host.documents)
        selectedFile = Host.url(Host.documents + "/vrx-log-" + Qt.formatDateTime(new Date(), "yyyy-MM-dd-HHmm") + ".txt")
        open()
    }
    fileMode: FileDialog.SaveFile
    defaultSuffix: "txt"
    nameFilters: [qsTr("Text (*.txt)")]
    onAccepted: picked(Host.path(selectedFile))
}
