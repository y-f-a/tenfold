# tenfold

![tenfold's eight pages mid-performance: drums, bass, chords, lead, arp, atmosphere, effects and the Song page](docs/screenshot.png)

tenfold turns the trackpad into an electronic music studio you play with all
ten fingers. Every part of a track has its own page and its own instrument,
designed for what that part needs: a pad grid with note-repeat for drums, a
303-style bass with slides and a filter you ride, chords that voice-lead
themselves, an expressive lead with glides, vibrato and harmonies, an
arpeggiator, a bed of pads and choirs, a transitions desk of risers and
drops, and a Song page that turns your loops into a track. Everything
plays in one key and on one clock, and every kick pumps the mix.

All of it is synthesized from scratch, with no samples, at 48 kHz in
128-frame PipeWire callbacks (2.7 ms). The one page that plays recorded
sound is the Sampler, and the record is yours: drop a song on the window
and it is chopped on its own beat and played in the track's time and key.

## Install

On any Linux with PipeWire, x86_64 or arm64:

```bash
curl -fsSL https://maxberggren.github.io/tenfold/install.sh | sh
```

The script picks the way that suits the system, and checks every download
against its checksum:

- **Arch** and its kin (Omarchy, Arch Linux ARM on an Asahi Mac): the
  release's pacman package.
- **NixOS**: the flake in this repository, through `nix profile`. In a
  NixOS configuration, add `packages.${system}.default` from it instead
  (`flake.nix` shows how).
- **Everything else** (Ubuntu 23.04+, Debian 12+, Fedora, openSUSE, Mint,
  Pop!_OS…; on arm64 Ubuntu 24.04+ or Debian 13+): a bundle with its own
  Qt in `~/.local/lib/tenfold`, with a launcher entry. If PipeWire's library or polkit is missing, the system's
  package manager adds it.

`sh -s -- --uninstall` after the same command takes it away again.
[Read the script](site/install.sh) first if you like, or take a package
from [the releases](https://github.com/maxberggren/tenfold/releases).

Reading the trackpad's raw fingers takes root, so the first time tenfold
takes the pad in a run it asks for your password (through polkit) and reads
the pad with a small helper. To skip the password, let the person at the
computer read touchpads (only touchpads, not keyboards) with the udev rule
in `extras/`:

```bash
sudo install -Dm644 extras/70-tenfold.rules /etc/udev/rules.d/70-tenfold.rules
sudo udevadm control --reload-rules && sudo udevadm trigger --subsystem-match=input --action=change
```

### macOS

[Download tenfold-macos.dmg](https://github.com/maxberggren/tenfold/releases/latest/download/tenfold-macos.dmg),
open it and drag tenfold onto Applications. It runs on Apple silicon and
Intel Macs with macOS 12 or later.

- Taking the pad needs no permission: the pointer stops and the trackpad's
  clicks, scrolls and pinches go to the music until Esc gives it back.
- The Mac's own three- and four-finger swipes still switch spaces. Turn them
  off under System Settings › Trackpad › More Gestures while you play, or
  allow tenfold under Privacy & Security › Accessibility and it holds them
  back while the pad is taken.
- The Vocal page asks once for the microphone.
- tenfold's Ctrl shortcuts are ⌘ on the Mac, and the buttons say so.

### Windows 11 (experimental)

See [Building and testing on Windows](docs/windows.md) for the x64 build
and portable ZIP. Playing with the pad needs a Windows Precision Touchpad
that provides raw contacts. Playing hides and holds the pointer, including
for a mouse or TrackPoint. Press Esc to get it back. Windows system
gestures can still fire while you play.

## Playing

**The first start** offers eight styles (house, trap, lo-fi, synthwave,
techno, trance, amapiano, gamelan): a click starts with one, every page
set to its sound and tempo. *Show me how, step by step* (Enter) starts
the tutorial instead; Esc keeps the studio's own sounds.

**Easy to begin with, then everything.** A first start shows only what
playing needs; every key works from the start.

- To begin with: five tabs (Drums, Bass, Chords, Lead, Song, and *+ more*),
  the pad, **LOOP IT**, Undo, Pause and *Your loops*. Pages whose pads hold
  fine-tuning (Bass's rail, Chords' rhythms, Arp's panels) zoom onto the
  part that plays, with *▸ MORE: …* on the pad's edge. NEXT says what to do
  now and does it when clicked: loop, hear all of a part's sounds, add the
  next part (its tab lit), see every instrument, make the track. Chords
  name the plain chords and call the other rows by mood.
- Everything comes out, for good, when the player unfolds a control
  (*More controls* under the pad, *▸ MORE* on it) or makes a first track:
  all eleven tabs, every control on the pad and under it (in plain words:
  PLAY OVER, BRIGHTNESS, HOLD NOTES…), tempo, key, metronome, quantise,
  loop length, record, the guide, the tutorial, and FILE: save, open,
  export and start over in one menu.

A player who already has a song kept from the last quit starts with
everything out.

**LOOP IT**, Undo, Pause and *Your loops*.
  Pages whose pads hold fine-tuning (Bass's rail, Chords' rhythms, Arp's
  panels) zoom onto the part that plays; *▸ IN STUDIO* on the pad's edge
  opens Studio with the page whole, as *More controls* under the pad does.
  NEXT says what to do now, and the tab to try next is lit in its colour.
  Chords name the plain chords and call the other rows by mood.
- **Studio** is everything: all eleven tabs, every control on the pad and
  under it (in plain words: PLAY OVER, BRIGHTNESS, HOLD NOTES…), tempo,
  key, metronome, quantise, loop length, record, the guide, the tutorial,
  and FILE: save, open, export and start over in one menu.

A first start begins at Play; a player who already has a song kept from
the last quit begins at Studio.

**LOOP IT**, Undo and Pause. Pages whose
  pads hold fine-tuning (Bass's rail, Chords' rhythms, Arp's panels) zoom
  onto the part that plays, with a line on the pad's edge saying what
  waits in Studio. NEXT says what to do now, and the tab to try next
  pulses. Chords name the plain chords and call the other rows by mood.
- **Shape** adds each page's second row under the pad (swing, tone,
  glide…), tempo, key, metronome, quantise and loop length.
- **Studio** is everything: all eleven tabs, every control on the pad,
  record, the guide, the tutorial, the meters, and the song's file (save,
  open, export, start over) in one menu.

A first start begins at Play; a player who already has a song kept from
the last quit begins at Studio.

**LOOP IT** is Space as a button, and says what Space would do now: play
something first, loop it, add a layer, or wait for the bar line. The clip
slots end in **+**, where the next loop goes; clicking it with a loop
playing starts a new one beside it.

**Sounds.** The row of sounds under the pad ends in **+N MORE** and **→**
(the next sound, as → is). +N MORE opens the sound browser: every sound
the page has, as tiles with a few words each. A click chooses one and a
bar of it plays in the key; ← → step through them, each heard (Enter
keeps it, Esc goes back to the one before).

Click **Take the trackpad**, the bright button at the top of the panel, to
hand the trackpad to tenfold. Esc gives it back, and with the trackpad not
taken Esc pauses and plays, as Ctrl+P. Then pick a page with its number:

| Key | Page | What the fingers do |
|---|---|---|
| 1 | Drums | 16 pads in fifteen kits, from house and trap to boom bap, jungle, an 80s Linn, a CR-78 and jazz brushes, plus amapiano (a sliding log drum), tabla with tanpura, gamelan (hold R and W for the kotekan), Game Boy chiptune, a djembe ensemble, an orchestral kit (a film score's timpani, taiko, bass drum, snare, cymbals, tubular bells and a held braam, simulated as they are built, in a scoring stage; held, a drum plays a real mallet roll, and a rolled timpani glides with its pedal: see [docs/orchestral.md](docs/orchestral.md)) and two kits on the TR-808's own circuits: dembow (reggaeton's boom-ch-boom-chick, timbales, a güira) and drill (an 808 that slides while it rings, triplet hats, the snare on three off the grid; see [docs/urban-kits.md](docs/urban-kits.md)). Tap to hit, hold to roll (slide up for faster), land several fingers for a groove, click to keep it. A thumb on the bottom strip (or B / N) is note-repeat. |
| 2 | Bass | Notes of the key across the pad; height opens the sound, a second finger slides. The rail has octave, roll, wobble, filter, grit and bend. Sixteen sounds from sub to acid to 808, a Moog-style ladder bass and an upright; past P, → reaches an amapiano log drum, a Balkan tuba, NES chip, a tabla bayan, a didgeridoo, a marimbula (steel tongues on a plywood box, simulated), a flatwound P-Bass and FM, a six-operator FM slap bass (see [docs/fm.md](docs/fm.md)). |
| 3 | Chords | Columns are the key's chords, rows their colour (power, sus, triad, add9, seventh). Hold to play, slide to recolour; the top rail gates them in rhythm. The others follow the chord you play. Fifteen sounds from pad, trance and organ to Rhodes keys, a string machine, dub-techno stabs and funk guitar, plus a musette accordion, kalimba, a gong kebyar gamelan, pedal steel and a sitar. Further along, all simulated: FM EP, a six-operator FM electric piano (see [docs/fm.md](docs/fm.md)); a strummed steel-string dreadnought (ACOUSTIC: real open and barre chord shapes, a capo up the register, down- and upstrokes on the gate's grid, chucks on the backbeat); DRIVE, a high-gain rhythm guitar double-tracked hard left and right (power chords on the 5 row, barre chords on the others, a shorter gate palm-mutes it into chugs; see [docs/drive.md](docs/drive.md)); a Wurlitzer 200A (reeds that bark when pressed hard, its tremolo up the row) and a Hohner Clavinet D6 (tangent-struck strings, the pickup switches up the row, a thump on every release; see [docs/wurlitzer.md](docs/wurlitzer.md) and [docs/clavinet.md](docs/clavinet.md)); and a jazz vibraphone (VIBES: four mallets, the hold its pedal, the twist its motor; see [docs/mallets.md](docs/mallets.md)). |
| 4 | Lead | A two-octave neck: glide, wiggle for vibrato, twist to bend, a second finger for legato, the left column for harmonies. Fifteen sounds from anthem to hoover, a vintage mono synth and a breathy flute, plus a sitar, a steel pan, an Italo sync lead, an erhu and an accordion. Further along, all simulated: a bowed solo violin (pressure is the bow's weight, height its speed; see [docs/violin.md](docs/violin.md)); a blues harp (a ten-hole harmonica, cross harp, its blue notes bent and overblown) and a clarinet (a reed on a cylinder, hollow down low, a twelfth up over the break; see [docs/harmonica.md](docs/harmonica.md) and [docs/clarinet.md](docs/clarinet.md)); an oud (fretless slides, quarter-tone twists, risha tremolo; see [docs/oud.md](docs/oud.md)), a koto (press harder to bend the note up behind its bridge; see [docs/koto.md](docs/koto.md)) and a Marxophone (lead hammers bouncing on steel strings for as long as you hold the key; see [docs/marxophone.md](docs/marxophone.md)). |
| 5 | Arp | Hold notes on the left; the pads on the right set rate, rhythm, range, tone, groove and echo. Click to latch. Fifteen sounds from trance pluck and acid to marimba, harp, Rhodes and organ, plus a steel pan, a sitar, a log drum, a Game Boy pulse and a gamelan gangsa. Further along, all simulated: a fingerpicked steel-string acoustic (thumb on the bass strings, each note ringing on its own string; see [docs/acoustic.md](docs/acoustic.md)); a Wurlitzer 200A (wurli, its switch the tremolo) and a Hohner Clavinet D6 (clav, colour the pickups, its switch the mute slider); pizzicato strings, one violinist or a section; a vibraphone (motor tremolo, the gate as its pedal), a glockenspiel, a celesta and a wind-up music box (see [docs/mallets.md](docs/mallets.md)); a kora (a buzzing calabash harp-lute whose runs ripple between the hands; see [docs/kora.md](docs/kora.md)) and a koto (accents pressed up into the note). |
| 6 | Atmos | Five layers (drone, pad, choir, glass, air), one per finger; click to latch, F freezes, S swells. Ten scenes on Q–P, from dawn and cathedral to neon (synthwave) and dub (dub techno), and five more on Shift Q–T: gamelan, raga (a tanpura), mbira, city pop and khoomei (throat singing); L picks the style hand-laid layers play in: classic, neon, dub, tape (lo-fi) or one of the five new scenes. |
| 7 | FX | Risers that all peak on the next phrase line, impacts, sub drops, sweeps, throws, in fifteen sets from EDM and analog to dub, lo-fi, trap, cinema and ambient, plus amapiano, gamelan, chiptune, phonk and shoegaze. Click to drop now. |
| 8 | Vocal | Your microphone, heard at once in the headphones. Each finger in the middle is your voice again as a harmony in the key (−8ve to +8ve, the note named in each lane; height the throat, your own on the middle line); touch a word on the tape and it plays again; the left edge is a filter, the right freeze and stutter, the top echo, reverb, radio and crush; the bottom edge is for resting a thumb; click for tape stop. Hard tune, prism, choir, vocoder and robot on ← →, then talk box, throat singing, sitar, gamelan and chopped and screwed (B picks each one's option). Space loops your last phrase as audio, cut in the breaths; Shift+Space layers it. |
| Shift 1 | Sampler | Drop a sound file on the window, or paste a link to a song (Ctrl+V): it is laid out in five rows of whole bars, cut where its sounds land (↑ ↓ turn the pages of a long one). Tap a chop and it plays in time, each beat of the song one beat of the track; hold and it repeats. Hold a moment, then slide: the chop's start moves; with a second finger beside the first, its end (a tap that skids changes nothing; Delete puts a chop back). Space makes a loop of what you played, as on every page (pressing the pad down does nothing here). S separates the song into drums, bass, vocals and the rest, and ← → choose which plays. See [The Sampler](#the-sampler). |
| 0 | Arrange | Every part's clips, scenes on the bar, a ten-finger mixer, a tension fader for builds and drops. I writes a whole track from your loops. |
| 9 | Visual | Everything playing, drawn as a raymarched world you fly through: a city whose towers are the parts, a tunnel, gem crystals, a Menger sponge, a gyroid lattice. One finger steers, two roll and scale the world, three travel between worlds, four turn space inside out, five dial endless variations, two hands do it all at once. See [The visualizer](#the-visualizer). |

`?` shows the guide for the page you're on. Letter keys play most pages too.

**New here?** Ctrl+T (or the Tutorial button) clears the studio and walks you from silence to a
finished, recorded track: a beat, chords, a bassline that follows them, a
melody, an arp, an atmosphere, a build and its drop looped for the track,
your own voice with a choir of it and a sung loop (V lends a demo singer if
there's no microphone), then the mix, a song of your own and the whole written track, heard through
to its echo and saved, every feature met when the song needs it. Each step lights
where the fingers go and moves on by itself once you've done it;
Ctrl+Return skips ahead, Ctrl+Shift+Return goes back, Esc leaves.

**Loops.** Play something, then press **Space**. With nothing else playing,
press it where your phrase would start again: that loop sets the tempo. Over
something playing, Space finds the bars you repeated and loops them from the
bar line, leaving out whatever you tried before. F1–F8 launch a page's eight
slots and Backspace stops it. Right after Space, ↑ and ↓ make the loop longer or shorter (1, 2,
4, 8 or 16 bars, ending where it ended); once the arrows rest for three
seconds it stays. On Drums, which have no octave, ↑ and ↓ do it at any
time, like the Loop shorter / Loop longer buttons. With nothing else playing, a loop sets the tempo only when
you played a pattern or pressed Space in its flow; after a wait, the tempo
stays.

**Layers.** Over a page's own playing loop, Space puts what you just played on
top of it, as one loop. Shift+Space makes a new loop in its place instead.
The Vocal page has it the other way round: Space makes a new vocal loop,
Shift+Space layers the singing onto the one playing.
A layer is as long as fits the loop (one, two, four… bars over a longer one,
never longer than it; on Atmos, the whole loop), and lands without stopping
the loop. Each layer plays on its own: its own voice on Bass and Lead, its
own chords on Chords (a different chord steps the other back), its own
pattern on Arp, so layers sound together instead of cutting each other off.

**Speakers and feedback.** The Vocal page plays your voice straight back, so
it wants headphones. On a laptop's own speakers it keeps that monitor muted
and says so (Shift+M: hear it on the speakers anyway); and if it hears the
speakers howl back into the microphone, it mutes the monitor at once and asks
for headphones. Plugging them in brings it back; singing still loops either
way. See [docs/feedback.md](docs/feedback.md).

**The Song page (0).** A song is a row of sections (intro, groove, build,
drop, breakdown, outro) in the band under the lanes. I writes one from your
loops and plays it; Space records one as you play here (clips, mutes, the
moves, the fader), and while a song plays Space punches in, replacing the bars
you play over. P plays it from the top, Enter (or Ctrl+P) pauses. The moves work live on
whatever plays: B builds to the end of the phrase with your FX loop leading
in, Shift+Return drops (everything back on the ONE; the payoff of a build or a
breakdown), N breaks down, X echoes out. Pick a section (← → while stopped,
or tap it in the band) and the lanes show what plays in it: tap a loop to
play it there or take the part out, D doubles the section, Delete removes it,
Shift+O takes each edit back.

**A part's voices on the Song page.** The ▸ at the left of a part's name
opens its voices under its lane: each pad of the drum kits its loops play,
each stem of a sampled song once S has separated it (drums, bass, vocals,
other; until then the song is one voice, MIX), each layer Space
put on another part's loop. Each has an M and an S (mute it, or solo it
among the part's voices; tapping its name mutes, holding it solos) and, for
the drums, the Sampler, bass, chords and lead, a level to drag; the number
beside it puts the voice back as played. One part's voices show at a time,
and the chip is amber while any of them is set. It changes what the loops
play, never what your hands play, and the song file keeps it. Set while
the song is recorded (Space), a voice's mute, solo or level goes into the
song at that moment, like a part's mute, and plays back there.

**Editing loops on the Song page.** Hold a clip (a second finger, or the mouse
button) or right-click it to pick it; right-click opens a menu of what can be
done to it, and the same actions show as buttons under the song while
something is picked. D doubles a loop into a free slot, Shift+← → (or [ ])
move it, Delete clears it. Pick a second loop of the same part (hold or
right-click it too) and M layers it into the first, Shift+M chains it after.
Ctrl+Z takes back each edit. Hold Shift and tap another loop of a part
that is playing, and the two play together from the next bar, layered into
a free slot (both originals stay); Shift+tap a third and it joins them.

**The same keys on every page.** Letters are each page's own (pads, notes,
chords, scenes); the rest means the same everywhere, and every one of them
also has a button in the band under the pad, so the mouse alone can play:

| Key | Does |
|---|---|
| ← → | the sound: kit, preset, scene, FX set |
| ↑ ↓ | octave or register (Drums: the loop longer or shorter, any time; FX: riser length) |
| Shift ← → | the rhythm: swing, gate, arp rate, FX drop style |
| - + | tone: darker, brighter |
| Enter | play and pause everything (as Ctrl+P) |
| Shift Enter | hold or latch (FX and Song: drop; Drums: keep the roll) |
| F10 | overdub (FX and the Song page: drop) |
| § (the key left of 1) | follow the Chords page |
| Delete | let go, or sounds back |
| F1–F8 · Shift F1–F8 · Backspace | launch a slot · clear it · stop |

Older keys ([ ] \ = and each page's letters) still work too. The clip
slots under the pad launch or stop with a click.

**Changed your mind?** Ctrl+Z takes back the newest change to the page's
loops (a loop, a layer, a pass played into one), up to 16 back, and what
was playing before comes back. On the Song page it takes back the newest
change anywhere. Ctrl+Shift+Z brings back what Ctrl+Z took back. Ctrl+N starts over (it asks first, in a dialog): every loop
cleared, the mix set back, nothing left muted.

**Everywhere:** Ctrl+↑/↓ tempo, Ctrl+←/→ key, Ctrl+[ ] mode, Ctrl+M
metronome, Ctrl+G quantise (on to begin with: Space and overdubs tighten hits
to the sixteenths; off, a loop keeps your timing as you played it, laid back
or pushed),
Enter or Ctrl+P pause and play (Esc too, while the trackpad isn't taken;
every loop stops at once; again, the same
loops play on together from a downbeat, and a song on the Song page from
the bar it stopped in), Ctrl+R record to `~/Music/tenfold` (Ctrl+Shift+R, or
Shift+click Record: with the Visual page's picture, as an `.mp4`), Ctrl+Q quit.

**Songs.** Ctrl+S saves the song to a `.tenfold` file to pick up where you
left off: tempo, key and mode, every part's loops (layers too, and the Vocal
page's recorded singing), which ones play, the mix, each page's sounds and settings, and the Song page's song and
scenes. Ctrl+Shift+S saves it under a new name, Ctrl+O opens one (the
buttons beside the pad do the same). Quitting keeps the song in
`~/.local/state/tenfold/last.tenfold`, and the next start offers it back:
Ctrl+Shift+O. Starting over (Ctrl+N, FILE › Start over, or the tutorial over loops)
keeps the song it clears in `before-start-over.tenfold` beside it, and
Ctrl+Shift+O opens whichever of the two is newer. A song saved while paused
opens paused: Ctrl+P plays it. A song file is JSON you can read; `tenfold check song.tenfold`
says whether one opens and what is in it.

**Export.** EXPORT beside the pad (Ctrl+E) writes the song, or the loops
playing, to a folder for Live or any other studio:
- a 24-bit WAV for each part, and optionally for each drum pad, Sampler stem
  or layer;
- the full mix;
- a MIDI file of the drums, bass, chords, lead and arp.

Every file starts on bar 1 and all are the same length, so they line up when
dropped in at 1.1.1. With the master's glue on, the part stems add up to the
mix. The export renders on its own while you play on. Closing the dialog
(or Esc) leaves it running; only Cancel stops it.
[docs/export.md](docs/export.md) says what the files hold and how to bring
them into Live.

| Key | Does |
|---|---|
| Ctrl S · Ctrl Shift S | save the song · save it as |
| Ctrl O | open a song |
| Ctrl Shift O | the song as it was when tenfold last quit |
| Ctrl E | export: stems, voices, the mix and MIDI to a folder |

## The Sampler

Shift+1 is the Sampler (Tab reaches it too, after Vocal). It plays a song you bring: a file dragged onto the window (anything
`ffmpeg` reads; a WAV needs nothing), or a link on the clipboard pasted
with Ctrl+V (anything `yt-dlp` fetches; the download is kept in
`~/.cache/tenfold/sampler`). tenfold finds the song's beat, its bar lines
and its key, and lays it out on the pad: five rows of four bars, each row
starting where a section of the song does as far as that can be heard,
cut on every bar line and every beat a sound lands on (Shift ← → cut it
finer or coarser: half a beat, a beat, two, a bar, two bars, four, eight,
sixteen).

U (or the QUEUE button) makes taps line up instead of playing at once: the
first plays as a tap does, and each one after waits for the chop before it
to end and starts on that moment, so a row of taps plays back to back in
the order tapped. The chops waiting show their place in the line, and the
button counts them. U again goes back to playing at once and drops what
was still waiting.

A chop plays in the track's time: the song's beat grid is followed beat by
beat, so each of its beats lasts exactly one of the studio's, whatever
tempo the song was made at and however a drummer wandered. The stretching
keeps the song's pitch and never repeats, drops or smears a drum: it
splices between hits, and aims one last small splice just before each hit
so the hit itself comes out on the beat. At the song's own tempo nothing is
stretched at all. So:

- **With nothing made yet**, the studio takes the song's tempo and key: it
  plays untouched, and every other page is in tune with it.
- **Into a track already going**, the song is stretched to the tempo
  (halved or doubled first when that is closer) and moved to the key by the
  shortest way; the top edge says what is being done (`93.5 → 124 BPM`,
  `F MIN +2`). The key left of 1 turns the key matching off, `,` and `.`
  tune by hand, T hands the song's tempo and key to the studio after all.

| Key | Does |
|---|---|
| ← → | the stem played: mix, drums, bass, vocals, other (after S) |
| S | separate the stems (once on their way, they come) |
| O | back and forth between the song restored and the original (for a song that didn't go through a lossy codec: restore it as it is played) |
| ↑ ↓ | the page of the song |
| Shift ← → | how it is cut |
| , . · the key left of 1 | tune a semitone · match the studio's key |
| T · B | the studio takes the song's tempo and key · the bar lines a beat later |
| Delete | the chop's own start and end back (Shift: every chop's) |
| Q W E R | the songs loaded (four at most) |

**Stems.** S splits the song into drums, bass, vocals and the rest with
Demucs's Hybrid Transformer model (htdemucs, Meta, MIT licence), computed
by tenfold itself on the CPU (`src/stems.cpp`): no Python, no download, no
graphics card. Its weights come with the packages in a compact form of
tenfold's own, 40 MB where the published file is 84: each layer kept as
finely as the stems need it (`extras/htdemucs-bits.txt`), so they differ
from the published weights' stems by 45 to 56 dB, far less than moving
the song's segments by a tenth of a second changes them, and in a blind
test no one could tell them apart. The repository carries it
(`extras/htdemucs.tfq`); `bin/model --remake` makes it again from the
published file after the bits change. A four-minute song takes about 27 seconds on an
M2 Pro's eight fast cores. The stems are kept beside the download, so a
song separated once has them at once the next time.

**Restoring.** A song that went through a lossy codec (an MP3, a
stream's AAC or Opus) is restored where it is played: Apollo (Kai Li and
Yi Luo, 2024; weights CC BY-SA 4.0), computed by tenfold on the CPU like
the stems (`src/restore.cpp`), draws back the top octave the encoder threw
away and cleans up its smeared, swirling artefacts. A chop is restored the
first time it sounds, in the background at the lowest priority: it plays as
it came that once, and restored from the next time, a second or three
later on an M2 Pro. Only what is played is worked on, half a second of the
song at a time, and each half second is kept beside the download, so a song
played again has its chops restored at once. The network looks 0.55 s
either way along the song, and each part is worked out with that much of
the song around it, so parts restored apart are the song restored whole to
the sample and join without a seam. None of it shows: O goes back and
forth between the song (and its stems) restored and the original, and
starts it for any other song; S separates the stems straight away, and
each stem's chops are restored on demand as they are played. Its weights come with the repository and the packages in
tenfold's compact form like the stem model's: 12.6 MB where the published
file is 66, each layer kept only as finely as the restored sound needs
(`extras/apollo-bits.txt`), which restores eight test clips as close to
their lossless originals as the published weights do, to 0.01 dB.

**Songs.** A song file names the sampled song (its path or link), the grid
its loops were made on and every chop you moved, not its sound: opened on
a computer without the sound it says so, and dropping the song in again
puts it back in its place with its loops.

`TENFOLD_FFMPEG` and `TENFOLD_YTDLP` name the tools when they aren't on the
PATH, `TENFOLD_STEMS_MODEL` and `TENFOLD_RESTORE_MODEL` the models'
weights; `TENFOLD_SAMPLER_CACHE` moves the cache.

## The visualizer

Page 9 turns everything playing into a picture: one hue for the chord at a
low light, and each part's own mark in its page's colour. The kick shoves
the world in and flares its edges with a shockwave, the snare breaks space
into slabs, hats glint and streak down the city's road, the bass lifts the
skyline and swells space, the lead is a ribbon of light at its pitch, arp
notes are orbs that light the walls as you pass, the atmosphere is the fog,
a build whitens and shakes it and a drop flashes into the next world, the
voice is a filament down the middle. With the drums alone it is near black.

| Key | Does |
|---|---|
| A S D F G | the worlds: city, tunnel, crystal, sponge, lattice (← → step, Shift: a little way) |
| ↑ ↓ · [ ] | more or less folded · roll |
| K · W · T · Z · H · + − | kaleidoscope · warp · trails · zoom · colours · speed |
| Space · Backspace | another variation · the world back home |
| P · M · Q · C | autopilot (wanders when left alone; a drop moves it on) · the fingers drawn · quality · CRT glass |
| Shift Return · F10 | the picture in a window of its own · that window full screen (on the other screen, if there is one) |

In the second window F11 or a double-click goes full screen and Esc comes
back. The trackpad keeps playing the page the main window shows, whichever
tenfold window has the focus, and keys typed in the second window go to
that page too: put the picture on a projector, play on pages 1–8, and come
to page 9 when the hands should shape the picture. What they shape stays
when they lift.

Ctrl+Shift+R records the picture with the sound: it is drawn a second time,
offscreen at 1280×720 (`TENFOLD_VIDEO_SIZE=1920x1080` for more), and piped
to `ffmpeg` at 30 frames a second, each frame placed by the WAV's own sample
count so the two cannot drift; at stop the two are muxed into an `.mp4`
beside the `.wav`. Without `ffmpeg` (`TENFOLD_FFMPEG` names one) the window
says so and records the sound alone. The audio thread never waits on any of
it.

Offline, `tenfold visualize` draws a script as `render` plays it, to a video
with its sound or to a still:

```bash
tenfold visualize docs/visual/live-set-visual.tf demo.mp4 --from 98 --to 143.5
tenfold visualize docs/parts/risers/build-and-drop.tf drop.png --at 32.75
```

The shaders are `src/visual/*.frag`, baked into the `.qsb` files beside them
by `bin/shaders` (Qt's `qsb` from qt6-shadertools when it is there, else
`tools/qsbmini`, which bakes OpenGL and Vulkan but not Metal; the macOS
bundle is baked with `qsb`).

## Without a trackpad

Every page can be driven from a script, which is how it is tested:

```bash
tenfold render docs/parts/drums/house_hands.tf out.wav --json
tenfold screenshot shot.png docs/parts/lead/anthem.tf --page 4 --at 10
tenfold bench
tenfold check song.tenfold
tenfold visualize docs/visual/live-set-visual.tf out.mp4 --from 98 --to 120
```

`src/offline.h` documents the script language (`page`, `down`, `move`,
`glide`, `up`, `tap`, `click`, `key`, `tempo`, `drop` for a sound file onto
the Sampler), and `docs/parts/` has demos for every page.

## How it's built

`docs/PARTS.md` describes the studio: one clock, one key, a mixer channel
and eight clip slots per part, and the contract a page implements. Each page
is one file in `src/`.

Everything tenfold needs from the system is in `src/platform.h`: the
trackpad read raw, the sound card, the file dialogs and the clock. The
studio, the pages and the window only see that header. Linux implements it
in `src/linux/` (evdev and a pkexec helper for the pad, PipeWire for sound,
xdg-desktop-portal for dialogs), macOS in `src/macos/` (MultitouchSupport
for the pad, CoreAudio, AppKit's panels), and Windows in `src/windows/`
(Raw Input, WASAPI, WinMM and shell dialogs). `src/contacts.h` turns any
pad's raw contacts into the size and pressure the pages play, learned per
player. The engine tests run offline. The device paths also need a check
on the target hardware.

```bash
bin/build        # qmake6 + make into build/tenfold (TENFOLD_PORTABLE=1: for any CPU)
bin/test         # the dev tier: the critical tests, in seconds
bin/test --full  # every page's tests and the studio's, before a release
bin/install      # package and install, so it shows up in the launcher
```

`bin/test` runs the tests in parallel on every core, the slowest first, and
shows only what failed. Plain `bin/test` is the dev tier, to keep running
while working: the framework, loops, Space and undo, song files, every
page's basic play path and a smoke test for each instrument, the tests each
class names in its `Q_CLASSINFO("dev", ...)`. `bin/test --full` runs every
test, the long renders, the sweeps over every sound and the tests that time
the studio against the clock among them; CI runs it on every push. One suite
or one test runs on its own, every test of it, with QtTest's output:

```bash
bin/test DrumsTests                                     # one suite
bin/test DrumsTests::kicksPlayedAlongArentLayeredTwice  # one test
bin/test -h                                             # more
```

On Linux, building needs Qt 6.8 or newer (base, declarative, wayland),
PipeWire and ALSA development files. The pad helper uses polkit.
Noto Sans Mono is compiled in (`src/fonts`, under the OFL), and the stem
and restore models' weights are installed beside the program
(`extras/LICENSE-htdemucs`, `extras/LICENSE-apollo`).
Two tools are used when they are there and missed politely when not:
`ffmpeg` (video recording; the Sampler reading more than WAV) and `yt-dlp`
(links pasted into the Sampler).

Every push to master builds and tests tenfold for x86_64 and arm64
(`.github/workflows/build.yml`): the pacman package on Arch, the bundle with
Qt's own build on the oldest system it supports (`bin/bundle` makes it),
which is then
installed and run on Ubuntu, Debian, Fedora and openSUSE, the Nix
flake, and on macOS the tests and `tenfold.app` in a disk image
(`bin/bundle-macos` makes it). The Mac app is signed with a Developer ID
and notarized when the repository has the keys; `bin/set-signing-secrets`
hands them to GitHub. A version tag publishes a release with the packages, the bundles and
their checksums:

```bash
git tag v0.2.0 && git push origin v0.2.0
```

The install page and its script live in `site/` and are published to
GitHub Pages by `.github/workflows/site.yml`.
