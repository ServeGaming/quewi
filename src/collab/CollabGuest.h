#pragma once

#include "collab/CollabHost.h"   // Person, HostState
#include "collab/CollabProtocol.h"
#include "collab/Roles.h"

#include <QHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QVector>
#include <QJsonValue>
#include <QUuid>

#include <memory>

class QTcpSocket;
class QUdpSocket;
class QTimer;
class QFile;

namespace quewi::core { class Workspace; }

namespace quewi::collab {

class WorkspaceMirror;

// Finds hosts on the network by their beacons.
class CollabDiscovery : public QObject {
    Q_OBJECT
public:
    using Host = DiscoveredHost;
    explicit CollabDiscovery(QObject *parent = nullptr);
    ~CollabDiscovery() override;
    bool start(quint16 beaconPort = Protocol::kBeaconPort);   // false if the port can't be bound
    void stop();
    QVector<Host> hosts() const;           // fresh ones only, sorted by name
signals:
    void hostsChanged();
private:
    void onReadyRead();
    void prune();
    QUdpSocket *m_sock = nullptr;
    QTimer *m_prune = nullptr;
    QHash<QString, Host> m_hosts;          // "address:port" → host
};

// Joining: connects, gets the snapshot, keeps the mirror in step.
//
// Flow: connectTo() → snapshotReady() → caller takes the workspace with
// takeWorkspace(), installs it, calls attach(ws). From then on local edits to
// ws go to the host, host changes apply to ws. A resync emits snapshotReady()
// again (same dance: take, install, attach).
class CollabGuest : public QObject {
    Q_OBJECT
public:
    explicit CollabGuest(QObject *parent = nullptr);
    ~CollabGuest() override;

    void connectTo(const QHostAddress &address, quint16 port,
                   const QString &myName, const QString &code);
    void leave();                       // bye + close; emits left("")
    bool isJoined() const { return m_joined; }

    std::unique_ptr<core::Workspace> takeWorkspace();
    void attach(core::Workspace *ws);   // ws must outlive the attachment or be re-attached
    core::Workspace *workspace() const { return m_ws; }

    QString hostName() const { return m_hostName; }
    QString showName() const { return m_showName; }
    HostState state() const { return m_state; }
    QVector<Person> people() const { return m_people; }
    QUuid myId() const { return m_myId; }

    // This computer's identity (default: collab::Identity's machine id, and the
    // name given to connectTo()). Sent in hello; the host's ops messages say
    // who wrote them by machine id. Tests set their own: every guest in a test
    // process would otherwise share one Identity.
    void setMachineId(const QUuid &id) { m_machineId = id; }
    QUuid myMachineId() const;
    QString myName() const { return m_myName; }

    // Shared outputs: tell the host what this computer is playing for it.
    void reportPlaying(const QList<QUuid> &cues);
    void reportFinished(const QUuid &cue);

    // Edits allowed right now (joined, host allows, host not locked).
    bool canEdit() const;
    bool canGo() const;

    // Tests: pretend host paths never exist on this machine (host and guest
    // share a disk in a one-process test), so resolve() goes to the cache.
    void setUseLocalFiles(bool on) { m_useLocal = on; }

    void setMyCue(const QUuid &cue);    // presence
    void requestGo();
    // Part 3: GO on this guest's own standby — the host fires exactly this
    // cue (if the host's "Guests' GO" is "their own next cue"; a host set to
    // "the host's next cue", or a 1.3.5 host, fires its own standby instead).
    void requestGo(const QUuid &cue, const QUuid &list);
    // The host fires the guest's own cue (state().guestGoOwn): the guest
    // moves its own playhead after a GO, as a local GO would.
    bool goFiresOwnCue() const { return m_joined && m_state.guestGoOwn; }
    void requestPanic();
    void requestSave();

    // Files: where the cached copy of a host path lives (or would).
    static QString cachePathFor(const QString &hostPath);
    // Local path to use for a host path: the host path itself if that file
    // exists here, else the cached copy if complete, else "" (and asks the
    // host for it once). Install as AudioCue's path resolver.
    QString resolve(const QString &hostPath);

signals:
    void snapshotReady();
    void refused(const QString &why);
    void left(const QString &why);      // "" = we left; else what happened
    void stateChanged();
    void peopleChanged();
    void notice(const QString &text);
    void fileArrived(const QString &hostPath, const QString &localPath);
    // Our undo stack was cleared because someone else changed the cue order.
    void undoReset();
    // Changes to the show with their author, one feed for the edit history:
    // what the host sends from other people (byId != my machine id; my own
    // echoes are skipped) and what my own mirror sends as me.
    void changesReceived(const QJsonArray &ops, const QUuid &byId, const QString &byName);
    // The host wants this computer to run a cue's action (or `part` of it),
    // or to obey a transport command ("panic", "fadeAll", "pause", "resume").
    // Only ever from the host; there is no way for a guest to send these.
    void runRequested(const QUuid &cue, quewi::collab::RunPart part);
    void transportRequested(const QString &what, double seconds);

private:
    void onConnected();
    void onReadyRead();
    void onDisconnected();
    void handle(const QJsonObject &msg);
    void handleChunk(const QJsonObject &header, const QByteArray &bytes);
    void send(const QJsonObject &msg);
    void loadSnapshot(const QJsonObject &snap);
    void onMirrorOps(const QJsonArray &ops);
    // resolve() every "filePath" in a snapshot or ops (requests what's missing).
    void fetchFilesIn(const QJsonValue &v);
    void finish(const QString &why);   // emits left() once per connection

    QTcpSocket *m_sock = nullptr;
    Protocol::Decoder m_dec;
    QString m_myName, m_code;
    bool m_joined = false;
    bool m_leaving = false;
    bool m_useLocal = true;
    QUuid m_myId;
    QUuid m_machineId;
    QString m_hostName, m_showName;
    QString m_byeWhy;                          // the host's reason, if it said goodbye
    bool m_leftEmitted = true;                 // no connection yet
    HostState m_state;
    QVector<Person> m_people;
    std::unique_ptr<core::Workspace> m_pendingWs;
    QPointer<core::Workspace> m_ws;
    WorkspaceMirror *m_mirror = nullptr;
    QSet<QString> m_requested;                 // host paths asked for this connection
    // Pacing: at most kMaxInFlight file requests out at once; the rest wait
    // here (a show with hundreds of files must not trip the host's per-guest
    // queue cap, and the first files should arrive first).
    static constexpr int kMaxInFlight = 8;
    QSet<QString> m_inFlight;
    QHash<QString, int> m_missingTries;          // fileMissing answers per path
    QHash<QString, int> m_saveTries;             // failed receives / saves per path
    // A receive or save that failed (disk busy, a file locked by antivirus):
    // ask again in a moment, a few times, instead of giving up for good.
    void retrySaveLater(const QString &path);
    QList<QJsonObject> m_fetchQueue;
    void queueFetch(const QJsonObject &req);
    void fetchDone(const QString &path);
    QHash<QString, qint64> m_missingAt;        // host path -> when the host said it lacks it
    QHash<QString, QJsonObject> m_incomingMeta; // host path -> {size, mtime} from the first chunk
    qint64 m_lastResyncMs = 0;                 // our last resyncReq
    bool m_resyncQueued = false;
    void requestResync();                      // rate limited: one per 2 s
    static QString metaPathFor(const QString &cachePath) { return cachePath + QStringLiteral(".meta"); }
    QHash<QString, QFile *> m_incoming;        // host path → partial file
};

} // namespace quewi::collab
