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
4. Close the dialog if you like. Hosting carries on.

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
  Otherwise you'll see *Only the host can GO*.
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
