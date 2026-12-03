#pragma once

#include <QHash>
#include <QString>
#include <QStringList>
#include <QUuid>
#include <QVector>
#include <QWidget>

class QComboBox;
class QEvent;
class QLabel;
class QObject;

namespace quewi::ui {

// Who plays what, for the host: one menu each for Sound, Video (picture) and
// Lighting & control, listing this computer and every other machine the show
// knows. Plain data in, one signal out — it knows nothing about the network
// or the workspace.
//
// Role keys are exactly "sound", "video", "control".
class RolesEditor : public QWidget {
    Q_OBJECT
public:
    struct Machine {
        QUuid   id;
        QString name;
        bool    connected = false;
        bool    isHost = false;     // this computer
    };

    explicit RolesEditor(QWidget *parent = nullptr);

    // "sound", "video", "control" — in the order shown.
    static QStringList roles();
    // "Sound", "Video (picture)", "Lighting & control".
    static QString roleTitle(const QString &role);

    // Every machine the show knows, this computer (isHost) included. Machines
    // that aren't connected stay in the menus, greyed, with "— not here".
    // Safe to call whenever the people change: the choices are kept.
    void setMachines(const QVector<Machine> &machines);
    QVector<Machine> machines() const { return m_machines; }

    // Null id (or the host's own id) = this computer. Does not emit.
    void setAssignment(const QString &role, const QUuid &machineId);
    // Null = this computer.
    QUuid assignment(const QString &role) const;

signals:
    // The user picked a machine for a role. Null id = this computer.
    void assignmentChanged(const QString &role, const QUuid &machineId);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void rebuild();
    void refreshNote();
    QUuid normalised(const QUuid &id) const;
    const Machine *find(const QUuid &id) const;

    QVector<Machine>         m_machines;
    QHash<QString, QUuid>    m_assigned;     // role → machine, null = here
    QHash<QString, QComboBox *> m_combos;
    QLabel *m_explain = nullptr;
    QLabel *m_note = nullptr;
};

} // namespace quewi::ui
