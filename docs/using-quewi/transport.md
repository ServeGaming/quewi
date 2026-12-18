# Transport — GO, Panic, Pause, Fade All

The four buttons at the bottom of the window are the only controls
that stay live in [Show Mode](show-mode.md). They're the operator's
hands during a run.

---

## GO

**Action:** fires the next cue in the active list.

**Default key:** <kbd>Space</kbd>.

The transport bar's left side shows what GO will fire next —
cue number, name, type — in large legible text. The GO button on
the right is green when there's a cue queued, blue when the
pointer's past the end of the list.

After firing:

- **DoNotContinue** (default) — pointer moves to the next row,
  but GO has to be pressed again.
- **AutoContinue** — quewi fires the next cue after the
  current cue's `postWait` elapses (immediately if post-wait is 0).
- **AutoFollow** — next cue fires the moment the current cue
  finishes (audio voice ends, fade completes, etc.).

When a cue auto-continues or auto-follows into the next, GO's pointer skips
past the whole chain, so the next GO fires the cue *after* the chain rather
than re-firing something that's already running.

Continue mode is per-cue, edit it in the Inspector or set
defaults in Preferences.

---

## GO for each cue list

When a show has two or more cue lists, a row of GO buttons appears above the
transport: one per list, labelled with its name (for example **GO · Act 2**).
Each button fires that list's next cue without switching tabs.

Each list keeps its own place. Switching tabs no longer jumps back to the top.

To turn the per-list buttons off, or to choose which transport buttons show,
open **Preferences → GO buttons**. You can show or hide GO, DCA GO, GO Both,
Advance, Pause, Fade All and Panic. Hiding a button doesn't disable its
keyboard shortcut, so Space, Esc and the rest still work.

---

## DCA GO

If the show has a [Mix (DCA) list](mix.md), a second, smaller **DCA GO**
button sits left of the main GO. It fires the next DCA cue at the console
from anywhere in the app. It's greyed out, with a tooltip saying why, until a
console is connected. It is deliberately a different colour and size from
the playback GO so the two are never confused.

---

## Pause

**Action:** freezes the show where it is: every playing audio and video
cue, plus every pending pre-wait, post-wait and auto-continue timer. Lights
stay as they are.

**Default key:** <kbd>Mod</kbd>+<kbd>.</kbd>

While paused, the button reads **Resume**. Press it again (or send
`/quewi/resume`) and everything picks up exactly where it stopped, timers
included.

Compare:

| Pause | Fade All | Panic |
|---|---|---|
| Instant freeze, no fade | 2-second fade-out | 50 ms fade-out |
| Resumable | Not resumable | Not resumable |
| For "we're holding for a sec" | For "wrap this section cleanly" | For "something is wrong, STOP" |

Fade All and Panic both cancel pending pre-waits and auto-continues, so
nothing fires after them.

---

## Fade All

**Action:** fade every running cue out over 2 seconds. Audio
fades to silence, video alpha fades to 0, lights fade to black.

**Default key:** <kbd>Mod</kbd>+<kbd>Shift</kbd>+<kbd>.</kbd>

Use this when you need a clean musical ending and Panic would be
abrupt.

### Hold Fade All: fade out and pause

**Press and hold Fade All for half a second** and the music fades out and
then pauses, instead of stopping. A fill creeps across the button while you
hold; let go once it has fired. Lights are left exactly as they are, because
this is for music (use plain Fade All to take lights down too).

While it is fading out and while it is paused, **Fade All reads "Fade In"**
and **Pause reads "Resume"**, and both blink gently (about once a second).
Press **either** one and the music resumes and fades back up to the level
each track had, over the same time. A short click on Fade All still does the
ordinary 2-second Fade All. Pressing Fade In while the fade-out is still
running cancels the pause and brings the music back up from wherever it got to.

Tracks keep their place while paused, and pending pre-waits and
auto-continues freeze just as they do with Pause. Panic and Fade All clear it.

Turn it off, or change the fade time (0.5-10 s, default 2), in
**Preferences → GO buttons → Fade & pause**. It is on by default. Two
shortcuts with no default key, **Fade & Pause** and **Fade In & Resume**, can
be bound in **Tools → Keyboard shortcuts…**; Show Mode's Pause and Fade All
buttons behave the same way. When a show is shared over the network, the
computers playing for the host fade too.

---

## Panic

**Action:** hard stop everything immediately.

- Audio: 50 ms fade-out (just enough to avoid a click), then voices end
- Lighting: blackout — every patched universe drops to zero
- Video: every active video voice stops

**Default key:** <kbd>Esc</kbd>.

Panic is the "something is wrong" button. The fade is 50 ms (not
0) specifically to avoid a click on the speakers — that's the
shortest fade that's smooth.

---

## The ACTIVE strip: bar or waveform

While anything plays, the **ACTIVE** strip above the transport lists each
playing track with its time, level meter and a **Stop** button. Click or drag
along a track's bar to jump to that spot — useful for skipping back to a
section in rehearsal.

Click **Waveform** at the right of the ACTIVE header (or **View → Waveforms
in Active Strip**) to swap each bar for the track's live waveform. The part
already played is amber, and a white line marks the playhead. Click or drag
anywhere on the waveform to jump there. The waveform starts at the cue's
trim-in point and ends where the track stops.

The waveforms shrink as more tracks play at once: one track gets a tall view,
and at five or more each row is a thin strip, so the cue list keeps its room.
A looping track, or one still loading, keeps the plain bar. quewi remembers
your choice.

---

## Selection vs the queue pointer

These are not the same thing.

- **Selection** = the highlighted row(s) in the cue list. Click
  to select. Arrow keys move the selection. The Inspector edits
  the selected cue.
- **Queue pointer** = the cue GO will fire next. Shown in the
  transport bar. Advances automatically after each fire.

When you click a cue in the list, **both** the selection AND
the queue pointer move there. That's the most intuitive thing
the operator wants ("I want to skip to this cue now").

When the queue pointer advances after a fire, the selection
doesn't follow by default — so the operator can look ahead in
the list while the show plays. You can change this in
Preferences → Transport → **Selection follows queue pointer**.

---

## Targeting cues vs transport

Don't confuse Panic (transport action) with a Stop cue
(content). They serve different purposes:

- **Panic** kills everything in flight, no cue authoring needed.
  It's the seatbelt.
- **Stop cue** (a [control cue](../cue-types/control-cues.md))
  fires from inside the cue list, stops one specific target
  cue. Authored ahead of time; part of the show structure.

Same shape for Pause / Resume — there are control cue versions
of these for show-authored use, AND transport-bar buttons for
the operator's-fingers use.

---

## Defaults and rebinding

The transport keys are listed in [keyboard shortcuts](shortcuts.md).
Rebind any of them in **Tools → Keyboard shortcuts…** — useful if
you want a hardware footswitch sending a particular key, or to
align with another tool's muscle memory.

---

## Over OSC

Every transport action has an OSC equivalent:

| Action | OSC address |
|---|---|
| GO | `/quewi/go` |
| Pause | `/quewi/pause` |
| Resume | `/quewi/resume` |
| Fade All | `/quewi/fadeAll` (optional seconds argument, default 2) |
| Fade out and pause | `/quewi/fadePause` (optional seconds argument, default from Preferences) |
| Fade in and resume | `/quewi/fadeResume` (optional seconds argument) |
| Panic | `/quewi/panic` |

`/quewi/query/transport` replies on `/quewi/reply/transport` with
`{"paused":…, "fadePaused":…}`.

Full address surface in [OSC reference](../osc-control/reference.md).
