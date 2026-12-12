import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Lightweight Settings drawer (Ctrl+,): audio devices & buffer quantum,
// trackpad selection & calibration, first-run permissions, Ableton Link,
// live MIDI Out (with MPE) & MIDI In, and persisted export/visualizer defaults.
Rectangle {
    id: dialog
    color: "#000000"
    focus: visible
    Keys.onPressed: event => event.accepted = true
    Keys.onReleased: event => event.accepted = true
    readonly property bool compact: height < 760
    readonly property int rowHeight: compact ? 34 : 40
    property color tint: "#FFB000"
    readonly property color amber: "#FFB000"
    readonly property color green: "#39FF88"
    readonly property color cyan: "#2EE6FF"
    readonly property color red: "#FF4136"
    readonly property string mono: "Noto Sans Mono"
    signal closed()

    onVisibleChanged: if (visible) backend.refreshDevices()

    MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons; onWheel: wheel => wheel.accepted = true }

    component SectionLabel: Text {
        color: dialog.amber
        font.family: dialog.mono
        font.pixelSize: 13
        font.weight: Font.Bold
        font.letterSpacing: 1.8
        font.capitalization: Font.AllUppercase
        Layout.topMargin: 6
    }

    component OptionButton: PanelButton {
        Layout.fillWidth: true
        Layout.preferredHeight: dialog.rowHeight
        labelSize: dialog.compact ? 12 : 13
    }

    PanelBox {
        id: box
        anchors.centerIn: parent
        anchors.verticalCenterOffset: -36
        width: Math.min(parent.width - 32, 880)
        height: Math.min(parent.height - 32 - 72, column.implicitHeight + 84)
        title: qsTr("Settings")
        color: dialog.tint

        Flickable {
            id: flick
            anchors.fill: parent
            anchors.margins: 18
            anchors.topMargin: 24
            contentHeight: column.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            readonly property bool overflows: contentHeight > height + 1
            ScrollBar.vertical: ScrollBar {
                policy: flick.overflows ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
                contentItem: Rectangle { implicitWidth: 6; color: dialog.tint }
            }

            ColumnLayout {
                id: column
                width: flick.width - (flick.overflows ? 16 : 0)
                spacing: dialog.compact ? 6 : 10

                // --- Audio -----------------------------------------------------
                RowLayout {
                    Layout.fillWidth: true
                    SectionLabel { text: qsTr("Audio · devices & buffer"); Layout.fillWidth: true }
                    PanelButton {
                        Layout.preferredWidth: 140
                        Layout.preferredHeight: 30
                        label: qsTr("Rescan")
                        labelSize: 12
                        color: dialog.cyan
                        onClicked: backend.refreshDevices()
                    }
                }
                Text {
                    text: qsTr("Output")
                    color: Qt.darker(dialog.cyan, 1.1)
                    font.family: dialog.mono
                    font.pixelSize: 12
                    font.capitalization: Font.AllUppercase
                }
                GridLayout {
                    Layout.fillWidth: true
                    columns: Math.max(2, Math.min(3, Math.floor(column.width / 240)))
                    columnSpacing: 8
                    rowSpacing: 6
                    Repeater {
                        model: backend.audioOutputs
                        OptionButton {
                            required property var modelData
                            label: modelData.name
                            color: dialog.cyan
                            active: backend.audioOutput === modelData.id
                            onClicked: backend.setAudioConfig(modelData.id, backend.audioInput, backend.audioBuffer)
                        }
                    }
                }
                Text {
                    text: qsTr("Microphone / Input")
                    color: Qt.darker(dialog.cyan, 1.1)
                    font.family: dialog.mono
                    font.pixelSize: 12
                    font.capitalization: Font.AllUppercase
                }
                GridLayout {
                    Layout.fillWidth: true
                    columns: Math.max(2, Math.min(3, Math.floor(column.width / 240)))
                    columnSpacing: 8
                    rowSpacing: 6
                    Repeater {
                        model: backend.audioInputs
                        OptionButton {
                            required property var modelData
                            label: modelData.name
                            color: dialog.cyan
                            active: backend.audioInput === modelData.id
                            onClicked: backend.setAudioConfig(backend.audioOutput, modelData.id, backend.audioBuffer)
                        }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Repeater {
                        model: [64, 128, 256, 512]
                        OptionButton {
                            required property int modelData
                            label: qsTr("%1 frames").arg(modelData)
                            key: (1000.0 * modelData / Math.max(1, backend.sampleRate)).toFixed(1) + " ms"
                            color: dialog.green
                            active: backend.audioBuffer === modelData
                            onClicked: backend.setAudioConfig(backend.audioOutput, backend.audioInput, modelData)
                        }
                    }
                }

                // --- Trackpad & Permissions ------------------------------------
                SectionLabel { text: qsTr("Trackpad · device & calibration") }
                GridLayout {
                    Layout.fillWidth: true
                    columns: Math.max(2, Math.min(3, Math.floor(column.width / 240)))
                    columnSpacing: 8
                    rowSpacing: 6
                    Repeater {
                        model: backend.trackpads
                        OptionButton {
                            required property var modelData
                            label: modelData.name
                            color: dialog.green
                            active: backend.trackpadId === modelData.id
                            onClicked: backend.selectTrackpad(modelData.id)
                        }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Text {
                        Layout.fillWidth: true
                        text: backend.contactCalibrationText
                        color: dialog.green
                        font.family: dialog.mono
                        font.pixelSize: 13
                        elide: Text.ElideRight
                    }
                    PanelButton {
                        Layout.preferredWidth: 180
                        Layout.preferredHeight: dialog.rowHeight
                        label: qsTr("Reset calibration")
                        labelSize: 12
                        color: dialog.amber
                        opacity: backend.contactCalibrated ? 1 : 0.45
                        onClicked: backend.resetContactCalibration()
                    }
                    PanelButton {
                        visible: backend.canInstallPadRule
                        Layout.preferredWidth: 230
                        Layout.preferredHeight: dialog.rowHeight
                        label: qsTr("Skip password prompts")
                        labelSize: 12
                        color: dialog.green
                        active: true
                        onClicked: backend.installPadRule()
                    }
                    PanelButton {
                        visible: backend.needsAccessibility
                        Layout.preferredWidth: 230
                        Layout.preferredHeight: dialog.rowHeight
                        label: qsTr("Allow Accessibility")
                        labelSize: 12
                        color: dialog.amber
                        active: true
                        onClicked: backend.openAccessibilitySettings()
                    }
                }

                // --- Ableton Link ----------------------------------------------
                SectionLabel { text: qsTr("Ableton Link · tempo & phase sync") }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    OptionButton {
                        label: backend.linkEnabled ? qsTr("Link · On") : qsTr("Link · Off")
                        key: backend.linkStatus
                        color: dialog.green
                        active: backend.linkEnabled
                        onClicked: backend.setLinkEnabled(!backend.linkEnabled)
                    }
                    OptionButton {
                        label: qsTr("Start / Stop sync")
                        key: backend.linkStartStopSync ? qsTr("syncs pause/play") : qsTr("tempo & phase only")
                        color: dialog.amber
                        active: backend.linkStartStopSync
                        opacity: backend.linkEnabled ? 1 : 0.45
                        onClicked: backend.setLinkStartStopSync(!backend.linkStartStopSync)
                    }
                }

                // --- Live MIDI Out (MPE) & MIDI In -----------------------------
                SectionLabel { text: qsTr("MIDI · live out (MPE) & in") }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    OptionButton {
                        label: backend.midiOutEnabled ? qsTr("MIDI Out · On") : qsTr("MIDI Out · Off")
                        key: backend.midiOutMpe ? "MPE" : qsTr("Ch 1–10")
                        color: dialog.cyan
                        active: backend.midiOutEnabled
                        onClicked: backend.setMidiOutEnabled(!backend.midiOutEnabled)
                    }
                    OptionButton {
                        label: qsTr("MPE expression")
                        key: backend.midiOutMpe ? qsTr("±48st · CC74 · pressure") : qsTr("standard MIDI")
                        color: dialog.amber
                        active: backend.midiOutMpe
                        opacity: backend.midiOutEnabled ? 1 : 0.45
                        onClicked: backend.setMidiOutMpe(!backend.midiOutMpe)
                    }
                    OptionButton {
                        label: backend.midiInEnabled ? qsTr("MIDI In · On") : qsTr("MIDI In · Off")
                        key: qsTr("plays active page")
                        color: dialog.green
                        active: backend.midiInEnabled
                        onClicked: backend.setMidiInEnabled(!backend.midiInEnabled)
                    }
                }
                Text {
                    visible: backend.midiOutEnabled
                    text: qsTr("MIDI Output port")
                    color: Qt.darker(dialog.cyan, 1.1)
                    font.family: dialog.mono
                    font.pixelSize: 12
                    font.capitalization: Font.AllUppercase
                }
                GridLayout {
                    visible: backend.midiOutEnabled
                    Layout.fillWidth: true
                    columns: Math.max(2, Math.min(3, Math.floor(column.width / 240)))
                    columnSpacing: 8
                    rowSpacing: 6
                    Repeater {
                        model: backend.midiOutputs
                        OptionButton {
                            required property var modelData
                            label: modelData.name
                            color: dialog.cyan
                            active: backend.midiOutPort === modelData.id
                            onClicked: backend.setMidiOutPort(modelData.id)
                        }
                    }
                }
                Text {
                    visible: backend.midiInEnabled
                    text: qsTr("MIDI Input port")
                    color: Qt.darker(dialog.green, 1.1)
                    font.family: dialog.mono
                    font.pixelSize: 12
                    font.capitalization: Font.AllUppercase
                }
                GridLayout {
                    visible: backend.midiInEnabled
                    Layout.fillWidth: true
                    columns: Math.max(2, Math.min(3, Math.floor(column.width / 240)))
                    columnSpacing: 8
                    rowSpacing: 6
                    Repeater {
                        model: backend.midiInputs
                        OptionButton {
                            required property var modelData
                            label: modelData.name
                            color: dialog.green
                            active: backend.midiInPort === modelData.id
                            onClicked: backend.setMidiInPort(modelData.id)
                        }
                    }
                }

                // --- Defaults: Export & Visualizer -----------------------------
                SectionLabel { text: qsTr("Defaults · export & visualizer") }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: dialog.rowHeight
                        color: "transparent"
                        border.color: dialog.cyan
                        border.width: 1
                        Text {
                            anchors.fill: parent
                            anchors.margins: 8
                            verticalAlignment: Text.AlignVCenter
                            text: backend.exportFolder
                            color: dialog.cyan
                            elide: Text.ElideMiddle
                            font.family: dialog.mono
                            font.pixelSize: 13
                        }
                    }
                    PanelButton {
                        Layout.preferredWidth: 160
                        Layout.preferredHeight: dialog.rowHeight
                        label: qsTr("Export folder…")
                        labelSize: 12
                        color: dialog.cyan
                        onClicked: backend.pickExportFolder()
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Repeater {
                        model: [
                            { id: "date", label: qsTr("Prefix: Date") },
                            { id: "song", label: qsTr("Prefix: Song") },
                            { id: "none", label: qsTr("Prefix: None") }
                        ]
                        OptionButton {
                            required property var modelData
                            label: modelData.label
                            color: dialog.amber
                            active: backend.exportPrefixStyle === modelData.id
                            onClicked: backend.setExportPrefixStyle(modelData.id)
                        }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Repeater {
                        model: [
                            { q: 0, label: qsTr("Visual: Draft") },
                            { q: 1, label: qsTr("Visual: Normal") },
                            { q: 2, label: qsTr("Visual: Fine") },
                            { q: 3, label: qsTr("Visual: Full") }
                        ]
                        OptionButton {
                            required property var modelData
                            label: modelData.label
                            color: dialog.cyan
                            active: backend.visualQuality === modelData.q
                            onClicked: backend.setVisualQuality(modelData.q)
                        }
                    }
                    OptionButton {
                        label: qsTr("CRT glass")
                        color: dialog.amber
                        active: backend.visualCrt
                        onClicked: backend.setVisualCrt(!backend.visualCrt)
                    }
                }
            }
        }
    }

    PanelBox {
        anchors.top: box.bottom
        anchors.topMargin: 10
        anchors.horizontalCenter: box.horizontalCenter
        width: box.width
        height: 68
        color: dialog.tint
        RowLayout {
            anchors.fill: parent
            anchors.margins: 10
            anchors.topMargin: 12
            spacing: 10
            Text {
                Layout.fillWidth: true
                text: Qt.platform.os === "windows" ? qsTr("Settings saved automatically")
                                                   : qsTr("Saved automatically to ~/.config/tenfold/settings.json")
                color: dialog.amber
                opacity: 0.8
                font.family: dialog.mono
                font.pixelSize: 12
                elide: Text.ElideRight
            }
            PanelButton {
                Layout.preferredWidth: 220
                Layout.fillHeight: true
                label: qsTr("Collect & Save")
                key: "Ctrl Alt S"
                labelSize: 13
                color: dialog.green
                onClicked: { dialog.closed(); backend.collectAndSaveSong() }
            }
            PanelButton {
                Layout.preferredWidth: 120
                Layout.fillHeight: true
                label: qsTr("Close")
                key: "Esc"
                labelSize: 14
                color: dialog.tint
                onClicked: dialog.closed()
            }
        }
    }
}
