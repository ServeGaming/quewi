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
`presence {cue}` (cue id or null), `go`, `panic`, `save`, `fileReq {path}`,
`resyncReq` (the guest dropped its own edits because editing is off, or it
drifted: please send a fresh snapshot), `bye`.

Host → guest: `welcome {guestId, hostName, showName, snapshot, state, people}`,
`refused {why}` (bad code / protocol / full; then close), `ops {ops, by}`,
`resync {snapshot}`, `state {standby, playing: [ids], locked, allowEdit,
allowGo, dirty, path}`, `people {people: [{id, name, cue, host}]}`,
`notice {text}`, `fileMissing {path}`, `bye {why}` (the host stopped sharing or
removed this guest; then it closes). File data uses kind 1 frames with header
`{path, offset, total}`, 256 KiB per chunk.

Beacon (UDP broadcast to 53561 every 1 s, plain JSON):
`{"quewiCollab":1, "name": <host computer name>, "show": <show name>, "port": <tcp port>}`.

## Files (step 3)

Guests keep cue payloads' `filePath` as the **host's** path (so nothing
round-trips a changed path). `audio::setPathResolver(fn)` lets the guest map a
host path to a local file: same path if it exists locally, else the cached copy
in `QStandardPaths::CacheLocation/collab/<sha1(hostPath)>/<fileName>`, else
empty (not available yet → the cue is not loaded, no error). When a file
arrives the guest re-prepares the cues that use it. The host serves only paths
that some cue in the workspace currently uses.

## Security

Join code: 6 random digits made when hosting starts, shown on the host. Wrong
code → `refused` and close; 5 wrong codes from one address → that address is
ignored for 60 s. Messages > 64 MiB close the connection. Only workspace edits,
presence, GO/Panic (when allowed), save and file reads for files in the show
are possible — no arbitrary paths, no other OSC-style commands.

## Testing

- `test_collab_mirror`: WorkspaceJson round trip; every edit kind → ops →
  applied to a second workspace → identical JSON; moves; echo suppression;
  undo on host.
- `test_collab_net`: host + 2 guests on localhost in one process: code,
  snapshot, edits both ways, 3-way convergence, lock → refused + resync, GO
  allowed / not, file transfer, presence, disconnect.
- End to end: two real quewi processes (offscreen), driven over OSC.
