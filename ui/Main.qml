import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: win
    visible: true
    width: 420
    height: 620
    title: "lsfg-cap control"
    color: "#16181d"

    property color fg: "#e6e8ee"
    property color muted: "#8a90a0"
    property color accent: "#7aa2f7"
    property color panel: "#1e2128"

    ScrollView {
        anchors.fill: parent
        contentWidth: availableWidth
        ColumnLayout {
            width: win.width
            spacing: 14

            // --- header / connection ---
            RowLayout {
                Layout.fillWidth: true
                Layout.margins: 16
                Label {
                    text: "lsfg-cap"
                    color: win.fg
                    font.pixelSize: 22
                    font.bold: true
                    Layout.fillWidth: true
                }
                Rectangle {
                    width: 12; height: 12; radius: 6
                    color: backend.connected ? "#9ece6a" : "#f7768e"
                }
                Label {
                    text: backend.connected ? "connected" : "waiting…"
                    color: win.muted
                    font.pixelSize: 12
                }
            }

            // --- live stats ---
            Frame {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                background: Rectangle { color: win.panel; radius: 10 }
                GridLayout {
                    anchors.fill: parent
                    columns: 2
                    rowSpacing: 4
                    columnSpacing: 12
                    function row(k, v) {}
                    Label { text: "source cadence"; color: win.muted }
                    Label {
                        color: win.fg
                        text: (backend.sourceFps > 0 ? backend.sourceFps.toFixed(2) + " fps" : "—")
                              + "  [" + backend.pattern + "]"
                    }
                    Label { text: "capture / unique"; color: win.muted }
                    Label { color: win.fg; text: backend.captureFps.toFixed(1) + " / " + backend.uniqueFps.toFixed(1) + " fps" }
                    Label { text: "present"; color: win.muted }
                    Label { color: win.fg; text: backend.presentFps.toFixed(1) + " fps" }
                    Label { text: "video delay"; color: win.muted }
                    Label { color: win.fg; text: backend.latencyMs >= 0 ? backend.latencyMs.toFixed(1) + " ms" : "—" }
                    Label { text: "capture path"; color: win.muted }
                    Label { color: win.fg; text: backend.dmabuf ? "DMA-BUF" : "SHM" }
                    Label { text: "frame gen"; color: win.muted }
                    Label {
                        text: backend.interpolating ? "active" : "off"
                        color: backend.interpolating ? "#9ece6a" : win.muted
                    }
                    Label { text: "device"; color: win.muted }
                    Label { color: win.fg; text: backend.device; font.pixelSize: 11 }
                }
            }

            // --- controls ---
            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                spacing: 12

                RowLayout {
                    Layout.fillWidth: true
                    Label { text: "Frame generation"; color: win.fg; Layout.fillWidth: true }
                    Switch {
                        id: fgSwitch
                        onToggled: backend.setFg(checked)
                    }
                }

                Label { text: "Multiplier"; color: win.muted }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Repeater {
                        model: [2, 3, 4]
                        Button {
                            required property int modelData
                            text: modelData + "×"
                            Layout.fillWidth: true
                            checkable: true
                            checked: multiplierGroup.value === modelData
                            onClicked: { multiplierGroup.value = modelData; backend.setMultiplier(modelData) }
                        }
                    }
                }
                QtObject { id: multiplierGroup; property int value: 2 }

                Label { text: "Flow scale: " + flowSlider.value.toFixed(2); color: win.muted }
                Slider {
                    id: flowSlider
                    Layout.fillWidth: true
                    from: 0.25; to: 2.0; value: 1.0; stepSize: 0.05
                    onMoved: backend.setFlow(value)
                }

                Label { text: "Scene-cut sensitivity: " + sceneSlider.value + "%"; color: win.muted }
                Slider {
                    id: sceneSlider
                    Layout.fillWidth: true
                    from: 10; to: 90; value: 45; stepSize: 1
                    onMoved: backend.setSceneCut(Math.round(value))
                }

                Rectangle {
                    Layout.fillWidth: true
                    height: 1
                    color: "#2a2e38"
                }

                RowLayout {
                    Layout.fillWidth: true
                    Label { text: "Anime4K upscaling"; color: win.fg; Layout.fillWidth: true }
                    Switch {
                        id: upSwitch
                        onToggled: backend.setUpscale(checked)
                    }
                }

                Label {
                    text: "Line thinning: " + a4kStrength.value.toFixed(2)
                    color: win.muted
                    enabled: upSwitch.checked
                }
                Slider {
                    id: a4kStrength
                    Layout.fillWidth: true
                    from: 0.0; to: 1.0; value: 0.40; stepSize: 0.05
                    enabled: upSwitch.checked
                    onMoved: backend.setA4kStrength(value)
                }

                Label {
                    text: "Detail restore: " + a4kSharp.value.toFixed(2)
                    color: win.muted
                    enabled: upSwitch.checked
                }
                Slider {
                    id: a4kSharp
                    Layout.fillWidth: true
                    from: 0.0; to: 1.0; value: 0.35; stepSize: 0.05
                    enabled: upSwitch.checked
                    onMoved: backend.setA4kSharpness(value)
                }

                Rectangle {
                    Layout.fillWidth: true
                    height: 1
                    color: "#2a2e38"
                }

                Label { text: "Present mode"; color: win.muted }
                ComboBox {
                    id: presentBox
                    Layout.fillWidth: true
                    model: ["fifo", "mailbox", "immediate"]
                    onActivated: backend.setPresent(currentText)
                }

                RowLayout {
                    Layout.fillWidth: true
                    Label { text: "Overlay (takeover)"; color: win.fg; Layout.fillWidth: true }
                    Switch { onToggled: backend.setOverlay(checked) }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Label { text: "Fullscreen"; color: win.fg; Layout.fillWidth: true }
                    Switch { onToggled: backend.setFullscreen(checked) }
                }
            }

            Item { Layout.preferredHeight: 8 }

            Button {
                text: "Quit engine"
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                Layout.bottomMargin: 16
                onClicked: backend.quitEngine()
            }
        }
    }
}
