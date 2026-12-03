#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QUuid>

#include <memory>

namespace quewi::core { class Workspace; class CueList; }

namespace quewi::collab {

// A whole workspace as one JSON object: the snapshot a guest gets on join.
// Carries exactly what ShowFile saves (keep the two in step):
//   { "name": s,
//     "lists": [ { "id", "name", "kind": "normal|soundboard|mix|matrix",
//                  "matrix": {...}  (Kind::Matrix only),
//                  "cues": [ { "id", "type", "payload" } ... ] } ... ],
//     "sections": { "patches": {...}, "script": {...}, "cart": {...},
//                   "mix": {...} } }
// Ids are braced QUuid strings. Cues are built with
// show::ShowFile::cueFromTypeAndPayload (unknown types → memo, as on load).
namespace WorkspaceJson {

QJsonObject toJson(const core::Workspace &ws);

// Fill an EMPTY workspace (no cue lists) from toJson() output. The undo stack
// stays empty and the workspace ends clean. Returns false (and leaves what it
// managed) if `json` isn't a snapshot (no "lists" array).
bool fromJson(const QJsonObject &json, core::Workspace &ws);

// Pieces, shared with WorkspaceMirror.
QString kindName(int kind);            // core::CueList::Kind as int → "normal"…
int     kindFromName(const QString &); // unknown → Normal
QJsonObject listMeta(const core::CueList &list);   // {id, name, kind, matrix?}
// Section by name: "name" (data is {"name": s}), "patches", "script", "cart",
// "mix". Unknown name → empty object / false.
QJsonObject section(const core::Workspace &ws, const QString &name);
bool applySection(core::Workspace &ws, const QString &name, const QJsonObject &data);
// Every section name, in a stable order.
const QStringList &sectionNames();

} // namespace WorkspaceJson
} // namespace quewi::collab
