#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QUuid>
#include <QList>
#include <QStringList>

#include "core/Workspace.h"   // QPointer<Workspace> needs the complete type

namespace quewi::core { class Workspace; class CueList; }
namespace quewi::cues { class Cue; }

namespace quewi::collab {

// Watches one Workspace and turns every change into ops (see
// docs/dev/collaboration.md, "Ops"); applies ops that came from elsewhere.
// Knows nothing about the network.
//
// Outgoing: ops are collected during one event-loop turn and emitted together
// as opsReady(batch). Cue changes are diffed against the last payload this
// mirror saw, so a Cue::changed that didn't change anything saved (audio
// decoding, a voice starting) emits nothing.
//
// Incoming: applyOps(). With `undo` set (the host) structural and field
// changes go through the workspace's undo stack inside one macro named
// `undoText`; sections and list metadata apply directly (as they do in the UI
// today). Without `undo` (a guest) everything applies directly and the mirror
// is "applying": its caches follow, but it emits nothing for those changes.
class WorkspaceMirror : public QObject {
    Q_OBJECT
public:
    explicit WorkspaceMirror(core::Workspace *ws, QObject *parent = nullptr);
    ~WorkspaceMirror() override;

    core::Workspace *workspace() const { return m_ws; }

    struct ApplyResult {
        bool ok = true;            // false: something didn't fit (unknown list/cue id…)
        bool structural = false;   // a cue was inserted/removed/moved, or lists changed
        bool listRemoved = false;  // a cue list was removed (the workspace's undo stack was cleared)
        QString error;             // first problem, for logs
    };
    ApplyResult applyOps(const QJsonArray &ops, bool undo, const QString &undoText = {});

    // Payload keys that are derived at runtime, not user edits (an audio cue's
    // durationSeconds once its file decodes; the same inside a video cue's
    // "sound"). The ONE list: they are never diffed, never sent, never cause
    // ops; received ones are applied harmlessly (fromPayload ignores them).
    // Dotted names address a key inside a nested object.
    static QStringList derivedKeys(const QString &cueType);
    static QJsonObject stripDerived(const QString &cueType, QJsonObject payload);

    // Does any op in this (outgoing) batch change something the user can edit?
    // (A cueSet of derived keys only does not.)
    bool hasRealChange(const QJsonArray &ops) const;

    // Emit whatever is queued now instead of waiting for the event loop
    // (tests; and before a guest disconnects).
    void flush();

    // While true nothing is emitted (caches still follow).
    void setMuted(bool muted) { m_muted = muted; }

signals:
    void opsReady(const QJsonArray &ops);

private:
    void attachList(core::CueList *list);
    void detachList(core::CueList *list);
    void attachCue(core::CueList *list, cues::Cue *cue);
    void onCueChanged(cues::Cue *cue);
    void onCueInserted(core::CueList *list, int row);
    void onCueAboutToRemove(core::CueList *list, int row);
    void onCueRemoved(core::CueList *list, int row);
    QJsonArray currentLists() const;
    void applyLists(const QJsonArray &desired);
    void onListsChanged();
    void onSectionChanged(const QString &name);
    void queue(const QJsonObject &op);
    void scheduleFlush();

    QPointer<core::Workspace> m_ws;
    QJsonArray m_pending;
    bool m_flushScheduled = false;
    bool m_muted = false;
    int  m_applying = 0;           // >0 while applying without undo
    QHash<QUuid, QJsonObject> m_lastPayload;   // cue id → last payload seen
    QHash<QUuid, QUuid> m_cueList;             // cue id → list id
    QJsonArray m_lastLists;                    // last "lists" op data
    QHash<QString, QJsonObject> m_lastSection; // section name → last data
    QHash<core::CueList *, QUuid> m_removing;  // aboutToRemoveCue → id, until cueRemoved
    QSet<core::CueList *> m_attached;
    int  m_holdLists = 0;                      // >0 while applyLists() runs: one "lists" op at the end
    QList<QUuid> m_announce;         // lists added with cues in them: send those cues once
};

} // namespace quewi::collab
