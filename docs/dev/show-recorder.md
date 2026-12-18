# Show Recorder — multitrack recording of a performance (design)

Matthew's ask (2026-12-18), for a sound engineer: record a performance from
the console and get **all the stems in one file that can still be managed** —
no Reaper, no render steps. "Choose where it saves (an external SSD)", and
"support timecode and all the metadata in the world possible". First real
test: Matthew's **Yamaha DM7 over USB into his MacBook**; the engineer's
show rig is an **Allen & Heath on a Mac**.

Every one of the target consoles (A&H SQ/Qu/CQ/dLive/Avantis, Behringer
X32/Wing, Midas M32/HD96, Yamaha DM7/DM3/TF/CL/QL) gives the computer one
multichannel audio device over USB or Dante. On macOS those are Core Audio
devices that Qt Multimedia's `QAudioSource` opens with every channel. (Windows
needs ASIO for >2ch on most of them — **not in this phase**; the recorder works
on Windows with any device WASAPI exposes, which is enough for tests.)

## Phases

1. **Record** (this phase): Tools → Record Show…. Pick the input device, the
   channels, the folder (any drive — external SSD), the timecode source; name
   the channels; press Record. One multichannel Broadcast WAV (RF64 past 4 GB)
   with every metadata standard we can write, a marker at every GO, and
   sidecar files. Crash-safe.
2. **Manage** (next): open a recording in quewi — a fader / mute / solo /
   pan per stem, waveform lanes with the GO markers, jump to a cue, export a
   stereo mix or split stems (WAV per stem) in one click.
3. **Virtual soundcheck** (after): play the stems back out of the same device
   to the console's USB returns.

## Phase 2 in detail (Matthew, 2026-12-18)

> "the point of this is that it can record separate stems but also that those stems are
> automatically in one file that can be also separated back into stems inside quewi and
> have our audio editor built into that."

Contract: `src/record/RecordingSession.h`. Decisions:

* **One file stays the source of truth.** Opening a take never rewrites the WAV. Every
  change — stem names, gain, pan, mute, solo, colours, and audio-editor edits (trims,
  fades, gain, effects, cut-outs) — is a non-destructive *mix* saved in the `.quewirec`
  under `"mix"`, applied when playing or exporting. Undo/redo throughout.
* **Nothing is decoded whole** (3 h × 32 stems = 66 GB as float). Playback streams from
  the WAV; waveform lanes come from a peak cache `<take>.quewirec.peaks` (built in the
  background on first open, reused after, rebuilt when stale). A stem is extracted to a
  cached mono file only when opened in the audio editor or exported.
