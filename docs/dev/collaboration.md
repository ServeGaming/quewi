# Collaboration (host + join over the local network)

Matthew, 2026-12-03: "Same building during tech, work through every step and
don't finish until it is tested and completed." Design agreed in chat:

- One quewi **hosts** the show (the machine with the speakers and the desk). It
  holds the only real copy, runs every GO and saves the file.
- Others **join** over the LAN: they get a live mirror, see what's standing by
  and playing, and (if the host allows) edit. Every edit reaches everyone at
  once. No merging later; the host's copy wins.
- Not in scope: internet / cloud editing; two machines both running the show.

## Steps

1. **Join and watch** — snapshot on join, live updates, host's standby + what's
   playing on the guest, read-only.
2. **Edit from a guest** — edits go to the host and apply there (host's undo
   covers them, one undo step per batch, "Edit by <name>"); last change wins per
   cue field; presence (who is on which cue).
3. **Audio files** — the guest fetches the host's audio files it doesn't have,
   only files cues in the show use; waveforms and local audition then work.
4. **Safety** — 6-digit join code; Show Mode lock on the host makes every guest
   read-only; only the host GOs unless "Guests can GO" is on (then guests can
   GO and Panic).

## Architecture (`src/collab/`, library `quewi_collab`)

| Piece | Job |
|---|---|
| `WorkspaceJson` | Whole workspace ⇄ one JSON object (lists, kinds, matrix configs, cues, sections). The join snapshot. Mirrors ShowFile's content exactly. |
| `WorkspaceMirror` | Watches one Workspace and emits **ops** (JSON) for every change; applies incoming ops. No network. |
| `CollabProtocol` | Framing on TCP: `u32 length (BE)`, `u8 kind`, body. kind 0 = UTF-8 JSON object, kind 1 = file chunk (`u16 headerLen`, JSON header, raw bytes). |
| `CollabHost` | QTcpServer (default port 53560, falls back upward), join code, UDP beacon (53561), sessions, applies guest ops through the host's undo stack, broadcasts, serves files, host state, presence, permissions. |
| `CollabGuest` | Discovery (listens for beacons), connect + hello, snapshot, ops both ways, file cache, host state, presence. |
| `src/ui/Collab*` | Host / Join dialog, Collaboration panel (people, status), presence markers. |
| MainWindow | Menu (File → Host this show… / Join a show… / Leave), guest mode (swap in the mirror workspace, GO forwarding, Save → host), lock. |

## Ops (JSON objects, field `op`)

| op | fields | meaning |
|---|---|---|
| `cueSet` | `list`, `id`, `fields` | Payload keys that changed. A `null` value = key removed. |
| `cueInsert` | `list`, `after` (cue id or null = top), `id`, `type`, `payload` | A cue was added (or is the second half of a move). |
| `cueRemove` | `list`, `id` | A cue was removed (or first half of a move). |
| `lists` | `lists`: `[{id, name, kind, matrix?}]` in tab order | The set/order/names/kinds of cue lists. Receiver adds missing (empty), removes extra, renames, reorders, sets kind + matrix config. |
| `section` | `name` (`name`/`patches`/`script`/`cart`/`mix`), `data` | Whole section, last writer wins. |

Ids are braced QUuid strings (`QUuid::toString()`); kinds are `normal`,
`soundboard`, `mix`, `matrix`.

A mirror batches ops per event-loop turn (0 ms timer) and emits
`opsReady(QJsonArray)`. A `cueRemove` + `cueInsert` of the same id in one batch
is a **move**: the applier uses MoveCueCommand when it's on the undo stack (a
playing cue isn't destroyed).

**Echo rules.** The host applies guest batches with `applyOps(batch, undo)`
— *not* guarded — so its own mirror emits the resulting ops to every guest,
including the sender. Guests apply host ops guarded (`m_applying`): their
mirror updates its caches but emits nothing. A guest receiving its own echoed
change finds no difference → nothing happens.

**Guest undo.** Guests apply remote ops outside their undo stack. A remote
structural op (cueInsert/cueRemove/lists) clears the guest's undo stack (row
based commands would otherwise undo the wrong cue).

**Drift.** The host replies `{"op":"resync"}` + a fresh snapshot when a guest
batch can't apply (unknown id, edits not allowed). The guest replaces its mirror.

## Session messages (kind 0 JSON, field `op`)

