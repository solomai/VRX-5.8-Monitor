// SPDX-License-Identifier: GPL-2.0-only
pragma Singleton
import QtCore
import QtQuick

// Window state and settings. The core runs the channel, scanning, auto search and recording: Core.
Item {
    id: store

    // ---- window
    property bool panel: false
    property string page: "root"      // root decoder indicators quality diagnostics
    property bool fullscreen: false

    // ---- indicators beside the picture
    property bool indicators: true
    property bool showChannel: true
    property bool showLevel: true
    property bool showStandard: false
    property bool showFps: true
    property bool showDelay: false
    property bool showLoss: false

    // ---- picture
    property bool wide: false
    property real brightness: 0
    property real contrast: 0
    property real saturation: 0

    // ---- decoder
    property bool filters: true       // all of a group at once, each one keeps its own choice
    property bool enhancements: true
    property bool comb: true
    property bool smoothLines: true
    property bool denoise: true
    property bool sparkle: true
    property bool carrier: true
    property bool holdTorn: true
    property bool autoLevels: true
    property bool wholeFields: true
    property int receivers: 0         // 0 both, 1, 2
    readonly property var decoder: ({ antenna: [2, 0, 1][receivers],
                                      comb: filters && comb, denoise: filters && denoise, sparkle: filters && sparkle, carrier: filters && carrier, holdTorn: filters && holdTorn,
                                      smoothLines: enhancements && smoothLines, wholeFields: enhancements && wholeFields, autoLevels: enhancements && autoLevels,
                                      wide: wide, brightness: brightness, contrast: contrast, saturation: saturation })
    onDecoderChanged: Core.setPicture(decoder)

    // ---- reception
    readonly property var bands: ["Raceband", "Fatshark", "Boscam A", "Boscam B", "Boscam E", "Lowband"]
    readonly property var intervals: [2, 5, 10, 15, 30, 60]
    property int saved: -1            // the adapter's last channel, -1: none yet, then the core searches by itself
    readonly property int current: Core.channel   // number as on the map, -1: none yet
    readonly property string channel: current >= 0 ? Core.channelNames[current] : ""
    readonly property int mhz: current >= 0 ? Core.channelMhz[current] : 0
    property int interval: 30         // s between auto search scans
    onIntervalChanged: Core.setInterval(interval)
    property bool weakSound: false
    property bool manualGain: false
    property real gain: 30            // dB
    property int rate: 0              // Auto 40 20
    property string adapter: ""       // id of the selected one, if there are several
    function choose(id) { adapter = id; Core.setAdapter(id) }
    Binding { target: Core; property: "watchAdapters"; value: store.panel }
    Binding { target: Core; property: "watchSmoothness"; value: store.panel && store.page === "diagnostics" }
    readonly property var radio: ({ rate: rate, manualGain: manualGain, gain: gain })
    onRadioChanged: Core.setRadio(radio)

    // ---- recording and screenshots
    readonly property var rates: [8, 4, 2]          // Mb/s
    readonly property var leads: [0, 2, 5, 10, 15]  // s of pre-record
    property int quality: 0           // rates
    property int prerec: 0            // s
    property string videoDir: ""      // "": Host.videos
    property string shotDir: ""       // "": Host.shots
    readonly property var recorder: ({ kbps: rates[quality] * 1000, before: prerec, video: videoDir || Host.videos, shots: shotDir || Host.shots })
    onRecorderChanged: Core.setRecording(recorder)
    onPageChanged: if (page === "quality") Core.setRecording(recorder)   // at the same time the core learns how much space there is now
    readonly property bool canRecord: Core.recording || Core.encoder !== "" && !mapOpen && (live || searching && Core.searchAlive || Core.recordReady)
    function toggleRecord() { if (canRecord) Core.record(!Core.recording) }
    function shot() { if (live) Core.shot() }
    function clock(s) {
        const two = n => String(n).padStart(2, "0"), hours = Math.floor(s / 3600)
        return (hours ? hours + ":" : "") + two(Math.floor(s / 60) % 60) + ":" + two(s % 60)
    }

    // ---- what to remember between runs. Host saves the language
    Settings {
        location: Host.settings
        property alias channel: store.saved
        property alias interval: store.interval
        property alias weakSound: store.weakSound
        property alias manualGain: store.manualGain
        property alias gain: store.gain
        property alias rate: store.rate
        property alias adapter: store.adapter
        property alias receivers: store.receivers
        property alias filters: store.filters
        property alias enhancements: store.enhancements
        property alias comb: store.comb
        property alias smoothLines: store.smoothLines
        property alias denoise: store.denoise
        property alias sparkle: store.sparkle
        property alias carrier: store.carrier
        property alias holdTorn: store.holdTorn
        property alias autoLevels: store.autoLevels
        property alias wholeFields: store.wholeFields
        property alias wide: store.wide
        property alias brightness: store.brightness
        property alias contrast: store.contrast
        property alias saturation: store.saturation
        property alias indicators: store.indicators
        property alias showChannel: store.showChannel
        property alias showLevel: store.showLevel
        property alias showStandard: store.showStandard
        property alias showFps: store.showFps
        property alias showDelay: store.showDelay
        property alias showLoss: store.showLoss
        property alias quality: store.quality
        property alias prerec: store.prerec
        property alias videoDir: store.videoDir
        property alias shotDir: store.shotDir
    }
    Component.onCompleted: {          // the file may have been edited by hand
        const fix = (name, low, high, usual) => { if (!(store[name] >= low && store[name] <= high)) store[name] = usual }
        fix("saved", -1, 47, -1); fix("rate", 0, 2, 0); fix("receivers", 0, 2, 0); fix("gain", 0, 49, 30)
        fix("quality", 0, 2, 0)
        if (leads.indexOf(prerec) < 0) prerec = prerec > 15 ? 15 : 0   // 30 used to be allowed too
        for (const name of ["brightness", "contrast", "saturation"]) fix(name, -1, 1, 0)
        if (intervals.indexOf(interval) < 0) interval = 30
    }

    // ---- source
    property bool searched: false     // auto search was on when the app went to the background
    function open() {
        if (!opened) { opened = true; Core.log(facts) }
        Core.setAdapter(adapter)
        Core.setInterval(interval)           // also the usual one: then the log has it
        Core.openAdapter(saved)
        if (searched) Core.setSearch(true)   // before the map: turned on after it, it would close the map
        if (mapOpen) Core.setMap(true)
        if (toast) brief.restart()           // a recording that ended on leaving the screen: its message waits for the user
    }
    function close() { searched = Core.search; Core.close(); brief.stop() }   // the core forgets the mode together with the source

    // ---- channel map: while it is open, the receiver scans and the video stands still
    property bool mapOpen: false
    property int mapView: 0           // 0 channels, 1 spectrum
    function openMap(view) {
        if (adapterProblem) return
        mapView = view; mapOpen = true
    }
    onMapOpenChanged: { noSignal = false; Core.setMap(mapOpen) }   // otherwise after a choice the old channel's message would flash
    onAdapterProblemChanged: if (adapterProblem) mapOpen = false   // the explanation is not visible under the map
    function pick(index) {
        if (index < 0) return
        Core.setChannel(index)        // the core itself finishes the scan and turns off auto search
        mapOpen = false
    }
    function step(way) {              // the adjacent transmitter from the last scan
        if (adapterProblem || mapOpen) return
        const all = Core.found.filter(s => s.kind === "video").sort((a, b) => a.mhz - b.mhz).map(s => s.channel)
        if (!all.length) return openMap(0)
        const at = all.indexOf(current)
        pick(all[at >= 0 ? (at + way + all.length) % all.length : way > 0 ? 0 : all.length - 1])
    }
    function levelBars(db) { return db > 24 ? 4 : db > 16 ? 3 : db > 8 ? 2 : 1 }

    // ---- auto search
    readonly property bool searching: Core.scan === "search" && receiving
    function toggleSearch() {         // in the middle of a scan: stop, also the first search
        if (adapterProblem) return
        const on = !Core.search && !searching
        Core.setSearch(on)
        if (on) mapOpen = false
    }

    // ---- derived
    // a restart is visible earlier than the core notices the signal is gone
    readonly property bool live: Core.signal && receiving && Core.scan === "" && !mapOpen
    readonly property bool adapterProblem: ["noadapter", "driver", "access", "busy", "usb2", "broken", "failed"].indexOf(Core.link) >= 0
    readonly property bool receiving: Core.link === "running"
    readonly property bool needsAccess: Core.link === "driver" || Core.link === "access"
    onNeedsAccessChanged: { replug = false; if (needsAccess) Access.look() }
    property bool replug: false       // permission is granted, but the system applies it only after reconnecting
    Connections {
        target: Access
        function onFinished(result) {
            store.replug = result === "replug" && store.needsAccess
            if (result === "failed") store.say(() => qsTr("It did not work. Restart the PC and try again"), "", true)
        }
    }
    readonly property bool hasPicture: Core.frameWidth > 0 && !adapterProblem
    property bool noSignal: false     // do not flash the message while the signal is just appearing
    Timer { interval: 400; running: store.receiving && !store.live && !store.mapOpen && Core.scan === ""; onTriggered: store.noSignal = true }
    onLiveChanged: { if (live) { noSignal = false; Host.keepAwake(true); drowse.stop() } else drowse.restart() }
    onReceivingChanged: if (!receiving) noSignal = false
    onSearchingChanged: noSignal = false
    onCurrentChanged: noSignal = false
    readonly property bool digitalHere: Core.kinds[current] === "digital" || Core.kinds[current] === "dnear"
    // What to say in the middle of the window. Empty: there is a picture or a search is running
    readonly property string problem: mapOpen || searching ? "" : receiving ? (!noSignal ? "" : digitalHere ? "digital" : "nosignal") : Core.link === "closed" ? "" : replug && needsAccess ? "replug" : Core.link
    readonly property int bars: live ? levelBars(Core.snr) : 0
    Timer { id: drowse; interval: 60000; onTriggered: Host.keepAwake(false) }   // a pause for scanning does not turn off the screen

    // ---- weak reception: the frame always, the sound if wanted
    readonly property bool weakShown: Core.weak > 0 && live
    property int beeps: 0
    property int warned: 0            // number of the warning for which we count beeps
    Timer {
        interval: 1000; repeat: true; triggeredOnStart: true
        running: store.weakSound && store.weakShown && store.beeps < 10
        onTriggered: { store.beeps++; Host.beep() }
    }

    // ---- messages: a short one for 4 s; a warning for 6 s, then only a mark until it goes away
    property var toast: null          // text, path: what to show, bad: something failed
    function say(what, path, bad) { toast = { text: what(), path: path || "", bad: !!bad }; brief.interval = bad ? 8000 : 4000; brief.restart(); got(what) }   // what: () => qsTr("...")
    Timer { id: brief; onTriggered: store.toast = null }
    // While recording, space matters more: the rest is visible in the picture too
    property bool diskLow: false
    readonly property real spare: Core.recording ? Core.diskLeft : -1   // enough for this many seconds
    onSpareChanged: diskLow = spare >= 0 && spare < (diskLow ? 2100 : 1800)   // two limits: at a single one it would come and go
    readonly property bool streaming: receiving || Core.link === "restart"   // losses often end in a stream restart, they do not go away with it
    readonly property string noticed: [diskLow ? "disk" : "", streaming && Core.cpuLosing ? "cpu" : "", streaming && Core.usbLosing ? "loss" : ""].filter(n => n).join(" ")
    readonly property var notices: noticed ? noticed.split(" ") : []   // what is wrong now, the most important first
    property string told: ""          // the warning on the plate now
    readonly property bool telling: told !== "" && toast === null && !panel   // otherwise it waits
    property real since: 0            // when the plate appeared, ms
    onTellingChanged: since = Date.now()
    onToldChanged: { since = Date.now(); if (turn.running) turn.restart() }
    property var untold: []           // these wait for their turn
    property var known: []            // notices before the change
    property var gone: ({})           // when each went away, ms
    onNoticesChanged: {
        const now = Date.now(), back = n => now - gone[n] < 60000   // comes and goes: the mark is enough
        for (const n of known) if (notices.indexOf(n) < 0 && untold.indexOf(n) < 0 && (n !== told || telling && now - since > 3000)) gone[n] = now   // only those there was time to read
        untold = notices.filter(n => untold.indexOf(n) >= 0 || known.indexOf(n) < 0 && !back(n))
        known = notices
        if (notices.indexOf(told) < 0) tellNext()
        Qt.callLater(readNotices)   // one that has gone is news when it comes back
    }
    function tellNext() { told = untold[0] || ""; untold = untold.slice(1) }
    function tellAgain() { untold = notices; tellNext() }
    function help(name, where) {      // the user goes to the page that helps: no need to tell it again
        untold = untold.filter(n => n !== name)
        if (told === name) tellNext()
        mapOpen = false; page = where; panel = true
    }
    // Each goes to the log once, when its text is visible for the first time: on the plate or in the settings
    readonly property string relief: prerec > 0 && !Core.recording ? "prerec" : filters && carrier ? "carrier" : ""   // what to turn off to help the processor
    function reliefText() {           // not a property: the log asks for it in English
        return relief === "prerec" ? qsTr("The processor can't keep up. Turn off pre-recording")
             : relief === "carrier" ? qsTr("The processor can't keep up. Turn off the “Weak signal” filter") : qsTr("The processor can't keep up. Close other programs")
    }
    readonly property string reliefPage: relief === "prerec" ? "root" : relief === "carrier" ? "decoder" : ""   // where that is turned off
    readonly property string visibleNotices: (panel ? notices : telling ? notices.filter(n => n === told) : []).map(n => n === "cpu" ? n + " " + relief : n).join(",")
    property var read: []             // of those that have not gone away yet
    onVisibleNoticesChanged: Qt.callLater(readNotices)
    signal appeared(string notice)
    function readNotices() {
        const all = visibleNotices ? visibleNotices.split(",") : [], fresh = all.filter(n => read.indexOf(n) < 0)
        read = read.filter(n => notices.indexOf(n.split(" ")[0]) >= 0).concat(fresh)
        for (const n of fresh) appeared(n.split(" ")[0])
    }
    Timer { id: turn; interval: 6000; repeat: true; running: store.telling; onTriggered: store.tellNext() }   // after a short message and the settings anew

    Connections {
        target: Core
        function onChanged() {
            if (Core.keep >= 0) store.saved = Core.keep
            if (Core.usb === 1) store.verdictRead = false
            if (Core.weak > 0 && Core.weak !== store.warned) { store.warned = Core.weak; store.beeps = 0 }
        }
        function onAdaptersChanged() {        // the core may have learned which socket in USB 3 mode is the same one
            const chosen = Core.adapters.find(a => a.wanted)
            if (chosen) store.adapter = chosen.id
        }
        function onShotDone(path) { path ? store.say(() => qsTr("Screenshot saved"), path) : store.say(() => qsTr("The screenshot was not saved. Check its folder"), "", true) }
        function onVideoDone(path, reason) {   // vrx_stop: command, map, channel, standard, no signal, no space, error
            if (path) store.say(() => [qsTr("Video saved"), qsTr("Recording stopped, video saved"), qsTr("Recording stopped, video saved"),
                                 qsTr("The standard has changed, video saved"), qsTr("Recording stopped: no signal, video saved"),
                                 qsTr("The disk is full, video saved"), qsTr("Recording failed, the part before it is saved")][reason], path, reason > 4)
            else store.say(() => reason === 5 ? qsTr("The disk is full, nothing recorded") : reason === 6 ? qsTr("Recording failed. Check the video folder") : qsTr("Too short, nothing recorded"), "", true)
        }
        function onStronger(channel) { store.say(() => qsTr("%1: stronger signal").arg(Core.channelNames[channel])) }
    }

    function saveLog(path) {
        if (Core.saveLog(path)) say(() => qsTr("Log saved"), path)
        else say(() => qsTr("The log was not saved. Choose another folder"), "", true)
    }

    function shareLog() {
        if (Core.saveLog(Host.shared)) Host.shareLog()
        else say(() => qsTr("The log was not saved"), "", true)
    }

    // ---- the log: what the user was told, in English in any language, and what the core does not know about
    function english(what) { Host.plain(true); try { return what() } finally { Host.plain(false) } }
    function got(what) { Core.log('user got message "' + english(what) + '"') }   // what: as in say()
    property bool verdictRead: false  // the result of the last USB check
    property bool opened: false
    readonly property string facts: {
        const shown = [showChannel && "channel", showLevel && "level", showStandard && "standard", showFps && "fps", showDelay && "delay", showLoss && "losses"].filter(n => n)
        const folder = path => path ? "chosen" : "default"   // the path itself may tell about its owner
        return "app: language " + Host.language + ", indicators " + (indicators ? "on (" + (shown.join(", ") || "none") + ")" : "off")
             + ", warning sound " + (weakSound ? "on" : "off") + ", video folder " + folder(videoDir) + ", screenshot folder " + folder(shotDir)
    }
    onFactsChanged: if (opened) Core.log(facts)
    readonly property string view: [mapOpen ? (mapView ? "spectrum" : "channel map") : "", panel ? "settings" + (page === "root" ? "" : " (" + page + ")") : "",
                                    fullscreen ? "full screen" : ""].filter(n => n).join(", ") || "picture"
    property string viewed: "picture"
    onViewChanged: Qt.callLater(logView)   // the page and the panel change one after another
    function logView() { if (view !== viewed) { viewed = view; Core.log("window: " + view) } }

    function togglePanel() { panel = !panel; page = "root" }
    function back() {
        if (mapOpen) mapOpen = false
        else if (panel && page !== "root") page = "root"
        else if (panel) panel = false
        else if (fullscreen) fullscreen = false
    }
    function resetPicture() { brightness = 0; contrast = 0; saturation = 0 }
    function resetDecoder() {
        filters = true; enhancements = true
        comb = true; smoothLines = true; denoise = true; sparkle = true; carrier = true; holdTorn = true; autoLevels = true; wholeFields = true
        receivers = 0; manualGain = false; rate = 0
    }
}
