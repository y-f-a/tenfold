# Drum Rotations preview

This experiment runs inside Tenfold. Build the `rotations` branch with the usual [Windows instructions](windows.md) or `bin/build` on Linux. Use a copy of a song while trying the preview.

## Try a beat

1. Open **1 Drums**, choose **House** and leave the tutorial. Select **Drum Rotations** above Transport. Use the mouse with Tenfold's trackpad capture released.
2. **Master** opens with a continuously moving hand. Switch on **Metronome** to hear the beat. Newly created patterns cover four bars of four beats each. The hand takes one turn per pattern.
3. Play the pads or use Z for kick, X for snare and V for hats. **Trackpad** takes direct control of a supported touchpad. Esc releases it.
4. Purple spikes show the last four bars of ordinary drum hits. Press **Space** or **Loop It (Space)** to keep them playing. Jam over that loop and press Space again to add the new hits. An immediate second press adds nothing.
5. Click a ring or choose a drum from the menu. In **All**, click the rim to add a hit, click again for a half-strength ghost, then again to erase it. Click inside a numbered sector or choose a bar above the dial to zoom in. Change bar four, then select **All** to check the variation. The playhead keeps moving while you edit.
6. **Overdub** writes directly to the playing loop. End overdubbing before editing or pausing. **Pause** silences the drums while the clock runs. **Play** rejoins the current position. Use **×** to return to Transport, where Record saves the mix.

## Playback and editing

- **Master** shows one ring per active drum. Hover over a ring to identify it. Dim rings are silent. Drums with a different period have their own hands.
- **Mutate** varies one detail on the selected drum. It favours shifting an offbeat, adding a nearby ghost or changing an accent. Use **Undo** to compare.
- **Copy to all** replaces the other bars of this drum with independent copies of the selected bar. It requires a nonempty bar and a grid that repeats evenly across whole bars. Undo reverses the copy.
- **Length** stretches a whole drum lane. Selecting a bar only changes the view. Fill, Clear, Rotate and Mutate apply to the whole selected drum. The native grid allows up to 96 positions per lane. Four bars at 1/16 use 64 positions, or 96 with triplets.

Overdub writes to the combined period. A drum receiving new hits takes that period and its playback timing becomes the new editable pattern. Unchanged drums retain their separate lengths during ordinary layering. Soloed mixes and external clip edits can still flatten the lanes. Save a copy before experimenting.

## Timing and editing

Drag hits around the ring. Shift-drag horizontally for a fine adjustment, which turns off lane quantisation. **Rotate** moves the lane by one grid division. **Clear** empties the selected drum. **Fill** preserves existing hits and fills empty steps.

The grid is a ruler. **Quantise** snaps playback while retaining the original positions in the editor. When several hits snap to one step, only the strongest plays. Turning Quantise off restores the positions available after capture. Tenfold's own capture quantisation may already have tightened a performance.

Swing delays alternate positions between 0 and half a grid division. Pairs can cross beat boundaries on triplets. An odd final step stays straight. Swing works with Quantise off too.

## Limits

- Edits use the existing drum engine and ordinary song clips. Each nonempty lane repeats to a common length of at most 256 beats and 2048 events. The editor rejects changes that exceed either limit.
- Each edited drum clip can include optional `rotations` data. This fork restores independent lengths, grids, timing, ghosts, swing and mix settings when they reproduce the saved clip. Older songs and mismatched data use the combined clip. Saving in a build unaware of this field can discard the extra settings. Keep a separate copy.
- Playback still uses ordinary Tenfold clips. Outside Rotations, Space still uses Tenfold’s phrase detection. Inside Rotations the history window is fixed at 16 beats. A pre-existing clip keeps its own length. F10 toggles continuous overdub. For edits made outside Rotations, only matching editor data is retained.
- New hits use the selected kit. Recorded hits retain their original sounds. The editor supports 16-pad kits. Held 808 gestures are excluded from the purple preview. Use the original Transport to capture those gestures. A held 808 lane opens for playback only. Overdubbing and recording must finish before editing.
- Check a native render with `tenfold screenshot rotations.png --page 1 --rotations`. Run `bin/test DrumsTests` and `bin/test FrameworkTests clipEditsCheckContentAndPreservePlayback` for timing, audio and clip checks. A screenshot cannot verify live latency, Windows device switching or touchpad behaviour.

Run the bar navigation checks from the repository root with `QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software qmltestrunner -input tests/qml`.
