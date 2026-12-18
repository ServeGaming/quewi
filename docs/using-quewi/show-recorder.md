# Recording the show

**Tools → Record Show…** records a whole performance from your mixing console,
every channel at once, into **one file**. It's stamped with timecode and
metadata, and has a marker at every GO. You don't need a separate DAW, and
there's nothing to render afterwards.

## What you need

Any console that sends its channels to the computer over USB or Dante works:
Allen & Heath SQ / Qu / CQ / dLive / Avantis, Yamaha DM7 / DM3 / TF / CL / QL,
Behringer X32 / Wing, Midas M32 / HD96, or any multichannel interface.

- **Mac:** the console appears as an audio input (check **Audio MIDI Setup**;
  some consoles need their maker's USB driver). The first time you record,
  macOS asks for microphone access. Say **Allow**, or the recording is silent.
- **Windows:** quewi sees the channels Windows itself shows. Most consoles
  need ASIO to show more than 2, which quewi doesn't support yet.
- **On the console:** send each channel to the USB (or Dante) output with the
  same number, e.g. as a pre-fader direct out, so the recording isn't moved by
  your mix.

### Yamaha DM7 on a Mac

1. Connect the DM7's **USB to host** port to the Mac.
2. In **Audio MIDI Setup**, check the DM7 shows up and runs at the desk's
   rate (usually 48 kHz). If it doesn't show up, install the Yamaha Steinberg
   USB Driver.
3. On the DM7, patch each channel's direct out to the USB output with the
   same number.

## Setting up

1. **Input:** pick the console. quewi suggests the device with the most
   channels. Then choose the sample rate and **24-bit** (standard) or
   **32-bit float**.
2. **Save to:** press **Choose…** and pick a folder on your external SSD. The
   window shows free space and roughly how long you can record. If the drive
   is unplugged it says so, and it notices when you plug it back in.
3. **Channels:** press a channel number to arm it, and type a name ("Lead
   Vox", "Kick"). quewi fills in names from your **quewi Mix** channel list.
   The meters move as soon as the window is open, so you can check every
   input before the show.
4. **Timecode:**
   - **Time of day** (default): the clock time.
   - **Free run** from a start you type (e.g. `01:00:00:00`).
   - **LTC** read from one of the console's inputs.
   - **MTC** from a MIDI port.

   Every common frame rate is available, including 29.97 and 59.94
   drop-frame. If LTC or MTC isn't arriving when you press Record, quewi
   falls back to time of day and adds a marker saying so.
5. **Details:** show, venue, performance, engineer, console, notes. These go
   into the file's metadata.

### Names from the desk

If a Yamaha DM7 or an X32/M32 is connected in **quewi Mix**, the recorder
reads its channel names when the window opens, or when the console connects.
This only fills channels that have no name yet, or still read "Ch 7". Names
you typed are kept.

- **Names from desk** reads the names again and replaces the typed ones.
- **Input 1 is desk channel** is for when the console's USB or Dante outputs
  don't start at its channel 1. Example: if desk channels 17–48 arrive on
  inputs 1–32, set it to 17.
- If someone renames a channel on the desk, a name that came from the desk
  changes to match.

The button is greyed out when no console is connected. The DM7 keeps short
channel names, so long names may be cut off on the desk itself.

Press **Record** (it turns red). **● REC** and the running time show in
quewi's status bar while it records. The window can be closed: only **Stop**
ends the recording.

## Markers

While recording, a marker is added automatically for every:

- **GO** (cue number, name and list, e.g. "Q 23 · Defying Gravity");
- **Panic** and **Fade All**;
- dropout (if the computer ever falls behind, the gap is filled with silence
  so the file stays in time with the timecode).

Press **Marker** (or **Ctrl+M** / **⌘M**) to add your own. Type a name first
if you like ("Mic 4 crackle").

## What you get

The files go in your folder, named like `Into the Woods 2026-12-18 Fri eve T1.wav`.
The take number goes up by itself, so nothing is ever overwritten.

| File | What it is |
|---|---|
| `.wav` | Every channel in one Broadcast WAV (RF64 past 4 GB). Opens in Reaper, Pro Tools, Logic, Audition and other DAWs, with track names, timecode and markers. |
| `.quewirec` | quewi's record of the take: all the settings, metadata, markers, dropouts and timecode. |
| `.csv` | The markers as a spreadsheet. |
| `.txt` | A readable cue log, e.g. `19:32:04:12  Q 23  Defying Gravity`. |

Recordings are **not** saved inside your `.quewi` show file. A two-hour, 32-channel
take is around 35 GB.

## If something goes wrong

- **No meters move ("No signal on any channel"):** if every channel stays
  silent for a few seconds, the window says so. Check that the console is
  sending to its USB or Dante outputs (its output patch). On a Mac, check that
  quewi is allowed under **System Settings > Privacy & Security >
  Microphone**. The warning goes away as soon as any channel has signal. A few
  silent channels is normal and doesn't trigger it.

- **quewi quits, the computer sleeps, or a cable is pulled:** the file is kept
  playable while it records (its header is updated every couple of seconds).
  Next time quewi opens, it repairs any unfinished take in your folder and
  tells you.
- **The drive gets full:** quewi warns you when about 15 minutes are left,
  then stops cleanly with 1 GB still free.
- **Closing quewi while recording:** quewi asks first, then finishes the file
  properly.

## Remote control (OSC)

| Address | Does |
|---|---|
| `/quewi/record/start` | Record, with the settings last used in the window |
| `/quewi/record/stop` | Stop |
| `/quewi/record/marker [name]` | Add a marker |
| `/quewi/query/record` | Replies `/quewi/reply/record` with the state as JSON |

## Coming next

- **Manage a recording in quewi:** a fader, mute and solo per stem, jumping to
  any cue's marker, and exporting a stereo mix or separate stems in one click.
- **Virtual soundcheck:** playing the stems back out to the console.
