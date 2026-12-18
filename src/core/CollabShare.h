#pragma once

#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QUuid>

namespace quewi::core {

// Which cue lists a host shares with guests (docs/dev/collaboration.md,
// Part 3). Everything is shared unless the host unticks it; only the
// exceptions are stored. Saved in the show file meta `collab_share_json`.
// NOT a synced section: guests never see it and can never change it.
class CollabShare : public QObject {
    Q_OBJECT
public:
    explicit CollabShare(QObject *parent = nullptr) : QObject(parent) {}

    bool isShared(const QUuid &listId) const { return !m_unshared.contains(listId); }
    void setShared(const QUuid &listId, bool shared);
    QSet<QUuid> unshared() const { return m_unshared; }
    void setUnshared(const QSet<QUuid> &ids);
    bool isEmpty() const { return m_unshared.isEmpty(); }   // everything shared

    // {"unshared": ["{uuid}", ...]}; empty object when everything is shared.
    QJsonObject toJson() const;
    void fromJson(const QJsonObject &o);

signals:
    void changed();

private:
    QSet<QUuid> m_unshared;
};

} // namespace quewi::core
