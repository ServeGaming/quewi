#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUuid>

namespace quewi::core {

// Which computer plays what when a show is shared (docs/dev/collaboration.md,
// Part 2): role ("sound", "video", "control") -> the machine id of the quewi
// that plays it. No entry = the host plays it. Names are remembered beside
// the ids so "Sound is set to Brave Otter, who isn't here" can be said (and
// the role menu can list machines that aren't connected right now).
// Saved in the show file meta `outputs_json`, synced as the "outputs" section.
class OutputRoles : public QObject {
    Q_OBJECT
public:
    explicit OutputRoles(QObject *parent = nullptr) : QObject(parent) {}

    static const QStringList &roleNames();   // sound, video, control

    QUuid   machineFor(const QString &role) const { return m_roles.value(role); }
    QString nameFor(const QUuid &machine) const { return m_names.value(machine); }
    // Null machine = back to "the host plays it".
    void setRole(const QString &role, const QUuid &machine, const QString &name = {});
    QHash<QString, QUuid> roles() const { return m_roles; }
    bool isEmpty() const { return m_roles.isEmpty(); }
    void clear();

    // {"roles": {role: "{uuid}"}, "names": {"{uuid}": "Brave Otter"}}; empty
    // object when nothing is assigned. fromJson replaces everything and emits
    // changed() only if that differs.
    QJsonObject toJson() const;
    void fromJson(const QJsonObject &o);

signals:
    void changed();

private:
    QHash<QString, QUuid> m_roles;
    QHash<QUuid, QString> m_names;
};

} // namespace quewi::core