* **The window** (File → Open Recording…, Tools → Recordings…, double-click a
  `.quewirec`, the Record Show window's "Open last take"): a lane per stem (waveform,
  name, colour, M/S, fader, pan, level meter), a timecode ruler, the GO/manual/dropout
  markers as flags (click = jump; the marker list doubles as a cue index: "Q 23 ·
  Defying Gravity"), transport (play/stop/loop selection, spacebar), drag a range across
  the ruler, zoom from whole show to samples.
* **Our audio editor, built in:** "Edit stem…" (double-click a lane, or a range on it)
  opens quewi's audio editor on that stem/range; when it closes, its edits are stored on
  the stem and shown on the lane (edited badge; "Revert stem").
* **Separate back into stems:** Export → *Stems* (one mono BWF per stem, chosen stems,
  whole take or the selection, edits applied or raw), *Mixdown* (stereo), *Multitrack*
  (one poly BWF of chosen stems). Every export keeps timecode (TimeReference shifted to
  the range), names, iXML, INFO and the markers inside the range. "Make a cue from the
  selection" mixes a range to a file and adds an audio cue for it.
* **Record-time option**: "Also save each channel as its own file"
  (`RecorderSettings::alsoPerChannelFiles`), for engineers who want stems on disk straight
  away; the one poly file is still written.
* Phase 3 (virtual soundcheck) plays these stems back out to the desk's USB returns.

### Phase 2 — the engine (`src/record/RecordingSession.cpp`)

* **Opening.** A `.quewirec` (its `path`) or a `.wav` (its sidecar if there is one). A
  bare poly WAV from another app works too: names from iXML `TRACK_LIST`, else "Ch n";
  cue points become markers; PCM 16/24/32 or float, RF64. Saving such a take writes it
  a sidecar of its own (finalized, so recovery leaves it alone).
* **Peak cache** `<take>.quewirec.peaks` (or `<wav>.peaks`; falls back to the cache dir
  if the folder is read-only). Header `QWPEAKS1` v1 with channels/frames and the WAV's
  size + mtime (stale → rebuilt); three levels (256 / 4096 / 65536 samples per block) of
  int16 min/max per channel; built on a worker into `.tmp`, renamed when done, mapped.
  Below 64 samples per pixel the WAV is read directly.
* **Mix** saved under `"mix"` in the sidecar (other keys kept; `meta::writeJson` also now
  keeps keys it doesn't produce, so recovery can't drop the mix). QUndoStack; a fader
  drag (gain/pan of one stem) merges into one step; clean index = saved.
* **Edited stems.** `edits = {version, from, to, model}`. When edits are committed (or a
  take with edits is opened) the stem's range is rendered on a worker from the take's own
  samples through `AudioEditorRenderer` into memory (a "bake"); playback, peaks and
  exports use the bake inside `[from, to)` and the raw take outside it. Effect tails past
  `to` are cut. One edit range per stem: editing another range opens the union, with the
  old edit moved into place. Bakes are in RAM (float mono) — fine for songs, heavy for a
  whole 3 h stem.
* **Editor extraction** to `QStandardPaths::CacheLocation/recordings/<take> <hash>/stem NN
  F-T.wav` (never beside the take — that's often the show SSD). The cue-less
  `AudioEditorWindow(model, title)` emits `editingFinished(model)` on close →
  `commitStemEdits`.
* **Playback**: reader thread → block ring → `QAudioSink` pull device on quewi's main
  output (`audio/defaultOutputDeviceId`) unless an id is given; gains/pan/mute/solo are
  atomics read per block; meters post-fader, pre-mute; linear resampling if the device
  rate differs (untested on hardware). Tests use `hooks().playbackWithoutDevice`.
* **Export** on a worker to `<name>.part`, renamed when done (cancel removes it). Stems
  never overwrite (" (2)"). Stems/Multitrack apply edits (unless `applyEdits` is false)
  but not faders; Mixdown applies everything. TimeReference + `from`, markers in range
  shifted, iXML names, INFO.
* **Per-channel files** at record time: `"<take> - 01 Kick.wav"` beside the take, listed
  in the sidecar's `channelFiles`, finalized with the same cues/timecode; recovery
  finalizes them too.

## Phase 1 in detail

### The file

`<folder>/<Show> <yyyy-MM-dd> <Performance> T<take>.wav` (characters illegal on
any OS replaced with `-`; take auto-increments so nothing is ever overwritten).

* **Audio**: `WAVE_FORMAT_EXTENSIBLE`, N channels (1–128), the device's rate,
  **24-bit PCM** (default) or 32-bit float. `dwChannelMask = 0` (stems are
  not speakers).
* **RF64**: written as RIFF with a 28+ byte `JUNK` placeholder right after
  `WAVE`; if the data passes 4 GiB the placeholder becomes `ds64` and the
  header `RF64` on finalize (EBU Tech 3306).
* **bext** (EBU Tech 3285 v2): Description (show · venue · performance),
  Originator "quewi", OriginatorReference (unique, 32 chars), OriginationDate
  / Time (local, start of recording), **TimeReference** = timecode at the first
  sample, as samples since midnight, UMID (SMPTE 330M basic UMID, 32 bytes +
  zero padding), loudness fields 0x7FFF ("not computed"), CodingHistory
  `A=PCM,F=48000,W=24,M=multi,T=quewi <version>;<device>`.
* **iXML** (iXML 2.10): PROJECT (show), SCENE (performance), TAKE, TAPE
  (= date reel), NOTE, CIRCLED false, FILE_UID, SPEED (MASTER_SPEED,
  CURRENT_SPEED, TIMECODE_RATE e.g. `30000/1001`, TIMECODE_FLAG `DF`/`NDF`,
  FILE_SAMPLE_RATE, AUDIO_BIT_DEPTH, DIGITIZER_SAMPLE_RATE,
  TIMESTAMP_SAMPLE_RATE, TIMESTAMP_SAMPLES_SINCE_MIDNIGHT_HI/LO),
  TRACK_LIST (TRACK_COUNT, per track CHANNEL_INDEX, INTERLEAVE_INDEX, NAME,
  FUNCTION), HISTORY (ORIGINAL_FILENAME), FILE_SET (TOTAL_FILES 1,
  FAMILY_UID, FILE_SET_INDEX A), LOCATION (LOCATION_NAME = venue), USER
  (free text: engineer, console, device, quewi version, the cue log).
* **Markers**: `cue ` chunk (one point per marker, dwSampleOffset = sample
  frame) + `LIST/adtl` with `labl` ("Q 23 · Defying Gravity") and `note`
  (timecode · list · who). Reaper, Pro Tools (via import), Logic, Audition,
  WaveLab, BWF MetaEdit all read these.
* **LIST/INFO**: INAM (title), IPRD (show), IART (engineer), ICMT (notes),
  ICRD (date), ISFT ("quewi x.y.z"), ISRC/IENG as fitting.
* Chunk order: `RIFF/RF64 · WAVE · JUNK(ds64 slot) · fmt · bext · iXML ·
  LIST-INFO · JUNK pad to 4 KiB · data … · cue · LIST-adtl`. Metadata that
  only exists at the end (markers, final iXML) goes **after** `data`; the
  pre-data iXML is written at start with fixed padding so it can be
  rewritten in place at finalize.

### Not in the .quewi — its own files (decided 2026-12-18)

A take is ~16 GB/hour at 32 ch, so it never goes inside the show file (that
would break autosave, the crash journal and collaboration sync). The audio is
a **standard `.wav`** so any DAW opens it without quewi. Next to it, a small
**`.quewirec`** file (JSON) is quewi's "recording session": the metadata and
markers now, and in phase 2 the stem mixer's state (faders, mutes, solos,
export settings). Double-clicking a `.quewirec` opens the recording in quewi
(file association in phase 2). The show file may later keep a *list of links*
to its recordings — never the audio.

### Sidecars (same base name)

* `.quewirec` — JSON, everything: settings, channel names, device, rate, format, start
  wall-clock (UTC + local), timecode source/rate/start, every marker (sample,
  seconds, timecode, kind, cue number/name/list, who), every dropout (sample,
  frames lost), disk, quewi version, end reason.
* `.csv` — markers: `#,Name,Start(timecode),Start(seconds),Sample,Kind` —
  imports into Reaper's Region/Marker Manager and spreadsheets.
* `.txt` — a human cue log ("19:32:04:12  Q 23  Defying Gravity").

### Timecode

Rates: 23.976, 24, 25, 29.97 NDF, 29.97 DF, 30, 50, 59.94 NDF/DF, 60.
Sources:
* **Time of day** (default) — the system clock at the first sample.
* **Free run** from a set start (e.g. `01:00:00:00`).
* **LTC** decoded from one recorded input channel (the console or a TC
  generator feeds it) — the start TC is the LTC value at the first sample,
  extrapolated back; jumps/drops are logged as markers of kind `tc`.
* **MTC** from a MIDI input (quarter-frame + full-frame).
If the chosen external source isn't present when recording starts, fall back
to time of day and say so (marker + json). The live TC shows in the window.

### Safety

* Audio arrives on a capture thread (never the GUI thread) into a lock-free
  ring; a writer thread drains it to disk. GUI stalls can't drop audio.
* Every ~2 s the writer patches the RIFF/data sizes so a crash or pulled
  cable leaves a playable file; on next launch an unfinalized recording
  (`.quewirec` says `"finalized": false`) is repaired from its length.
* Dropouts (ring overflow, device gap) are counted, logged and marked.
* Refuses to start if the folder is missing (SSD unplugged) or not writable;
  shows free space and **time left** (from channels × rate × bytes); warns
  at 15 min left, stops cleanly at 1 GB free.
* Folder: QSettings `record/folder` per computer; default
  `~/Music/quewi Recordings`.

### Where it hooks into quewi

* GO / cue start → marker (`kind: "go"`, cue number + name + list + who —
  includes a collab guest's GO). Panic, Fade All, Stop → markers.
* Manual marker: a button, hotkey (`Ctrl+M` in the recorder window), OSC.
* OSC: `/quewi/record/start`, `/quewi/record/stop`, `/quewi/record/marker [s]`,
  `/quewi/query/record` → state json.
* Channel names: typed in the window; prefilled from the Mix show's channel
  names (`mix::MixShow`) where it has them; remembered per device.

### Code

* `src/record/` → library `quewi_record` (Qt Core + Multimedia, no Widgets):
  `Timecode`, `LtcDecoder`, `MtcDecoder`, `BwfWriter` (+ reader for tests and
  recovery), `RecordingMeta`, `ShowRecorder` (the engine the UI drives).
* `src/ui/RecorderWindow.*` (Fable) — the window.
* Tests: `test_record_formats` (writer/reader round trip, RF64 via a lowered
  threshold, markers, iXML/bext fields, recovery), `test_record_timecode`
  (rates, DF math, LTC encode→decode, MTC), `test_show_recorder` (engine with
  a fake source), e2e `tests/e2e/show_recorder.py`.
