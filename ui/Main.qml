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

    // The engine reports its real settings on connect; adopt them so the
    // controls reflect what's actually running (not QML widget defaults).
    Connections {
        target: backend
        function onStateSync(fg, multiplier, flow, present, overlay,
                             fullscreen, scenecut, dedup, upscale, a4kS, a4kSh) {
            fgSwitch.checked = fg
            multiplierGroup.value = multiplier
            flowSlider.value = flow
            var pi = presentBox.model.indexOf(present)
            if (pi >= 0) presentBox.currentIndex = pi
            overlaySwitch.checked = overlay
            fullscreenSwitch.checked = fullscreen
            sceneSlider.value = scenecut
            dedupSlider.value = dedup
            upSwitch.checked = upscale
            a4kStrength.value = a4kS
            a4kSharp.value = a4kSh
        }
    }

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
                    Label { text: "generated"; color: win.muted }
                    Label {
                        color: backend.generatedFps > 0 ? "#9ece6a" : win.muted
                        text: backend.generatedFps.toFixed(1) + " fps  (shown "
                              + backend.genShownFps.toFixed(0) + "/s)"
                    }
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

                // Presets: each sets the output resolution and tuning suited
                // to that scale factor (bigger jumps need stronger line work).
                QtObject {
                    id: presets
                    property var list: [
                        { name: "Auto (match window)", w: 0,    h: 0,    s: 0.40, sh: 0.35 },
                        { name: "720p → 1440p (2×)",   w: 2560, h: 1440, s: 0.55, sh: 0.45 },
                        { name: "1080p → 4K (2×)",     w: 3840, h: 2160, s: 0.55, sh: 0.45 },
                        { name: "1080p → 1440p (1.3×)",w: 2560, h: 1440, s: 0.35, sh: 0.30 },
                        { name: "1440p → 4K (1.5×)",   w: 3840, h: 2160, s: 0.40, sh: 0.35 },
                        { name: "Sharpen only (1×)",   w: 0,    h: 0,    s: 0.20, sh: 0.50 }
                    ]
                }

                Label { text: "Preset"; color: win.muted; enabled: upSwitch.checked }
                ComboBox {
                    id: presetBox
                    Layout.fillWidth: true
                    enabled: upSwitch.checked
                    model: presets.list.map(function(p) { return p.name })
                    onActivated: {
                        var p = presets.list[currentIndex]
                        if (p.w > 0 && p.h > 0)
                            backend.setOutSize(p.w, p.h)
                        backend.setA4kStrength(p.s)
                        backend.setA4kSharpness(p.sh)
                        a4kStrength.value = p.s
                        a4kSharp.value = p.sh
                    }
                }

                // Live scale readout so the preset's effect is visible.
                Label {
                    Layout.fillWidth: true
                    color: win.muted
                    font.pixelSize: 11
                    text: backend.srcW > 0
                          ? "source " + backend.srcW + "×" + backend.srcH +
                            "  →  output " + backend.outW + "×" + backend.outH +
                            "   (" + (backend.srcW > 0 ? (backend.outW / backend.srcW).toFixed(2) : "—") + "×)"
                          : "waiting for capture…"
                }

                // Advanced: the raw knobs, collapsed by default.
                CheckBox {
                    id: advToggle
                    text: "Advanced tuning"
                    enabled: upSwitch.checked
                    contentItem: Label {
                        text: advToggle.text
                        color: win.muted
                        leftPadding: advToggle.indicator.width + 4
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: advToggle.checked && upSwitch.checked
                    spacing: 6
                    Label { text: "Line thinning: " + a4kStrength.value.toFixed(2); color: win.muted }
                    Slider {
                        id: a4kStrength
                        Layout.fillWidth: true
                        from: 0.0; to: 1.0; value: 0.40; stepSize: 0.05
                        onMoved: backend.setA4kStrength(value)
                    }
                    Label { text: "Detail restore: " + a4kSharp.value.toFixed(2); color: win.muted }
                    Slider {
                        id: a4kSharp
                        Layout.fillWidth: true
                        from: 0.0; to: 1.0; value: 0.35; stepSize: 0.05
                        onMoved: backend.setA4kSharpness(value)
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    height: 1
                    color: "#2a2e38"
                }

                Label {
                    text: "New-frame sensitivity: " + dedupSlider.value + "%"
                    color: win.muted
                }
                Slider {
                    id: dedupSlider
                    Layout.fillWidth: true
                    from: 1; to: 100; value: 90; stepSize: 1
                    onMoved: backend.setDedup(Math.round(value))
                }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    font.pixelSize: 10
                    color: win.muted
                    text: "How readily a repaint counts as a new frame. Lower = "
                          + "more frames treated as duplicates (generation stops "
                          + "sooner); higher = subtle motion still generates."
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
                    Switch { id: overlaySwitch; onToggled: backend.setOverlay(checked) }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Label { text: "Fullscreen"; color: win.fg; Layout.fillWidth: true }
                    Switch { id: fullscreenSwitch; onToggled: backend.setFullscreen(checked) }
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
