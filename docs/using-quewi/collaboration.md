# Collaboration (sharing a show on the network)

During tech, one computer runs the show: it has the speakers and the desk.
Other people in the same building, on the same network, can join it from
their own computers. Everyone sees the same cue lists, and an edit from
anyone appears on everyone's screen straight away.

This is for a room, not the internet. Everyone needs to be on the same
network, usually the same Wi-Fi or the same wired network. It won't work
for someone working from home.

---

## Who does what

- **The host** keeps the only real copy of the show, runs every GO, and
  saves the file.
- **Guests** see the same show and can edit it. Their changes go to the
  host.

---

## Hosting a show

1. Open the show on the computer with the speakers, then choose
   **Tools → Host this show…**
2. Press **Start hosting**. A 6-digit join code appears, along with this
   computer's name, address and port.
3. Choose what guests can do:
   - **Guests can edit** is on by default. Turn it off and guests can
     only look.
   - **Guests can GO** is off by default. When it's on, guests can press
     GO and Panic, and it happens on the host.
   - **A guest's GO fires** chooses which cue a guest's GO plays:
     **their own next cue** (the default: the cue standing by on the
     guest's screen) or **the host's next cue**.
4. Under **Shared with guests**, untick any list guests shouldn't see (see
   [Sharing only some lists](#sharing-only-some-lists)).
5. Close the dialog if you like. Hosting carries on.

The **Collaboration** panel shows who is connected and which cue each
person is on. To stop, press **Stop hosting** in the panel, or use
**Tools → Stop hosting**.

If you open a different show while you're hosting, everyone follows you to
it.

---

## Joining a show

1. Choose **Tools → Join a show…**
2. Type your name. Others see it in the panel.
3. Pick a show from the list of shows hosted on the network. If the host
   isn't in the list, type its address instead: a name or an IP address,
   optionally with a port (for example `FOH-PC` or `192.168.1.20:53560`).
4. Enter the 6-digit code from the host's screen.

Joining replaces the show you have open with the host's. If your open show
has unsaved changes, quewi asks you to save it first.

---

## Each computer's name

Every computer has a generated two-word name, like **Lively Yak**, and a
coloured dot. The name sits in the bottom-right corner of the window. The
same name and colour appear in the Collaboration panel and in Edit History,
so you can tell who made each change.

Click the name in the corner to host, join, or rename this computer
(**Rename this computer…**). The name you type when you join a show becomes
this computer's name.

---

## Who plays what (sharing outputs)

On a shared show, the host decides which computer plays each kind of cue. In
**Tools → Host this show…**, choose the computer for each role:

- **Sound**: audio cues, and the soundtrack of a video cue.
- **Video**: picture cues: video, image and text cues.
- **Lighting & control**: OSC, MIDI, MSC and light cues.

By default, everything plays on the host. A cue plays on the computer that has
its role, through that computer's own outputs. GO stays on the host.

Fades, stops, pauses and other cues aimed at a cue happen where that cue
plays. Panic, Fade All and Pause on the host reach every computer with a role.
If the computer for a role isn't connected, the host plays it and says so.
DCA (mix) cues still run on the host.

The choice is saved in the show file. For example, one laptop on the sound
system can play the tracks while another on the projector plays the video,
both from the same show.

### Choosing where one cue plays

A single cue can play somewhere other than its role. Right-click one or more
cues in the cue list and choose **Plays on**, or use the **Plays on** row in
the Inspector of a sound or video cue:

- **Default (by role)**: where the cue's role says (the normal setting).
- **This computer (the host)**: always on the host.
- A computer by name: always on that computer.

To see the choice for every cue, turn on the **Plays on** column
(**Preferences → Cue List → Visible columns**). The choice is saved with the
cue, and Undo undoes it.

If the chosen computer isn't connected when the cue fires, the cue plays by
its role instead (or on the host), and the host says so in the status line.
Fades and stops aimed at the cue follow it to wherever it plays.

---

## Sharing only some lists

By default, guests see every cue list, soundboard, mix (DCA) list and matrix
list in the show. To keep one to the host, untick it under **Shared with
guests** in **Tools → Host this show…**, or in the Collaboration panel while
you're hosting.

- An unshared list disappears from every guest at once. It comes back,
  up to date, when you tick it again.
- Guests can't see, edit or GO cues in an unshared list, and the host doesn't
  send them its audio files.
- New lists are shared. Which lists are shared is saved in the show.
- If you untick everything, guests see one empty list called *Nothing
  shared*.

The soundboard grid layout and the mix channels themselves are still shared
even when those lists are unticked.

---

## Edit History

**View → Edit History** opens a panel listing every change, with who made it,
what changed and when. The newest change is at the top. Filter by person, or
search for a word. Double-click a line to jump to its cue.

On your own, the panel lists your edits. In a shared show, it lists everyone's.
It covers the current session only. It isn't saved in the show.

---

## While you're joined

- Edit as normal. Your changes go to the host and to everyone else.
- **Undo:** the host's Undo can undo your edits, one step per change. Your
  own Undo covers your edits. If someone else changes the cue order, your
  undo history starts again.
- If two people change the same thing, the last change wins. Talk to each
  other before you both touch the same cue.
- The panel shows what's standing by and what's playing on the host. Cues
  that are playing on the host are tinted in the cue list.
- **GO** on a guest is sent to the host if the host allows guests to GO.
  Otherwise you'll see *Only the host can GO*. GO plays the cue standing by
  on **your** screen (select any cue to stand it by), and your playhead moves
  on to the next one. The host's playhead stays where it is. A list's own GO
  button works the same way for that list. If the host chose **the host's
  next cue**, your GO plays the host's standby cue instead. Panic always
  stops everything.
- **Save** on a guest saves the show on the host. If the show has never
  been saved, the host has to save it first.
- **Save As** on a guest saves a copy on your own computer.

### Read-only guests

If the host is in [Show Mode](show-mode.md), or has **Guests can edit**
turned off, every guest becomes read-only. A banner in the panel says so,
and editing is locked. Any change you made at that moment is discarded, and
your copy is put back in step with the host.

### Audio files

You don't need the show's audio files on your computer. A guest fetches each
audio file the show uses from the host, and only the files that cues in the
show use. That means waveforms and listening work on your own computer.

If the same file already exists at the same path on your computer, quewi
uses that copy instead.

---

## Leaving

Choose **Tools → Leave the session**, or **Leave** in the panel. What's on
your screen becomes a copy that isn't saved anywhere. Save it if you want to
keep it.

Closing quewi while you're joined just leaves the session. If the host stops
hosting or the network drops, you're told, and you keep your copy of the
show.

---

## Security

You need the code to join. After 5 wrong codes from one computer, that
computer is ignored for a minute.

Only these things go over the network: edits to the show, GO and Panic (when
the host allows them), Save, and the show's own audio files.

---

## Network and firewalls

- The host listens on **TCP port 53560**, or the next free port above it.
- Hosts announce themselves on **UDP port 53561**, so guests can find them
  in the list.
- **Windows:** the first time you host, Windows Firewall may ask whether to
  allow quewi. Allow it on private networks.
- **macOS:** macOS asks for permission to find devices on the local network.
  Allow it.
- Some venue networks block announcements. If the host doesn't appear in the
  list, type its address when you join.

---

## Troubleshooting

- **"Wrong code":** check the six digits on the host's screen and try again.
- **Can't see the host:** are both computers on the same network or Wi-Fi?
  If the list is still empty, type the address shown in the host's dialog.
- **Version mismatch:** both computers need the same version of quewi.
