# quewi OSC Remote API

A reference for building any external app (lighting console, iPad
remote, Stream Deck plugin, Companion module, your own custom code)
that talks to quewi over OSC.

This document covers the full surface: every address quewi responds to,
every notification it pushes, and every field on every cue type that's
editable over the wire.

---

## TL;DR

| Setting | Value |
|---|---|
| Host | the machine running quewi |
| Port | **53535** (UDP) |
| Protocol | OSC 1.1 |
| Direction | bidirectional — peer sends, quewi replies on the same port and pushes live updates back |

Send `/quewi/heartbeat` and you're connected. Send `/quewi/go` and quewi fires its next cue.

```python
# Smallest working example
from pythonosc.udp_client import SimpleUDPClient
client = SimpleUDPClient("127.0.0.1", 53535)
client.send_message("/quewi/go", [])
```

---

## Four things you can do

1. **Trigger** — one-shot commands like `/quewi/go`, `/quewi/cue/start 3.5`, `/quewi/undo`. No reply expected.
2. **Edit** — mutate any field of any cue (`/quewi/cue/<n>/set/<field>`), add or remove cues, switch the active list, open/save the workspace.
3. **Query** — ask for state and get a single reply back: version, show name, list of cue lists, full cue list as JSON, single cue as JSON.
4. **Subscribe** — send `/quewi/subscribe` once and receive live push notifications whenever something changes (cue inserted, edited, removed, fired, list switched). This is how you mirror state without polling.

All four share the same UDP socket. Quewi reads the source port of every inbound message and replies / pushes back to that port, so your app only needs one socket open.

---

## Trigger reference (peer → quewi, no reply)

### Transport

| Address | Args | Effect |
|---|---|---|
| `/quewi/go` | — | Fire the next cue (same as pressing GO) |
| `/quewi/panic` | — | Hard-stop everything: 50 ms audio fade + lighting blackout + all video stopped. Pending pre-waits and auto-continues are cancelled |
| `/quewi/stop` | — | Same as `/quewi/panic` |
| `/quewi/pause` | — | Real pause, same as the Pause button. Audio and video freeze in place, and pending pre-waits and auto-continues freeze with their remaining time |
| `/quewi/resume` | — | Resume everything that was paused, timers included |
| `/quewi/heartbeat` | — | No-op, useful as a keepalive ping |
| `/quewi/advance` | — | *(1.3.0)* [Advance](../using-quewi/vamps.md): out of a vamp, on from a hold, past a skip — the most urgent one playing (a hold, then a vamp, then a skip; newest song first). Does nothing when nothing is waiting. See [Vamps and Advance](#vamps-and-advance) |
| `/quewi/cue/<num>/advance` | — | *(1.3.0)* The same for one cue in the active list |

### Per-engine stops

These let a controller stop one engine without affecting the others. Use `/quewi/panic` if you want everything.

| Address | Args | Effect |
|---|---|---|
| `/quewi/lighting/blackout` | — | Blackout all DMX universes (instant) |
| `/quewi/lighting/fadeOut` | optional `f` seconds (default 2.0) | Soft blackout — fades every active channel on every active universe down to 0 over the duration. |
| `/quewi/video/stop` | — | Stop all video surfaces instantly (audio keeps going) |
| `/quewi/video/fadeOut` | optional `f` seconds (default 1.0) | Soft stop — animates every active layer's opacity to 0 over the duration, then stops them. |
| `/quewi/fadeAll` | optional `f` seconds (default 2.0) | **Headline one-button graceful stop.** Audio, lighting, and video all ramp to silent / black / empty in the same window, and pending pre-waits and auto-continues are cancelled so nothing fires afterwards. |
| `/quewi/fadePause` | optional `f` seconds (default: Preferences fade time, 2.0) | Fades every playing track to silence, then pauses (positions kept, pre-waits frozen). Lights are untouched. |
| `/quewi/fadeResume` | optional `f` seconds | Resumes and fades each track back to the level it had. Also what `/quewi/resume` does while fade-paused. |

### Cue navigation

| Address | Args | Effect |
|---|---|---|
| `/quewi/cue/select` | `f` cue number | Move the selection to that cue |
| `/quewi/cue/start` | `f` cue number | Fire that cue directly |
| `/quewi/cue/stop` | `f` cue number | Stop the audio voice for that cue (audio only) |
| `/quewi/select/next` | — | Move the selection **down** one cue — does NOT fire. The next `/quewi/go` targets it. |
| `/quewi/select/previous` | — | Move the selection **up** one cue — does NOT fire. |
| `/quewi/reset` | — | Return the playhead to the **top** of the active list (selects the first cue). The QLab-style "reset to top" before a run. |

Cue numbers accept any numeric type (`i / f / h / d`). Use whatever your client emits.

### Live mix control (on a *playing* cue)

Adjust a currently-playing audio cue's voice in real time, addressed by cue
number. Each is a no-op if the cue isn't playing (no live voice), so they're
safe to fire blind from a fader bank. Changes are applied immediately with no
fade — perfect for a remote fader, trackpad, or rotary.

From 1.1.0 these also work on **video cues**: `level` and `pan` ride the
video's soundtrack, and `seek` moves the picture *and* the soundtrack. On a
video whose sound is turned off, `seek` still moves the picture; `level` and
`pan` do nothing.

| Address | Args | Effect |
|---|---|---|
| `/quewi/cue/<num>/level` | `f` dB | Set the live output gain of the cue's voice (e.g. `-6.0`). |
| `/quewi/cue/<num>/pan` | `f` -1.0 … +1.0 | Set the live stereo pan (L `-1` … `+1` R; clamped). |
| `/quewi/cue/<num>/seek` | `f` seconds | Jump the playhead to that absolute position in the source file. |

These differ from `/quewi/cue/<num>/set/gainDb` and `/set/pan`, which edit the
cue's *stored* value (persisted, undoable) rather than nudging the live voice.
Use `set/*` to author the show; use `level`/`pan`/`seek` to ride a live mix.

```
# Ride cue 3's level down to -10 dB and pan it slightly left, live:
/quewi/cue/3/level -10.0
/quewi/cue/3/pan   -0.3
```

### Per-cue effects — EQ / compressor / reverb / delay

Set a parameter on a cue's effect, addressed by **effect type** and **parameter
id**. The change is written to the cue (so it persists and the next GO uses it)
**and**, if the cue is currently playing, ridden on the live voice immediately —
so you can dial in a compressor from a remote while the cue plays. The effect is
created with sensible defaults if the cue didn't have one yet.

| Address | Args | Effect |
|---|---|---|
| `/quewi/cue/<num>/fx/<type>/<param>` | `f` value (or `T`/`F` for `enabled`) | Set one effect parameter on the cue. |
| `/quewi/cue/<num>/fx/list` | — | Reply on `/quewi/reply/cue/fx` with the cue's chain as JSON (see below). |

`<type>` is `eq`, `compressor`, `reverb`, `delay`, or (from 1.0.2)
`distortion`, `lofi`, `pitch`, `tremolo`. `<param>` is one of that
effect's parameter ids, or the special `enabled` (`0`/`F` = bypass, `1`/`T` =
on). Unknown type or param are **rejected** (no silent no-op).

| Effect (`<type>`) | Parameter ids (`<param>`) |
|---|---|
| `eq` | `eqN_freq`, `eqN_gain`, `eqN_q`, `eqN_type`, `eqN_enabled` for band N = 1…6 |
| `compressor` | `threshold`, `ratio`, `attack`, `release`, `knee`, `makeup` |
| `reverb` | `roomSize`, `damping`, `width`, `wet` |
| `delay` | `timeL`, `timeR`, `feedback`, `wet` |
| `distortion` | `drive` (0–1), `tone` (0–1), `mix` (0–1), `output` (dB, −24…6) |
| `lofi` | `bits` (2–16), `downsample` (1–32), `mix` (0–1) |
| `pitch` | `semitones` (−12…12), `mix` (0–1) |
| `tremolo` | `rate` (Hz, 0.1–20), `depth` (0–1), `stereo` (0–1; 1 = auto-pan) |

