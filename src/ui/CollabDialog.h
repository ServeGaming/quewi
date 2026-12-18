#pragma once

#include "collab/CollabTypes.h"

#include <QDialog>
#include <QString>
#include <QVector>

class QCheckBox;
class QComboBox;
class QEvent;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QShowEvent;
class QWidget;

namespace quewi::ui {

class RolesEditor;
class ShareListsEditor;

// Host this show… / Join a show… — one dialog, two modes. It knows nothing
// about the network: the caller pushes plain data in through the setters and
// acts on the signals (see docs/dev/collaboration.md).
//
// Host mode: the join code (big, readable across a booth), this computer's
// name and port, what guests are allowed to do, who plays what (sound, video,
// lighting & control), who's connected, and Start / Stop hosting. Closing the dialog does not stop hosting.
//
// Join mode: your name, the hosts found on the network, an address field for
// when the host isn't found, the code, and Join.
class CollabDialog : public QDialog {
    Q_OBJECT
public:
    enum class Mode { Host, Join };

    explicit CollabDialog(Mode mode, QWidget *parent = nullptr);

    Mode mode() const { return m_mode; }

    // ── Host mode ────────────────────────────────────────────────────
    // The 6-digit join code, as plain digits ("482913"). Shown grouped.
    void setCode(const QString &code);
    QString code() const { return m_code; }
    // e.g. "Booth-PC · port 53560".
    void setAddressLine(const QString &line);
    // Setting these does not emit the *Changed signals; only the user does.
    void setAllowEdit(bool on);
    void setAllowGo(bool on);
    bool allowEdit() const;
    bool allowGo() const;
    // Everyone in the session, the host included.
    void setPeople(const QVector<collab::Person> &people);
    // true = hosting: shows the code, the people and Stop hosting.
    void setRunning(bool running);
    bool isRunning() const { return m_running; }
    // "WHO PLAYS WHAT": feed it the machines and the show's assignments, and
    // act on its assignmentChanged. Null in Join mode.
    RolesEditor *rolesEditor() const { return m_roles; }
    // "Guests' GO fires: their own next cue / the host's next cue" (Part 3).
    // Setting it does not emit guestGoOwnChanged.
    void setGuestGoOwn(bool own);
    bool guestGoOwn() const;
    // "SHARED WITH GUESTS": which lists guests get. Null in Join mode.
    ShareListsEditor *shareEditor() const { return m_share; }

    // ── Join mode ────────────────────────────────────────────────────
    void setMyName(const QString &name);
    QString myName() const;
    // Hosts found on the network. Safe to call every second: the selection
    // and anything typed are kept.
    void setHosts(const QVector<collab::DiscoveredHost> &hosts);

    // ── Both modes ───────────────────────────────────────────────────
    // A line under the fields: "Connecting…", "Wrong code". Empty hides it.
    void setStatus(const QString &text, bool error = false);
    // Busy = waiting on the network: fields and the main button are off.
    void setBusy(bool busy);
    bool isBusy() const { return m_busy; }

signals:
    void startRequested();
    void stopRequested();
    void allowEditChanged(bool on);
    void allowGoChanged(bool on);
    void guestGoOwnChanged(bool own);
    // port 0 = the default port. code is always exactly 6 digits, name and
    // address are trimmed and never empty.
    void joinRequested(const QString &address, quint16 port,
                       const QString &name, const QString &code);

protected:
    void showEvent(QShowEvent *event) override;
    bool event(QEvent *event) override;

private:
    void fitHeight();
    void buildHost();
    void buildJoin();
    void refreshHostView();
    void refreshHostsEmpty();
    void tryJoin();

    Mode m_mode;
    bool m_running = false;
    bool m_busy = false;
    QString m_code;

    QLabel *m_status = nullptr;

    // Host mode
    QWidget     *m_codeCard = nullptr;
    QLabel      *m_codeLabel = nullptr;
    QLabel      *m_addressLabel = nullptr;
    QCheckBox   *m_allowEdit = nullptr;
    QCheckBox   *m_allowGo = nullptr;
    RolesEditor *m_roles = nullptr;
    QComboBox   *m_guestGo = nullptr;
    ShareListsEditor *m_share = nullptr;
    QLabel      *m_peopleHeader = nullptr;
    QListWidget *m_people = nullptr;
    QLabel      *m_peopleEmpty = nullptr;
    QLabel      *m_closeNote = nullptr;
    QPushButton *m_start = nullptr;
    QPushButton *m_stop = nullptr;

    // Join mode
    QLineEdit   *m_name = nullptr;
    QListWidget *m_hosts = nullptr;
    QLabel      *m_hostsEmpty = nullptr;
    QLineEdit   *m_address = nullptr;
    QLineEdit   *m_codeEdit = nullptr;
    QPushButton *m_join = nullptr;
    bool         m_addressTouched = false;   // the user typed an address
};

} // namespace quewi::ui
