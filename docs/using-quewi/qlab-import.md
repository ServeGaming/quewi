# Importing a QLab workspace

Bring a show built in QLab into quewi: **File → Import QLab workspace…**
and pick the `.qlab5` file. It opens as a new, unsaved quewi show; the QLab
file isn't changed. Save it to keep it.

---

## What comes across

- **Cue lists**, in order, with their names.
- **Every cue's** number, name, notes, colour, armed state, pre-wait,
  post-wait and continue mode (auto-continue / auto-follow).
- **Audio cues**: the file, start and end trim, the master level and loop.
  A cue with no name in QLab shows its file name there; it gets that name
  here.
- **Groups**, with their cues inside.
- **Fade cues** (target, duration, level), **Wait**, **Memo**, **Start**,
  **Stop**, **Pause**, **Load**, **Reset**, **Goto** and **Devamp** cues,
  still pointing at the same cues.
- **Network (OSC) cues**: the address and arguments, and the destination
  where QLab saved one. Check the destination before the show.
- **MIDI cues** (notes, program and control changes, MSC, SysEx). Pick the
  MIDI output in each cue's Inspector.
- **Video** and **image** cues (the file, loop and trims) and **text** cues
  (the words, not the styling).

## What doesn't

quewi has no Light, Script, Mic, Camera, Timecode or MIDI File cue. Those
come in as **memo cues** with the same name and timing, and a note saying
what they were (a Script cue keeps its script in the note), so nothing
disappears without a trace.

Within audio cues, output routing, per-channel levels, effects, playing
more than once, slices (loop points) and playback rate aren't imported;
each affected cue has a note saying what was lost. A cue number quewi can't
use (like `A1`) becomes 0, with the original in the cue's notes.

The summary after the import lists all of this.

---

## Finding the audio

QLab saves where each file was on the Mac it was made on, and where it was
relative to the workspace. quewi looks next to the workspace first. If the
show's files aren't there (a different computer, a different folder), the
summary says how many were found: use **Tools → Relink missing files…** and
point it at the folder that holds them.

---

## Notes

- Made for QLab 5 workspaces (`.qlab5`). QLab 4 files may work but haven't
  been tested.
- Levels are read as QLab stores them and converted to dB. Fades with
  "stop target when done" don't stop their target in quewi; the cue's note
  says so.
