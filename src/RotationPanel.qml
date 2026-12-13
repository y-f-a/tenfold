import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Item {
    id: panel

    property var rotationState: ({})
    property real playheadPhase: rotationState.phase ?? -1
    property bool metronome: false
    property real bpm: 120
    signal metronomeRequested()
    signal tempoRequested(int delta)
    property bool trackpadPlaying: false
    property bool trackpadStarting: false
    property string trackpadError: ""
    signal edit(string action, int value, real amount)
    signal closeRequested()
    signal trackpadToggleRequested()

    implicitWidth: 300
    implicitHeight: 610

    readonly property color amber: "#FF931C"
    readonly property color cyan: "#2EE6FF"
    readonly property color green: "#39FF88"
    readonly property color darkAmber: "#745022"
    readonly property int steps: Math.max(1, rotationState.steps ?? 16)
    readonly property int selectedPad: rotationState.pad ?? 0
    readonly property int division: rotationState.division ?? 16
    readonly property int swing: rotationState.swing ?? 0
    readonly property real beats: rotationState.length ?? 4
    readonly property var hits: rotationState.hits ?? []
    readonly property var divisions: [0, 4, 8, 16, 32]
    property bool master: true
    property int selectedBar: -1
    readonly property int barCount: Math.ceil(beats / 4)
    readonly property real windowStart: selectedBar < 0 ? 0 : selectedBar * 4 / beats
    readonly property real windowEnd: selectedBar < 0 ? 1 : Math.min(1, (selectedBar + 1) * 4 / beats)
    readonly property var windowHits: hits.filter(hit => inWindow(hit.phase))
    onBarCountChanged: if (selectedBar >= barCount) showBar(-1)
    readonly property bool locked: Boolean(rotationState.preview || rotationState.held)
    readonly property bool taking: Boolean(rotationState.taking)
    readonly property bool layering: Boolean(rotationState.overdub)
    property real playheadBeat: -1
    readonly property var lanes: rotationState.lanes ?? []
    readonly property var recentHits: (rotationState.recentHits ?? []).filter(
        hit => hit.pad === selectedPad && inWindow(hit.phase))
    readonly property real masterPeriod: rotationState.period > 0 ? rotationState.period : 16

    function selectPad(pad) {
        edit("pad", pad, 0)
        master = false
        showBar(-1)
    }

    function showBar(bar) {
        if (bar < -1 || bar >= barCount)
            return
        selectedBar = bar
        resetPreview()
    }

    function inWindow(phase) {
        return phase >= windowStart && phase < windowEnd
    }

    function viewPhase(phase) {
        return (phase - windowStart) / (windowEnd - windowStart)
    }

    // Redraw the face only when the hand enters or leaves a spike.
    readonly property int flashing: {
        if (!rotationState.playing || playheadPhase < 0 || rotationState.mute || rotationState.level === 0)
            return -1
        let age = 0.12 / beats
        let latest = -1
        for (const hit of hits) {
            const elapsed = (playheadPhase - hit.phase + 1) % 1
            if (elapsed < age) {
                latest = hit.index
                age = elapsed
            }
        }
        return latest
    }

    property int targetStep: -1
    property real previewPhase: -1
    property int previewHit: -1

    function stepPhase(step) {
        const delayed = step % 2 === 1 && step + 1 < steps
        return (step + (delayed ? swing / 200 : 0)) / steps
    }

    function phaseDistance(a, b) {
        const distance = Math.abs(a - b)
        return Math.min(distance, 1 - distance)
    }

    function nearestStep(phase) {
        const fullPhase = windowStart + phase * (windowEnd - windowStart)
        let closest = -1
        let distance = Infinity
        for (let step = 0; step < steps; ++step) {
            const candidate = stepPhase(step)
            if (!inWindow(candidate))
                continue
            const delta = selectedBar < 0 ? phaseDistance(candidate, fullPhase)
                                         : Math.abs(candidate - fullPhase)
            if (delta < distance) {
                closest = step
                distance = delta
            }
        }
        return closest
    }

    function updatePreview(gesture, step, deltaX) {
        if (!gesture.hit || !gesture.moved)
            return
        if (gesture.fine) {
            const delta = nudgeDelta(deltaX)
            previewHit = gesture.hit.index
            previewPhase = (gesture.hit.phase + delta / beats + 1) % 1
        } else {
            targetStep = step
        }
    }

    function nudgeDelta(deltaX) {
        return Math.max(-0.45, Math.min(0.45, deltaX / 300)) * beats / steps
    }

    function finishGesture(gesture, step, deltaX) {
        if (!gesture)
            return
        resetPreview()
        if (gesture.pad !== selectedPad || gesture.bar !== selectedBar)
            return
        if (gesture.fine) {
            if (gesture.moved)
                edit("nudge", gesture.hit.index, nudgeDelta(deltaX))
        }
        else if (gesture.hit && gesture.moved && step >= 0 && step !== gesture.step)
            edit("move", gesture.hit.index, step)
        else if (!gesture.moved && gesture.step >= 0) {
            // The backend cycles the earliest hit in a cell. Do not
            // change a hit outside a zoomed window when a grid cell straddles it.
            const first = hits.filter(hit => hit.step === gesture.step)
                .reduce((earliest, hit) => !earliest || hit.phase < earliest.phase ? hit : earliest, null)
            if (!first || inWindow(first.phase))
                edit("cycle", gesture.step, 0)
        }
    }

    function resetPreview() {
        targetStep = -1
        previewPhase = -1
        previewHit = -1
    }

    function spike(ctx, phase, radius, half, color) {
        ctx.save()
        ctx.rotate(phase * 2 * Math.PI)
        ctx.translate(0, -radius)
        ctx.beginPath()
        ctx.moveTo(0, -half)
        ctx.lineTo(half * 0.45, -half * 0.12)
        ctx.lineTo(0, half)
        ctx.lineTo(-half * 0.45, -half * 0.12)
        ctx.closePath()
        ctx.fillStyle = color
        ctx.fill()
        ctx.restore()
    }

    component Readout: Text {
        color: panel.amber
        font.family: "Noto Sans Mono"
        font.pixelSize: 13
        font.capitalization: Font.AllUppercase
        textFormat: Text.PlainText
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    component Key: Button {
        id: key
        // Mouse edits must leave Space available to the instrument.
        focusPolicy: Qt.TabFocus
        property color ink: panel.amber
        property bool lit: false
        implicitWidth: 34
        implicitHeight: 28
        leftPadding: 4
        rightPadding: 4
        topPadding: 0
        bottomPadding: 0
        hoverEnabled: true

        background: Rectangle {
            color: key.lit || key.down ? key.ink : key.hovered ? "#241408" : "black"
            border.color: key.activeFocus ? "white" : key.ink
            opacity: key.enabled ? 1 : 0.35
        }
        contentItem: Readout {
            text: key.text
            color: key.lit || key.down ? "black" : key.ink
            opacity: key.enabled ? 1 : 0.45
            horizontalAlignment: Text.AlignHCenter
        }
    }

    component Selector: ComboBox {
        id: selector
        focusPolicy: Qt.TabFocus
        implicitHeight: 28
        topPadding: 0
        bottomPadding: 0
        leftPadding: 8
        rightPadding: 24
        font.family: "Noto Sans Mono"
        font.pixelSize: 13
        font.capitalization: Font.AllUppercase
        palette.text: panel.amber
        palette.windowText: panel.amber
        palette.window: "black"
        palette.base: "black"
        palette.button: "black"
        palette.buttonText: panel.amber
        palette.highlight: panel.amber
        palette.highlightedText: "black"
        contentItem: Readout { text: selector.displayText }
        indicator: Readout {
            x: selector.width - 20
            height: selector.height
            text: "▾"
        }
        background: Rectangle {
            color: "black"
            border.color: selector.activeFocus ? "white" : panel.amber
        }
    }

    component Stepper: RowLayout {
        id: stepper
        property string title
        property string display
        property string less: "−"
        property string more: "+"
        property bool canDecrease: true
        property bool canIncrease: true
        signal decrease()
        signal increase()
        spacing: 6

        Readout { text: stepper.title; Layout.preferredWidth: 88 }
        Key {
            text: stepper.less
            enabled: stepper.canDecrease
            onClicked: stepper.decrease()
            Accessible.name: qsTr("Decrease %1").arg(stepper.title)
        }
        Readout {
            text: stepper.display
            horizontalAlignment: Text.AlignHCenter
            Layout.fillWidth: true
        }
        Key {
            text: stepper.more
            enabled: stepper.canIncrease
            onClicked: stepper.increase()
            Accessible.name: qsTr("Increase %1").arg(stepper.title)
        }
    }

    component PercentRow: RowLayout {
        id: percent
        property string title
        property int setting
        signal edited(int newValue)
        spacing: 6

        Readout { text: percent.title; Layout.preferredWidth: 76 }
        Slider {
            id: slider
            implicitHeight: 24
            Layout.fillWidth: true
            from: 0
            to: 100
            stepSize: 1
            value: percent.setting
            onMoved: if (!pressed) percent.edited(Math.round(value))
            onPressedChanged: if (!pressed && value !== percent.setting) percent.edited(Math.round(value))
            Accessible.name: percent.title

            background: Rectangle {
                x: slider.leftPadding
                y: (slider.height - height) / 2
                width: slider.availableWidth
                height: 5
                color: "#565656"
                Rectangle {
                    width: slider.visualPosition * parent.width
                    height: parent.height
                    color: panel.amber
                }
            }
            handle: Rectangle {
                x: slider.leftPadding + slider.visualPosition * (slider.availableWidth - width)
                y: (slider.height - height) / 2
                width: 14
                height: width
                radius: width / 2
                color: panel.amber
                border.color: slider.activeFocus ? "white" : panel.amber
            }
        }
        Readout {
            text: Math.round(slider.value) + "%"
            horizontalAlignment: Text.AlignRight
            Layout.preferredWidth: 42
        }
    }

    Rectangle {
        anchors.fill: parent
        color: "black"
    }
    PanelBox {
        anchors.fill: parent
        title: "Rotation"
        color: panel.amber
        stroke: 1

        ScrollView {
            anchors.fill: parent
            clip: true
            contentWidth: availableWidth
            contentHeight: controls.implicitHeight
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

            ColumnLayout {
                id: controls
                width: parent.width
                spacing: 5

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 4
                    Key {
                        Layout.fillWidth: true
                        lit: panel.trackpadPlaying || panel.trackpadStarting
                        ink: panel.trackpadError ? "#FF5959" : panel.green
                        text: panel.trackpadPlaying ? qsTr("Release · Esc")
                              : panel.trackpadStarting ? qsTr("Cancel · Esc")
                              : panel.trackpadError ? qsTr("Retry pad") : qsTr("Trackpad")
                        Accessible.name: panel.trackpadPlaying ? qsTr("Release trackpad") : qsTr("Play with the trackpad")
                        ToolTip.visible: hovered
                        ToolTip.text: panel.trackpadError || Accessible.name
                        onClicked: panel.trackpadToggleRequested()
                    }
                    Key {
                        Layout.fillWidth: true
                        lit: panel.metronome
                        ink: panel.cyan
                        text: qsTr("Metronome")
                        onClicked: panel.metronomeRequested()
                    }
                    Key {
                        text: "−"
                        implicitWidth: 24
                        Accessible.name: qsTr("Decrease tempo")
                        onClicked: panel.tempoRequested(-1)
                    }
                    Readout {
                        text: Math.round(panel.bpm)
                        Accessible.name: qsTr("%1 BPM").arg(text)
                    }
                    Key {
                        text: "+"
                        implicitWidth: 24
                        Accessible.name: qsTr("Increase tempo")
                        onClicked: panel.tempoRequested(1)
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 4
                    Key {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 56
                        enabled: !panel.layering && !panel.taking
                        text: panel.rotationState.playing ? qsTr("Pause") : qsTr("Play")
                        ink: panel.green
                        lit: Boolean(panel.rotationState.playing)
                        onClicked: panel.edit("play", 0, 0)
                    }
                    Key {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 124
                        enabled: !panel.layering && !panel.taking && !panel.rotationState.preview
                        text: qsTr("Loop It (Space)")
                        ink: "#C5A0FF"
                        lit: Boolean(panel.rotationState.recentHits?.length)
                        onClicked: panel.edit("capture", 0, 0)
                    }
                    Key {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 84
                        ink: "#FF5959"
                        lit: panel.layering
                        enabled: panel.layering || (!panel.taking && !panel.rotationState.preview)
                        text: panel.layering ? qsTr("End") : qsTr("Overdub")
                        Accessible.name: panel.layering ? qsTr("End overdub") : qsTr("Overdub")
                        onClicked: panel.edit("overdub", 0, 0)
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    Key {
                        text: "Master"
                        Layout.preferredWidth: 72
                        lit: panel.master
                        Accessible.name: qsTr("Master rotation")
                        onClicked: panel.master = !panel.master
                    }
                    Selector {
                        Layout.fillWidth: true
                        model: panel.rotationState.names ?? []
                        currentIndex: panel.master ? -1 : panel.selectedPad
                        displayText: panel.master ? qsTr("Choose a drum") : currentText
                        Accessible.name: qsTr("Drum pad")
                        onActivated: index => {
                            panel.selectPad(index)
                            currentIndex = Qt.binding(() => panel.master ? -1 : panel.selectedPad)
                        }
                    }
                    Key {
                        text: "×"
                        Accessible.name: qsTr("Close rotation editor")
                        onClicked: panel.closeRequested()
                    }
                }

                RowLayout {
                    visible: !panel.master
                    Layout.fillWidth: true
                    spacing: 4
                    Key {
                        objectName: "rotationBar-1"
                        text: qsTr("All")
                        lit: panel.selectedBar < 0
                        Accessible.name: qsTr("All bars")
                        onClicked: panel.showBar(-1)
                    }
                    Flickable {
                        id: barStrip
                        Layout.fillWidth: true
                        Layout.preferredHeight: barKeys.height + (barKeys.width > width ? 6 : 0)
                        contentWidth: barKeys.width
                        contentHeight: barKeys.height
                        boundsBehavior: Flickable.StopAtBounds
                        flickableDirection: Flickable.HorizontalFlick
                        clip: true
                        ScrollBar.horizontal: ScrollBar {
                            padding: 0
                            implicitHeight: 6
                            policy: ScrollBar.AsNeeded
                        }
                        Connections {
                            target: panel
                            function onSelectedBarChanged() {
                                const button = barButtons.itemAt(panel.selectedBar)
                                if (!button)
                                    return
                                if (button.x < barStrip.contentX)
                                    barStrip.contentX = button.x
                                else if (button.x + button.width > barStrip.contentX + barStrip.width)
                                    barStrip.contentX = button.x + button.width - barStrip.width
                            }
                        }

                        Row {
                            id: barKeys
                            spacing: 4
                            Repeater {
                                id: barButtons
                                model: panel.barCount
                                Key {
                                    required property int index
                                    objectName: "rotationBar" + index
                                    text: String(index + 1)
                                    lit: panel.selectedBar === index
                                    Accessible.name: qsTr("Bar %1").arg(index + 1)
                                    onClicked: panel.showBar(index)
                                }
                            }
                        }
                    }
                }

                Item {
                    id: dial
                    objectName: "rotationDial"
                    visible: !panel.master
                    Layout.alignment: Qt.AlignHCenter
                    // Keep transport visible on laptop screens before scrolling.
                    Layout.preferredWidth: Math.min(controls.width, 246,
                        Math.max(200, panel.height - 491))
                    Layout.preferredHeight: width

                    readonly property real center: width / 2
                    readonly property real radius: Math.max(1, center - 13)

                    function position(phase, radius) {
                        const angle = phase * Math.PI * 2
                        return Qt.point(center + Math.sin(angle) * radius,
                                        center - Math.cos(angle) * radius)
                    }

                    function phaseAt(x, y) {
                        return (Math.atan2(x - center, center - y) / (2 * Math.PI) + 1) % 1
                    }

                    function stepAt(x, y) {
                        const distance = Math.hypot(x - center, y - center)
                        return Math.abs(distance - radius) <= 22 ? panel.nearestStep(phaseAt(x, y)) : -1
                    }

                    function hitAt(x, y) {
                        let closest = null
                        const shownSteps = panel.steps * (panel.windowEnd - panel.windowStart)
                        let limit = Math.min(13, Math.PI * radius / shownSteps)
                        for (const hit of panel.windowHits) {
                            const point = position(panel.viewPhase(hit.phase), radius)
                            const distance = Math.hypot(x - point.x, y - point.y)
                            if (distance < limit) {
                                closest = hit
                                limit = distance
                            }
                        }
                        return closest
                    }

                    Canvas {
                        id: face
                        anchors.fill: parent
                        onWidthChanged: requestPaint()
                        onHeightChanged: requestPaint()
                        Connections {
                            target: panel
                            function onFlashingChanged() { face.requestPaint() }
                            function onStepsChanged() { face.requestPaint() }
                            function onSwingChanged() { face.requestPaint() }
                            function onWindowHitsChanged() { face.requestPaint() }
                            function onWindowStartChanged() { face.requestPaint() }
                            function onWindowEndChanged() { face.requestPaint() }
                            function onRecentHitsChanged() { face.requestPaint() }
                            function onTargetStepChanged() { face.requestPaint() }
                            function onPreviewPhaseChanged() { face.requestPaint() }
                        }

                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.reset()
                            ctx.clearRect(0, 0, width, height)
                            ctx.beginPath()
                            ctx.arc(dial.center, dial.center, dial.radius, 0, Math.PI * 2)
                            ctx.strokeStyle = "#B6670D"
                            ctx.lineWidth = 3
                            ctx.stroke()

                            if (panel.selectedBar < 0 && panel.barCount > 1) {
                                for (let beat = 0; beat < panel.beats; beat += 4) {
                                    const phase = beat / panel.beats
                                    const inner = dial.position(phase, dial.radius - 13)
                                    const outer = dial.position(phase, dial.radius - 5)
                                    ctx.beginPath()
                                    ctx.moveTo(inner.x, inner.y)
                                    ctx.lineTo(outer.x, outer.y)
                                    ctx.strokeStyle = panel.cyan
                                    ctx.lineWidth = 2
                                    ctx.stroke()
                                }
                            }

                            for (let step = 0; step < panel.steps; ++step) {
                                const fullPhase = panel.stepPhase(step)
                                if (!panel.inWindow(fullPhase))
                                    continue
                                const phase = panel.viewPhase(fullPhase)
                                const beat = step * panel.beats / panel.steps
                                const downbeat = Math.abs(beat - Math.round(beat)) < 0.0001
                                const inner = dial.position(phase, dial.radius - (downbeat ? 8 : 5))
                                const outer = dial.position(phase, dial.radius + 4)
                                ctx.beginPath()
                                ctx.moveTo(inner.x, inner.y)
                                ctx.lineTo(outer.x, outer.y)
                                ctx.strokeStyle = step === panel.targetStep ? panel.green : downbeat ? panel.amber : panel.darkAmber
                                ctx.lineWidth = step === panel.targetStep ? 3 : 1
                                ctx.stroke()
                            }

                            ctx.translate(dial.center, dial.center)
                            for (const hit of panel.windowHits) {
                                const moving = hit.index === panel.previewHit && panel.previewPhase >= 0
                                const fullPhase = moving ? panel.previewPhase : hit.phase
                                if (!panel.inWindow(fullPhase))
                                    continue
                                const color = hit.index === panel.flashing ? panel.green : hit.ghost ? panel.cyan : panel.amber
                                panel.spike(ctx, panel.viewPhase(fullPhase), dial.radius, hit.ghost ? 8 : 13, color)
                            }
                            ctx.globalAlpha = 0.78
                            for (const hit of panel.recentHits)
                                panel.spike(ctx, panel.viewPhase(hit.phase), dial.radius, 13, "#c5a0ff")
                        }
                    }

                    Item {
                        anchors.fill: parent
                        visible: panel.inWindow(panel.playheadPhase)
                        rotation: panel.viewPhase(panel.playheadPhase) * 360
                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            y: 3
                            width: 2
                            height: dial.radius * 0.48
                            color: panel.green
                        }
                    }

                    Column {
                        anchors.centerIn: parent
                        width: parent.width * 0.58
                        spacing: 3
                        Readout {
                            width: parent.width
                            horizontalAlignment: Text.AlignHCenter
                            text: panel.rotationState.name ?? ""
                            font.pixelSize: 21
                            font.bold: true
                        }
                        Readout {
                            width: parent.width
                            horizontalAlignment: Text.AlignHCenter
                            color: panel.cyan
                            text: panel.selectedBar < 0 ? qsTr("All bars")
                                : qsTr("Bar %1 / %2").arg(panel.selectedBar + 1).arg(panel.barCount)
                        }
                        Readout {
                            width: parent.width
                            horizontalAlignment: Text.AlignHCenter
                            text: panel.windowHits.length === 1 ? qsTr("1 hit") : qsTr("%1 hits").arg(panel.windowHits.length)
                            font.letterSpacing: 1
                        }
                    }

                    // Numbered wedges use the actual share of the lane, including
                    // a shorter last bar.
                    Repeater {
                        model: panel.selectedBar < 0 && panel.barCount > 1 ? panel.barCount : 0
                        Readout {
                            required property int index
                            readonly property point point: dial.position(
                                (index * 4 + Math.min(4, panel.beats - index * 4) / 2) / panel.beats,
                                dial.radius * 0.70)
                            x: point.x - width / 2
                            y: point.y - height / 2
                            visible: panel.barCount <= 16
                            text: String(index + 1)
                            color: panel.cyan
                            font.bold: true
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        preventStealing: true
                        property var gesture: null

                        onPressed: mouse => {
                            const distance = Math.hypot(mouse.x - dial.center, mouse.y - dial.center)
                            const phase = dial.phaseAt(mouse.x, mouse.y)
                            if (panel.selectedBar < 0 && panel.barCount > 1 && panel.barCount <= 16 &&
                                    distance >= dial.radius * 0.5 && distance < dial.radius - 24) {
                                panel.showBar(Math.min(panel.barCount - 1, Math.floor(phase * panel.beats / 4)))
                                return
                            }
                            const hit = dial.hitAt(mouse.x, mouse.y)
                            if (panel.locked || panel.taking || panel.layering ||
                                    (!hit && Math.abs(distance - dial.radius) > 16)) {
                                mouse.accepted = false
                                return
                            }
                            gesture = {
                                pad: panel.selectedPad,
                                bar: panel.selectedBar,
                                step: hit ? hit.step : panel.nearestStep(phase),
                                hit: hit, x: mouse.x, y: mouse.y,
                                fine: Boolean(hit && (mouse.modifiers & Qt.ShiftModifier)),
                                moved: false
                            }
                        }

                        onPositionChanged: mouse => {
                            if (!gesture)
                                return
                            const dx = mouse.x - gesture.x
                            gesture.moved = gesture.moved || Math.hypot(dx, mouse.y - gesture.y) > 4
                            panel.updatePreview(gesture, dial.stepAt(mouse.x, mouse.y), dx)
                        }

                        onReleased: mouse => {
                            panel.finishGesture(gesture, dial.stepAt(mouse.x, mouse.y),
                                                gesture ? mouse.x - gesture.x : 0)
                            gesture = null
                        }

                        onCanceled: {
                            gesture = null
                            panel.resetPreview()
                        }
                    }
                }

                Item {
                    id: overview
                    objectName: "rotationMaster"
                    visible: panel.master
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: Math.min(controls.width, 450, Math.max(230, panel.height - 210))
                    Layout.preferredHeight: width
                    readonly property real center: width / 2
                    readonly property real outerRadius: Math.max(1, center - 18)
                    readonly property real gap: Math.max(1, Math.min(30,
                        (outerRadius - Math.max(48, center * 0.32)) / Math.max(1, panel.lanes.length - 1)))
                    property int hoveredLane: -1
                    readonly property var focusedLane: panel.lanes[hoveredLane] ?? null

                    function radius(index) {
                        return outerRadius - gap * index
                    }

                    function laneAt(x, y) {
                        const r = Math.hypot(x - center, y - center)
                        const index = Math.round((outerRadius - r) / gap)
                        return index >= 0 && index < panel.lanes.length &&
                            Math.abs(radius(index) - r) <= Math.min(18, gap / 2) ? index : -1
                    }

                    Canvas {
                        id: rings
                        anchors.fill: parent
                        onWidthChanged: requestPaint()
                        onHeightChanged: requestPaint()
                        onVisibleChanged: if (visible) requestPaint()
                        Connections {
                            target: panel
                            function onLanesChanged() {
                                if (overview.hoveredLane >= panel.lanes.length)
                                    overview.hoveredLane = -1
                                rings.requestPaint()
                            }
                            function onMasterPeriodChanged() { rings.requestPaint() }
                        }
                        Connections {
                            target: overview
                            function onHoveredLaneChanged() { rings.requestPaint() }
                        }
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.reset()
                            ctx.clearRect(0, 0, width, height)
                            ctx.translate(overview.center, overview.center)
                            if (!panel.lanes.length) {
                                ctx.beginPath()
                                ctx.arc(0, 0, overview.outerRadius, 0, 2 * Math.PI)
                                ctx.strokeStyle = panel.darkAmber
                                ctx.lineWidth = 2
                                ctx.stroke()
                            }
                            // Keep a readable scale when the common period is long.
                            const tickPeriod = Math.max(1, Math.ceil(panel.masterPeriod / 64))
                            for (let beat = 0; beat < panel.masterPeriod; beat += tickPeriod) {
                                const angle = beat / panel.masterPeriod * 2 * Math.PI
                                const bar = beat % 4 === 0
                                const inner = overview.outerRadius + (bar ? 6 : 10)
                                const outer = overview.outerRadius + 14
                                const sin = Math.sin(angle)
                                const cos = Math.cos(angle)
                                ctx.beginPath()
                                ctx.moveTo(inner * sin, -inner * cos)
                                ctx.lineTo(outer * sin, -outer * cos)
                                ctx.strokeStyle = bar ? panel.amber : panel.darkAmber
                                ctx.lineWidth = bar ? 2 : 1
                                ctx.stroke()
                            }
                            for (let i = 0; i < panel.lanes.length; ++i) {
                                const lane = panel.lanes[i]
                                const radius = overview.radius(i)
                                const size = Math.min(12, overview.gap * 0.43)
                                const dimmed = overview.hoveredLane >= 0 && i !== overview.hoveredLane
                                ctx.globalAlpha = (lane.silent ? 0.4 : 1) * (dimmed ? 0.45 : 1)
                                ctx.beginPath()
                                ctx.arc(0, 0, radius, 0, 2 * Math.PI)
                                ctx.strokeStyle = i === overview.hoveredLane ? panel.amber : panel.darkAmber
                                ctx.lineWidth = i === overview.hoveredLane ? 2 : 1
                                ctx.stroke()
                                for (const hit of lane.hits)
                                    panel.spike(ctx, hit.phase, radius, hit.ghost ? size * 0.65 : size,
                                        hit.ghost ? panel.cyan : panel.amber)
                                ctx.globalAlpha *= 0.78
                                for (const hit of lane.recentHits ?? [])
                                    panel.spike(ctx, hit.phase, radius, size, "#c5a0ff")
                            }
                        }
                    }

                    Item {
                        anchors.fill: parent
                        visible: panel.playheadBeat >= 0
                        rotation: (panel.playheadBeat / panel.masterPeriod % 1) * 360
                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            y: 4
                            width: 2
                            height: overview.center - y
                                - (overview.focusedLane || !panel.lanes.length ? 45 : 0)
                            color: panel.green
                        }
                    }

                    // Each hand follows its own period, even across the wrap
                    // of the currently selected drum.
                    Repeater {
                        model: panel.master ? panel.lanes : []
                        Item {
                            required property int index
                            required property var modelData
                            anchors.fill: parent
                            visible: Boolean(panel.rotationState.playing) && panel.playheadBeat >= 0 &&
                                modelData.length !== panel.masterPeriod && modelData.hits.length > 0
                            opacity: modelData.silent ? 0.35 : 1
                            rotation: (panel.playheadBeat / modelData.length % 1) * 360
                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                y: overview.center - overview.radius(index) - height / 2
                                height: overview.gap
                                width: 3
                                color: panel.green
                            }
                        }
                    }
                    MouseArea {
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: overview.hoveredLane >= 0 ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onPositionChanged: mouse => overview.hoveredLane = overview.laneAt(mouse.x, mouse.y)
                        onExited: overview.hoveredLane = -1
                        onClicked: mouse => {
                            const index = overview.laneAt(mouse.x, mouse.y)
                            if (index >= 0)
                                panel.selectPad(panel.lanes[index].pad)
                        }
                    }
                    Column {
                        anchors.centerIn: parent
                        visible: !panel.lanes.length || overview.focusedLane !== null
                        spacing: 4
                        Readout {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: overview.focusedLane ? panel.rotationState.names[overview.focusedLane.pad]
                                                       : qsTr("Play a pad")
                            font.pixelSize: 17
                            font.bold: true
                        }
                        Readout {
                            anchors.horizontalCenter: parent.horizontalCenter
                            color: panel.cyan
                            text: {
                                const lane = overview.focusedLane
                                if (!lane)
                                    return qsTr("Space loops the last 4 bars")
                                const recent = lane.recentHits?.length ?? 0
                                if (recent > 0)
                                    return qsTr("%1 recent").arg(recent)
                                return lane.hits.length === 1 ? qsTr("1 hit") : qsTr("%1 hits").arg(lane.hits.length)
                            }
                            font.pixelSize: 11
                        }
                    }
                }

                Readout {
                    visible: panel.rotationState.preview || (!panel.master && panel.locked)
                    Layout.fillWidth: true
                    text: panel.rotationState.preview ? qsTr("Playback only · unsupported take")
                                                     : qsTr("Held 808 · playback only")
                    font.pixelSize: 11
                }
                RowLayout {
                    visible: !panel.master && !panel.locked
                    enabled: !panel.taking && !panel.layering
                    Layout.fillWidth: true
                    spacing: 6
                    Readout { text: "Grid"; Layout.preferredWidth: 88 }
                    Selector {
                        Layout.fillWidth: true
                        model: ["Custom", "1/4", "1/8", "1/16", "1/32"]
                        currentIndex: panel.divisions.indexOf(panel.division)
                        Accessible.name: qsTr("Grid division")
                        onActivated: index => {
                            panel.edit("grid", panel.divisions[index], 0)
                            currentIndex = Qt.binding(() => panel.divisions.indexOf(panel.division))
                        }
                    }
                    Key {
                        text: "Triplet"
                        Layout.fillWidth: true
                        Layout.preferredWidth: 70
                        enabled: panel.division !== 0
                        lit: Boolean(panel.rotationState.triplet)
                        onClicked: panel.edit("triplet", 0, 0)
                    }
                }
                Stepper {
                    visible: !panel.master && !panel.locked
                    enabled: !panel.taking && !panel.layering
                    Layout.fillWidth: true
                    title: "Count"
                    display: String(panel.steps)
                    canDecrease: panel.steps > 1
                    canIncrease: panel.steps < 96
                    onDecrease: panel.edit("count", panel.steps - 1, 0)
                    onIncrease: panel.edit("count", panel.steps + 1, 0)
                }
                RowLayout {
                    visible: !panel.master && !panel.locked
                    enabled: !panel.taking && !panel.layering
                    Layout.fillWidth: true
                    spacing: 6
                    Readout { text: "Quantise"; Layout.preferredWidth: 88 }
                    Key {
                        Layout.fillWidth: true
                        text: "On"
                        lit: Boolean(panel.rotationState.quantise)
                        onClicked: if (!lit) panel.edit("quantise", 0, 0)
                    }
                    Key {
                        Layout.fillWidth: true
                        text: "Off"
                        lit: !panel.rotationState.quantise
                        onClicked: if (!lit) panel.edit("quantise", 0, 0)
                    }
                }
                PercentRow {
                    visible: !panel.master && !panel.locked
                    enabled: !panel.taking && !panel.layering && panel.steps > 1
                    Layout.fillWidth: true
                    title: "Swing"
                    setting: panel.swing
                    onEdited: newValue => panel.edit("swing", newValue, 0)
                }
                Stepper {
                    visible: !panel.master && !panel.locked
                    enabled: !panel.taking && !panel.layering
                    Layout.fillWidth: true
                    title: "Length"
                    display: panel.beats === 1 ? qsTr("1 beat") : qsTr("%1 beats").arg(panel.beats)
                    canDecrease: panel.beats > 1
                    canIncrease: panel.beats < 256
                    onDecrease: panel.edit("length", panel.beats - 1, 0)
                    onIncrease: panel.edit("length", panel.beats + 1, 0)
                }
                Stepper {
                    visible: !panel.master && !panel.locked
                    enabled: !panel.taking && !panel.layering
                    Layout.fillWidth: true
                    title: panel.selectedBar < 0 ? qsTr("Rotate") : qsTr("Rotate all")
                    display: String(panel.rotationState.rotate ?? 0)
                    less: "◀"
                    more: "▶"
                    onDecrease: panel.edit("rotate", -1, 0)
                    onIncrease: panel.edit("rotate", 1, 0)
                }
                PercentRow {
                    visible: !panel.master && !panel.locked
                    enabled: !panel.taking && !panel.layering
                    Layout.fillWidth: true
                    title: "Level"
                    setting: panel.rotationState.level ?? 100
                    onEdited: newValue => panel.edit("level", newValue, 0)
                }
                RowLayout {
                    visible: !panel.master && !panel.locked
                    enabled: !panel.taking && !panel.layering
                    Layout.fillWidth: true
                    spacing: 4
                    Key {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 46
                        text: "Mute"
                        lit: Boolean(panel.rotationState.mute)
                        onClicked: panel.edit("mute", 0, 0)
                    }
                    Key {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 46
                        text: "Solo"
                        ink: panel.green
                        lit: Boolean(panel.rotationState.solo)
                        onClicked: panel.edit("solo", 0, 0)
                    }
                    Key {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 46
                        text: "Fill"
                        ToolTip.visible: hovered && panel.selectedBar >= 0
                        ToolTip.text: qsTr("Fill all bars of this drum")
                        onClicked: panel.edit("fill", 0, 0)
                    }
                    Key {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 62
                        text: "Mutate"
                        ToolTip.visible: hovered && panel.selectedBar >= 0
                        ToolTip.text: qsTr("Mutate all bars of this drum")
                        enabled: panel.hits.length > 0
                        onClicked: panel.edit("mutate", 0, 0)
                    }
                    Key {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 50
                        text: "Clear"
                        ToolTip.visible: hovered && panel.selectedBar >= 0
                        ToolTip.text: qsTr("Clear all bars of this drum")
                        enabled: panel.hits.length > 0
                        onClicked: panel.edit("clear", 0, 0)
                    }
                }
                Readout {
                    visible: !panel.master && !panel.locked && panel.selectedBar >= 0
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: qsTr("Fill, Mutate and Clear affect all bars")
                    font.pixelSize: 11
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    Key {
                        visible: !panel.master && !panel.locked && panel.selectedBar >= 0 && panel.barCount > 1
                        Layout.fillWidth: true
                        Layout.preferredWidth: 114
                        text: qsTr("Copy to all")
                        enabled: !panel.taking && !panel.layering && panel.windowHits.length > 0 &&
                            panel.beats % 4 === 0 && panel.steps % panel.barCount === 0 &&
                            (!panel.swing || (panel.steps / panel.barCount) % 2 === 0)
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Replace every bar of this drum with a copy of bar %1").arg(panel.selectedBar + 1)
                        onClicked: panel.edit("copyBar", panel.selectedBar, 0)
                    }
                    Key {
                        visible: panel.taking && panel.rotationState.ownTake
                        text: qsTr("Cancel take")
                        onClicked: panel.edit("cancel", 0, 0)
                    }
                    Key {
                        Layout.fillWidth: true
                        text: "Undo"
                        enabled: panel.rotationState.canUndo ?? true
                        onClicked: panel.edit("undo", 0, 0)
                    }
                    Key {
                        Layout.fillWidth: true
                        text: "Redo"
                        enabled: panel.rotationState.canRedo ?? true
                        onClicked: panel.edit("redo", 0, 0)
                    }
                }
                Readout {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    visible: !panel.master && !panel.locked && !panel.taking && !panel.layering
                    text: qsTr("Space loops · F10 overdubs") + "\n" + qsTr("Click for hit → ghost → erase") + "\n" + qsTr("Drag to move · Shift-drag to nudge")
                    font.pixelSize: 11
                }
            }
        }
    }
}