From 1.1.0, `fx/...` and `fx/list` also work on a **video cue**: they edit
and report its soundtrack's effects (the same rack **Edit sound…** opens).

A cue that plays its own editor render has its effects baked into that file,
so the stored rack isn't applied again on GO. Changing it over OSC updates the
stored rack, but you hear the change only after the render is updated.

```
# Compress cue 3 at 4:1 with a -18 dB threshold, then notch band 3 of its EQ:
/quewi/cue/3/fx/compressor/threshold -18.0
/quewi/cue/3/fx/compressor/ratio       4.0
/quewi/cue/3/fx/eq/eq3_freq          900.0
/quewi/cue/3/fx/eq/eq3_gain           -6.0
/quewi/cue/3/fx/eq/eq3_q               2.0
# Bypass the reverb:
/quewi/cue/3/fx/reverb/enabled         0
```

The `fx/list` reply is JSON so a remote can build a live UI — each effect's
type, name, enabled flag, and every parameter with its current value + range:

```json
{ "cue": 3.0, "effects": [
  { "type": "compressor", "name": "Compressor", "enabled": true,
    "params": [ { "id": "ratio", "label": "Ratio", "value": 4.0, "min": 1.0, "max": 20.0 }, … ] } ] }
```

There is intentionally **no way to remote-drive the audio editor window** — the
editor is a local GUI, but its effect *parameters* are exactly what these verbs
reach, with no need for the editor to be open. (One effect of each type per cue
for now — the rack is track-0 of the cue's editor session.)

### Soundboard (cart)

The cart view is a tap-to-fire **soundboard** — a grid of colour-coded pads, each
bound to a cue, MIDI-pad style. Toggle to it from the View menu, or push it to the
front with `/quewi/cart/show`. Pads are addressed either by a **flat row-major
index** (0 = top-left, counting left-to-right then top-to-bottom) or by explicit
**row + column** (both 0-based).

| Address | Args | Effect |
|---|---|---|
| `/quewi/cart/fire` | `i` index | Fire the pad at that flat index (row-major, 0-based) |
| `/quewi/cart/fire` | `i` row, `i` col | Fire the pad at that row + column (both 0-based) |
| `/quewi/cart/stop` | — | Stop everything the board started (audio fade + lighting blackout + video stop) |
| `/quewi/cart/show` | — | Bring the soundboard to the front |
| `/quewi/cart/layer` | `i` index | Switch the soundboard to that **layer** (0-based). |

Index / row / col / layer accept any numeric type (`i / f / h / d`). A pad with no
cue bound is a no-op. Locally, pads also fire from a keyboard **hotkey** or an
assigned **MIDI note** (set per pad in Edit Layout → click a pad). The OSC paths
above are the network equivalent — handy for a tablet remote, a Stream Deck, or a
lighting console macro.

**Layers:** the soundboard holds multiple switchable pages of pads ("layers" —
e.g. Act 1 / Act 2 / spot FX). Only the active layer fires (locally or over OSC),
so `/quewi/cart/fire` always targets the layer currently shown. Use
`/quewi/cart/layer <i>` to flip pages remotely before firing. `firePadAt` /
`firePadIndex` address pads within the active layer.

```
# Fire the third pad (flat index 2), then the pad at row 1, column 0:
/quewi/cart/fire 2
/quewi/cart/fire 1 0
```

### Cue editing

| Address | Args | Effect |
|---|---|---|
| `/quewi/cue/add` | `s` type, optional `f` number, optional `s` name | Append a new cue. Type keys: `audio`, `memo`, `osc`, `fade`, `group`, `wait`, `light`, `light-fade`, `video`, `image`, `text`, `midi`, `msc`, `start`, `stop`, `goto`, `pause`, `load`, `reset`, `devamp` |
| `/quewi/cue/remove` | `f` cue number | Remove the cue with that number (undoable) |
| `/quewi/cue/<num>/move` | `i` new row | Move the cue to a new 0-based row in the active cue list. Undoable. Posts `/quewi/notify/cue/moved` and `/quewi/notify/cueList/reordered` after the move. |
| `/quewi/cue/<num>/set/<field>` | one value (`i/h/f/d/s/T/F`) | Edit a field on the cue with that number. See the full field reference at the bottom. Setting `filePath` on an audio cue (or a video cue that plays its sound) starts decoding the file straight away, like picking it in the Inspector, so the next GO plays it *(fixed in 1.1.0: before, the first GO after a remote `filePath` found the file still decoding and played nothing)*. |
| `/quewi/cue/<num>/convert` | — | *(1.1.0)* Convert a video cue to an audio cue, or back. See [Video ↔ audio conversion](#video-audio-conversion). |

### Cue list / active list

| Address | Args | Effect |
|---|---|---|
| `/quewi/cueList/select` | `s` id or name | Switch the active cue list. Accepts either the UUID string or the list's display name. |

### Workspace file ops

| Address | Args | Effect |
|---|---|---|
| `/quewi/workspace/new` | — | Start a new empty show. **If the current show has unsaved changes, quewi shows a Save / Discard / Cancel prompt on the quewi machine** and waits for someone there to answer it; a remote can't answer it. To stay promptless, check `dirty` with `/quewi/query/workspace` and `/quewi/workspace/save` first. |
| `/quewi/workspace/open` | optional `s` path | If a path is given, load that .quewi file — if the current show has unsaved changes, quewi first shows its Save / Discard / Cancel prompt on the quewi machine (since 1.1.0; before, they were lost silently). With no args, asks about unsaved changes and then opens the file picker, both on the quewi machine. |
| `/quewi/workspace/save` | — | Save to the current path (or open Save-As if untitled) |
| `/quewi/workspace/relink` | `s` folder | *(1.3.2)* Relink missing files: every cue whose file isn't on the quewi machine is pointed at the file of the same name in that folder (folders inside it are searched too). One undo step, no dialogs. Replies `/quewi/reply/workspace/relink` `s` JSON `{relinked, stillMissing: [...], ambiguous: [...]}` |

### Undo / redo

| Address | Args | Effect |
|---|---|---|
| `/quewi/undo` | — | Step back through the undo stack |
| `/quewi/redo` | — | Step forward through the undo stack |

---

## Lighting triggers (v5)

*New in 1.1.0.* [Lighting triggers](../using-quewi/lighting-triggers.md) are
points and ranges on an audio cue's song that send OSC, MIDI or MSC to a
lighting desk, or fire a cue, as the song plays past them. On a **video
cue** the same addresses reach its soundtrack's triggers (whether or not the
sound is turned on), so a remote doesn't need to care which type it is.
Any other cue type is ignored (no reply).

Cue ids (in `trigger/fired` and the list reply) are written **with braces**,
like every other cue id in the API. Trigger ids, and the `cueId` of a
"fire cue" action, are written **without braces**; `<ref>` and `cueId`
accept either form.

`<num>` is the cue number in the active list. `<ref>` picks one trigger and
is either its **0-based index** (triggers are kept sorted by start time), its
**id** (UUID, with or without braces), or its **name** (case-insensitive).
A ref that parses as a whole number is always treated as an index.

Every edit is undoable through `/quewi/undo`, one step per message, and
pushes `/quewi/notify/cue/changed` for the cue like any other edit.

### Addresses

| Address | Args | Reply | Effect |
|---|---|---|---|
| `/quewi/cue/<num>/triggers/list` | — | `/quewi/reply/cue/triggers` `s` JSON | List the cue's triggers (shape below). |
| `/quewi/cue/<num>/triggers/set` | `s` JSON array | — | Replace all of the cue's triggers. An empty string or `[]` clears them; anything else that isn't a JSON array is ignored. |
| `/quewi/cue/<num>/triggers/add` | `f` start, optional `f` end, optional `s` name | `/quewi/reply/cue/triggers/added` `s i` id, index | Add a trigger. With an end greater than the start it's a range; otherwise a point. It starts with both actions set to Nothing. The reply gives its new id and the index it landed at. |
| `/quewi/cue/<num>/triggers/add` | `s` JSON object | same | Add a fully specified trigger (shape below). Any `id` in the object is ignored; a new one is made. |
| `/quewi/cue/<num>/triggers/clear` | — | — | Remove all of the cue's triggers. |
| `/quewi/cue/<num>/trigger/<ref>/set/<field>` | one value (`i/h/f/d/s/T/F`) | — | Edit one field of one trigger (fields below). Unknown fields and bad values are ignored. |
| `/quewi/cue/<num>/trigger/<ref>/remove` | — | — | Remove that trigger. |
| `/quewi/cue/<num>/triggers/group/<name>/set/<field>` | one value | — | Edit one field of **every** trigger in group `<name>`, e.g. `…/group/Chorus%20bumps/set/enter.hold 0.1`. Each trigger keeps its other fields. `set/group` renames the group (or with `""` ungroups it). One undo step. |
| `/quewi/cue/<num>/triggers/group/<name>/shift` | `f` seconds | — | Move every trigger in the group by that much (negative = earlier). Nothing goes before 0: the shift stops where the earliest one reaches the start. |
| `/quewi/cue/<num>/triggers/group/<name>/remove` | — | — | Remove every trigger in the group. |
| `/quewi/cue/<num>/trigger/<ref>/test` | optional `s` `"exit"` | — | Send the trigger's enter action now (or its exit action with `"exit"`), exactly as playback would. Works even when triggers are disarmed, and doesn't push `trigger/fired`. |
| `/quewi/triggers/armed` | optional `T`/`F` or `i` 0/1 | `/quewi/reply/triggers/armed` `T`/`F` | Arm or disarm all lighting triggers on this computer (the **Tools → Lighting Triggers Armed** switch; remembered across restarts). With no argument it changes nothing and just replies. |
| `/quewi/query/triggers/armed` | — | `/quewi/reply/triggers/armed` `T`/`F` | Read the master switch. |
| `/quewi/cue/<num>/triggers/record` | `s` `"start"` [`s` desk cue list] | — | *(new in 1.2.0)* Record lighting triggers from the desk against this audio or video cue **while it plays for real**: each cue the desk runs is noted at the song's position. It stops by itself when the song stops (after it has played). Needs an Eos desk being read back. Nothing is sent to the desk. |
| `/quewi/cue/<num>/triggers/record` | `s` `"stop"` | — | Stop recording. The take waits for `keep` or `discard`. |
| `/quewi/cue/<num>/triggers/record` | `s` `"keep"` [`s` group] | — | Add the take to the cue as **Go to cue** triggers, in one undo step, in group "Recorded" (or the name given, made unique). |
| `/quewi/cue/<num>/triggers/record` | `s` `"discard"` | — | Throw the take away. |

Notifications (see [the notifications table](#notifications-pushed-to-subscribers)):

| Address | Args |
|---|---|
| `/quewi/notify/trigger/fired` | `s d s s s` cue id, cue number, trigger id, trigger name, `"enter"` / `"exit"` |
| `/quewi/notify/triggers/armed` | `T` / `F` |
| `/quewi/notify/triggers/recording` | `d T/F` cue number, recording or not *(new in 1.2.0)* |
| `/quewi/notify/triggers/recorded` | `d s` cue number, JSON `[{"at": 12.4, "list": "2", "cue": "8.4", "label": "Back"}, …]`: the take, when recording stops *(new in 1.2.0)* |

### Trigger fields

For `/trigger/<ref>/set/<field>`:

| Field | Type | Meaning |
|---|---|---|
| `name` | `s` | Display name |
| `start` | `f` | Seconds in the song file (clamped to ≥ 0) |
| `end` | `f` | Seconds in the song file. Greater than `start` makes it a range; `-1` (or anything ≤ `start`) makes it a point |
| `enabled` | `T` / `F` | A disabled trigger sends nothing |
| `group` | `s` | The trigger's group (empty = none). Triggers in a group are selected and edited together in the editor, and by the `triggers/group/<name>/…` addresses |
| `enter` | `s` JSON object | Replace the whole enter action (a point's only action) |
| `exit` | `s` JSON object | Replace the whole exit action (used by ranges) |
| `enter.<field>` / `exit.<field>` | one value | Edit one field of an action, e.g. `enter.address`, `exit.kind` (action fields below) |

Triggers are kept sorted by `start`, so editing `start` can change a
trigger's index. Address it by id (or name) if you edit several in a row.
Names used as `<ref>` must be valid in an OSC address: no spaces, `/`, `*`,
`?`, `#`, `,`, `[ ]` or `{ }`. Ids always work. A group `<name>` is
percent-decoded, so a space is `%20` (`Chorus%20bumps`).

### Action fields

An action's `kind` decides which other fields matter:

| `kind` | Fields |
|---|---|
| `none` | — (sends nothing) |
| `desk` | `do` (`s`, what the [lighting desk](#lighting-desk-v5) should do, below), plus `number` (`s`: cue, sub, fader, macro or sequence number; cue numbers can be decimal), `list` (`i`, 1–9999: cue list, fader page or sequence), `level` (`i`, 0–100 %), `hold` (`f`, seconds a bump stays pressed, 0.02–30), `text` (`s`, a command line) as that `do` needs |
| `osc` | `host` (`s`, empty = the lighting desk's), `port` (`i`, 1–65535; 0 = the lighting desk's), `transport` (`i`: 0 UDP, 1 TCP/SLIP, 2 WebSocket), `address` (`s`), `args` (`s`, comma-separated and auto-typed like an OSC cue's `rawArgs`) |
| `midi` | `midiPort` (`s`, empty = first available), `midiType` (`noteOn`, `noteOff`, `cc`, `program`, `raw`), `channel` (`i`, 1–16), `data1` (`i`, note / controller / program, 0–127), `data2` (`i`, velocity / value, 0–127), `rawHex` (`s`, e.g. `"90 3C 7F"`, used when `midiType` is `raw`) |
| `msc` | `midiPort` (`s`), `deviceId` (`i`, 0–127; 127 = all-call), `commandFormat` (`i`, e.g. 1 Lighting, 2 Moving lights, 127 All), `command` (`i`, e.g. 1 GO, 2 STOP, 3 RESUME), `qNumber` (`s`), `qList` (`s`) |
| `cue` | `cueId` (`s`, the UUID of the cue to fire). A trigger can't fire its own song. |

`do` values for `desk`:

| `do` | Does | Uses | Desks |
|---|---|---|---|
| `go` | GO on the main cue list | — | all |
| `goList` | GO on another cue list. Eos: presses the GO of the fader that list is loaded on (`number` = fader, `list` = fader page; an empty `number` is an error). grandMA3: `Go+ Sequence <list>` | `number`, `list` | Eos, MA3 |
| `stop` | Stop | — | Eos, MSC |
| `back` | Back | — | Eos, MA3 |
| `cue` | Go to cue `number` in list `list` | `number`, `list` | all |
| `subLevel` | Set sub `number` to `level` | `number`, `level` | Eos |
| `subBump` | Press sub `number`'s bump for `hold` seconds | `number`, `hold` | Eos |
| `faderLevel` | Set fader `number` on page `list` to `level` | `number`, `list`, `level` | Eos |
| `faderBump` | Press fader `number` on page `list` for `hold` seconds | `number`, `list`, `hold` | Eos |
| `macro` | Fire macro `number` | `number` | Eos, MSC |
| `command` | Type `text` on the command line and press Enter | `text` | Eos, MA3 |

A `do` the current desk can't do sends nothing, and says so in the status
bar. `/quewi/query/lightingDesk` lists the ones it can.

`kind` also accepts `firecue`; `midiType` also accepts `controlchange` and
`programchange`. Numbers are clamped to their range. Changing `kind` keeps
the other fields, so switching back restores them.

### Trigger JSON

What `/triggers/set` takes (an array of these), what `/triggers/add` takes
(one of these), and what's stored in the cue as `lightTriggers`:

```json
{
  "id": "6f1c2d1e-3a7b-4c55-9b0e-2f7d8a1c9e40",
  "name": "Chorus wash",
  "start": 42.5,
  "end": 58.0,
  "enabled": true,
  "enter": { "kind": "osc", "host": "10.101.100.101", "port": 8000,
             "transport": 0, "address": "/eos/sub/1", "args": "1.0" },
  "exit":  { "kind": "osc", "host": "10.101.100.101", "port": 8000,
             "transport": 0, "address": "/eos/sub/1", "args": "0.0" }
}
```

- `end` and `exit` are only written for a range. A point has `start` and
  `enter` only. When you send one, a missing `end` means a point.
- Each action object holds only `kind` plus that kind's fields, for
  example `{"kind": "midi", "midiPort": "", "midiType": "noteOn", "channel": 1, "data1": 60, "data2": 127}`,
  `{"kind": "msc", "midiPort": "", "deviceId": 127, "commandFormat": 1, "command": 1, "qNumber": "12", "qList": "1"}`,
  `{"kind": "cue", "cueId": "…"}`, or `{"kind": "none"}`. `rawHex` is
  written only when `midiType` is `raw`.
- Missing fields on input take their defaults (`enabled` true, port 8000,
  channel 1, and so on).

### The list reply

`/quewi/reply/cue/triggers` carries one JSON string:

```json
{
  "cue": 3.0,
  "id": "2b0f…",
  "type": "audio",
  "armed": true,
  "triggers": [
    { "id": "6f1c…", "name": "Chorus wash", "start": 42.5, "end": 58.0,
      "enabled": true, "index": 0, "range": true,
      "enter": { "kind": "osc", "host": "10.101.100.101", "port": 8000, "transport": 0,
                 "address": "/eos/sub/1", "args": "1.0",
                 "summary": "OSC /eos/sub/1 1.0 → 10.101.100.101:8000" },
      "exit":  { "kind": "osc", "…": "…",
                 "summary": "OSC /eos/sub/1 0.0 → 10.101.100.101:8000" } },
    { "id": "a913…", "name": "Blackout", "start": 61.0,
      "enabled": true, "index": 1, "range": false,
      "enter": { "kind": "cue", "cueId": "c4d2…", "summary": "fire cue", "cueNumber": 12.0 } }
  ]
}
```

Compared with the stored shape, each trigger gains `index` (its 0-based
position, usable as `<ref>`) and `range` (`true`/`false`), and each action
gains `summary` (one readable line, the same text the Lighting tab shows)
and, for `cue` actions whose target exists, `cueNumber`. `type` is
`"audio"` or `"video"`; `armed` is the master switch.

```
# Add a point at 12.0 s, make it fire Eos cue 5, check it, then play:
/quewi/cue/3/triggers/add                          12.0 "LightsUp"
/quewi/cue/3/trigger/LightsUp/set/enter.kind     "osc"
/quewi/cue/3/trigger/LightsUp/set/enter.host     "10.101.100.101"
/quewi/cue/3/trigger/LightsUp/set/enter.address  "/eos/cue/1/5/fire"
/quewi/cue/3/trigger/LightsUp/test
/quewi/cue/start 3
```

### Video ↔ audio conversion

| Address | Args | Effect |
|---|---|---|
| `/quewi/cue/<num>/convert` | — | A video cue becomes an audio cue playing its soundtrack; an audio cue that came from a video (or plays a video file) becomes a video cue again. The cue keeps its id, number, name, waits, notes and colour, so targets and links still resolve. Converting back restores the screen, position, size and opacity; sound edits, effects and lighting triggers carry over both ways. The cue is stopped first if it's playing. Undoable. Ignored in Show Mode, and for an audio cue that has nothing to do with video. |

The cue is swapped in place in the same row, so a remote sees
`/quewi/notify/cue/removed` followed by `/quewi/notify/cue/added` for the
**same cue id**; re-query it to get the new JSON (`"type"` flips between
`"video"` and `"audio"`). An audio cue that came from a video carries a
`videoOrigin` object in its JSON (the stored video settings).

### Soundboard → mic

*New in 1.1.0.* The soundboard's
[Send sounds to your mic](../using-quewi/soundboard.md#sending-sounds-to-your-mic)
settings. They belong to the quewi computer, not the show, and are
remembered across restarts.

| Address | Args | Effect |
|---|---|---|
| `/quewi/soundboard/mic/device` | `s` output device name or id; `""` = off | Where pad sounds go (the virtual cable). Matched by id, then exact name, then part of a name (case-insensitive). If nothing matches, the status bar says so and nothing changes. An empty string turns sending to the mic off. |
| `/quewi/soundboard/mic/input` | `s` input device name or id; `""` = none | The real microphone to mix in. Matched the same way. |
| `/quewi/soundboard/mic/gain` | `f` dB | Sound level in the mic, relative to each pad's own level. |
| `/quewi/soundboard/mic/inputGain` | `f` dB | Voice level (your microphone). |
| `/quewi/soundboard/mic/monitor` | `T`/`F` or `i` | Also play pad sounds on the soundboard's own output. |
| `/quewi/soundboard/mic/passthrough` | `T`/`F` or `i` | Mix your microphone into the cable. |
| `/quewi/query/soundboard/mic` | — | Reply `/quewi/reply/soundboard/mic` `s` JSON (below). |

Any change, from the quewi machine or OSC, pushes
`/quewi/notify/soundboard/mic/changed` (no args).

```json
{
  "enabled": true,
  "device": "{0.0.0.00000000}.{…}",
  "deviceName": "CABLE Input (VB-Audio Virtual Cable)",
  "monitor": true,
  "gainDb": 0.0,
  "passthrough": true,
  "input": "{0.0.1.00000000}.{…}",
  "inputName": "Microphone (USB Audio)",
  "inputGainDb": 0.0,
  "outputs": [ { "id": "…", "name": "CABLE Input (VB-Audio Virtual Cable)", "virtual": true }, … ],
  "inputs":  [ { "id": "…", "name": "Microphone (USB Audio)", "virtual": false }, … ]
}
```

`enabled` is `true` when a mic device is set. `outputs` and `inputs` list
every device on the quewi machine, so a remote can offer a picker;
`virtual` marks devices that look like virtual cables.

---


### Lighting desk (v5)

The desk that `desk` actions (and OSC actions with no host or port) go to:
the **Tools → Lighting Desk…** setting. It belongs to the quewi computer,
not the show, and is remembered across restarts.

| Address | Args | Reply | Effect |
|---|---|---|---|
| `/quewi/query/lightingDesk` | — | `/quewi/reply/lightingDesk` `s` JSON | Read the desk setting (shape below). |
| `/quewi/lightingDesk/set` | `s` JSON object | — | Change any of the fields at once. Fields left out keep their value. |
| `/quewi/lightingDesk/<field>` | one value | — | Change one field. Unknown fields are ignored. |

```js
{
  "type": "eos",            // "eos", "ma3" or "ma2msc"
  "host": "127.0.0.1",
  "port": 8000,
  "ma3Prefix": "",          // grandMA3: "gma3" sends /gma3/cmd
  "midiPort": "",           // grandMA2 / MSC: the MIDI output
  "mscDeviceId": 127,
  "eosFaderBank": 9,        // the OSC fader bank quewi uses for fader actions
  "feedback": true,         // Eos: read the desk's state back over TCP
  "feedbackPort": 3032,     // Eos's OSC TCP port
  "name": "ETC Eos / Ion / Element / Nomad",   // reply only
  "summary": "…",                              // reply only
  "actions": [ { "do": "go", "name": "GO (next cue)" }, … ]   // reply only
}
```

`actions` lists the `do` values this desk can do, with their names, so a
remote can offer the same choices as quewi's **What should it do?** list.

When quewi is reading an Eos desk back (`feedback` on), the reply also has
`state`: what the desk itself says it's doing.

```js
"state": {
  "link": "live",           // "connecting", "live" or "failed"
  "detail": "",             // why it failed / what it's doing
  "showName": "Into the Woods",
  "blind": false,
  "progress": 0.42,         // the active cue, 0..1 (-1 = unknown)
  "active":  { "list": "1", "cue": "12", "label": "Chorus wash", "time": "5.00", "percent": 42 },
  "pending": { "list": "1", "cue": "13", "label": "Blackout", "time": "3.00", "percent": 0 }
}
```

### Vamps and Advance

*New in 1.3.0.* An audio cue's `playEvents` field holds its
[vamps, repeats, holds, skips and markers](../using-quewi/vamps.md), as a
JSON array (send it as a string with `/quewi/cue/<num>/set/playEvents`):

```json
[
  {"kind": "vamp",   "start": 42.0, "end": 45.8, "name": "Vamp A"},
  {"kind": "vamp",   "start": 61.2, "end": 65.0, "count": 4},
  {"kind": "vamp",   "start": 90.0, "end": 97.6, "exit": "nextBar"},
  {"kind": "hold",   "start": 120.5, "name": "Fermata"},
  {"kind": "skip",   "start": 130.0, "end": 141.0},
  {"kind": "marker", "start": 150.0, "name": "Letter D"}
]
```

| Key | Meaning |
|---|---|
| `kind` | `vamp`, `hold`, `skip`, `marker` (`caesura`/`fermata` read as `hold`, `repeat` as `vamp`) |
| `start`, `end` | seconds in the file (`end` for vamps and skips only; at least 0.05 s long) |
| `count` | vamps: `0` / left out = until Advance; `N` ≥ 2 = a repeat that plays N times and goes on by itself |
| `exit` | vamps: `endOfPass` (default) / `nextBar` (needs the cue's `beatGrid`) / `now` |
| `name` | optional label |
| `id` | made up when left out |

Vamps can't overlap; one that starts inside an earlier vamp is dropped.
`/quewi/advance` and `/quewi/cue/<num>/advance` press Advance (above).

### Matrix List

*New in 1.2.0.* The [Matrix List](../using-quewi/matrix-list.md)
merges a quewi cue list with an Eos desk's cue list into one running
order. Remotes can read it, a page at a time: a 300-row show doesn't fit
in one UDP packet.

| Address | Args | Reply |
|---|---|---|
| `/quewi/query/matrix` | `[from i] [count i] [list s]` | `/quewi/reply/matrix` `s` JSON: rows `from` (default 0) to `from + count` (default 100, at most 500). |
| `/quewi/query/matrix/current` | `[before i] [after i] [list s]` | `/quewi/reply/matrix` `s` JSON: the rows around standby (default 3 before, 12 after); around the desk's live cue if nothing is on standby. |

`list` picks a Matrix List by name or id. Without it: the one on screen,
else the show's first. A show with none replies `{"error": "no matrix list"}`.

```js
{
  "list": "Matrix", "id": "{…}",       // the Matrix List
  "source": "Main",                     // the quewi cue list it interleaves
  "deskList": "2",                      // the desk's cue list
  "desk": "live",                       // "live", "cached" (last read, desk not connected) or "none"
  "total": 149, "from": 0,              // rows in the whole list; first row in this reply
  "standbyRow": 0,                      // row of the cue GO fires next (-1 = none)
  "deskActiveRow": 14,                  // row of the desk's running cue (-1 = not shown)
  "deskPendingRow": 15,
  "rows": [
    { "row": 0, "kind": "quewi",        // "quewi", "hit" (a lighting cue part-way
                                        //  through the song above) or "desk" (on its own)
      "cue": { "id": "{…}", "number": "2", "name": "Blackout", "type": "OSC", "notes": "…" },
      "standby": true, "running": false,          // quewi rows only
      "lights": [
        { "list": "2", "number": "0.99", "part": 1, "uid": "5ED1…", "label": "B/O",
          "notes": "…", "scene": "Act 1", "sceneEnd": true,
          "up": 3, "down": 3, "follow": 2, "hang": 1,     // seconds; left out when not set
          "parts": 2,                    // the desk's part count; "partsListed": parts shown with it
          "how": "fired",                // "manual" (placed by hand), "fired" (quewi fires it
                                         //  at GO), "hit" (in a song, see "at"), "order"
          "at": 30.0, "trigger": "Chorus",   // hits only: seconds after the song's GO
          "missing": true,               // not on the desk (left out when false)
          "active": false, "pending": false }
      ] },
    { "row": 5, "kind": "desk", "after": "2", "lights": [ … ] }   // "after": the quewi cue it follows
  ]
}
```

Two more things in a row. A desk scene appears as its own row before the
cues in it, `{"row": 9, "kind": "scene", "scene": "Trad. Hispanic",
"firstCue": "6", "lastCue": "23"}`, and every row inside a scene has
`"inScene": "<name>"`. A lighting cue also carries what the desk records
for it, whenever it's set: `"upDelay"`, `"focus"`, `"colour"`, `"beam"`
(seconds), `"link"` (the cue it links to), `"loop"`, `"mark"`, `"block"`,
`"assert"` (as the desk writes them, for example `"M"`, `"b"`),
`"allFade"`, `"preheat"`, `"curve"`, `"rate"`, `"timecode"`, `"effects"`
(`["903"]`) and `"actions"` (`["M1"]` = macro 1).

`/quewi/notify/matrix/changed` (`s` Matrix List id) is pushed when the
rows change shape (a placement, the desk's list read again, the source
list edited): query again. Standby and the desk's live cue moving don't
push it; follow `/quewi/notify/cue/state` and re-query `current`, or poll.

## Queries (peer → quewi, quewi replies)

| Send | Reply address | Reply args |
|---|---|---|
| `/quewi/query/version` | `/quewi/reply/version` | `s` version string |
| `/quewi/query/showName` | `/quewi/reply/showName` | `s` workspace name |
| `/quewi/query/cueLists` | `/quewi/reply/cueLists` | repeating `s s` — list id, list name |
| `/quewi/query/cues` | `/quewi/reply/cues` **or** `/quewi/reply/cues/chunk` (see below) | When the full JSON fits in a single safe-sized UDP datagram (~16 KB or smaller), `/quewi/reply/cues s` ships it intact — the existing shape every remote already speaks. When the payload is bigger, quewi splits it across multiple `/quewi/reply/cues/chunk i i s` messages (chunk index, total chunks, partial JSON). Remotes concatenate chunks in `index` order and parse the assembled string. **Backward-compatible**: small workspaces still see the original single-message reply. |
| `/quewi/query/cue <num>` | `/quewi/reply/cue` | `s` JSON of one cue. No reply if not found. |
| `/quewi/query/playingCues` | `/quewi/reply/playingCues` | `s` JSON array of currently-playing cues: `[{id, type, number, state}, …]`. Use this to rebuild a "now playing" view after a reconnect, or to drive a Fade All button against ground truth (instead of accumulating from notify events that could have been lost). `state` matches `/quewi/notify/cue/playback`. |
| `/quewi/query/workspace` | `/quewi/reply/workspace` | `s` JSON `{name, path, dirty, lastSavedTs}`. `dirty` is `true` when there are unsaved edits. `lastSavedTs` is Unix epoch seconds (0 if untitled). Use this to render "modified" badges and show the absolute file path. |
| `/quewi/query/triggers/armed` | `/quewi/reply/triggers/armed` | `T` / `F` — the lighting-trigger master switch *(1.1.0, see [Lighting triggers](#lighting-triggers-v5))* |
| `/quewi/cue/<num>/triggers/list` | `/quewi/reply/cue/triggers` | `s` JSON of the cue's lighting triggers *(1.1.0)* |
| `/quewi/query/soundboard/mic` | `/quewi/reply/soundboard/mic` | `s` JSON of the soundboard → mic settings and device lists *(1.1.0, see [Soundboard → mic](#soundboard-mic))* |
| `/quewi/query/matrix [from i] [count i] [list s]` | `/quewi/reply/matrix` | `s` JSON of the Matrix List's rows *(1.2.0, see [Matrix List](#matrix-list))* |
| `/quewi/query/matrix/current [before i] [after i] [list s]` | `/quewi/reply/matrix` | the same, around standby |
| `/quewi/query/cueListDetails` | `/quewi/reply/cueListDetails` | `s` JSON `[{id, name, cueCount, isActive}, …]`. Richer alias for `/quewi/query/cueLists` — useful for cue-list picker UIs that need cue counts + which list is currently active without a follow-up round trip. The original `/quewi/query/cueLists` (id/name pairs) stays for backward compat. |

---

## Subscriptions (peer → quewi, quewi pushes back)

### Subscribe / unsubscribe

| Send | Effect |
|---|---|
| `/quewi/subscribe` | optional `s` pattern (default `/quewi/notify/*`). Registers the sender's host:port. Sending twice is a no-op. **Server replies with `/quewi/reply/subscribe <pattern s> <count i>`** so a remote can confirm the packet landed (useful over flaky Wi-Fi). |
| `/quewi/unsubscribe` | optional `s` pattern. Empty pattern removes all of this peer's subscriptions. |

**Patterns ending in `/*` match deeper addresses too.** `/quewi/notify/*`
(the default) receives every notification below it: `/quewi/notify/cue/state`,
`/quewi/notify/trigger/fired`, `/quewi/notify/soundboard/mic/changed` and so
on. `/quewi/notify/cue/*` receives just the cue ones. Any other pattern is
matched with plain OSC rules, where `*` stops at a `/`.

!!! warning "Fixed in 1.1.0: the default subscription received nothing"
    Before 1.1.0, `/quewi/notify/*` was matched with plain OSC rules, and
    every notify address has at least two levels after `/quewi/notify/`, so
    the default subscription (and any remote that sent that pattern) never
    received a single notification. Remotes that worked around it with
    more specific patterns (such as `/quewi/notify/cue/*`) keep working
    unchanged.

Subscriptions live in memory only. If quewi restarts, re-subscribe. (Run a heartbeat loop and reconnect on timeout.)

### Notifications pushed to subscribers

| Address | Args | When |
|---|---|---|
| `/quewi/notify/workspace/changed` | — | Show loaded, closed, or created. Best response: re-query everything. |
| `/quewi/notify/cueList/active` | `s s` id, name | Active cue list switched |
| `/quewi/notify/cue/added` | `s i d` cue id, row, **cue number** | A cue was inserted. The cue number was added as a third argument in v0.9.57 so remotes can immediately `/quewi/query/cue <num>` without re-querying the whole list. Older remotes that only parsed the first two args still work. |
| `/quewi/notify/showName/changed` | `s` display name (with `*` suffix when dirty) | Pushed whenever the window-title display name changes — file opens, file saves, or dirty-state transitions. Lets remotes mirror the title bar without polling. |
| `/quewi/notify/cue/removed` | `s` cue id | A cue was deleted |
| `/quewi/notify/cue/changed` | `s s` cue id, JSON | Any field of an existing cue changed. JSON matches `/quewi/query/cue`. |
| `/quewi/notify/cue/state` | `s s d` cue id, state, number | Cue transport state. `state` is `"fired"` when GoEngine fires a cue, or `"finished"` when the cue's effect completes — `"finished"` is emitted for audio (when the voice ends), light-fade, fade, wait (after their declared duration), and for instant cues (memo / osc / midi / msc / start / stop / goto / pause / load / reset / devamp / light). Video and group `"finished"` aren't pushed yet — the controller can poll `/quewi/query/cue` if it needs that signal. |
| `/quewi/notify/cue/playback` | `s s d d d` cue id, state, elapsed, remaining, position | **4 Hz heartbeat** while any audio cue is playing. `state` ∈ `"playing"`, `"paused"`, `"fading-out"`. `elapsed` is seconds since fire (after preWait). `remaining` is seconds until natural finish, or `-1.0` if unknown (loops, indefinite). `position` is the playhead in the source file, in seconds. Stops automatically when no audio voices are alive. Designed for transport progress bars on remote controllers — sized so a remote can interpolate between ticks for sub-250-ms updates. |
| `/quewi/notify/cue/moved` | `s i i` cue id, old row, new row | Pushed after a `/quewi/cue/<num>/move` completes. |
| `/quewi/notify/cueList/reordered` | `s s` list id, JSON ordered ids | Pushed alongside `/notify/cue/moved` — lets a remote update its cache of row order without re-fetching every cue. |
| `/quewi/notify/workspace/dirty` | `T` / `F` | Pushed on dirty-state transitions: `T` when the user edits anything, `F` when a save makes it clean. Pairs with the existing `/quewi/notify/workspace/changed` (full reload) for two distinct semantics. |
| `/quewi/notify/trigger/fired` | `s d s s s` cue id, cue number, trigger id, trigger name, `"enter"` / `"exit"` | *(1.1.0)* A lighting trigger sent during playback. Points always say `"enter"`. Not pushed while triggers are disarmed, for edges set to Nothing, for Test, or for the audio editor's Send while previewing. The cue is the one the trigger is on (a video cue for a soundtrack's triggers). |
| `/quewi/notify/triggers/armed` | `T` / `F` | *(1.1.0)* The lighting-trigger master switch changed (Tools menu or OSC). |
| `/quewi/notify/soundboard/mic/changed` | — | *(1.1.0)* A soundboard → mic setting changed (on the quewi machine or over OSC). Re-query with `/quewi/query/soundboard/mic`. |
| `/quewi/notify/matrix/changed` | `s` Matrix List id | *(new in 1.2.0)* The Matrix List's rows changed. Re-query with `/quewi/query/matrix`. |
| `/quewi/notify/triggers/recording` | `d T/F` | *(new in 1.2.0)* Recording triggers from the desk started / stopped for that cue. |
| `/quewi/notify/triggers/recorded` | `d s` | *(new in 1.2.0)* The take, as JSON, when recording stops. Keep or discard it with `/quewi/cue/<num>/triggers/record`. |

---

## Cue JSON shape

Replies and `/quewi/notify/cue/changed` pushes encode a cue as a single OSC string containing this JSON:

```json
{
  "id":       "{uuid}",
  "type":     "audio",
  "number":   3.5,
  "name":     "Overture",
  "preWait":  0.0,
  "postWait": 0.0,
  "notes":    "",
  "armed":    true,

  // type-specific keys vary — see the field reference below.
  "filePath":       "S:/OST/01 OVERTURE.wav",
  "gainDb":         0.0,
  "fadeInSeconds":  0.0,
  "trimInSeconds":  0.0,
  "loop":           false
}
```

Always check `"type"` before reading type-specific fields.

---

## Complete field reference

`/quewi/cue/<number>/set/<field>  <value>` works for every field listed
in this section. The OSC argument type column shows what to send; quewi
coerces numeric types (`i/h/f/d`) to whatever the field expects.

### Common base fields (every cue type)

| Field | Type | Units / range | Meaning |
|---|---|---|---|
| `name` | `s` | — | Human-readable cue name |
| `number` | `f` / `i` | ≥ 0 | Cue number used for display and the `/cue/<n>/...` routing key |
| `preWait` | `f` | seconds, ≥ 0 | Delay before the cue fires |
| `postWait` | `f` | seconds, ≥ 0 | Delay after firing before the continue logic runs |
| `continueMode` | `i` | 0 = Don't continue, 1 = Auto-continue, 2 = Auto-follow | `1` fires the next cue **immediately** on GO (after pre-wait); `2` fires the next cue only **after this cue's action finishes** (audio/video reaches its end, or the duration elapses), then post-wait |
| `notes` | `s` | — | Free-form notes |
| `armed` | `T` / `F` (or `i` 0/1) | — | When false the cue is skipped on GO |
| `color` | `s` | `#AARRGGBB` hex | Row tint colour |

### AudioCue (`type: "audio"`)

| Field | Type | Units / range | Meaning |
|---|---|---|---|
| `filePath` | `s` | absolute path | Audio file to play |
| `durationSeconds` | `d` | seconds | **Read-only.** Total source-file duration. Populated by quewi from file metadata when `filePath` decodes; absent before then. Not settable via `/cue/<n>/set/durationSeconds` — remotes use it to scale a transport progress bar against the `/notify/cue/playback` elapsed/remaining values. |
| `gainDb` | `f` | dB | Output gain |
| `fadeInSeconds` | `f` | seconds, ≥ 0 | Fade-in on start |
| `fadeOutSeconds` | `f` | seconds, ≥ 0 | Fade-out on stop |
| `trimInSeconds` | `f` | seconds, ≥ 0 | Start offset into the file |
| `trimOutSeconds` | `f` | seconds, ≥ 0 | End trim from the file end |
| `pan` | `f` | -1.0 (L) … +1.0 (R) | Stereo pan |
| `loop` | `T` / `F` | — | Loop playback |
| `outputDeviceId` | `s` | device id | Audio output device |
| `objectAudio` | `T` / `F` | — | Enable object-based (spatial) audio routing |
| `speakerPatchId` | `s` (UUID) | — | Speaker patch used for object-audio rendering |
| `objAzimuth` | `f` | degrees, -180 … +180 | Source azimuth |
| `objElevation` | `f` | degrees, -90 … +90 | Source elevation |
| `objSpread` | `f` | 0.0 … 1.0 | Source spread (0 = point, 1 = omni) |
| `lightTriggers` | `s` (JSON array) | — | *(1.1.0)* The cue's [lighting triggers](#trigger-json). Send the whole array as a JSON string; `""` or `[]` clears them. Left out of the cue JSON when there are none. Prefer the [trigger addresses](#lighting-triggers-v5) for edits: they make one undo step per message, whereas repeated `set/lightTriggers` messages merge into one. |
| `beatGrid` | `s` (JSON object) | — | *(1.1.0)* The song's [beat grid](../using-quewi/lighting-triggers.md#beat-grid): `{"bpm": 128, "firstBeat": 0.37, "beatsPerBar": 4}`. `bpm` 0 = none. Left out of the cue JSON when there's no grid. |
| `playEvents` | `s` (JSON array) | seconds in the file | *(1.3.0)* [Vamps, repeats, holds, skips and markers](#vamps-and-advance). `""` or `[]` clears them. Left out of the cue JSON when there are none. |
| `cuts` | `s` (JSON array) | seconds in the file | *(1.1.0)* Sections cut out of the middle, as `[[start, end], …]`. Playback jumps over them. Overlapping cuts merge; ones shorter than 10 ms are dropped. `""` or `[]` restores them all. Left out of the cue JSON when there are none. |
| `videoOrigin` | — | JSON object | **Read-only.** *(1.1.0)* Present on an audio cue converted from a video cue: the video's settings, restored if it's converted back. |

### FadeCue (`type: "fade"`)

| Field | Type | Units / range | Meaning |
|---|---|---|---|
| `targetId` | `s` (UUID) | — | Cue whose parameter is faded |
| `parameter` | `s` | e.g. `"gainDb"`, `"opacity"` | Field on the target to fade |
| `targetValue` | `f` | parameter-dependent | Value at the end of the fade |
| `durationSeconds` | `f` | seconds, ≥ 0 | Fade duration |

### WaitCue (`type: "wait"`)

| Field | Type | Units / range | Meaning |
|---|---|---|---|
| `durationSeconds` | `f` | seconds, ≥ 0 | Time to wait before continuing |

### GroupCue (`type: "group"`)

| Field | Type | Units / range | Meaning |
|---|---|---|---|
| `mode` | `i` | 0 = FireAll, 1 = FireFirst, 2 = Timeline | How children are fired |
| `stepInterval` | `f` | seconds, ≥ 0 | Interval between staggered child fires |
| `childIds` | `s` (csv UUIDs) | — | Ordered ids of child cues |
| `childOffsets` | `s` (csv floats) | seconds | Per-child time offsets, parallel to `childIds` |

### MemoCue (`type: "memo"`)

No type-specific fields — inherits the base only.

### Targeting cues (`type: "start" | "stop" | "goto" | "pause" | "load" | "reset" | "devamp"`)

| Field | Type | Units / range | Meaning |
|---|---|---|---|
| `targetId` | `s` (UUID) | — | The cue this control cue acts upon |

### OscCue (`type: "osc"`)

| Field | Type | Units / range | Meaning |
|---|---|---|---|
| `address` | `s` | OSC path, e.g. `/track/1/mute` | OSC address pattern |
| `host` | `s` | hostname or IP | Destination host |
| `port` | `i` | 0 … 65535 | Destination port |
| `transport` | `i` | 0 = UDP, 1 = TCP | Transport protocol |
| `rawArgs` | `s` | csv tokens — `true`/`false`/`nil`/`inf` → typed tags; ints → `i`/`h`; floats → `f`; quoted strings → `s` | Auto-typed OSC argument list |

### LightCue (`type: "light"`)

| Field | Type | Units / range | Meaning |
|---|---|---|---|
| `universe` | `i` | typically 1 … | DMX universe number |
| `channels` | `s` (JSON map) | keys "1" … "512", values 0 … 255 | Channel → DMX value map |

### LightFadeCue (`type: "light-fade"`)

| Field | Type | Units / range | Meaning |
|---|---|---|---|
| `targetId` | `s` (UUID) | — | The LightCue to fade toward |
| `durationSeconds` | `f` | seconds, ≥ 0 | Fade duration |

### VideoCue (`type: "video"`)

| Field | Type | Units / range | Meaning |
|---|---|---|---|
| `screenIndex` | `i` | 0 … N-1 | Output screen index |
| `posX` | `f` | 0.0 … 1.0 | Surface X (normalized) |
| `posY` | `f` | 0.0 … 1.0 | Surface Y (normalized) |
| `posW` | `f` | 0.0 … 1.0 | Surface width (normalized) |
| `posH` | `f` | 0.0 … 1.0 | Surface height (normalized) |
| `opacity` | `f` | 0.0 … 1.0 | Surface opacity |
| `filePath` | `s` | absolute path | Video file. The soundtrack follows it |
| `loop` | `T` / `F` | — | Loop playback. The soundtrack follows it |
| `soundEnabled` | `T` / `F` | — | *(1.1.0)* Play the video's soundtrack through the audio engine. On for new video cues; off for shows saved before 1.1.0 |
| `sound.<field>` | as the audio field | — | *(1.1.0)* Any [AudioCue field](#audiocue-type-audio) of the soundtrack: `sound.gainDb`, `sound.pan`, `sound.fadeInSeconds`, `sound.fadeOutSeconds`, `sound.trimInSeconds`, `sound.trimOutSeconds`, `sound.outputDeviceId`, `sound.lightTriggers`, … (`filePath` and `loop` follow the video's own, so set those on the video) |

In the cue JSON the soundtrack appears as a nested `"sound"` object holding
the AudioCue fields (including `lightTriggers` when there are any).

### ImageCue (`type: "image"`)

| Field | Type | Units / range | Meaning |
|---|---|---|---|
| `screenIndex` | `i` | 0 … N-1 | Output screen index |
| `posX` … `posH`, `opacity` | `f` | as VideoCue | Surface placement and opacity |
| `filePath` | `s` | absolute path | Image file |

### TextCue (`type: "text"`)

| Field | Type | Units / range | Meaning |
|---|---|---|---|
| `screenIndex` | `i` | 0 … N-1 | Output screen index |
| `posX` … `posH`, `opacity` | `f` | as VideoCue | Surface placement and opacity |
| `text` | `s` | — | Displayed text |
| `fontPixelSize` | `i` | pixels, > 0 | Font pixel size |
| `textColor` | `s` | `#AARRGGBB` hex | Text colour |

### MidiCue (`type: "midi"`)

| Field | Type | Units / range | Meaning |
|---|---|---|---|
| `portName` | `s` | MIDI output port name | Destination MIDI port |
| `bytes` | `s` | hex string, separators ignored — `"90 3C 7F"` | Raw MIDI message bytes |

### MscCue (`type: "msc"`)

| Field | Type | Units / range | Meaning |
|---|---|---|---|
| `portName` | `s` | MIDI output port name | Destination MIDI port |
| `deviceId` | `i` | 0 … 127 (0x7F = all-call) | MSC device ID |
| `commandFormat` | `i` | e.g. 0x01 Lighting, 0x10 Sound, 0x7F All | MSC command format |
| `command` | `i` | e.g. 0x01 GO, 0x02 STOP, 0x03 RESUME | MSC command |
| `qNumber` | `s` | ASCII | Q_number field |
| `qList` | `s` | ASCII | Q_list field |
| `qPath` | `s` | ASCII | Q_path field |

---

## Recipe: mirror the cue list in real time

The standard pattern for a lighting console, secondary monitor, or any "show me what quewi is doing" app:

```python
from pythonosc.udp_client import SimpleUDPClient
from pythonosc.dispatcher import Dispatcher
from pythonosc.osc_server import BlockingOSCUDPServer
import json

QUEWI_HOST = "192.168.1.50"
QUEWI_PORT = 53535
MY_PORT    = 53536          # we listen here for replies + pushes

client = SimpleUDPClient(QUEWI_HOST, QUEWI_PORT)
cues = {}                   # cue_id → cue dict

def on_cues_reply(addr, json_str):
    for c in json.loads(json_str):
        cues[c["id"]] = c
    redraw()

def on_cue_changed(addr, cue_id, json_str):
    cues[cue_id] = json.loads(json_str)
    redraw()

def on_cue_added(addr, cue_id, row):
    client.send_message("/quewi/query/cue", [float(row)])

def on_cue_removed(addr, cue_id):
    cues.pop(cue_id, None)
    redraw()

def on_cue_state(addr, cue_id, state, number):
    print(f"Cue {number} ({cue_id}): {state}")
    # update your "now playing" indicator here

def on_workspace_changed(addr):
    cues.clear()
    client.send_message("/quewi/query/cues", [])

dispatcher = Dispatcher()
dispatcher.map("/quewi/reply/cues",               on_cues_reply)
dispatcher.map("/quewi/notify/cue/changed",       on_cue_changed)
dispatcher.map("/quewi/notify/cue/added",         on_cue_added)
dispatcher.map("/quewi/notify/cue/removed",       on_cue_removed)
dispatcher.map("/quewi/notify/cue/state",         on_cue_state)
dispatcher.map("/quewi/notify/workspace/changed", on_workspace_changed)

# 1. Subscribe first — that way you don't miss anything between
#    the initial pull and the subscription taking effect.
client.send_message("/quewi/subscribe", [])

# 2. Pull the initial state.
client.send_message("/quewi/query/cues", [])

# 3. Serve forever — replies and pushes both land here.
BlockingOSCUDPServer(("0.0.0.0", MY_PORT), dispatcher).serve_forever()
```

Same pattern works in any language with an OSC client.

---

## Recipe: build a cue from scratch

```python
client.send_message("/quewi/cue/add", ["audio", 4.0, "Bird outside"])
client.send_message("/quewi/cue/4/set/filePath",     "C:/sfx/sparrow.wav")
client.send_message("/quewi/cue/4/set/gainDb",       -3.0)
client.send_message("/quewi/cue/4/set/fadeInSeconds", 1.5)
client.send_message("/quewi/cue/4/set/loop",          True)
client.send_message("/quewi/workspace/save", [])
```

Every step is undoable through `/quewi/undo`.

---

## What's NOT yet exposed over OSC

So your controller doesn't try and fail silently:

- **Patch editing** — speaker patches, DMX universe patches, projection mapping are all GUI-only.
- **Preferences** — listen port/interface, theme, and keyboard shortcuts must be set on the quewi machine (the OSC port/interface are also overridable via the `osc/udpPort` / `osc/listenAddress` QSettings keys — see *Notes on the network*).
- **Script viewer & command palette** — the script window and the command-palette dispatch surface aren't on the wire.
- **Live lighting / video ride** — DMX is controllable per-cue (`light` / `light-fade` cues, `/set/channels`) and via `/quewi/lighting/blackout|fadeOut`, but there's no direct "set universe N channel C to value V" live verb yet; video supports `/set/opacity`, `/set/pos*` (stored) and `/quewi/video/fadeOut|stop`, but no live opacity-ride verb. Most operators automate these as cues instead.
- **Soundboard pad *editing*** — pads fire and layers switch over OSC, but binding a cue to a pad / restyling a pad is GUI-only.
- **Video / group "finished" push** — `/quewi/notify/cue/state finished` covers audio, light-fade, fade, wait, and all instant cue types. Video and group completion needs cue↔voice tracking on VisualCue and child completion bookkeeping on GroupCue respectively; those land in v1.1+.

Everything else — fire, navigate (next/previous/reset), add/remove/**move**/edit-any-field, switch lists, switch soundboard layers, ride a live mix (level/pan/seek), **set EQ/compressor/reverb/delay params (stored + live)**, lighting triggers, video ↔ audio conversion, soundboard → mic settings, open/save, undo/redo, and full query/subscribe — **is** on the wire. If you need one of the gaps above, file an issue on the repo.

---

## Notes on the network

Quewi binds UDP on **all IPv4 interfaces** (`0.0.0.0`) so any host on your network can reach it. For real shows:

- Use a wired backstage network that isn't on the public Wi-Fi.
- If you must use Wi-Fi, firewall the port so only your control surface's IP can reach quewi.
- The listen interface and port are configurable in Preferences → OSC; the QSettings keys are `osc/listenAddress` and `osc/udpPort` if you want to override from a script.

TCP/SLIP and WebSocket transports are wired but disabled by default — turn them on in Preferences → OSC → Advanced. Reply messages are sent over UDP only for now, regardless of which transport the request arrived on.
