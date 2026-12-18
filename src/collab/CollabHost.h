#pragma once

#include "collab/CollabTypes.h"
#include "collab/Roles.h"

#include <QHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QUuid>
#include <QVector>

class QTcpServer;
class QTcpSocket;
class QTimer;
class QUdpSocket;

namespace quewi::core { class Workspace; }

namespace quewi::collab {

class WorkspaceMirror;

// Hosting: accepts guests, keeps them in step with the workspace, applies
// their edits through the host's undo stack. See docs/dev/collaboration.md.
class CollabHost : public QObject {
    Q_OBJECT
public:
    explicit CollabHost(QObject *parent = nullptr);
    ~CollabHost() override;

    // Start listening (port 0 = Protocol::kDefaultPort, then the next 20 up)
    // and beaconing. Makes a new 6-digit join code. False + error() if no port.
    bool start(core::Workspace *ws, const QString &hostName, quint16 port = 0,
               const QHostAddress &bindAddress = QHostAddress::AnyIPv4);   // tests bind LocalHost
    void stop();                      // says bye to everyone, closes
    bool isRunning() const;
    quint16 port() const;
    QString code() const { return m_code; }
    void setCode(const QString &sixDigits);   // tests / --collab-host
    QString error() const { return m_error; }
    // The host's beacon can be turned off (tests run several hosts).
    void setBeaconEnabled(bool on);

    // The workspace was swapped (File → Open on the host): everyone resyncs.
    void setWorkspace(core::Workspace *ws);

    // Fed by MainWindow; sent to guests when it changes (at most every 100 ms).
    void setState(const HostState &s);
    HostState state() const { return m_state; }

    // The host's own selection, for presence.
    void setHostCue(const QUuid &cue);
    QVector<Person> people() const;

    void kick(const QUuid &guestId, const QString &why);

    // This computer's identity in the session (default: collab::Identity's
    // machine id, and the host name given to start()). Tests set their own
    // because every "computer" in a test process shares one Identity.
    void setIdentity(const QUuid &machineId, const QString &name);
    QUuid hostMachineId() const;
    QString hostMachineName() const;

    // ── Shared outputs (docs/dev/collaboration.md, Part 2) ──
    // Where `cue`'s action should run, from the show's OutputRoles and who is
    // connected (see collab::routeCue). Empty = here. A role assigned to a
    // machine that isn't connected plays here and says so once (notice()).
    QList<RouteDest> route(const cues::Cue *cue);
    // Tell a connected machine to run a cue's action (or `part` of it).
    // False if that machine isn't connected.
    bool sendRun(const QUuid &machine, const QUuid &cue, RunPart part = RunPart::All);
    // Panic / Fade All / Pause / Resume ("panic", "fadeAll", "pause",
    // "resume") go to every connected machine that has a role.
    // `seconds` is the fade time for "fadeAll" / the panic fade.
    void sendTransport(const QString &what, double seconds = 0.0);
    // The cues the other machines say they are playing (a union).
    QSet<QUuid> remotePlaying() const;
    // Who could be given a role: this computer, everyone connected, and
    // machines named in the show's assignments that aren't here now.
    struct Machine { QUuid id; QString name; bool connected = false; bool host = false; };
    QVector<Machine> machines() const;
    QUuid connectedMachineByName(const QString &name) const;   // null if nobody here has it

    // Pre-auth limits (tests shorten the timeout): a connection that hasn't
    // sent a valid hello within this long is closed. Default 5000.
    void setHelloTimeoutMs(int ms) { m_helloTimeoutMs = ms; }

    // Files a guest may be sent (see docs/dev/collaboration.md, Security).
    bool canServe(const QString &path) const;

