#pragma once

#include "core/OpsText.h"

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QObject>
#include <QString>
#include <QUuid>

namespace quewi::core {

class Workspace;

// Who changed what, in words (docs/dev/collaboration.md, Part 2). In memory
// for the app session; MainWindow clears it on New / Open. Fed from
// collaboration ops: addOps() describes a batch with OpsDescriber and appends
// one entry per change.
class EditHistory : public QObject {
    Q_OBJECT
public:
    struct Entry {
        QDateTime when;
        QUuid     whoId;      // the author's machine id
        QString   whoName;
        QUuid     cueId;      // null: about a list / the show
        QUuid     listId;
        QString   text;
    };
    struct Editor { QUuid id; QString name; };

    static constexpr int kCap = 5000;

    explicit EditHistory(QObject *parent = nullptr);

    // Tell it which workspace the ops will be about: caches its cue labels and
    // list names now, so the first batch can be described against "before".
    void setWorkspace(const Workspace *ws);

    // Describe `ops` (already applied to `ws`, or about to be: either works for
    // everything except a list's old name, see OpsDescriber) and append an
    // entry per change. Returns how many were added.
    int addOps(const QJsonArray &ops, const Workspace *ws, const QUuid &whoId, const QString &whoName);
    // One entry by hand (tests, or events that aren't ops).
    void addEntry(const Entry &e);

    const QList<Entry> &entries() const { return m_entries; }
    int count() const { return int(m_entries.size()); }

    // The last person to change this cue (id null = nobody has this session).
    Editor lastEditor(const QUuid &cueId) const { return m_last.value(cueId); }

    void clear();

signals:
    void entryAdded(int index);       // index in entries() right now
    void trimmed(int removedFromFront);   // the cap dropped the oldest entries
    void cleared();

private:
    QList<Entry> m_entries;
    QHash<QUuid, Editor> m_last;
    OpsDescriber m_describer;
};

} // namespace quewi::core
