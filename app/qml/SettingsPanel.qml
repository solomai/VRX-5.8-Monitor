// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic as C

// One list without tabs; decoder, indicators, quality and diagnostics open in the same panel
Rectangle {
    id: panel
    color: Theme.surface
    readonly property var titles: ({ root: qsTr("Settings"), decoder: qsTr("Decoder"), indicators: qsTr("Indicators"), quality: qsTr("Recording quality"), diagnostics: qsTr("Diagnostics") })
    function short(path) {             // the last two folders: "Recordings / VRX"
        const parts = path.split("/").filter(p => p)
        return parts.slice(-2).join(" / ")
    }
    function place(folder) { return short(Host.folderName(folder)) }   // the name on the disk: it does not depend on the app language
    MouseArea { anchors.fill: parent }

    Item {
        id: head
        width: parent.width; height: 56
        Btn { id: backBtn; visible: Store.page !== "root"; x: 6; anchors.verticalCenter: parent.verticalCenter; quiet: true; glyph: "chevron-left"; tip: qsTr("Back"); onClicked: Store.page = "root" }
        Label { x: backBtn.visible ? 54 : 20; anchors.verticalCenter: parent.verticalCenter; text: panel.titles[Store.page]; font.pixelSize: Theme.title; font.weight: Font.DemiBold }
        Btn { anchors.right: parent.right; anchors.rightMargin: 8; anchors.verticalCenter: parent.verticalCenter; quiet: true; glyph: "x"; tip: qsTr("Close (Esc)"); onClicked: Store.panel = false }
    }
    component Wrong: Column {
        id: list
        property var names
        spacing: 12; bottomPadding: names.length ? 12 : 0
        Repeater {
            model: list.names
            Notes { required property string modelData; warning: modelData; listed: true; width: list.width }
        }
    }
    Wrong {   // what is wrong now: the most important does not scroll away, unless the panel is too low for that
        id: first
        x: 12; y: head.height; width: parent.width - 24
        names: panel.height < 280 ? [] : Store.notices.slice(0, 1)
    }
    Flickable {
        id: flick
        y: first.y + first.height; width: parent.width; height: parent.height - y
        contentHeight: loader.y + loader.height + 24; clip: true
        boundsBehavior: Flickable.StopAtBounds
        Wrong { id: rest; x: 12; width: parent.width - 24; names: Store.notices.slice(first.names.length) }
        Loader {
            id: loader
            x: 12; y: rest.height; width: parent.width - 24
            active: panel.visible
            sourceComponent: ({ root: rootPage, decoder: decoderPage, indicators: indicatorsPage, quality: qualityPage, diagnostics: diagPage })[Store.page]
            onSourceComponentChanged: flick.contentY = 0
        }
        C.ScrollBar.vertical: C.ScrollBar {
            policy: flick.contentHeight > flick.height ? C.ScrollBar.AlwaysOn : C.ScrollBar.AlwaysOff
            width: 10
            contentItem: Rectangle { implicitWidth: 4; radius: 2; color: Theme.track }
            background: null
        }
    }

    Loader {   // system folder picker
        id: folders
        active: panel.visible && Host.folders
        source: Host.dialogs ? "FolderPick.qml" : "FolderPickSystem.qml"
        property bool video: true
        function pick(forVideo) { video = forVideo; item.ask(video ? Store.recorder.video : Store.recorder.shots) }
        Connections { target: folders.item; function onPicked(path) { if (folders.video) Store.videoDir = path; else Store.shotDir = path } }
    }

    Loader {
        id: logs
        active: panel.visible && Host.dialogs
        source: "LogPick.qml"
        Connections { target: logs.item; function onPicked(path) { Store.saveLog(path) } }
    }

    Component {
        id: rootPage
        ColumnLayout {
            spacing: 12
            Group {
                name: qsTr("Picture")
                extra: Btn { quiet: true; text: qsTr("Reset"); ink: Theme.accent; implicitHeight: 32; implicitWidth: contentItem.implicitWidth + 16; onClicked: Store.resetPicture() }
                SetRow { title: qsTr("Format"); Segmented { implicitWidth: 130; options: ["4:3", "16:9"]; current: Store.wide ? 1 : 0; onChosen: i => Store.wide = i === 1 } }
                SetRow { title: qsTr("Brightness"); Level { from: -1; to: 1; value: Store.brightness; onMoved: Store.brightness = value } }
                SetRow { title: qsTr("Contrast"); Level { from: -1; to: 1; value: Store.contrast; onMoved: Store.contrast = value } }
                SetRow { title: qsTr("Saturation"); Level { from: -1; to: 1; value: Store.saturation; onMoved: Store.saturation = value } }
                LinkRow { text: qsTr("Decoder"); onClicked: Store.page = "decoder" }
                LinkRow { text: qsTr("Indicators"); value: Store.indicators ? qsTr("On") : qsTr("Off"); onClicked: Store.page = "indicators" }
            }
            Group {
                name: qsTr("Recording")
                LinkRow { text: qsTr("Quality"); value: [qsTr("High"), qsTr("Medium"), qsTr("Low")][Store.quality]; onClicked: Store.page = "quality" }
                SetRow {
                    title: qsTr("Pre-recording, s")
                    Segmented { even: false; pad: 16; options: [qsTr("Off")].concat(Store.leads.slice(1)); current: Store.leads.indexOf(Store.prerec); onChosen: i => Store.prerec = Store.leads[i] }
                }
                Label { visible: Store.prerec > 0; Layout.fillWidth: true; Layout.bottomMargin: 8; wrapMode: Text.Wrap; font.pixelSize: Theme.small; color: Theme.muted; text: qsTr("Recording will start %1 s before you press the button").arg(Store.prerec) }
                LinkRow { enabled: Host.folders; text: qsTr("Video"); value: panel.place(Store.recorder.video); onClicked: folders.pick(true) }
                LinkRow { enabled: Host.folders; text: qsTr("Screenshots"); value: panel.place(Store.recorder.shots); onClicked: folders.pick(false) }
            }
            Group {
                name: qsTr("Reception")
                SetRow { title: qsTr("Auto search every, s") }
                Segmented { Layout.fillWidth: true; Layout.topMargin: -4; Layout.bottomMargin: 6; options: Store.intervals; current: Store.intervals.indexOf(Store.interval); onChosen: i => Store.interval = Store.intervals[i] }
                Label { visible: Store.interval <= 5; Layout.fillWidth: true; Layout.topMargin: 2; Layout.bottomMargin: 6; wrapMode: Text.Wrap; font.pixelSize: Theme.small; color: Theme.warn; text: qsTr("The picture will pause often") }
                SetRow { visible: Host.sound; title: qsTr("Warning sound"); help: qsTr("Beeps when reception is weak"); Toggle { checked: Store.weakSound; onToggled: Store.weakSound = checked } }
            }
            Group {
                name: qsTr("Adapter")
                SetRow {
                    title: Store.receiving ? qsTr("USB 3 · all good") : Store.adapterProblem ? qsTr("Not ready") : qsTr("Starting")
                    Rectangle { width: 10; height: 10; radius: 5; color: Store.receiving ? Theme.ok : Theme.warn }
                }
                SetRow {
                    id: which
                    readonly property var all: Core.adapters
                    readonly property int at: all.findIndex(a => a.used)
                    visible: all.length > 1
                    title: qsTr("Which one"); help: at >= 0 ? qsTr("USB port %1").arg(all[at].port) : ""
                    Segmented { even: false; options: which.all.map((a, i) => i + 1); current: which.at; onChosen: i => Store.choose(which.all[i].id) }
                }
                LinkRow { text: qsTr("Diagnostics"); onClicked: Store.page = "diagnostics" }
            }
            Loader { id: dev; Layout.fillWidth: true; visible: active; active: Host.devPanel.toString() !== ""; source: Host.devPanel }
            Group {
                name: qsTr("Language")
                Choice {
                    Layout.fillWidth: true; Layout.topMargin: 6; Layout.bottomMargin: 6
                    options: Host.languages.map(l => l.name); current: Host.languages.findIndex(l => l.code === Host.language)
                    onChosen: i => Host.language = Host.languages[i].code
                }
            }
            ColumnLayout {
                Layout.fillWidth: true; Layout.margins: 12; Layout.bottomMargin: 0; spacing: 4
                Repeater {   // "0.1.0 (fcae7c9, modified)": the number, below it the commit. A release has only the number
                    model: ("VRX 5.8 Monitor " + Application.version).replace(")", "").split(" (")
                    Label { required property string modelData; required property int index; Layout.fillWidth: true; wrapMode: Text.Wrap; font.pixelSize: index ? 13 : 15; color: Theme.muted; text: modelData }
                }
            }
        }
    }

    Component {
        id: decoderPage
        ColumnLayout {
            spacing: 12
            Group {
                key: "filters"; name: qsTr("Filters")
                Check { key: "comb"; text: qsTr("Clean text and color"); help: qsTr("No colored fringes around letters") }
                Check { key: "denoise"; text: qsTr("Noise reduction"); help: Store.comb ? qsTr("Less grain and fewer color blotches") : qsTr("Needs clean text and color"); enabled: Store.comb }
                Check { key: "sparkle"; text: qsTr("Remove specks"); help: qsTr("Paints over white and black specks of a weak signal") }
                Check { key: "carrier"; text: qsTr("Weak signal"); help: qsTr("Pulls outlines out of the noise, loads the processor") }
                Check { key: "holdTorn"; text: qsTr("Hide glitches"); help: qsTr("A broken line is restored from the lines around it") }
            }
            Group {
                key: "enhancements"; name: qsTr("Enhancements")
                Check { key: "smoothLines"; text: qsTr("Smooth lines"); help: qsTr("Even diagonals without steps") }
                Check { key: "wholeFields"; text: qsTr("No break in motion"); help: qsTr("The picture is shown whole, 10 ms later") }
                Check { key: "autoLevels"; text: qsTr("Automatic levels"); help: qsTr("More contrast from a dull camera") }
            }
            Group {
                name: qsTr("Reception")
                SetRow {
                    title: qsTr("Gain"); help: Store.manualGain ? qsTr("%1 dB").arg(Math.round(Store.gain)) : ""
                    Segmented {
                        implicitWidth: 156; options: [qsTr("Auto"), qsTr("Manual")]; current: Store.manualGain ? 1 : 0
                        onChosen: i => { if (i && !Store.manualGain && Core.gain >= 0) Store.gain = Math.round(Core.gain); Store.manualGain = i === 1 }   // from what there is
                    }
                }
                Level { visible: Store.manualGain; Layout.fillWidth: true; from: 0; to: 49; stepSize: 1; value: Store.gain; onMoved: Store.gain = value }
                SetRow { title: qsTr("Receivers"); Segmented { implicitWidth: 156; options: [qsTr("Both"), "1", "2"]; even: false; current: Store.receivers; onChosen: i => Store.receivers = i } }
                SetRow { title: qsTr("Stream rate"); help: "MS/s"; Segmented { implicitWidth: 156; options: ["Auto", "40", "20"]; current: Store.rate; onChosen: i => Store.rate = i } }
            }
            Btn { Layout.fillWidth: true; text: qsTr("Reset"); onClicked: Store.resetDecoder() }
        }
    }

    Component {
        id: indicatorsPage
        ColumnLayout {
            Group {
                key: "indicators"; name: qsTr("Show on screen"); help: Host.mobile ? qsTr("Next to the picture") : qsTr("Next to the picture, key I")
                Head { Layout.topMargin: 6; text: qsTr("Signal") }
                Check { key: "showChannel"; text: qsTr("Channel"); help: qsTr("Name and frequency") }
                Check { key: "showLevel"; text: qsTr("Signal level"); help: qsTr("Bars and dB above the noise") }
                Check { key: "showStandard"; text: qsTr("Standard"); help: qsTr("PAL or NTSC") }
                Rectangle { Layout.fillWidth: true; Layout.topMargin: 6; Layout.bottomMargin: 6; implicitHeight: 1; color: Theme.line }
                Head { Layout.topMargin: 6; text: qsTr("Stream") }
                Check { key: "showFps"; text: "FPS"; help: qsTr("Frames shown per second") }
                Check { key: "showDelay"; text: qsTr("Delay"); help: qsTr("From the adapter to the screen, ms") }
                Check { key: "showLoss"; text: qsTr("USB losses"); help: qsTr("Over the last second, %") }
            }
        }
    }

    Component {
        id: qualityPage
        ColumnLayout {
            id: qp
            spacing: 8
            function number(value) { return Number(value).toLocaleString(Qt.locale(Host.language), "f", value < 10 ? 1 : 0) }
            Group {
                Repeater {
                    model: [qsTr("High"), qsTr("Medium"), qsTr("Low")]
                    Check {
                        required property string modelData
                        required property int index
                        readonly property int rate: Store.rates[index]
                        round: true; on: Store.quality === index
                        text: modelData; help: qsTr("%1 Mb/s · ~%2 GB per hour").arg(rate).arg(qp.number(rate * 0.45))
                        onClicked: Store.quality = index
                    }
                }
            }
            Label {
                visible: Core.diskFree >= 0
                Layout.leftMargin: 12; Layout.rightMargin: 12; Layout.topMargin: 4; Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.muted; font.pixelSize: Theme.small
                text: qsTr("%1 GB free, that is ~%2 h").arg(qp.number(Core.diskFree / 1e9)).arg(qp.number(Core.diskFree / 1e9 / (Store.rates[Store.quality] * 0.45)))
            }
            Label { Layout.leftMargin: 12; Layout.rightMargin: 12; Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.muted; font.pixelSize: Theme.small; text: qsTr("Applies from the next recording") }
        }
    }

    Component {
        id: diagPage
        ColumnLayout {
            spacing: 12
            function number(value, digits) { return Number(value).toLocaleString(Qt.locale(Host.language), "f", digits) }
            id: d
            component Fact: SetRow { id: fact; property string value; implicitHeight: 32; Label { digits: true; text: fact.value; font.weight: Font.DemiBold } }
            Smoothness {}
            Group {
                function about(usb) { return ({ 2: ["circle-check", Theme.ok, qsTr("The port is good"), ""],
                                                  3: ["triangle-alert", Theme.warn, qsTr("The port loses a little data"), qsTr("Short glitches are possible. Another USB 3 port may be better")],
                                                  4: ["triangle-alert", Theme.warn, qsTr("The port is not good enough"), qsTr("Try another USB 3 port without a hub")] })[usb] }
                readonly property var verdict: about(Core.usb)
                onVerdictChanged: tell()
                Component.onCompleted: tell()   // the check has ended while the page was closed
                function tell() {
                    if (!verdict || Store.verdictRead) return
                    Store.verdictRead = true
                    Store.got(() => about(Core.usb)[2])
                }
                id: usb
                name: qsTr("USB check")
                Label { Layout.fillWidth: true; Layout.topMargin: 4; wrapMode: Text.Wrap; color: Theme.muted; text: qsTr("Takes about 20 s and tells whether this port is good enough"); lineHeight: 1.3 }
                Btn { visible: Core.usb !== 1; enabled: Store.receiving && Core.scan === ""; Layout.fillWidth: true; Layout.topMargin: 12; Layout.bottomMargin: 6; text: qsTr("Check the port"); onClicked: Core.checkUsb() }
                Rectangle {
                    visible: Core.usb === 1; Layout.fillWidth: true; Layout.topMargin: 32; Layout.bottomMargin: 20; implicitHeight: 4; radius: 2; color: Theme.raised
                    Rectangle { width: parent.width * Core.usbDone; height: 4; radius: 2; color: Theme.accent; Behavior on width { NumberAnimation { duration: 250 } } }
                }
                Row { visible: !!usb.verdict; Layout.topMargin: 6; Layout.bottomMargin: 6; spacing: 8; Glyph { icon: usb.verdict ? usb.verdict[0] : ""; color: usb.verdict ? usb.verdict[1] : Theme.muted } Label { text: usb.verdict ? usb.verdict[2] : ""; anchors.verticalCenter: parent.verticalCenter } }
                Label { visible: !!usb.verdict && text !== ""; Layout.fillWidth: true; Layout.bottomMargin: 6; wrapMode: Text.Wrap; font.pixelSize: Theme.small; color: Theme.muted; text: usb.verdict ? usb.verdict[3] : "" }
            }
            Group {
                name: qsTr("Right now")
                Fact { title: qsTr("Level above noise"); value: Store.live ? d.number(Core.snr, 0) + " dB" : "–" }
                Fact { title: qsTr("Standard"); value: Core.standard || "–" }
                Fact { title: qsTr("Stream rate"); value: d.number(Core.sampleRate, 0) + " MS/s" }
                Fact { title: qsTr("Gain"); value: Core.gain >= 0 ? d.number(Core.gain, 0) + " dB" : "–" }
                Fact { title: qsTr("Stream restarts"); value: Core.restarts }
                Fact { title: qsTr("Delay"); value: Store.live ? d.number(Core.delay, 1) + " ms" : "–" }
                Fact { title: qsTr("Delay, 99 % of lines"); value: Store.live ? d.number(Core.delayWorst, 1) + " ms" : "–" }
                Fact { title: qsTr("USB losses"); value: d.number(Core.sourceLoss, 1) + " %" }
                Fact { title: qsTr("Processor losses"); value: d.number(Core.cpuLoss, 1) + " %" }
                Fact { title: qsTr("Recording encoder"); value: Core.encoder || "–" }
            }
            Group {
                name: qsTr("Log")
                Label { Layout.fillWidth: true; Layout.topMargin: 4; wrapMode: Text.Wrap; color: Theme.muted; text: qsTr("One file without personal data, for when something goes wrong") }
                Btn { Layout.fillWidth: true; Layout.topMargin: 12; Layout.bottomMargin: 6; glyph: "file-down"; text: Host.dialogs ? qsTr("Save the log") : qsTr("Share the log"); onClicked: Host.dialogs ? logs.item.ask() : Store.shareLog() }
            }
        }
    }
}