    // ── Sharing only some lists (Part 3) ──
    // The workspace's CollabShare says which cue lists guests get. Unshared
    // lists are never in a snapshot or an op, guests' edits to them are
    // dropped (and the guest resynced), and their files aren't served.
    // Changing the selection live adds / removes the lists on every guest.
    bool isListShared(const QUuid &listId) const;
    // The snapshot a guest gets: WorkspaceJson::toJson minus unshared lists.
    // If nothing is shared, one empty placeholder list stands in (a show
    // with no lists at all can't be shown).
    QJsonObject guestSnapshot() const;
    static QUuid placeholderListId();

signals:
    void peopleChanged();
    void guestJoined(const QString &name);
    void guestLeft(const QString &name);
    // A guest asked; MainWindow does it (checks allowGo itself is done here).
    void goRequested(const QString &byName);
    // Part 3: a guest's GO on ITS OWN standby (only when HostState.guestGoOwn
    // and the cue's list is shared). The host fires exactly that cue and
    // leaves its own playhead where it is.
    void goCueRequested(const QString &byName, const QUuid &cue, const QUuid &list);
    void panicRequested(const QString &byName);
    void saveRequested(const QString &byName);
    // A guest's edits were applied (for the status line).
    void editedBy(const QString &name);
    void logMessage(const QString &text);
    // Every batch of changes the host broadcast: its own edits (author = the
    // host's machine id and name) and each guest's batch (that guest's).
    void changesApplied(const QJsonArray &ops, const QUuid &byId, const QString &byName);
    // A machine finished a cue it ran for us (a natural end), so the host can
    // carry on auto-following. Only machines that hold a role are listened to.
    void remoteCueFinished(const QUuid &cue, const QUuid &machine);
    // The union of what the other machines are playing changed.
    void remotePlayingChanged();
    // Something the host should say in its status line ("Sound is set to
    // Brave Otter, who isn't here — playing here").
    void notice(const QString &text);

private:
    struct Guest;
    void onNewConnection();
    void onReadyRead(Guest *g);
    void onDisconnected(Guest *g);
    void handle(Guest *g, const QJsonObject &msg);
    void send(Guest *g, const QJsonObject &msg);
    void broadcast(const QJsonObject &msg, Guest *except = nullptr);
    void sendFile(Guest *g, const QJsonObject &req);
    void rebuildServable();
    void sendPeople();
    void schedulePeople();
    void sendResync(Guest *g);
    void requestResync(Guest *g);      // rate limited: one per 2 s per guest
    Guest *guestForSocket(const QTcpSocket *sock) const;
    void onMirrorOps(const QJsonArray &ops);
    void sendBeacon();
    void flushState();

    QPointer<core::Workspace> m_ws;
    WorkspaceMirror *m_mirror = nullptr;
    QTcpServer *m_server = nullptr;
    QUdpSocket *m_beacon = nullptr;
    QTimer *m_beaconTimer = nullptr;
    QTimer *m_stateTimer = nullptr;
    bool m_beaconOn = true;
    QString m_hostName;
    QString m_code;
    QString m_error;
    QUuid m_hostId;
    QUuid m_hostCue;
    HostState m_state;
    HostState m_sentState;
    bool m_stateSent = false;
    QVector<Guest *> m_guests;
    struct BadCodes { int count = 0; qint64 first = 0; qint64 blockedUntil = 0; };
    QHash<QString, BadCodes> m_badCodes;             // address → wrong-code history
    qint64 m_lastStateMs = 0;
    void pumpFiles(Guest *g);
    void dropGuest(Guest *g, const QString &why = {});
    void sendBye(Guest *g, const QString &why);
    QString m_lastEditor;                            // name on the batch being applied
    QUuid m_lastEditorId;                            // its machine id
    QUuid m_hostMachineId;                           // empty until needed: Identity's
    QString m_hostMachineName;
    QSet<QString> m_noticedRoles;                    // roles already complained about
    Guest *guestForMachine(const QUuid &machine) const;
    QSet<QString> m_servable;                        // files the host itself put in the show
    int m_helloTimeoutMs = 5000;
    // Part 3: sharing some lists, per-cue "plays on".
    QJsonArray filterOutgoing(const QJsonArray &ops) const;
    bool filterIncoming(QJsonArray &ops) const;    // false: something was dropped
    QJsonArray sharedListsMeta() const;
    QSet<QUuid> currentSharedIds() const;
    bool pathInSharedList(const QString &path) const;
    void onShareChanged();
    void watchWorkspace(core::Workspace *ws);
    QSet<QUuid> m_sharedSent;                        // the lists guests have now
    bool m_shareFlushing = false;                    // flushing edits made under the old selection
    QSet<QUuid> m_noticedPlaysOn;                    // cues already complained about
    QTimer *m_peopleTimer = nullptr;
    qint64 m_lastPeopleMs = 0;
};

} // namespace quewi::collab
