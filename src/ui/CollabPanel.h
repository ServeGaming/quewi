#pragma once

#include "collab/CollabTypes.h"

#include <QColor>
#include <QString>
#include <QUuid>
#include <QVector>
#include <QWidget>

#include <functional>

class QLabel;
class QPushButton;
class QVBoxLayout;

namespace quewi::ui {

class ShareListsEditor;

// The Collaboration panel, docked while hosting or joined: what session this
// is, who's in it and which cue each person is on, and — on a guest — what
// the host has standing by and playing, with a clear banner when this
// computer can't edit. Plain data in, one signal out; no network code.
class CollabPanel : public QWidget {
    Q_OBJECT
public:
    using CueLabel = std::function<QString(const QUuid &)>;

    explicit CollabPanel(QWidget *parent = nullptr);

    // A person's colour: the same for a given id on every computer and every
    // run, so the cue list can mark their cue with the dot shown here.
    static QColor colorFor(const QUuid &id);

    // "Hosting · code 482913" / "Joined Sam's MacBook".
    void setSessionLine(const QString &line);

    // Everyone in the session. cueLabel turns a cue id into "12 · Thunder"
    // (may be empty, or return "" for a cue it doesn't know).
    void setPeople(const QVector<collab::Person> &people, const CueLabel &cueLabel);

    // Guests only: what the host is doing. Shows the "On the host" block and,
    // when !allowEdit || locked, the read-only banner.
    void setHostState(const collab::HostState &state, const CueLabel &cueLabel);
    // Hides the "On the host" block and the banner again (hosting, or left).
    void clearHostState();
    bool isReadOnly() const { return m_readOnly; }

    // Who plays what, in one line: "Sound: Brave Otter · Video: this computer
    // · Control: this computer". Shown to host and guests alike; it wraps
    // between the roles, never inside a name. Empty hides it.
    void setRolesLine(const QString &line);
    QString rolesLine() const { return m_rolesText; }

    // The button at the bottom: "Leave" (default) or "Stop hosting".
    void setLeaveText(const QString &text);

    // Host only: "SHARED WITH GUESTS", the same checklist as the host dialog
    // (Part 3). Hidden until setShareVisible(true).
    ShareListsEditor *shareEditor() const { return m_share; }
    void setShareVisible(bool on);

signals:
    void leaveRequested();

private:
    QLabel      *m_session = nullptr;
    QLabel      *m_banner = nullptr;
    QWidget     *m_hostBlock = nullptr;
    QLabel      *m_standby = nullptr;
    QWidget     *m_playing = nullptr;
    QVBoxLayout *m_playingLayout = nullptr;
    QLabel      *m_goNote = nullptr;
    QWidget     *m_rolesBlock = nullptr;
    QLabel      *m_roles = nullptr;
    QString      m_rolesText;
    QLabel      *m_peopleHeader = nullptr;
    QWidget     *m_peopleBox = nullptr;
    QVBoxLayout *m_peopleLayout = nullptr;
    QPushButton *m_leave = nullptr;
    QWidget     *m_shareBlock = nullptr;
    ShareListsEditor *m_share = nullptr;
    bool         m_readOnly = false;
};

} // namespace quewi::ui
