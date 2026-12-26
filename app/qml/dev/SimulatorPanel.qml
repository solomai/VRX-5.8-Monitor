// SPDX-License-Identifier: GPL-2.0-only
import QtQuick
import QtQuick.Layouts

// Simulator instead of the adapter. Exists only in the development build (VRX_DEV), so it is not translated
ColumnLayout {
    id: sim
    readonly property var now: Core.simulator
    function set(change) { Core.simulator = Object.assign({}, now, change) }
    spacing: 0
    Head { text: "Simulator" }
    SetRow { title: "Instead of the adapter"; help: "A synthetic picture and made-up transmitters"; Toggle { checked: sim.now.on; onToggled: { sim.set({ on: checked }); Store.open() } } }
    SetRow { visible: sim.now.on; title: "Standard"; Segmented { implicitWidth: 150; options: ["NTSC", "PAL"]; current: sim.now.pal ? 1 : 0; onChosen: i => sim.set({ pal: i === 1 }) } }
    SetRow { visible: sim.now.on; title: "Transmitter"; help: Core.channelNames[7]; Toggle { checked: !sim.now.muted; onToggled: sim.set({ muted: !checked }) } }
    SetRow { visible: sim.now.on; title: "Signal to noise"; help: sim.now.snr + " dB"; Level { from: -6; to: 40; stepSize: 1; value: sim.now.snr; onMoved: sim.set({ snr: value }) } }
}