Guest → host: `hello {name, code, protocol: 1, appVersion}`, `ops {ops: [...]}`,
`presence {cue}` (cue id or null), `go`, `panic`, `save`, `fileReq {path, size?, mtime?}`,
`resyncReq` (the guest dropped its own edits because editing is off, or it
drifted: please send a fresh snapshot), `bye`.

Host → guest: `welcome {guestId, hostName, showName, snapshot, state, people}`,
`refused {why}` (bad code / protocol / full; then close), `ops {ops, by}`,
`resync {snapshot}`, `state {standby, playing: [ids], locked, allowEdit,
allowGo, dirty, path}`, `people {people: [{id, name, cue, host}]}`,
`notice {text}`, `fileMissing {path}`, `fileSame {path}`, `bye {why}` (the host stopped sharing or
removed this guest; then it closes). File data uses kind 1 frames with header
`{path, offset, total, size, mtime}`, 256 KiB per chunk.

Beacon (UDP broadcast to 53561 every 1 s, plain JSON):
`{"quewiCollab":1, "name": <host computer name>, "show": <show name>, "port": <tcp port>}`.

## Files (step 3)

Guests keep cue payloads' `filePath` as the **host's** path (so nothing
round-trips a changed path). `audio::setPathResolver(fn)` lets the guest map a
host path to a local file: same path if it exists locally (kept as is: the
guest can't know the host's size before fetching, so a different file at the
same path on the guest's machine wins), else the cached copy in
`QStandardPaths::CacheLocation/collab/<sha1(hostPath)>/<fileName>`, else empty
(not available yet -> the cue is not loaded, no error). When a file arrives the
guest re-prepares the cues that use it.

Staleness: the first chunk header carries `size` and `mtime` (ms); the guest
keeps them in `<cached file>.meta`. Once per connection per path the guest asks
(`fileReq`, with its cached `size`/`mtime` if it has a copy and uses the copy
meanwhile); the host answers `fileSame {path}` if they match, otherwise streams
the file, which replaces the cached one. `fileMissing` makes the guest forget
the request; the same path is not asked for again within 10 s.

## Security

Join code: 6 random digits made when hosting starts, shown on the host. Wrong
code -> `refused` and close; 5 wrong codes from one address -> that address is
ignored for 60 s (checked when a connection opens **and** when its hello
arrives, so a burst of already-open connections can't dodge it).

Before a guest has joined: at most 8 unauthenticated connections (3 per
address), a frame may be at most 64 KiB, and no valid hello within 5 s closes
the connection. After joining frames up to 64 MiB are allowed.

Edits, `save` (needs edit rights and no lock), GO/Panic (when allowed) and file
reads are the only things a guest can do. A guest may request at most one full
resync per 2 s (more are answered once the window is over); presence updates
are coalesced to one `people` broadcast per 200 ms.

**Files a guest can read.** The host serves a path only if it is on the host's
allow-list: every `filePath` (any depth, objects and arrays) present when
hosting started or when `setWorkspace` was called, plus those introduced by the
**host's own** edits (changes its mirror sees that did not come from applying a
guest batch; the first half of a move doesn't count). A path a guest's ops put
into a cue is never servable unless it was already allowed. On top of that: no
UNC / network paths (`\\...`, `//...`), absolute local paths only, a regular
file, and a media extension (audio: wav aif aiff mp3 m4a aac flac ogg opus wma
caf; video: mp4 mov m4v mkv avi webm wmv; images: png jpg jpeg gif bmp tif tiff
webp). Per guest: up to 4 files stream at once, up to 64 requests wait; beyond
that the answer is `fileMissing` (the guest asks again later). Messages
> 64 MiB close the connection.

**Derived payload keys.** Values a cue computes at runtime (an audio cue's
`durationSeconds` once its file decodes; `sound.durationSeconds` in a video
cue) are listed in `WorkspaceMirror::derivedKeys(type)`. They are never diffed
or sent; if received they are applied harmlessly. (A fade/wait cue's
`durationSeconds` is a real edit and is not in the list.) A read-only guest
asks for a resync only when a dropped op holds a real edit, at most every 2 s.

**Undo.** Whenever a batch removes a cue list (either mode) that workspace's
undo stack is cleared afterwards: its commands hold raw `CueList*`.

## Testing

- `test_collab_mirror`: WorkspaceJson round trip; every edit kind → ops →
  applied to a second workspace → identical JSON; moves; echo suppression;
  undo on host.
- `test_collab_net`: host + 2 guests on localhost in one process: code,
  snapshot, edits both ways, 3-way convergence, lock → refused + resync, GO
  allowed / not, file transfer, presence, disconnect.
- End to end: two real quewi processes (offscreen), driven over OSC.

---

# Part 2 (2026-12-03): shared outputs, names, edit history

Matthew: "make a shared workspace also share outputs. So one computer can be
for tracks and another for projections and use the same show file but one can
output the sound to its respective output … funny generated names that display
somewhere on the corner so we know who is who making edits … any edits made by
any computer I want to be able to see in a view mode … toggled in view."

## Identity: each computer has a funny name

- `collab::Identity` (src/collab/Identity.h/.cpp): a persistent machine id
  (QUuid) and a generated name like "Brave Otter" / "Velvet Heron"
  (adjective + animal, ~60 × ~60 words, theatre-safe), both stored in
  QSettings `collab/machineId`, `collab/myName` on first run. The name can be
  changed (the Join dialog's name field writes it). `colorFor(id)` is
  ui::CollabPanel::colorFor (same colour everywhere).
- Shown always: a small chip in the status bar's right corner (dot in the
  person's colour + name); clicking it opens the Collaboration panel.
- hello carries `machineId`; Person gains `machineId` (people lists, presence
  and history use it). A guest's session id stays as is.

## Outputs: who plays what

- Roles: `sound` (audio cues and a video cue's soundtrack), `video` (video,
  image, text cues — the picture), `control` (OSC, MIDI, MSC, light,
  light-fade, mix/DCA cues). Everything else (group, wait, memo, goto,
  start/stop/pause/load/reset/devamp/fade) is logic that runs on the host, but
  a targeting cue's ACTION runs where its target plays.
- The show stores an assignment `role → machineId` in a new workspace section
  `outputs` (saved in the show file meta `outputs_json`, synced by the mirror
  like the other sections; WorkspaceJson + ShowFile both learn it). Unassigned
  role = the host plays it (today's behaviour). Assigned to a machine that
  isn't connected = the host plays it and says so once in the status line
  ("Sound is set to Brave Otter, who isn't here — playing here").
- The host stays the only GO: GoEngine gets a router
  `std::function<QUuid(const cues::Cue *)>` returning the machine that plays a
  cue's action (null = here). In doFire, before the per-type action, if the
  router names another machine: CollabHost sends `{"op":"run","cue":id}` to
  that guest and the host does NOT run the action locally; everything else
  (pre-wait, continue, auto-follow, groups) stays on the host.
- Guest on `run`: fires the cue's action with its own GoEngine in a
  "remote action" mode (no pre-wait, no continue/follow, no linked fires) —
  this is the one exception to "a guest's copy never fires". It reports
  `{"op":"cueEvent","cue":id,"event":"finished"}` when the action ends
  naturally (audio/video end), and `{"op":"playing","cues":[ids]}` when its
  playing set changes. The host turns finished into GoEngine cueFinished (so
  auto-follow works) and merges playing into HostState.playing.
- Panic / Fade All / Pause / Resume on the host are also sent to every guest
  that has a role (`{"op":"transport","what":"panic|fadeAll|pause|resume"}`),
  and a guest's role machine obeys them locally.
- The Collaboration dialog (host) shows the three roles with a menu each:
  "This computer (<name>)" or any connected/known machine by name.

## Edit history

- `core::EditHistory` (src/core/EditHistory.h/.cpp, QObject): entries
  `{when, whoId, whoName, cueId, listId, text}` (capped 5000, in memory for the
  app session; cleared on New/Open). `text` is human: "Renamed cue 12 to
  Storm", "Changed gain on cue 12 Thunder", "Added cue 14 Rain",
  "Removed cue 9", "Moved cue 3", "Renamed list Main to Act 1", "Changed the
  mix channels". Built from mirror ops by `collab::describeOps(ops, ws)`.
- Fed from: no session → a local WorkspaceMirror (author = me); hosting →
  CollabHost signal `changesApplied(ops, whoId, whoName)` for the host's own
  edits and each guest batch; joined → CollabGuest signal for received ops
  with their author (skipping echoes of my own edits, `byId == myId`), plus my
  own mirror's ops as me. Host ops messages carry `by` and `byId`.
- `lastEditor(cueId)` → (id, name) for the optional cue-list column
  "Edited by".
- View menu: "Edit History" (the History dock, toggle) and "Show who edited
  each cue" (the column).

## Part 2 as built (protocol + code map)

- Messages added. Guest → host: `hello` gains `machineId`; `playing {cues:[ids]}`
  and `cueEvent {cue, event:"finished"}` (only listened to from a machine that
  holds a role). Host → guest: `welcome` gains `hostMachineId`; people entries
  gain `machineId`; `ops` carries `by` (name) and `byId` (machine id of the
  author); `run {cue, part:"all|picture|sound"}`; `transport {what:"panic|fadeAll|
  pause|resume", seconds}`. `run` / `transport` exist only host → guest: a guest
  that sends them is ignored. `cueRemove` ops also carry `number` and `name`
  (for the history; appliers ignore them).
- Code: `collab::Identity`, `collab::routeCue` / `roleForCue` (Roles.h),
  `core::OutputRoles` (`Workspace::outputRoles()`), `core::EditHistory` +
  `core::OpsDescriber` / `describeOps` (OpsText.h, in core so EditHistory can use
  it), `CollabHost::route / sendRun / sendTransport / remotePlaying / machines`,
  `GoEngine::setRouter / fireRemoteAction / applyTransport / noteRemoteFinished`.
  The host's Panic / Fade All / Pause / Resume are forwarded from inside GoEngine
  (`setTransportForwarder`), so every way of triggering them reaches the guests.
- Known limits: mix (DCA) cues are role "control" but their console action runs
  from MainWindow, so they are not routed; a machine that drops while playing a
  cue for the host never reports it finished (an auto-follow after it waits); a
  video cue split over two machines advances on whichever half ends first.
- Tests: `test_collab_net` (identity, history feed, roles, absent machine, split
  video, guests can't run), `test_collab_mirror` (outputs section, show file,
  Identity), `test_edit_history`, `test_go_remote`, e2e roles block.

# Part 3 (2026-12-18): guests GO their own cue, shared lists, per-cue "plays on"

Asked for after the first Windows host → MacBook guest test: a guest could only
fire the host's next cue; every list was shared; a cue could only go where its
role went.

## Guests GO their own next cue

- A guest's GO (main GO, or a per-list GO button) sends
  `go {cue, list}`: the cue standing by **on the guest** (its own playhead in
  that list, `m_listStandby` included). The host checks the guest may GO and
  that the list is shared, then emits `CollabHost::goCueRequested(byName, cue,
  list)`; `MainWindow::collabFireGuestCue` fires exactly that cue through
  `GoEngine::fire` (routing, pre-wait, continue/follow as usual). The host's
  own playhead does not move. The guest moves its own playhead on
  (`GoEngine::standbyAfter`, or a Goto's target) the moment it sends.
- Host setting, in the host dialog under "Guests can GO": **A guest's GO
  fires: their own next cue** (default) **/ the host's next cue** (the 1.3.5
  behaviour: `go` → the host's standby, the guest's playhead stays put).
  Stored in QSettings `collab/guestGoOwn` (per computer, not per show) and
  sent to guests as `state.guestGo: "own" | "host"`. Env
  `QUEWI_COLLAB_GUEST_GO=host|own` overrides it at start (tests).
- Panic stays global: its own `panic` message, unchanged.
- Code: `CollabGuest::requestGo(cue, list)`, `CollabGuest::goFiresOwnCue()`,
  `HostState::guestGoOwn`, `MainWindow::collabGuestGo` (MainWindowCollab3.cpp),
  the joined branches at the top of `onGoRequested` / `onListGoRequested`.

## Sharing only some lists

- `core::CollabShare` (`Workspace::collabShare()`): the set of lists the host
  does NOT share (empty = everything shared, the default; new lists are
  shared). Saved in the show meta `collab_share_json` (`{"unshared":[ids]}`,
  only when something is unshared). Not a synced section: guests never see it.
- All filtering is on the host (`CollabHost`):
  - the snapshot (`welcome`, `resync`) is `guestSnapshot()`: the show minus
    unshared lists;
  - outgoing ops (`filterOutgoing`): cue ops in unshared lists dropped, the
    `lists` op lists only shared lists;
  - incoming ops (`filterIncoming`): cue ops aimed at an unshared list are
    dropped (the guest gets a notice and a resync); a guest's `lists` op has
    the host's unshared lists put back at their host positions so applying it
    never removes them;
  - files: `canServe` also needs the path to be used by a cue in a shared list;
  - GO: `go {cue, list}` on an unshared list is refused with a notice.
- Changing the selection live (`onShareChanged`): flush what's queued (filtered
  by what guests had), then broadcast one `ops` batch with `share: true`: a
  `lists` op with the new shared lists, plus a `cueInsert` for every cue of each
  newly shared list. New guests ignore `share: true` batches in Edit History.
- Nothing shared at all: guests get one empty placeholder list,
  id `{6b1f0a52-3c1e-4f7e-9b0d-5a8e2c4d1f00}`, "Nothing shared" (a guest can't
  have zero lists). Edits to it are refused.
- UI: `ui::ShareListsEditor` (a checkable list, "Name · Kind": Cue list /
  Soundboard / Mix (DCA) / Matrix) under **SHARED WITH GUESTS** in the host
  dialog and in the Collaboration panel (host only). `MainWindow::refreshShareLists`
  / `wireShareLists`.
- Known limits: the cart (soundboard grid) and mix (channels / ensembles)
  sections still sync whole even if a soundboard or mix list is unshared;
  `state.standby` / `state.playing` can name a hidden cue (guests just can't
  show it); presence is unaffected.

## Per-cue "plays on"

- Cue fields `playsOn` (`""` = by role, `"host"` = the host, or a machine id
  `{uuid}`) and `playsOnName` (last-known name, for showing when that computer
  isn't here). Base `Cue` fields, so they sync, undo, save, and work through
  `/quewi/cue/N/set/playsOn`. Only in the payload when set (older quewis read
  the same payload; a 1.3.5 copy drops them).
- Routing: `collab::routeCue(ws, cue, machineFor, override)` asks the override
  first for output cues (audio, video, image, text, osc, midi, msc, light,
  light-fade; a targeting cue asks about its target). `CollabHost::route`'s
  override: `"host"` or the host's own id → here; a connected guest → that
  guest; anyone else → falls back to the role (then the host), with a notice
  once per cue: "<cue> is set to play on <name>, who isn't here — playing it
  by role instead". Logic cues (memo, wait, group, goto, ...) never move.
- A guest that plays a cue through plays-on without having a role is marked
  `runsForUs`: its `playing` / `cueEvent` reports are listened to and Panic /
  Fade All / Pause / Resume reach it.
- UI (the Inspector is being redesigned, so not there yet): cue list
  right-click **Plays on ▸** (Default (by role) / This computer (the host) /
  each computer; applies to every selected output cue as one undo step), and
  an optional cue-list column **Plays on** (Preferences → Cue List → Visible
  columns). `ui::PlaysOnPicker` is a self-contained combo for the Inspector:

  ```cpp
  // in the Inspector's common section (MainWindow passes the machines in)
  auto *pick = new ui::PlaysOnPicker(this);
  pick->setMachines(mainWindow->playsOnMachines());   // refresh when people change
  pick->setValue(cue->playsOn(), cue->playsOnName()); // on cue change; emits nothing
  connect(pick, &ui::PlaysOnPicker::valueChosen, this,
          [=](const QString &value, const QString &name) {
      mainWindow->applyPlaysOn({cue}, value, name);    // one undo step, both fields
  });
  ```

## Part 3 as built (protocol + compatibility)

- Protocol version stays 1; everything is additive.
  - Guest → host: `go` gains optional `cue` and `list` (ids).
  - Host → guest: `state` gains `guestGo: "own" | "host"`; `ops` may carry
    `share: true`.
  - Cue payloads may carry `playsOn` / `playsOnName`.
- New guest + 1.3.5 host: no `guestGo` in the state → treated as "host"; the
  guest sends a plain GO and doesn't move its playhead (old behaviour).
- 1.3.5 guest + new host: its `go` has no cue → the host's standby fires;
  sharing works (it's all host-side), but a 1.3.5 guest lists share changes
  in its Edit History; a 1.3.5 guest sent `run` via plays-on plays it.
- Per-cue plays-on needs a new host (a 1.3.5 host ignores the fields).
- Tests: `test_collab_net` (guestGoNamesItsOwnCue, unsharedListNeverReachesGuests,
  unsharingLiveRemovesAndResharingRestores, unsharedFilesAreNotServed,
  playsOnRoutesEachCue, playsOnAbsentMachineFallsBackToRole),
  `test_collab_mirror` (show file round-trip of the share set and plays-on,
  plays-on as a cueSet, parsePlaysOn, HostState guestGo), `test_collab_ui`
  (share editor, PlaysOnPicker, host dialog / panel), e2e
  `tests/e2e/collab_part3.py` (OSC 53681-53684, collab port 53690; test hooks
  `/quewi/test/guestGoMode i`, `/quewi/test/share s i`, `/quewi/test/showList s`,
  `/quewi/test/playsOn f s`, `/quewi/test/collabState`).
