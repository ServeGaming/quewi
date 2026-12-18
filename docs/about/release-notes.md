# Release notes

## Unreleased

### New

- **Show Recorder: names from the desk.** With a Yamaha DM7 or X32/M32
  connected in quewi Mix, the recorder fills its channel names from the
  console's own channel names. It only fills channels you haven't named.
  **Names from desk** reads them again and replaces what's typed. **Input 1 is
  desk channel** handles USB or Dante outputs that don't start at channel 1.
  [Names from the desk →](../using-quewi/show-recorder.md#names-from-the-desk)
- **Show Recorder: "No signal" warning.** If every channel stays silent for a
  few seconds, the window tells you what to check: the desk's USB/Dante output
  patch, and on a Mac, microphone access for quewi. On a Mac where microphone
  access is turned off, Record now says so instead of recording silence.

### Fixed

- **Dropping a show recording made with quewi 1.4.0 onto quewi could crash
  it.** 1.4.0 wrote a slightly wrong header into its recordings, and the media
  decoder quewi used for audio files crashed on it. quewi now reads WAV files
  itself, without the media decoder, so those recordings (and any other WAV)
  load normally. A WAV quewi can't make sense of now says so instead of being
  passed on.

## 1.4.0 (2026-12-18)

### New

- **Record the show.** **Tools → Record Show…** records every channel from
  your console (over USB or Dante) into one Broadcast WAV, saved to any folder
  you choose, such as an external SSD. It has timecode (time of day, free run,
  LTC or MTC), named tracks, full metadata (BWF, iXML, INFO) and a marker at
  every GO, plus a `.quewirec` session file, a marker CSV and a cue log.
  Unfinished takes are repaired automatically.
  [Recording the show →](../using-quewi/show-recorder.md)

- **Hold Fade All to fade out and pause.** Press and hold **Fade All** and the
  music fades out and pauses, lights untouched. Fade All turns into **Fade In**,
  Pause turns into **Resume**, and both blink; press either to fade the music
  back up to where it was. On by default, with a fade-time setting, in
  **Preferences → GO buttons**. Also bindable keys, and OSC
  `/quewi/fadePause` and `/quewi/fadeResume`.
  [Hold Fade All →](../using-quewi/transport.md#hold-fade-all-fade-out-and-pause)

- **Waveforms in the ACTIVE strip.** Click **Waveform** on the ACTIVE strip
  (or **View → Waveforms in Active Strip**) to show each playing track's live
  waveform with a playhead instead of the thin bar. Click anywhere on it to
  jump there. The waveforms shrink as more tracks play at once.
  [The ACTIVE strip →](../using-quewi/transport.md#the-active-strip-bar-or-waveform)
- **A guest's GO plays the guest's own next cue.** On a shared show, GO on a
  guest now fires the cue standing by on the guest's screen, and the guest's
  playhead moves on. The host's playhead stays put. The host can switch back
  to "the host's next cue" in **Tools → Host this show…**.
  [While you're joined →](../using-quewi/collaboration.md#while-youre-joined)
- **Share only some lists.** Untick cue lists, soundboards, mix (DCA) or
  matrix lists under **Shared with guests** to keep them on the host. Guests
  don't see them, can't edit them and don't get their audio files.
  [Sharing only some lists →](../using-quewi/collaboration.md#sharing-only-some-lists)
- **Choose where each cue plays.** Right-click cues → **Plays on** to send a
  cue to a particular computer, or keep it on the host, whatever its role
  says. There's a **Plays on** column too.
  [Choosing where one cue plays →](../using-quewi/collaboration.md#choosing-where-one-cue-plays)
- **A new Inspector design to try.** **View → Inspector Design → New** shows
  the cue number and name large at the top, lines every field up in one
  column and puts the values you look for most in larger type. It has the same
  fields as before. **Classic** is still the default; switch back at any time.
  [Two designs →](../using-quewi/inspector.md#two-designs-classic-and-new)

### Fixed

- **The Inspector no longer runs off the edge of its panel.** On a narrow
  panel (always, on a 1280-pixel-wide screen) the right-hand side of an audio,
  video or group cue was cut off: the gain fader, **Browse…** and the Reset
  buttons couldn't be reached without floating the panel and stretching it.
  Everything now fits the panel at any width. Below about 380 pixels the labels
  move above their fields, and rows of buttons wrap.
- **Long names can't resize the Inspector.** A long cue name, file name, path,
  port name or error message is cut short with "…" (hover to read all of it)
  and never changes the panel's width or the window's minimum size.
- An audio cue's file details stayed red after you had selected a cue whose
  file failed to load.
- **Plays on in the Inspector.** In a shared show, a sound or video cue's
  Inspector has a **Plays on** row, the same choice as right-click → Plays on.
- **A guest no longer gives up on a file.** If saving a file from the host
  failed (the disk was busy, or antivirus held the file for a moment), the
  guest never asked for it again and the cue stayed silent. It now tries again
  after 1, 2, 4 and 8 seconds.

## 1.3.5 (2026-12-03)

### New

- **GO buttons for each cue list.** With two or more cue lists, a GO button
  for each one sits above the transport and fires that list's next cue without
  switching tabs. Each list keeps its own place. Turn the buttons off, or
  choose which transport buttons show, in **Preferences → GO buttons**.
  [GO for each cue list →](../using-quewi/transport.md#go-for-each-cue-list)
- **Shared outputs: who plays what.** In a shared show, the host chooses which
  computer plays sound, video, and lighting & control cues, in
  **Tools → Host this show…**. GO stays on the host.
  [Who plays what →](../using-quewi/collaboration.md#who-plays-what-sharing-outputs)
- **Computer names.** Each computer has a generated two-word name and colour,
  shown in the bottom-right corner of the window and in the Collaboration
  panel. Click the name to rename this computer.
  [Each computer's name →](../using-quewi/collaboration.md#each-computers-name)
- **Edit History.** **View → Edit History** lists every change (who, what and
  when), newest first. Filter by person, search, and double-click to jump to
  the cue. [Edit History →](../using-quewi/collaboration.md#edit-history)

### Changed

- **Object audio is switched off for now.** Its controls are hidden. Cues that
  use it play as normal stereo cues, and their settings stay saved in the show.

### Fixed

- **The Inspector keeps the width you give it.** Selecting a cue no longer
  shrinks it. The soundboard and Matrix List pages, even when hidden, held
  the cue list's side of the window wide, and the NEXT line grew with each
  cue's name; on a laptop screen that squeezed the Inspector on every
  selection. Long names in NEXT now end in "…" (hover for the full name).

## 1.3.4 (2026-12-03)

### New

- **Work on a show together during tech.** One computer hosts the show
  (Tools → Host this show…) and others in the building join it with a
  6-digit code (Tools → Join a show…). Everyone sees the same cue lists and
  every edit appears on everyone's screen straight away; the host keeps the
  only real copy, runs GO and saves. Guests fetch the show's audio files from
  the host. Show Mode on the host makes guests read-only. See
  [Collaboration](../using-quewi/collaboration.md).
- **Import a QLab workspace.** File → Import QLab workspace… turns a `.qlab5`
  into a quewi show: cue lists, numbers, names, notes, waits, continue modes,
  audio files with trims and levels, groups, fades, and the targeting,
  network and MIDI cues. What quewi doesn't have comes in as memo cues with a
  note. See [Importing a QLab workspace](../using-quewi/qlab-import.md).

### Fixed

- **OSC replies now come from quewi's OSC port.** Replies to queries and
  notify pushes used to go out from a second, random port. Remotes that only
  accept answers from the port they talk to (iPad apps on Apple's networking,
  many OSC libraries) could fire GO but never saw anything come back. They now
  come from the listening port (53535 by default). See
  [OSC overview](../osc-control/overview.md).

## 1.3.3 (2026-11-16)

### Fixed

- **GO always plays the track, even if it hasn't finished loading.** Pressing
  GO on a sound whose file hadn't decoded yet (a big file, a slow disk, or a
  GO straight after opening the show) used to show *audio still decoding*,
  play nothing, and move on, so the cue was lost. Now the GO stands: the
  status line says *loading…* and the track starts the moment its first audio
  is in, normally a split second. Panic, Pause and a Stop cue still apply
  while it waits. If a file really won't load within 15 seconds, the status
  line says so.

### New

- **Import a TheatreMix show.** The Mix grid has an **Import TheatreMix
  file…** button: pick a `.tmix` and its cues, DCA assignments, channel names
  and ensembles come in. See [quewi Mix](../using-quewi/mix.md).

### Also fixed

- **A long file name no longer squashes the Inspector.** The cue pickers
  (fade target, link, group) asked to be as wide as the longest cue name,
  which pushed the panel out of shape, worst on a Mac.

### Improved

- **The license key box formats as you type.** Letters become capitals and
  the dashes go in by themselves (`QW-XXXX-XXXX-XXXX-XXXX`). Typing or pasting
  just the 16-character part adds the `QW`; spaces and extra characters are
  dropped, and the look-alikes O, I and L become 0 and 1.

## 1.3.2 (2026-11-15)

Fixes from a full check of vamps, holds and skips.

### New

- `/quewi/workspace/relink <folder>` does **Relink missing files** from a
  remote and replies with what it found.

### Fixed

- **A hold at the end of a vamp** (or inside one) stopped the music on the
  first pass instead of letting the vamp loop, and the pass count ran away.
  A hold at a vamp's end now waits until the vamp is left; one inside a
  vamp stops the first pass once, then the vamp loops as usual.
- **Advance in a skip** (or a vamp leaving "now" / "at the next bar") that
  jumped over a hold stopped at the hold. It now goes past it.
- **Clicks at loop points**: a vamp at the very top of a song (or at its
  trim-in) looped with a hard splice; and Advance pressed in the last few
  milliseconds of a pass could click. Advance pressed within 3 ms of the
  loop point now counts from the top of the next pass.
- **A vamp in the last seconds of a song with a Fade Out** faded on every
  pass and jumped back up at the loop. The fade-out now waits until nothing
  is left to wait for.
- **A vamp reaching past the trim-out** (or drawn a hair past the end of the
  file) ended the song. It loops at the end instead.
- **A vamp ending inside a cut section** looped short by the cut's length.
- **Seeking**: seeking while the song was stopped at a hold did nothing;
  holds you had gone back before didn't stop again; an exit still on its
  way survived the seek. A song with Loop on now stops at its holds every
  time round, not only the first.
- **GO on a song that was already vamping** left the first one looping with
  nothing able to Advance it. Advance now reaches each in turn, and edits
  to the song's vamps reach both.
- **Devamp** (and `/quewi/cue/<n>/advance`) aimed at a **video cue** did
  nothing — it now moves the video's soundtrack on — and aimed at a
  **group** it moves on every song in the group.
- The VAMPS lane's right-click menu can turn an event into a **Hold** or a
  **Marker** (it only offered vamp, repeat and skip).
- **Lighting desk link**: with a desk address that doesn't answer at all (a
  wrong IP, a firewall), the link sat at "Connecting…" for half a minute or
  more. It now says it can't reach the desk after 2.5 s and keeps retrying.

## 1.3.1 (2026-11-15)

A rehearsal fix for vamps, and a way to find a show's tracks on another
computer.

### Fixed

- **A vamp deleted while its song was playing kept looping, and Advance
  couldn't release it** (you had to stop the track). Edits to a song's
  vamps, holds and skips now reach the song while it plays: a deleted vamp
  or hold lets go at once and the music plays on from where it is; one you
  move, or add ahead of the playhead, happens where it now is; and Advance
  always acts on what the editor shows. Undo and redo count as edits too.

### New

- **Relink missing files.** Open a show on another computer and its cues
  still point at where the tracks were on the old one. **Tools → Relink
  missing files…** asks for the folder the tracks are in on this computer
  and points every cue with a missing file at the file of the same name
  there (folders inside it are searched too). It's one undo step, and it
  tells you what it couldn't find. When you open a show with missing files,
  the status bar says so. [Pre-flight →](../using-quewi/preflight.md)

## 1.3.0 (2026-10-28)

Vamps, repeats, holds and skips for performance tracks, run with one
Advance button; and quewi now starts with a trial key.

### New

- **Trial keys.** quewi asks for a key the first time it starts. A key works
  on one computer for 14 days from when it's first entered, needs the
  internet only once, and survives updates.
  [Your trial key →](../getting-started/install.md#your-trial-key)

- **Vamps, repeats, holds and skips**, the way performance tracks (Concord /
  Right On Cue's Stage|Tracks) are run. Mark them on a song in its editor
  (the new VAMPS lane, and the Vamps tab): a **vamp** loops until you press
  **Advance**, a **repeat** plays a section N times and goes on, a **hold**
  stops the music until Advance, a **skip** plays through unless you Advance
  inside it, and **markers** label points. A vamp leaves at the end of its
  pass, at the next bar, or straight away — your choice per vamp — and its
  loop point is crossfaded. **ADVANCE** appears beside GO (and in Show Mode)
  while such a song plays; <kbd>→</kbd> does it too. Lighting triggers inside
  a vamp fire on every pass.
  [Vamps →](../using-quewi/vamps.md)
- **Devamp cues work**: Advance for one cue, and they end a whole-cue loop
  after its pass (as in QLab). They used to do nothing.
- **OSC:** `/quewi/advance`, `/quewi/cue/<n>/advance`, and the audio cue
  field `playEvents`.

## 1.2.0 (2026-10-05)

The Matrix List puts sound and lights in one running order, with GO Lights
and GO Both; a command menu with a leader key; a safe key for GO and Delete;
bigger cue list text; and the first real pass at the macOS and Linux builds:
MIDI on Linux, macOS permissions, trackpads and keys.

### New

- **Matrix List: the whole show in one running order.** quewi reads your
  ETC Eos / Ion / Element / Nomad desk's cue list (over the same
  connection Show Mode already uses, read-only) and interleaves it with a
  quewi cue list: one row per moment, sound and video on the left,
  lighting cues with their labels, times, notes and scenes in a Lights
  column. Lighting cues quewi fires sit with the cue that fires them; hits
  inside a song sit under it at their time; the rest follow the desk's
  order, and you can drag any of them onto the quewi cue they go with.
  Standby, what's playing and the desk's live and pending cues are
  highlighted as the show runs. Placements and the desk's cues are saved
  with the show, so it reads right with no desk connected. Add one with
  **List → Matrix List (sound + lights)**.
  [Matrix List →](../using-quewi/matrix-list.md)
- **Line up sound with lights.** Drag a lighting cue onto a sound cue, or
  a sound cue onto a lighting cue, and they share a row. Or right-click
  either one and choose **Line up with…** or **Unlink**. quewi's cue order
  never changes. Cues you've lined up by hand are marked ◆, and
  <kbd>Mod</kbd>+<kbd>Z</kbd> undoes.
- **GO Lights.** The Matrix List's own button fires the desk's next cue in
  its cue list, and is labelled with it ("GO Lights  8.4  Back").
  <kbd>Mod</kbd>+<kbd>Shift</kbd>+<kbd>G</kbd> does the same. It's in Show
  Mode too, under GO, when the Matrix List is up.
- **GO Both.** With a Matrix List on screen, a **GO Both** button beside
  the green GO fires quewi's next cue and the desk's next lighting cue in
  one press. No default shortcut; give it one in Keyboard shortcuts.
  [GO Both →](../using-quewi/matrix-list.md#go-both)
- **Back and Stop for the lights.** Beside GO Lights: **◀ Back** fires the
  desk cue before the one running in the Matrix List's cue list
  (<kbd>Mod</kbd>+<kbd>Shift</kbd>+<kbd>B</kbd>), and **■ Stop** presses
  the desk's Stop key (no default shortcut). Both are in Show Mode too.
- **The Matrix List reads more of the desk.** Follows, hangs, links, loops,
  block and assert show under each lighting cue, and a line joins cues that
  run on from each other. **Details** (all of them, or one row with a
  double-click) shows every time and flag the desk records, plus its
  effects and macros. The desk's **scenes** head their cues and fold away
  with a click.
- **Record lighting triggers from the desk.** In the audio editor, press
  **● Record from desk**, play the song and run the desk as you would in
  the show. Every cue you fire is noted at that moment of the song. When the
  song stops you see what was caught and keep it as triggers (one undo step)
  or throw it away. Nothing is sent to the desk.
  [Recording triggers →](../using-quewi/lighting-triggers.md#recording-triggers-from-the-desk)
- **Show Mode follows the Matrix List.** When it's the page you were on,
  COMING UP shows the merged order, lighting cues included, and STANDBY
  says which lighting cues go with the next GO.
- **OSC:** `/quewi/query/matrix` and `/quewi/query/matrix/current` return
  the merged list as JSON (paged), and `/quewi/notify/matrix/changed` says
  when to ask again.
  [OSC reference →](../osc-control/reference.md#matrix-list)
- **Command menu.** `Ctrl+K` is now a Spotlight-style panel over the main
  window: fuzzy search across every menu action, the cues in the list on
  screen (type a number or a name; `↵` stands the cue by, `Ctrl+↵` opens it
  in its editor), the other cue lists, recent shows, Preferences pages and
  themes, with shortcuts shown beside each result and your recent picks
  first. It also has a **leader key** — tap **`** (backtick) for a key menu
  of one-letter categories (**C** Cue, **L** Lights, **S** Show, **G** Go
  to, …) and drill down by letter, Omarchy-style: **`** **C** **A** is a new
  Audio cue, **`** **L** **D** the Lighting Desk. Hold the leader and press
  the letter to skip a step, and pin anything to a chord with `Ctrl+P`.
  The letters come from the menus' accelerators and stay put between runs.
  GO, Panic, Pause and Fade All are not in the menu, `Space` does nothing
  in it, and in Show Mode only run-safe items appear. The leader is
  rebindable (**Preferences → Command menu**, or Keyboard shortcuts).
  [Command menu →](../using-quewi/command-menu.md)
- **Safe key.** Preferences → Show Mode → Safe key can make GO and Delete
  need a key held down (Shift, Ctrl, Alt or any key, such as a foot switch),
  so a stray Space or Delete does nothing.
  [Safe key →](../using-quewi/shortcuts.md#safe-key)
- **Bigger cue list text.** Ctrl+scroll (or Ctrl+= / Ctrl+-) over the cue
  list zooms its text and rows from 70 % to 300 %; Ctrl+0 resets.
- **Every kind of list from the List menu.** New cue list, Soundboard and
  Mix (DCA) list moved from the tabs' "+" button into the List menu.
- **Show Mode fits more.** Any number of lighting hits fit (runs of beats fold
  into one row, "+N more" for the rest), song names show in full, and the
  layout gives each area the room it needs.

### macOS and Linux

The Mac and Linux builds had been built and shipped but barely run. This
release is the first in-depth pass:

- **Linux: MIDI works.** The AppImage was built without ALSA, so MIDI
  devices never appeared. It's built in now, and a release can't ship
  without it.
- **macOS: permissions.** quewi now asks for the microphone before using it
  (soundboard "Send to mic", live mic routing) and tells macOS it talks to
  devices on your network (lighting desks, consoles, remotes), so macOS 15
  asks once instead of silently blocking it.
- **macOS: open a show from Finder.** Double-clicking a `.quewi` file, or
  dropping one on quewi's Dock icon, opens it (asking to save first, as
  dragging onto the window does).
- **macOS: projector windows stay up** when you click into another app.
- **macOS: keys.** The MacBook's delete key deletes cues. The safe key's
  choices read ⇧ Shift, ⌘ Command, ⌥ Option and ⌃ Control (new), and
  Ctrl+Space, which is Spotlight on a Mac, is no longer offered as the
  command menu's leader there.
- **Trackpads.** Scrolling a list follows your fingers instead of flying
  a hundred rows; zooming the timeline is smooth instead of jumping, and
  sideways swipes and Shift-scroll pan it; ⌘-scroll zoom on the cue list
  stops when your fingers lift, and pinch zooms it.
- **Two quewis on one Mac or Linux machine** no longer share an OSC port
  (and split your remote's messages between them); the second one moves to
  another port and says so.
- **Linux: in-app updates** no longer close quewi without reopening it when
  the AppImage sits in a folder quewi can't write to.
- **Show Mode with a wider font** (as on a Mac): a running song's name takes
  a second line instead of being cut off, and the LIGHTING DESK heading
  keeps its words.
- quewi needs macOS 12 or later (it said 11, but couldn't run there).

### Fixed
- **Scrolling a Matrix List (or any table) moved about sixty rows a
  wheel notch.** Now it moves about three, as in the cue list.
- **The GO Lights button was cut off** at some window sizes. It now keeps
  its size and shortens a long label to fit.
- Reading an Eos desk back: the previous cue's time was read as its name.

## 1.1.0 (2026-10-04)

Songs that cue the lights, a stage manager's Show Mode that shows what the
desk is doing, a real video editor with splicing, video cues that play
their sound, and a soundboard you can talk through.

### New

- **Lighting triggers.** Mark points and ranges on a song and quewi cues
  the lighting desk as the playhead passes them. Set your desk once
  (**Tools → Lighting Desk…**: ETC Eos / Ion / Element / Nomad, grandMA3, or
  grandMA2 over MSC), then pick what each trigger does from a list: GO, GO
  on another cue list, Stop, Back, go to a cue, set or bump a sub or fader,
  fire a macro, type a command line, or fire another cue in the show. No
  OSC knowledge needed. **Custom OSC / MIDI** is there for anything else:
  any OSC message, MIDI note, control change or program change, or MSC
  command. Ranges do one thing on the way in and another on the way out.
  Make them in the audio editor's new **Lighting** tab or straight on the
  timeline's lighting lane (click for a point, drag for a range). **Test**
  sends one now, and **Send while previewing** lets you program the desk
  against the editor's playback. **Tools → Lighting Triggers Armed** is the
  master switch.
  [Lighting triggers →](../using-quewi/lighting-triggers.md)
- **Beat grid.** Give a song its tempo (type it, tap it, or let quewi
  detect it) and the timeline shows the beats, triggers snap to them, and
  **Fill with beats…** puts a trigger on every beat or bar of a section,
  for example bumping a sub in time with the chorus.
  [Beat grid →](../using-quewi/lighting-triggers.md#beat-grid)
- **Edit many triggers at once, and groups.** Ctrl-, Shift- or drag-select
  triggers and change them together. Only the setting you change is
  copied, so twelve bumps can get a new hold time and keep their own subs.
  Drag them as a block, delete, enable or duplicate them (a duplicate lands
  on the next bar). Groups keep a set together: **Fill with beats** groups
  what it adds, **Ctrl+G** groups a selection, and clicking any member in
  the timeline selects the lot. Over OSC, `triggers/group/<name>/…` edits,
  shifts or removes a whole group.
  [Editing several at once →](../using-quewi/lighting-triggers.md#editing-several-at-once)
- **A stage manager screen for Show Mode.** Show Mode now shows what's
  on standby (number, name and its notes in large type), what's coming
  up, what's playing with time remaining, a countdown to the next
  lighting hit, and what the lighting desk is doing, with large GO,
  Pause, Fade All and Panic buttons, a show stopwatch and a clock.
  Preferences can keep the old locked cue list instead.
  [Show Mode →](../using-quewi/show-mode.md#the-stage-manager-screen)
- **Lighting panel and desk read-back.** View → Lighting panel docks next
  to the cue list with the next lighting hits counting down and an armed
  switch. With an ETC Eos, Ion, Element or Nomad, quewi also reads the
  desk's running and next cue back over its OSC TCP port and shows them
  there and in Show Mode. It only reads; it never changes the desk.
  [Lighting panel →](../using-quewi/lighting-triggers.md#the-lighting-panel)
- **Video editor.** Double-click a video cue to open it in an editor laid
  out like Premiere Pro or DaVinci Resolve: a viewer with transport
  controls, an Inspector with the clip, video, audio and lighting
  settings, and a timeline with a picture track (V1) over the soundtrack
  (A1). Set In and Out points (drag them, or press **I** / **O** at the
  playhead) and drag fade handles for the picture and the sound. Space
  plays, the arrow keys step a frame, and every change is undoable. A
  trimmed video now starts and stops its picture at the trim too, not just
  its sound.
  [Video editor →](../cue-types/video.md#the-video-editor-new-in-110)
- **Splicing.** Cut sections out of the middle of a video: drag across
  the timeline and press **Delete**, or split it with the **Razor** tool
  (**B**) and delete a piece. **Keep only this** trims to a selection, and
  right-clicking a cut restores it. Picture, sound and lighting triggers
  all skip the cut, and the sound joins without a click. The file itself
  is never changed.
  [Splicing →](../cue-types/video.md#splicing-cutting-sections-out)
- **Video cues play their sound.** A video cue's soundtrack now goes
  through quewi's audio engine, with level, pan, fades, output and the
  full audio editor (**Edit sound…**). New video cues play their sound;
  shows saved before 1.1.0 open with it off, so they play exactly as
  before until you turn it on.
  [Video cues →](../cue-types/video.md#the-videos-sound-new-in-110)
- **Convert video ↔ audio cues.** **Convert to audio cue** keeps just the
  sound; **Convert back to video cue** restores the screen, position, size
  and opacity. The cue keeps its number and identity, so Fade, Start and
  Stop cues still find it, and sound edits and lighting triggers carry
  over. Also under **Cue → Convert Video ↔ Audio**. Undoable.
- **Send soundboard sounds to your mic.** Pads can play into a virtual
  cable (such as VB-Audio CABLE) that Discord, OBS or a game uses as its
  microphone, with your real voice mixed in.
  [Soundboard →](../using-quewi/soundboard.md#sending-sounds-to-your-mic)
- **Fit the Inspector.** Double-click the divider between the cue list and
  the Inspector to size the Inspector to its content.
  [Inspector →](../using-quewi/inspector.md#layout)
- **OSC remote API v5** (for HeliOSC and other remotes): lighting triggers
  (list, add, edit, remove, test, arm, and a `trigger/fired`
  notification), the lighting desk setting, beat grids, cuts, video ↔
  audio conversion, and the soundboard → mic settings.
  [Address reference →](../osc-control/reference.md#lighting-triggers-v5)

### Fixed

- **Space in the editors** plays and pauses wherever the focus is. Before,
  it pressed whichever button you'd last clicked.
- **Theme colours could go wrong at random.** A colour whose name started
  with another's (such as the row hover colour) could get the wrong value
  on some launches, so hover and selection colours were sometimes off.

- **OSC notifications never arrived for default subscribers.** Subscribing
  with the default pattern `/quewi/notify/*` matched none of the
  notification addresses, so remotes that relied on it received nothing.
  A pattern ending in `/*` now covers every level below it.
  [Subscriptions →](../osc-control/reference.md#subscribe-unsubscribe)
- **Setting a cue's file over OSC.** The file now starts decoding straight
  away, so the next GO plays it. Before, the first GO after a remote
  `set/filePath` found it still decoding and played nothing.
- **OSC `level`, `pan`, `seek` and `fx` on video cues** did nothing. They
  now drive the video's soundtrack, and `seek` moves the picture too.
- **OSC `/quewi/workspace/open <path>` lost unsaved changes.** It loaded
  straight over the current show; it now asks Save / Discard / Cancel on the
  quewi machine first, like New and Open….
- **Audio editor crash after removing a track.** Removing the active track
  while stopped left the editor and its effects rack pointing at the
  deleted track, so the next Play could crash. The editor now falls back
  to track 1 and closes any open EQ or compressor window for that track.
- **A second copy of quewi could delete the first one's recovery file.**
  Opening quewi while another copy had unsaved changes offered to "recover"
  that copy's live autosave, and answering No deleted it, leaving the
  running show without crash protection. Each copy now locks its own
  autosave, and recovery only offers ones whose quewi has actually closed
  or crashed.
- The video cue Inspector no longer shows a stray "Text size" label.

---

## 1.0.3 (September 2026)

A fix release for in-app updates.

!!! warning "Install this one by hand"
    The bugs fixed here are in the *old* version's updater, which is what
    runs an update. So from 1.0.2 or earlier, don't use Check for updates
    this time. Download `quewi-1.0.3-win64.msi` from the
    [releases page](https://github.com/ServeGaming/quewi/releases/latest)
    and run it (quewi closed). From 1.0.3 on, in-app updates work.

### Fixed

- **"Install update" just closed quewi.** The updater lost track of the file
  it had downloaded: by the time you clicked Yes, the path it held was
  garbage, so quewi crashed or said the file didn't exist. This was also
  behind the occasional "corrupted-looking path" in the update error.
- **Portable (zip) installs never updated in place.** The step that swaps
  the new files in was being started with a malformed command and silently
  never ran. It now runs, logs each step to `update-helper.log`, and always
  reopens quewi, even if the copy fails.
- The update prompt no longer promises a Windows permission prompt for
  portable installs, which don't need one.

The portable path was run end to end against the real 1.0.2 release:
download, quewi closing itself, files swapped, new version reopening,
clean-up. The installer (MSI) path shares the fixed download-and-close steps;
its install step already worked in the 1.0.0 → 1.0.1 update, once quewi was
closed.

---

## 1.0.2 (September 2026)

Effects presets, four new effects, sound effects straight from YouTube onto
the soundboard, and an updater that finishes the job.

**Updating from 1.0.1:** use **File → Check for updates…**. **If quewi
stays open after you click Yes, close it yourself.** The update then
installs. That's the bug this release fixes, so from 1.0.2 onwards quewi
closes itself.

### New

- **Effects presets.** A **Presets** menu on the audio editor's effects
  rack with 28 ready-made chains: Voice (Telephone, Old radio, Megaphone,
  Walkie-talkie, Voice clarity), Space (Next room, Cathedral, Canyon echo,
  Stadium announcer…), Character (Monster, Giant, Chipmunk, Robot, Ghost,
  Underwater…) and Mix. You can also save your own.
  [Effects rack →](../using-quewi/inspector.md#effects-rack-audio-cues-only)
- **Four new effects:** Distortion, Lo-Fi (bit crusher), Pitch Shift (higher
  or deeper without changing speed) and Tremolo (or auto-pan).
- **Import sound effects onto a pad.** Right-click an empty soundboard pad
  → **Import from URL…**. You get the same search, preview and download as
  the cue list importer, and the sound lands on that pad.
  [Import from URL →](../media-import.md)
- **Trim after importing.** The importer can open the download in the
  audio editor so you can cut one effect out of a long compilation.
- **Update Render.** Once a cue plays a rendered file, re-rendering updates
  that same file, with no save dialog. **Render As…** makes a new one.

### Fixed

- **In-app updates finish by themselves.** After you said Yes, quewi
  didn't close, so the installer sat waiting until you closed quewi
  yourself. quewi also asks about unsaved changes *before* the installer
  starts now, not after.
- **Effect changes in the audio editor are saved.** Changing only
  effects used to be lost when you closed the editor.
- **Effects no longer play twice after a render.** The render already
  contains them, so quewi no longer applies them live on top.
- **Shrinking the soundboard asks first** before removing pads that no
  longer fit (on every layer).
- **Fade All over OSC** (`/quewi/fadeAll`) now cancels pending
  auto-continues, like the button does.

---

## 1.0.1 (September 2026)

The first patch after 1.0. It adds soundboard keybinds and a set of mixing
features, and fixes a long list of bugs found in a front-to-back audit of
the app.

**Updating from 1.0.0:** use **File → Check for updates…**. If the in-app
update doesn't finish, download the installer from the
[releases page](https://github.com/ServeGaming/quewi/releases) and run it.
Your shows and settings are kept either way.

### New

- **Soundboard keybinds.** Give every pad its own key: right-click the pad
  → **Set keybind…**. On Windows, the keys can work **system-wide**, so
  pads fire even while quewi is in the background behind a game, Discord or
  OBS. [Soundboard →](../using-quewi/soundboard.md#keybinds)
- **DCA GO in the transport bar.** Fire the next DCA cue at the console
  from anywhere in quewi. [Transport →](../using-quewi/transport.md#dca-go)
- **Linked cues.** Pair a sound cue with a DCA cue, and one GO fires both,
  from either end. [quewi Mix →](../using-quewi/mix.md#linking-a-sound-cue-to-a-dca-cue)
- **DCA picker.** Double-click a DCA cell to tick who's on it, instead of
  typing names. [quewi Mix →](../using-quewi/mix.md#writing-cues)
- **Tear-off Inspector sections.** Drag a section's title out to float it,
  on another monitor if you like, and close it to dock it back.
  [Inspector →](../using-quewi/inspector.md#tearing-off-a-section)
- **Coffee theme** (View → Theme → Coffee).
- The soundboard's **+ Add layer** button now looks like an add button.

### Fixed: playback

- **Auto-continue waits for post-wait** before firing the next cue, and GO's
  pointer skips past the whole chain, so the next GO doesn't re-fire a
  running cue.
- **Pause is a real pause.** Sound, video and every pending wait freeze in
  place, and pressing Pause again (now labelled **Resume**) picks everything
  up. It used to stop the audio for good and black out the lights.
- **Fade All** fades lights instead of cutting them to black. Fade All and
  Panic (including over OSC) cancel pending pre-waits and auto-continues so
  nothing fires afterwards.
- Group cues, Start/Stop/Goto targets, and cues that trigger themselves are
  all fixed. A self-triggering chain can no longer hang the app.

### Fixed: audio

- **Fade cues hold their level.** They used to ramp down, then snap back to
  where they started.
- A **paused cue now stops** on Stop or Panic.
- **Loops** wrap cleanly to the trim-in point, with no gap, no replaying of
  trimmed audio, and no re-fade on every pass.
- A cue's **Fade Out** setting is now applied (it was stored but ignored),
  and fade-in is measured from trim-in.
- **Far less RAM for long files.** A 3-hour track used to hold about 4 GB of
  memory. It now uses about 45 MB, because long files are decoded to a
  temporary cache on disk and streamed from there. Every file also loads a
  little faster.

### Fixed: quewi Mix

- **A DCA GO only touches the mics in your show.** It used to mute and
  un-assign every channel on the desk, including band, playback returns and
  talkback.
- Clicking the Mix tab or editing a cell no longer resets the DCA playhead
  to cue 1.
- Renaming an ensemble or renumbering a mic carries through to every cue
  that uses it. Before, those mics were muted on GO.
- **X32:** quewi now notices when the console goes away and reconnects by
  itself. Also fixed a race on connect that could skip an assignment.
- **DM7:** full DCA rows are written until quewi knows the desk's state,
  so a fresh connection can't leave stale assignments behind.

### Fixed: everything else

- **Show Mode really locks.** Delete, undo, the new-cue keys and even
  Close Show still worked through their shortcuts mid-show. Now every
  editing action is off, and the mix page and detached lists lock too.
- **Crash recovery keeps your work.** A recovered show used to open marked
  as saved, with its recovery file already deleted, so closing it lost the
  work. It now opens as unsaved and stays protected until you save.
- **Esc in the audio editor** stops the editor's preview. It used to
  trigger a full Panic.
- **Soundboard Stop All** stops only the soundboard. It used to stop the
  cue list and the lights as well.
- **Keyboard shortcuts no longer collide.** Cue-creation keys only work in
  the cue list, so typing on the Soundboard or Mix page no longer creates
  cues. **New MSC cue moved to `Ctrl + Alt + M`** because it clashed with
  the Mix grid shortcut, and neither worked.
- Soundboard, mix and patch edits now mark the show as unsaved, so you're
  asked before closing without saving.
- Shrinking the soundboard now asks before removing pads that no longer fit.
- The audio editor now matches your theme.

---

## 1.0.0 (July 2026)

The first stable release: quewi Mix (DCA mixing for X32/M32 and DM7),
channels and ensembles, a full design pass across every theme, soundboard
layers, OSC control of the whole show, and a crash audit.
