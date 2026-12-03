#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QUuid>

namespace quewi::core {

class Workspace;

// One human sentence for one op (or one move), for the edit history.
struct OpDescription {
    QUuid   cueId;     // null when the op is about a list / the show
    QUuid   listId;
    QString text;      // "Renamed cue 12 to Storm"
};

// Turns collaboration ops (see docs/dev/collaboration.md, "Ops") into words.
// Stateful: it remembers cue labels and list names from before each batch, so
// "Removed cue 9" and "Renamed list Main to Act 1" can say what they refer to.
// prime() it from the workspace BEFORE the first change it should describe
// (EditHistory::setWorkspace does); without that the first batch is described
// against the workspace as it is after the change (list renames then can't
// name the old name).
//
// Texts: "Renamed cue 12 to Storm", "Changed level, file on cue 12 Thunder",
// "Added cue 14 Rain", "Removed cue 9", "Moved cue 3", "Added list X",
// "Removed list X", "Renamed list Main to Act 1", "Reordered the lists",
// "Changed the mix channels"…
class OpsDescriber {
public:
    void prime(const Workspace *ws);
    void reset();
    bool primed() const { return m_primed; }

    QList<OpDescription> describe(const QJsonArray &ops, const Workspace *ws);

    // Payload key -> what the user calls it ("gainDb" -> "level"); unknown
    // keys come back as they are.
    static QString friendlyField(const QString &key);

private:
    struct CueInfo { double number = 0.0; QString name; QUuid list; };
    struct ListInfo { QUuid id; QString name; QJsonObject meta; };
    QString labelOf(const QUuid &id, bool withName, const Workspace *ws) const;

    bool m_primed = false;
    QHash<QUuid, CueInfo> m_cues;
    QList<ListInfo> m_lists;
};

// One-shot convenience: a fresh describer primed from `ws` as it is now.
QList<OpDescription> describeOps(const QJsonArray &ops, const Workspace *ws);

} // namespace quewi::core
