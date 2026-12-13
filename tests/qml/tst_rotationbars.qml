import QtQuick
import QtTest
import "../../src"

Item {
    width: 380
    height: 840

    RotationPanel {
        id: panel
        anchors.fill: parent
    }

    SignalSpy {
        id: edits
        target: panel
        signalName: "edit"
    }

    TestCase {
        name: "RotationBars"
        when: windowShown

        function init() {
            panel.master = true
            panel.rotationState = {
                name: "Kick", pad: 0, length: 8, steps: 32, division: 16,
                hits: [
                    { index: 0, step: 0, phase: 0, ghost: false },
                    { index: 1, step: 16, phase: 0.5, ghost: false }
                ],
                lanes: []
            }
            panel.showBar(-1)
            edits.clear()
        }

        function barButton(bar) {
            const button = findChild(panel, "rotationBar" + bar)
            verify(button !== null)
            return button
        }

        function dialPoint(dial, step) {
            return dial.position(panel.viewPhase(panel.stepPhase(step)), dial.radius)
        }

        function test_navigation() {
            const dial = findChild(panel, "rotationDial")
            verify(!dial.visible)
            panel.selectPad(0)
            tryCompare(dial, "visible", true)
            compare(panel.selectedBar, -1)
            compare(panel.windowHits.length, 2)

            verify(waitForRendering(barButton(1)))
            mouseClick(barButton(1))
            compare(panel.selectedBar, 1)
            compare(panel.windowHits.length, 1)
            compare(panel.windowHits[0].index, 1)
            compare(panel.viewPhase(panel.windowHits[0].phase), 0)
            compare(panel.nearestStep(0.99), 31)

            mouseClick(barButton(-1))
            compare(panel.selectedBar, -1)
            compare(panel.windowHits.length, 2)
            compare(panel.nearestStep(0.99), 0)

            edits.clear()
            const sector = dial.position(0.75, dial.radius * 0.7)
            mouseClick(dial, sector.x, sector.y)
            compare(panel.selectedBar, 1)
            compare(edits.count, 0)
        }

        function test_shorteningLaneResetsInvalidBar() {
            panel.selectPad(0)
            verify(waitForRendering(barButton(1)))
            mouseClick(barButton(1))
            compare(panel.selectedBar, 1)

            panel.rotationState = { pad: 0, length: 4, steps: 16 }
            compare(panel.barCount, 1)
            compare(panel.selectedBar, -1)
        }

        function test_localDialEditsUseFullLaneIndices() {
            panel.selectPad(0)
            const dial = findChild(panel, "rotationDial")
            tryCompare(dial, "visible", true)
            verify(waitForRendering(barButton(1)))
            mouseClick(barButton(1))
            compare(panel.selectedBar, 1)
            edits.clear()

            const hit = dialPoint(dial, 16)
            const target = dialPoint(dial, 24)
            mouseClick(dial, target.x, target.y)
            compare(edits.count, 1)
            compare(Array.from(edits.signalArguments[0]), ["cycle", 24, 0])

            mousePress(dial, hit.x, hit.y)
            mouseMove(dial, target.x, target.y)
            mouseRelease(dial, target.x, target.y)
            compare(edits.count, 2)
            compare(Array.from(edits.signalArguments[1]), ["move", 1, 24])

            mousePress(dial, hit.x, hit.y, Qt.LeftButton, Qt.ShiftModifier)
            mouseMove(dial, hit.x + 30, hit.y)
            mouseRelease(dial, hit.x + 30, hit.y, Qt.LeftButton, Qt.ShiftModifier)
            compare(edits.count, 3)
            const nudge = edits.signalArguments[2]
            compare(nudge[0], "nudge")
            compare(nudge[1], 1)
            fuzzyCompare(nudge[2], 0.025, 0.001)
        }
    }
}
