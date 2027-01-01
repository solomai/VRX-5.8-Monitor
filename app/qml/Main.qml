// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Window

Window {
    id: win
    readonly property bool phone: Host.mobile || Host.startSize.width < 720 || Host.startSize.height < 480
    x: Host.start.x; y: Host.start.y; width: Host.start.width; height: Host.start.height
    minimumWidth: phone ? 0 : 720
    minimumHeight: phone ? 0 : 480
    visible: true
    // a screenshot is taken beyond the screen edge: one pixel is visible, otherwise Windows does not let us draw
    flags: Host.aside ? Qt.Tool | Qt.FramelessWindowHint | Qt.WindowDoesNotAcceptFocus
         : Host.quiet ? Qt.Window | Qt.WindowDoesNotAcceptFocus : Qt.Window
    title: "VRX 5.8 Monitor"
    color: Theme.bg
    readonly property bool full: !Host.aside && (Host.mobile || Store.fullscreen)
    property int usual: Window.Windowed   // a maximized window comes back from full screen maximized
    visibility: Host.mobile && !Host.aside ? Window.FullScreen : Window.Windowed
    onFullChanged: {
        if (full) usual = visibility === Window.Maximized ? Window.Maximized : Window.Windowed
        visibility = full ? Window.FullScreen : usual
    }
    Binding { target: Theme; property: "control"; value: win.phone ? 48 : 44 }

    // In the background it is Android ending the app, not the back button. It waits for the exit without a time limit, so a
    // refusal would hang the next start
    onClosing: e => {
        if (Host.mobile && !paused && (Store.mapOpen || Store.panel || Store.fullscreen)) { e.accepted = false; Store.back() }
        else Qt.quit()
    }
    Component.onCompleted: { Store.open(); app.forceActiveFocus() }

    // A minimized app on a phone must not drain the battery. Our own flag: in the background timers stand still,
    // and the core state after coming back is still old
    property bool paused: false
    Connections {
        target: Application
        function onStateChanged() {
            if (Application.state === Qt.ApplicationSuspended && !win.paused) { win.paused = true; Store.close() }
            else if (Application.state === Qt.ApplicationActive && win.paused) { win.paused = false; Store.open() }
        }
    }

    FocusScope {
        id: app
        anchors.fill: parent
        anchors.leftMargin: Host.mobile ? win.SafeArea.margins.left : 0
        anchors.rightMargin: Host.mobile ? win.SafeArea.margins.right : 0
        anchors.topMargin: Host.mobile ? win.SafeArea.margins.top : 0
        focus: true
        readonly property bool tall: height > width
        readonly property bool small: width < 940 || height < 560
        readonly property bool controls: !Store.fullscreen || peek.running || bar.hoveredNow
        readonly property real barSpace: Store.fullscreen ? 0 : bar.height
        readonly property bool side: Store.panel && !tall
        readonly property real panelWidth: Math.min(340, width * 0.46)

        // Letters are bound to physical keys, so they work in the Ukrainian layout too
        Keys.onPressed: e => {
            if (e.isAutoRepeat || e.modifiers & (Qt.ControlModifier | Qt.AltModifier)) return
            const map = view => Store.mapOpen && Store.mapView === view ? Store.back() : Store.openMap(view)
            const act = { F: () => Store.fullscreen = !Store.fullscreen, A: () => Store.toggleSearch(),
                          C: () => map(0), G: () => map(1),
                          I: () => Store.indicators = !Store.indicators, R: () => Store.toggleRecord(), S: () => Store.shot() }[Host.letter(e.nativeScanCode)]
            if (e.key === Qt.Key_F11) Store.fullscreen = !Store.fullscreen
            else if (e.key === Qt.Key_Escape || e.key === Qt.Key_Back && (Store.mapOpen || Store.panel || Store.fullscreen)) Store.back()
            else if (e.key === Qt.Key_Up) Store.step(-1)
            else if (e.key === Qt.Key_Down) Store.step(1)
            else if (act) act()
            else return
            e.accepted = true
        }
        Connections { target: Store; function onMapOpenChanged() { if (!Store.mapOpen) app.forceActiveFocus() } }

        Rectangle { anchors.fill: parent; color: "#000"; visible: Store.fullscreen }
        Picture {
            id: pic
            visible: Store.hasPicture
            width: parent.width - (app.side ? app.panelWidth : 0)
            height: app.tall && Store.panel ? Math.round(width * 3 / 4) + (Store.wide ? 0 : lineHeight) : parent.height - app.barSpace
        }
        Item {
            anchors.fill: pic
            Rectangle {   // over the frame a message has its own background, otherwise it merges with the OSD
                visible: message.visible && Store.hasPicture
                anchors.centerIn: parent; width: message.width + 48; height: message.height + 48
                radius: 12; color: Theme.surface; border.color: Theme.line
            }
            Message {
                id: message
                visible: Store.problem !== ""
                anchors.centerIn: parent; width: Math.min(parent.width - (Store.hasPicture ? 80 : 48), Store.hasPicture ? 352 : 400)
            }
            ScanInfo {
                visible: Store.searching && !Store.mapOpen
                card: Store.hasPicture
                anchors.centerIn: parent; width: Math.min(parent.width - 32, 400)
            }
        }
        FullInfo { anchors.fill: pic; pic: pic; visible: Store.fullscreen; lift: app.controls ? bar.height : 0 }

        MouseArea {   // mouse movement or a touch shows the controls for 3 s
            anchors.fill: pic; enabled: Store.fullscreen; hoverEnabled: true
            acceptedButtons: Qt.LeftButton
            property point was
            cursorShape: app.controls ? Qt.ArrowCursor : Qt.BlankCursor
            onPositionChanged: e => { if (Math.abs(e.x - was.x) + Math.abs(e.y - was.y) > 3) { was = Qt.point(e.x, e.y); peek.restart() } }
            onPressed: peek.restart()
            onDoubleClicked: Store.fullscreen = false
            Timer { id: peek; interval: 3000 }
        }

        SettingsPanel {
            visible: Store.panel
            x: app.tall ? 0 : parent.width - width
            y: app.tall ? pic.height : 0
            width: app.tall ? parent.width : app.panelWidth
            height: parent.height - y - (app.controls ? bar.height : 0)
            Rectangle { width: app.tall ? parent.width : 1; height: app.tall ? 1 : parent.height; color: Theme.raised }
        }

        BottomBar {
            id: bar
            readonly property bool hoveredNow: Store.fullscreen && over.hovered
            tall: app.tall
            visible: app.controls
            width: parent.width; height: implicitHeight
            anchors.bottom: parent.bottom
            HoverHandler { id: over }
        }

        MouseArea { anchors.fill: parent; anchors.bottomMargin: bar.visible && !map.full ? bar.height : 0; visible: Store.mapOpen; onClicked: Store.back() }
        ChannelMap {
            id: map
            visible: Store.mapOpen
            full: app.small
            width: full ? parent.width : 900
            height: full ? parent.height : Math.min(parent.height - bar.height - 32, Store.mapView ? 480 : 456)
            x: (parent.width - width) / 2
            y: full ? 0 : (parent.height - bar.height - height) / 2
        }

        Notes {   // one place for all messages in any window. The settings list the warnings themselves
            id: note
            warning: Store.toast || Store.panel ? "" : Store.told
            visible: warning !== "" || Store.toast !== null
            width: Math.min(440, pic.width - 24)
            x: pic.width - width - 12
            y: app.height - (app.controls && !(map.visible && map.full) ? bar.height : 0) - height - 12
            Connections { target: Store; function onAppeared(notice) { Store.got(() => note.about(notice)[1]) } }
        }
        Btn {   // in full screen the settings button with its mark is hidden: the same corner
            visible: Store.fullscreen && !app.controls && !Store.panel && !Store.mapOpen && !note.visible && Store.notices.length > 0
            anchors.right: parent.right; anchors.bottom: parent.bottom; anchors.margins: 12
            radius: height / 2; fill: Theme.surface; ink: Theme.warn
            readonly property var first: note.about(Store.notices[0]) || ["", ""]
            glyph: first[0]; tip: first[1]
            onClicked: Store.tellAgain()
        }
    }
}
