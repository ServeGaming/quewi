#include "collab/CollabHost.h"

#include "collab/CollabProtocol.h"
#include "collab/Identity.h"
#include "collab/WorkspaceJson.h"
#include "collab/WorkspaceMirror.h"
#include "core/CollabShare.h"
#include "core/CueList.h"
#include "core/OutputRoles.h"
#include "core/Workspace.h"
#include "cues/Cue.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonValue>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUdpSocket>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QUuid>
#include <QVector>

#include <algorithm>
#include <deque>

namespace quewi::collab {

namespace {

constexpr int kMaxGuests = 32;
constexpr int kBadCodeLimit = 5;
constexpr qint64 kBadCodeWindowMs = 60 * 1000;
constexpr int kStateMinMs = 100;
constexpr qint64 kPreAuthMaxFrame = 64 * 1024;     // until a guest has joined
constexpr int kMaxPreAuthTotal = 8;                // unauthenticated connections, all addresses
constexpr int kMaxPreAuthPerAddress = 3;
constexpr int kMaxFileStreams = 4;                 // streamed at once per guest
constexpr int kMaxFileQueue = 64;                  // asked for and not finished, per guest
constexpr qint64 kResyncMinMs = 2000;              // per guest
constexpr qint64 kPeopleMinMs = 200;
constexpr qint64 kFileWriteAhead = 2 * Protocol::kFileChunk;   // don't queue more than this per guest

QString S(const char *s) { return QString::fromLatin1(s); }

qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

QString addressKey(const QHostAddress &a)
{
    bool ok = false;
    const quint32 v4 = a.toIPv4Address(&ok);   // ::ffff:a.b.c.d too
    return ok ? QHostAddress(v4).toString() : a.toString();
}

// Every "filePath" string anywhere in this payload (objects and arrays, any
// depth): video cues' sounds are a nested payload.
void collectPaths(const QJsonValue &v, QSet<QString> &out)
{
    if (v.isObject()) {
        const auto o = v.toObject();
        for (auto it = o.begin(); it != o.end(); ++it) {
            if (it.key() == QLatin1String("filePath") && it.value().isString()) {
                if (!it.value().toString().isEmpty()) out.insert(it.value().toString());
            } else if (it.value().isObject() || it.value().isArray()) {
                collectPaths(it.value(), out);
            }
        }
    } else if (v.isArray()) {
        for (const auto &e : v.toArray()) collectPaths(e, out);
    }
}

bool mediaExtension(const QString &path)
{
    static const QSet<QString> ok = {
        S("wav"), S("aif"), S("aiff"), S("mp3"), S("m4a"), S("aac"), S("flac"), S("ogg"), S("opus"), S("wma"), S("caf"),
        S("mp4"), S("mov"), S("m4v"), S("mkv"), S("avi"), S("webm"), S("wmv"),
        S("png"), S("jpg"), S("jpeg"), S("gif"), S("bmp"), S("tif"), S("tiff"), S("webp"),
    };
    return ok.contains(QFileInfo(path).suffix().toLower());
}

QJsonArray peopleJson(const QVector<Person> &people)
{
    QJsonArray arr;
    for (const Person &p : people)
        arr.append(QJsonObject{
            { S("id"),   p.id.toString() },
            { S("name"), p.name },
            { S("cue"),  p.cue.isNull() ? QJsonValue(QJsonValue::Null) : QJsonValue(p.cue.toString()) },
            { S("host"), p.host },
            { S("machineId"), p.machineId.isNull() ? QString() : p.machineId.toString() },
        });
    return arr;
}

} // namespace

struct CollabHost::Guest {
    // file is opened when the transfer starts streaming, not when it is asked for.
    struct Out { QFile *file; QString path; qint64 total; qint64 offset; qint64 mtime; };

    QTcpSocket *sock = nullptr;
    Protocol::Decoder dec;
    QString addr;
    bool joined = false;
    bool dropping = false;      // being closed; ignore anything more
    QUuid id;
    QString name;
    QUuid cue;
    QUuid machineId;            // the guest's persistent Identity id
    QSet<QUuid> playing;        // what it says it is playing (cues we sent it to run)
    bool runsForUs = false;     // we have sent it a cue to run (a role, or a cue's "plays on")
    qint64 lastResyncMs = 0;
    bool resyncQueued = false;
    std::deque<Out> files;      // file reads being streamed, in order

    ~Guest()
    {
        for (auto &o : files) delete o.file;
    }
};

CollabHost::CollabHost(QObject *parent)
    : QObject(parent)
{
    m_stateTimer = new QTimer(this);
    m_stateTimer->setSingleShot(true);
    connect(m_stateTimer, &QTimer::timeout, this, &CollabHost::flushState);

    m_beaconTimer = new QTimer(this);
    m_beaconTimer->setInterval(Protocol::kBeaconMs);
    connect(m_beaconTimer, &QTimer::timeout, this, &CollabHost::sendBeacon);

    m_peopleTimer = new QTimer(this);
    m_peopleTimer->setSingleShot(true);
    connect(m_peopleTimer, &QTimer::timeout, this, &CollabHost::sendPeople);
}

CollabHost::~CollabHost()
{
    stop();
}

bool CollabHost::start(core::Workspace *ws, const QString &hostName, quint16 port,
                       const QHostAddress &bindAddress)
{
    stop();
    m_error.clear();
    if (!ws) {
        m_error = tr("No show to host.");
        return false;
    }

    auto *server = new QTcpServer(this);
    const quint16 first = port ? port : Protocol::kDefaultPort;
    bool listening = false;
    for (int i = 0; i <= 20 && !listening; ++i) {
        const int p = first + i;
        if (p > 65535) break;
        listening = server->listen(bindAddress, quint16(p));
    }
    if (!listening) {
        m_error = tr("Couldn't open a network port: %1").arg(server->errorString());
        delete server;
        return false;
    }
    m_server = server;
    connect(m_server, &QTcpServer::newConnection, this, &CollabHost::onNewConnection);

    m_ws = ws;
    m_hostName = hostName.isEmpty() ? tr("Host") : hostName;
    m_hostId = QUuid::createUuid();
    if (m_hostMachineId.isNull()) m_hostMachineId = Identity::machineId();
    watchWorkspace(ws);
    m_code = QStringLiteral("%1").arg(QRandomGenerator::system()->bounded(1000000), 6, 10, QLatin1Char('0'));
    m_badCodes.clear();
    m_stateSent = false;
    rebuildServable();

    m_mirror = new WorkspaceMirror(ws, this);
    connect(m_mirror, &WorkspaceMirror::opsReady, this, &CollabHost::onMirrorOps);

    m_beacon = new QUdpSocket(this);
    if (m_beaconOn) {
        sendBeacon();
        m_beaconTimer->start();
    }
    emit logMessage(tr("Hosting on port %1").arg(m_server->serverPort()));
    emit peopleChanged();
    return true;
}

void CollabHost::stop()
{
    if (!m_server) return;
    m_beaconTimer->stop();
    m_stateTimer->stop();
    m_peopleTimer->stop();
    m_server->close();

    // Never wait on a slow guest from here (it runs on the UI thread): write
    // the bye, ask for a graceful close and let each socket delete itself once
    // it is down (or after a couple of seconds, whichever is first).
    const auto guests = m_guests;
    m_guests.clear();
    for (Guest *g : guests) {
        QTcpSocket *sock = g->sock;
        sock->disconnect();        // no callbacks into half-torn-down state
        sock->setParent(nullptr);  // outlive the server
        delete g;
        if (sock->state() == QAbstractSocket::ConnectedState) {
            sock->write(Protocol::encodeJson({ { S("op"), S("bye") }, { S("why"), tr("The host stopped sharing.") } }));
            sock->flush();
            sock->disconnectFromHost();
        }
        if (sock->state() == QAbstractSocket::UnconnectedState) {
            sock->deleteLater();
        } else {
            QObject::connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
            QTimer::singleShot(2000, sock, &QObject::deleteLater);
        }
    }

    delete m_server;   m_server = nullptr;
    delete m_beacon;   m_beacon = nullptr;
    delete m_mirror;   m_mirror = nullptr;
    if (m_ws) {
        if (m_ws->outputRoles()) disconnect(m_ws->outputRoles(), nullptr, this, nullptr);
        if (m_ws->collabShare()) disconnect(m_ws->collabShare(), nullptr, this, nullptr);
    }
    m_ws = nullptr;
    m_servable.clear();
    emit peopleChanged();
}

bool CollabHost::isRunning() const { return m_server && m_server->isListening(); }

quint16 CollabHost::port() const { return m_server ? m_server->serverPort() : 0; }

void CollabHost::setCode(const QString &sixDigits) { m_code = sixDigits; }

void CollabHost::setBeaconEnabled(bool on)
{
    m_beaconOn = on;
    if (!isRunning()) return;
    if (on) {
        sendBeacon();
        m_beaconTimer->start();
    } else {
        m_beaconTimer->stop();
    }
}

void CollabHost::sendBeacon()
{
    if (!m_beacon || !m_server) return;
    const QString show = m_ws ? m_ws->name() : QString();
    m_beacon->writeDatagram(QJsonDocument(Protocol::makeBeacon(m_hostName, show, port())).toJson(QJsonDocument::Compact),
                            QHostAddress::Broadcast, Protocol::kBeaconPort);
}

void CollabHost::setWorkspace(core::Workspace *ws)
{
    if (!m_server) return;
    delete m_mirror;
    if (m_ws) {
        if (m_ws->outputRoles()) disconnect(m_ws->outputRoles(), nullptr, this, nullptr);
        if (m_ws->collabShare()) disconnect(m_ws->collabShare(), nullptr, this, nullptr);
    }
    m_ws = ws;
    watchWorkspace(ws);
    rebuildServable();
    m_mirror = new WorkspaceMirror(ws, this);
    connect(m_mirror, &WorkspaceMirror::opsReady, this, &CollabHost::onMirrorOps);
    for (Guest *g : QVector<Guest *>(m_guests))
        if (g->joined && m_guests.contains(g)) sendResync(g);
}

void CollabHost::setState(const HostState &s)
{
    m_state = s;
    if (m_stateSent && m_state == m_sentState) {
        m_stateTimer->stop();
        return;
    }
    const qint64 since = nowMs() - m_lastStateMs;
    if (since >= kStateMinMs) {
        flushState();
    } else if (!m_stateTimer->isActive()) {
        m_stateTimer->start(int(kStateMinMs - since));
    }
}

void CollabHost::flushState()
{
    if (!m_server) return;
    if (m_stateSent && m_state == m_sentState) return;
    m_sentState = m_state;
    m_stateSent = true;
    m_lastStateMs = nowMs();
    broadcast({ { S("op"), S("state") }, { S("state"), m_state.toJson() } });
}

void CollabHost::setHostCue(const QUuid &cue)
{
    if (m_hostCue == cue) return;
    m_hostCue = cue;
    if (m_server) schedulePeople();
}

QVector<Person> CollabHost::people() const
{
    QVector<Person> out;
    if (!m_server) return out;
    out.append({ m_hostId, hostMachineName(), m_hostCue, true, hostMachineId() });
    for (const Guest *g : m_guests)
        if (g->joined) out.append({ g->id, g->name, g->cue, false, g->machineId });
    return out;
}

void CollabHost::kick(const QUuid &guestId, const QString &why)
{
    for (Guest *g : QVector<Guest *>(m_guests))
        if (g->joined && g->id == guestId) {
            dropGuest(g, why.isEmpty() ? tr("You were removed by the host.") : why);
            return;
        }
}

// ── connections ─────────────────────────────────────────────────────────

void CollabHost::onNewConnection()
{
    while (m_server && m_server->hasPendingConnections()) {
        QTcpSocket *sock = m_server->nextPendingConnection();
        const QString addr = addressKey(sock->peerAddress());

        // Too many wrong codes from this address: say nothing at all.
        const auto it = m_badCodes.constFind(addr);
        if (it != m_badCodes.constEnd() && nowMs() < it->blockedUntil) {
            sock->abort();
            sock->deleteLater();
            continue;
        }

        // Unauthenticated connections are limited: they cost a socket each.
        int preTotal = 0, preAddr = 0;
        for (const Guest *o : m_guests)
            if (!o->joined) { ++preTotal; preAddr += (o->addr == addr); }
        if (preTotal >= kMaxPreAuthTotal || preAddr >= kMaxPreAuthPerAddress) {
            sock->abort();
            sock->deleteLater();
            continue;
        }

        auto *g = new Guest;
        g->sock = sock;
        g->dec.setMaxFrame(kPreAuthMaxFrame);
        g->addr = addr;
        m_guests.append(g);
        connect(sock, &QTcpSocket::readyRead, sock, [this, g] { onReadyRead(g); });
        connect(sock, &QTcpSocket::disconnected, sock, [this, g] { onDisconnected(g); });
        connect(sock, &QTcpSocket::bytesWritten, sock, [this, g] { pumpFiles(g); });

        // No valid hello in time: close. (Looked up by socket: g may be gone.)
        const QPointer<QTcpSocket> guard(sock);
        QTimer::singleShot(m_helloTimeoutMs, sock, [this, guard] {
            if (!guard) return;
            Guest *o = guestForSocket(guard);
            if (o && !o->joined && !o->dropping) {
                o->dropping = true;
                o->sock->abort();       // -> disconnected -> onDisconnected deletes it
            }
        });
    }
}

CollabHost::Guest *CollabHost::guestForSocket(const QTcpSocket *sock) const
{
    for (Guest *g : m_guests)
        if (g->sock == sock) return g;
    return nullptr;
}

void CollabHost::onReadyRead(Guest *g)
{
    if (g->dropping) return;
    const bool ok = g->dec.feed(g->sock->readAll());
    while (auto f = g->dec.next()) {
        if (f->kind != Protocol::Frame::Json) {      // guests never send files
            dropGuest(g);
            return;
        }
        handle(g, f->json);
        if (!m_guests.contains(g) || g->dropping) return;
    }
    if (!ok) {
        emit logMessage(tr("Dropped %1: %2").arg(g->name.isEmpty() ? g->addr : g->name, g->dec.error()));
        dropGuest(g);
    }
}

void CollabHost::onDisconnected(Guest *g)
{
    if (!m_guests.contains(g)) return;
    m_guests.removeOne(g);
    const bool wasJoined = g->joined;
    const QString name = g->name;
    const bool hadPlaying = !g->playing.isEmpty();
    g->sock->deleteLater();
    delete g;
    if (hadPlaying) emit remotePlayingChanged();
    if (wasJoined) {
        sendPeople();
        emit guestLeft(name);
        emit peopleChanged();
    }
}

void CollabHost::dropGuest(Guest *g, const QString &why)
{
    if (!m_guests.contains(g) || g->dropping) return;
    g->dropping = true;
    if (why.isEmpty()) {
        g->sock->abort();                 // emits disconnected → onDisconnected deletes g
    } else {
        sendBye(g, why);
        g->sock->disconnectFromHost();    // after the bye is written
        if (g->sock->state() == QAbstractSocket::UnconnectedState) onDisconnected(g);
    }
}

void CollabHost::sendBye(Guest *g, const QString &why)
{
    send(g, { { S("op"), S("bye") }, { S("why"), why } });
}

void CollabHost::send(Guest *g, const QJsonObject &msg)
{
    if (g->sock->state() != QAbstractSocket::ConnectedState) return;
    g->sock->write(Protocol::encodeJson(msg));
}

void CollabHost::broadcast(const QJsonObject &msg, Guest *except)
{
    const QByteArray bytes = Protocol::encodeJson(msg);
    for (Guest *g : m_guests)
        if (g->joined && g != except && !g->dropping && g->sock->state() == QAbstractSocket::ConnectedState)
            g->sock->write(bytes);
}

void CollabHost::schedulePeople()
{
    const qint64 since = nowMs() - m_lastPeopleMs;
    if (since >= kPeopleMinMs) sendPeople();
    else if (!m_peopleTimer->isActive()) m_peopleTimer->start(int(kPeopleMinMs - since));
}

void CollabHost::sendPeople()
{
    if (!m_server) return;
    m_peopleTimer->stop();
    m_lastPeopleMs = nowMs();
    broadcast({ { S("op"), S("people") }, { S("people"), peopleJson(people()) } });
    emit peopleChanged();
}

void CollabHost::sendResync(Guest *g)
{
    if (!m_ws || !m_mirror) return;
    m_mirror->flush();     // anything queued goes out as ops first, then the snapshot supersedes it
    if (!m_guests.contains(g)) return;
    send(g, { { S("op"), S("resync") }, { S("snapshot"), guestSnapshot() } });
}

// Rate limited: a guest can ask for a full snapshot at most once per 2 s; a
// request inside the window is answered once the window is over.
void CollabHost::requestResync(Guest *g)
{
    const qint64 since = nowMs() - g->lastResyncMs;
    if (since >= kResyncMinMs) {
        g->lastResyncMs = nowMs();
        sendResync(g);
        return;
    }
    if (g->resyncQueued) return;
    g->resyncQueued = true;
    const QPointer<QTcpSocket> guard(g->sock);
    QTimer::singleShot(int(kResyncMinMs - since) + 20, g->sock, [this, guard] {
        if (!guard) return;
        Guest *o = guestForSocket(guard);
        if (!o) return;
        o->resyncQueued = false;
        if (o->dropping) return;
        o->lastResyncMs = nowMs();
        sendResync(o);
    });
}

void CollabHost::onMirrorOps(const QJsonArray &ops)
{
    // What the host's own edits bring into the show may be served to guests.
    // Anything a guest's batch brings in may not (m_lastEditor is set while a
    // guest batch is applied and its echo is emitted).
    if (m_lastEditor.isEmpty()) {
        QSet<QUuid> removed;                       // a remove + insert of one cue is a move
        for (const auto &v : ops) {
            const auto o = v.toObject();
            if (o.value(S("op")).toString() == QLatin1String("cueRemove"))
                removed.insert(QUuid(o.value(S("id")).toString()));
        }
        for (const auto &v : ops) {
            const auto o = v.toObject();
            const QString kind = o.value(S("op")).toString();
            if (kind == QLatin1String("cueInsert")) {
                if (!removed.contains(QUuid(o.value(S("id")).toString())))
                    collectPaths(o.value(S("payload")), m_servable);
            } else if (kind == QLatin1String("cueSet")) {
                collectPaths(o.value(S("fields")), m_servable);
            }
        }
    }
    const bool byGuest = !m_lastEditor.isEmpty();
    const QString byName = byGuest ? m_lastEditor : hostMachineName();
    const QUuid byId = byGuest ? m_lastEditorId : hostMachineId();
    // Unshared lists never reach guests (Part 3).
    const QJsonArray out = filterOutgoing(ops);
    if (!out.isEmpty())
        broadcast({ { S("op"), S("ops") },
                    { S("ops"), out },
                    { S("by"), byName },
                    { S("byId"), byId.toString() } });
    if (!m_shareFlushing) m_sharedSent = currentSharedIds();
    emit changesApplied(ops, byId, byName);
}

// ── messages ────────────────────────────────────────────────────────────

void CollabHost::handle(Guest *g, const QJsonObject &msg)
{
    const QString op = msg.value(S("op")).toString();

    if (!g->joined) {
        if (op != QLatin1String("hello")) { dropGuest(g); return; }

        // Blocked meanwhile (a burst of wrong codes from this address): silence.
        const auto blocked = m_badCodes.constFind(g->addr);
        if (blocked != m_badCodes.constEnd() && nowMs() < blocked->blockedUntil) {
            g->dropping = true;
            g->sock->abort();
            return;
        }

        if (msg.value(S("protocol")).toInt(-1) != Protocol::kVersion) {
            send(g, { { S("op"), S("refused") },
                      { S("why"), tr("This quewi is a different version from the host's. Update both to the same version.") } });
            dropGuest(g, tr("Version mismatch."));
            return;
        }
        if (msg.value(S("code")).toString() != m_code) {
            auto &bad = m_badCodes[g->addr];
            const qint64 now = nowMs();
            if (bad.count == 0 || now - bad.first > kBadCodeWindowMs) { bad.count = 0; bad.first = now; }
            if (++bad.count >= kBadCodeLimit) bad.blockedUntil = now + kBadCodeWindowMs;
            send(g, { { S("op"), S("refused") }, { S("why"), tr("Wrong join code.") } });
            g->dropping = true;
            g->sock->disconnectFromHost();
            if (g->sock->state() == QAbstractSocket::UnconnectedState) onDisconnected(g);
            return;
        }
        int joinedCount = 0;
        for (const Guest *o : m_guests) joinedCount += o->joined;
        if (joinedCount >= kMaxGuests) {
            send(g, { { S("op"), S("refused") }, { S("why"), tr("The show is full.") } });
            g->dropping = true;
            g->sock->disconnectFromHost();
            if (g->sock->state() == QAbstractSocket::UnconnectedState) onDisconnected(g);
            return;
        }

        QString name = msg.value(S("name")).toString().trimmed().left(40);
        if (name.isEmpty()) name = tr("Guest");
        g->name = name;
        g->machineId = QUuid(msg.value(S("machineId")).toString());
        if (g->machineId.isNull()) g->machineId = QUuid::createUuid();   // an older guest: unique for this session
        g->dec.setMaxFrame(Protocol::kMaxFrame);
        g->id = QUuid::createUuid();
        m_badCodes.remove(g->addr);

        // Queued host changes go to the guests already here before the new
        // one's snapshot is taken (it already includes them).
        m_mirror->flush();
        g->joined = true;
        send(g, { { S("op"), S("welcome") },
                  { S("guestId"), g->id.toString() },
                  { S("hostName"), m_hostName },
                  { S("hostMachineId"), hostMachineId().toString() },
                  { S("showName"), m_ws->name() },
                  { S("snapshot"), guestSnapshot() },
                  { S("state"), m_state.toJson() },
                  { S("people"), peopleJson(people()) } });
        sendPeople();      // tell the others (the newcomer gets a second copy, harmless)
        m_noticedPlaysOn.clear();   // a machine that wasn't here may be now
        emit guestJoined(g->name);
        return;
    }

    if (op == QLatin1String("ops")) {
        QJsonArray ops = msg.value(S("ops")).toArray();
        if (!m_state.allowEdit || m_state.locked) {
            send(g, { { S("op"), S("notice") },
                      { S("text"), m_state.locked ? tr("The show is locked: editing is off.")
                                                  : tr("The host has turned guest editing off.") } });
            requestResync(g);
            return;
        }
        // Edits to a list this guest isn't given never apply (Part 3); a
        // "lists" op keeps the unshared lists where they are.
        const bool clean = filterIncoming(ops);
        m_mirror->flush();                 // host changes still queued aren't the guest's
        m_lastEditor = g->name;
        m_lastEditorId = g->machineId;
        const auto r = m_mirror->applyOps(ops, true, tr("Edit by %1").arg(g->name));
        m_mirror->flush();                 // emits the echo while m_lastEditor is set
        m_lastEditor.clear();
        m_lastEditorId = QUuid();
        if (!r.ok) {
            emit logMessage(tr("%1's edit didn't fit (%2); resyncing them").arg(g->name, r.error));
            requestResync(g);
        } else if (!clean) {
            send(g, { { S("op"), S("notice") }, { S("text"), tr("That list isn't shared with you.") } });
            requestResync(g);
        }
        emit editedBy(g->name);
    } else if (op == QLatin1String("resyncReq")) {
        requestResync(g);
    } else if (op == QLatin1String("presence")) {
        g->cue = QUuid(msg.value(S("cue")).toString());
        schedulePeople();
    } else if (op == QLatin1String("go") || op == QLatin1String("panic")) {
        if (!m_state.allowGo) {
            send(g, { { S("op"), S("notice") }, { S("text"), tr("Guests can't GO on this show.") } });
            return;
        }
        if (op == QLatin1String("panic")) {
            emit panicRequested(g->name);
            return;
        }
        // Part 3: a guest's GO names the cue it means (its own standby). The
        // host fires that cue when guests GO their own cues; otherwise (or
        // from a 1.3.5 guest, which names none) it fires the host's standby.
        const QUuid cue(msg.value(S("cue")).toString());
        const QUuid list(msg.value(S("list")).toString());
        if (m_state.guestGoOwn && !cue.isNull()) {
            if (!isListShared(list) || list == placeholderListId()) {
                send(g, { { S("op"), S("notice") }, { S("text"), tr("That cue isn't shared with you.") } });
                return;
            }
            emit goCueRequested(g->name, cue, list);
        } else {
            emit goRequested(g->name);
        }
    } else if (op == QLatin1String("save")) {
        if (!m_state.allowEdit || m_state.locked) {
            send(g, { { S("op"), S("notice") },
                      { S("text"), m_state.locked ? tr("The show is locked: saving from here is off.")
                                                  : tr("Guests can't save on this show.") } });
            return;
        }
        emit saveRequested(g->name);
    } else if (op == QLatin1String("playing") || op == QLatin1String("cueEvent")) {
        // What a machine playing for us reports. Only machines that hold a
        // role are listened to; run / transport never flow the other way.
        // (Or that we have sent a cue to run: a cue's own "plays on".)
        bool hasRole = g->runsForUs;
        if (m_ws && m_ws->outputRoles())
            for (const QUuid &m : m_ws->outputRoles()->roles())
                if (m == g->machineId) hasRole = true;
        if (!hasRole) return;
        if (op == QLatin1String("playing")) {
            QSet<QUuid> now;
            for (const auto &v : msg.value(S("cues")).toArray()) {
                const QUuid id(v.toString());
                if (!id.isNull()) now.insert(id);
            }
            if (now != g->playing) {
                g->playing = now;
                emit remotePlayingChanged();
            }
        } else if (msg.value(S("event")).toString() == QLatin1String("finished")) {
            const QUuid cue(msg.value(S("cue")).toString());
            if (!cue.isNull()) emit remoteCueFinished(cue, g->machineId);
        }
    } else if (op == QLatin1String("fileReq")) {
        sendFile(g, msg);
    } else if (op == QLatin1String("bye")) {
        dropGuest(g, tr("Goodbye."));
    }
    // anything else: ignore (newer guest talking to older host)
}

// ── shared outputs ──────────────────────────────────────────────────────

void CollabHost::setIdentity(const QUuid &machineId, const QString &name)
{
    m_hostMachineId = machineId;
    m_hostMachineName = name;
}

QUuid CollabHost::hostMachineId() const { return m_hostMachineId; }

QString CollabHost::hostMachineName() const
{
    return m_hostMachineName.isEmpty() ? m_hostName : m_hostMachineName;
}

CollabHost::Guest *CollabHost::guestForMachine(const QUuid &machine) const
{
    if (machine.isNull()) return nullptr;
    for (Guest *g : m_guests)
        if (g->joined && !g->dropping && g->machineId == machine) return g;
    return nullptr;
}

QUuid CollabHost::connectedMachineByName(const QString &name) const
{
    if (name == hostMachineName()) return hostMachineId();
    for (const Guest *g : m_guests)
        if (g->joined && !g->dropping && g->name == name) return g->machineId;
    return {};
}

QList<RouteDest> CollabHost::route(const cues::Cue *cue)
{
    if (!m_ws || !cue) return {};
    auto *roles = m_ws->outputRoles();
    const auto machineFor = [this, roles](const QString &role) -> QUuid {
        if (!roles) return {};
        const QUuid m = roles->machineFor(role);
        if (m.isNull() || m == m_hostMachineId) return {};
        if (guestForMachine(m)) return m;
        if (!m_noticedRoles.contains(role)) {
            m_noticedRoles.insert(role);
            const QString who = roles->nameFor(m).isEmpty() ? tr("another computer") : roles->nameFor(m);
            const QString label = role == QLatin1String("sound") ? tr("Sound")
                                : role == QLatin1String("video") ? tr("Video") : tr("Control");
            emit notice(tr("%1 is set to %2, who isn't here — playing here").arg(label, who));
        }
        return {};
    };
    // A cue's own "plays on" (Part 3) wins over the roles. The host itself
    // (by "host" or by its machine id) = here. A machine that isn't connected
    // falls back to the roles, and says so once per cue.
    const auto playsOn = [this](const cues::Cue *c) -> std::optional<QUuid> {
        const auto chosen = parsePlaysOn(c->playsOn());
        if (!chosen) return std::nullopt;
        if (chosen->isNull() || *chosen == hostMachineId()) return QUuid();
        if (guestForMachine(*chosen)) return *chosen;
        if (!m_noticedPlaysOn.contains(c->id())) {
            m_noticedPlaysOn.insert(c->id());
            const QString who = c->playsOnName().isEmpty() ? tr("another computer") : c->playsOnName();
            const QString num = c->number() == 0.0 ? QString() : QString::number(c->number());
            const QString what = num.isEmpty() ? (c->name().isEmpty() ? c->typeName() : c->name())
                                               : tr("Cue %1").arg(num);
            emit notice(tr("%1 is set to play on %2, who isn't here — playing it by role instead")
                            .arg(what, who));
        }
        return std::nullopt;
    };
    return routeCue(m_ws, cue, machineFor, playsOn);
}

bool CollabHost::sendRun(const QUuid &machine, const QUuid &cue, RunPart part)
{
    Guest *g = guestForMachine(machine);
    if (!g) return false;
    g->runsForUs = true;
    send(g, { { S("op"), S("run") }, { S("cue"), cue.toString() }, { S("part"), partName(part) } });
    return true;
}

void CollabHost::sendTransport(const QString &what, double seconds)
{
    if (!m_ws) return;
    QSet<QUuid> have;
    if (m_ws->outputRoles())
        for (const QUuid &m : m_ws->outputRoles()->roles()) have.insert(m);
    for (Guest *g : m_guests)
        if (g->joined && !g->dropping && (have.contains(g->machineId) || g->runsForUs))
            send(g, { { S("op"), S("transport") }, { S("what"), what }, { S("seconds"), seconds } });
}

QSet<QUuid> CollabHost::remotePlaying() const
{
    QSet<QUuid> out;
    for (const Guest *g : m_guests) out.unite(g->playing);
    return out;
}

QVector<CollabHost::Machine> CollabHost::machines() const
{
    QVector<Machine> out;
    if (!m_server) return out;
    out.append({ hostMachineId(), hostMachineName(), true, true });
    QSet<QUuid> seen { hostMachineId() };
    for (const Guest *g : m_guests)
        if (g->joined && !g->dropping && !seen.contains(g->machineId)) {
            seen.insert(g->machineId);
            out.append({ g->machineId, g->name, true, false });
        }
    if (m_ws && m_ws->outputRoles())
        for (const QUuid &m : m_ws->outputRoles()->roles())
            if (!seen.contains(m)) {
                seen.insert(m);
                out.append({ m, m_ws->outputRoles()->nameFor(m), false, false });
            }
    return out;
}

// ── sharing only some lists (Part 3) ───────────────────────────────────

void CollabHost::watchWorkspace(core::Workspace *ws)
{
    m_noticedRoles.clear();
    m_noticedPlaysOn.clear();
    if (!ws) { m_sharedSent.clear(); return; }
    if (auto *roles = ws->outputRoles())
        connect(roles, &core::OutputRoles::changed, this, [this] { m_noticedRoles.clear(); });
    if (auto *share = ws->collabShare())
        connect(share, &core::CollabShare::changed, this, &CollabHost::onShareChanged);
    m_sharedSent = currentSharedIds();
}

QUuid CollabHost::placeholderListId()
{
    // Fixed, so every guest and every run agree on it.
    static const QUuid id(QStringLiteral("{6b1f0a52-3c1e-4f7e-9b0d-5a8e2c4d1f00}"));
    return id;
}

bool CollabHost::isListShared(const QUuid &listId) const
{
    if (!m_ws || !m_ws->collabShare()) return true;
    return m_ws->collabShare()->isShared(listId);
}

QSet<QUuid> CollabHost::currentSharedIds() const
{
    QSet<QUuid> out;
    if (!m_ws) return out;
    for (const auto &l : m_ws->cueLists())
        if (isListShared(l->id())) out.insert(l->id());
    return out;
}

namespace {
QJsonObject placeholderMeta()
{
    return { { S("id"), CollabHost::placeholderListId().toString() },
             { S("name"), CollabHost::tr("Nothing shared") },
             { S("kind"), S("normal") } };
}
} // namespace

QJsonArray CollabHost::sharedListsMeta() const
{
    QJsonArray out;
    if (m_ws)
        for (const auto &l : m_ws->cueLists())
            if (isListShared(l->id())) out.append(WorkspaceJson::listMeta(*l));
    if (out.isEmpty()) out.append(placeholderMeta());
    return out;
}

QJsonObject CollabHost::guestSnapshot() const
{
    if (!m_ws) return {};
    QJsonObject snap = WorkspaceJson::toJson(*m_ws);
    QJsonArray lists;
    for (const auto &v : snap.value(S("lists")).toArray())
        if (isListShared(QUuid(v.toObject().value(S("id")).toString()))) lists.append(v);
    if (lists.isEmpty()) {
        QJsonObject p = placeholderMeta();
        p.insert(S("cues"), QJsonArray());
        lists.append(p);
    }
    snap.insert(S("lists"), lists);
    return snap;
}

QJsonArray CollabHost::filterOutgoing(const QJsonArray &ops) const
{
    // While the share selection changes, edits still queued were made under
    // the old one: filter them by what guests have now (newly shared lists
    // arrive whole, right after).
    const auto shared = [this](const QUuid &id) {
        return m_shareFlushing ? m_sharedSent.contains(id) : isListShared(id);
    };
    if (!m_shareFlushing && (!m_ws || !m_ws->collabShare() || m_ws->collabShare()->isEmpty())) return ops;
    QJsonArray out;
    for (const auto &v : ops) {
        QJsonObject o = v.toObject();
        const QString kind = o.value(S("op")).toString();
        if (kind == QLatin1String("cueSet") || kind == QLatin1String("cueInsert")
            || kind == QLatin1String("cueRemove")) {
            if (!shared(QUuid(o.value(S("list")).toString()))) continue;
        } else if (kind == QLatin1String("lists")) {
            QJsonArray lists;
            for (const auto &l : o.value(S("lists")).toArray())
                if (shared(QUuid(l.toObject().value(S("id")).toString()))) lists.append(l);
            if (lists.isEmpty()) lists.append(placeholderMeta());
            o.insert(S("lists"), lists);
        }
        out.append(o);
    }
    return out;
}

bool CollabHost::filterIncoming(QJsonArray &ops) const
{
    const QUuid placeholder = placeholderListId();
    const bool everything = !m_ws || !m_ws->collabShare() || m_ws->collabShare()->isEmpty();
    bool clean = true;
    QJsonArray out;
    for (const auto &v : ops) {
        QJsonObject o = v.toObject();
        const QString kind = o.value(S("op")).toString();
        if (kind == QLatin1String("cueSet") || kind == QLatin1String("cueInsert")
            || kind == QLatin1String("cueRemove")) {
            const QUuid list(o.value(S("list")).toString());
            if (list == placeholder || !isListShared(list)) { clean = false; continue; }
        } else if (kind == QLatin1String("lists") && m_ws) {
            // The guest only knows the shared lists: put the others back
            // where they are on the host, so applying this doesn't drop them.
            QJsonArray desired;
            for (const auto &l : o.value(S("lists")).toArray()) {
                const QUuid id(l.toObject().value(S("id")).toString());
                if (id == placeholder) continue;
                if (!everything && !isListShared(id)) {
                    // An unshared list the guest can't know about: ignore its version.
                    bool exists = false;
                    for (const auto &hl : m_ws->cueLists()) exists = exists || hl->id() == id;
                    if (exists) { clean = false; continue; }
                }
                desired.append(l);
            }
            if (!everything) {
                int i = 0;
                for (const auto &hl : m_ws->cueLists()) {
                    if (!isListShared(hl->id()))
                        desired.insert(std::min<qsizetype>(i, desired.size()), WorkspaceJson::listMeta(*hl));
                    ++i;
                }
            }
            if (desired.isEmpty()) continue;            // nothing left: ignore it
            o.insert(S("lists"), desired);
        }
        out.append(o);
    }
    ops = out;
    return clean;
}

bool CollabHost::pathInSharedList(const QString &path) const
{
    if (!m_ws) return false;
    for (const auto &l : m_ws->cueLists()) {
        if (!isListShared(l->id())) continue;
        for (int r = 0; r < l->cueCount(); ++r) {
            QSet<QString> paths;
            collectPaths(l->cueAt(r)->toPayload(), paths);
            if (paths.contains(path)) return true;
        }
    }
    return false;
}

// The host ticked / unticked lists: every guest gains or loses them now, as
// one batch of ops (a "lists" op, then the cues of each newly shared list).
// Marked "share" so guests don't log it as anybody's edit.
void CollabHost::onShareChanged()
{
    if (!m_server || !m_ws || !m_mirror) return;
    m_shareFlushing = true;
    m_mirror->flush();                       // what was queued goes out under the old selection
    m_shareFlushing = false;
    const QSet<QUuid> now = currentSharedIds();
    QJsonArray ops;
    ops.append(QJsonObject{ { S("op"), S("lists") }, { S("lists"), sharedListsMeta() } });
    for (const auto &l : m_ws->cueLists()) {
        if (!now.contains(l->id()) || m_sharedSent.contains(l->id())) continue;
        for (int r = 0; r < l->cueCount(); ++r) {
            auto *cue = l->cueAt(r);
            ops.append(QJsonObject{
                { S("op"),      S("cueInsert") },
                { S("list"),    l->id().toString() },
                { S("after"),   r > 0 ? QJsonValue(l->cueAt(r - 1)->id().toString()) : QJsonValue(QJsonValue::Null) },
                { S("id"),      cue->id().toString() },
                { S("type"),    cue->typeKey() },
                { S("payload"), WorkspaceMirror::stripDerived(cue->typeKey(), cue->toPayload()) } });
        }
    }
    m_sharedSent = now;
    broadcast({ { S("op"), S("ops") },
                { S("ops"), ops },
                { S("by"), hostMachineName() },
                { S("byId"), hostMachineId().toString() },
                { S("share"), true } });
    emit logMessage(tr("Shared lists changed"));
}

// ── files ───────────────────────────────────────────────────────────────

void CollabHost::rebuildServable()
{
    m_servable.clear();
    if (!m_ws) return;
    for (const auto &list : m_ws->cueLists())
        for (int r = 0; r < list->cueCount(); ++r)
            collectPaths(list->cueAt(r)->toPayload(), m_servable);
}

// A guest may only read what the host itself put in the show: a path that was
// in the show when hosting started (or the workspace was swapped), or that the
// host's own edits brought in later. Paths a guest's ops introduced never
// qualify (unless already allowed). On top of that: local absolute paths only
// (no \\server\share, which would make the host open network connections),
// regular files, media extensions.
bool CollabHost::canServe(const QString &path) const
{
    if (path.isEmpty() || !m_servable.contains(path)) return false;
    if (!pathInSharedList(path)) return false;      // only what a shared list uses (Part 3)
    if (path.startsWith(QStringLiteral("\\\\")) || path.startsWith(QStringLiteral("//"))) return false;
    if (QDir::isRelativePath(path)) return false;
    if (!mediaExtension(path)) return false;
    return QFileInfo(path).isFile();
}

void CollabHost::sendFile(Guest *g, const QJsonObject &req)
{
    const QString path = req.value(S("path")).toString();
    auto missing = [&] { send(g, { { S("op"), S("fileMissing") }, { S("path"), path } }); };
    if (!canServe(path)) { missing(); return; }
    // Already on its way: the guest asking again means it dropped what it had
    // (a failed save), so start that file over rather than carry on mid-way.
    for (auto &o : g->files)
        if (o.path == path) {
            o.offset = 0;
            if (o.file) o.file->seek(0);
            pumpFiles(g);
            return;
        }
    if (int(g->files.size()) >= kMaxFileQueue) { missing(); return; }

    const QFileInfo fi(path);
    const qint64 mtime = fi.lastModified().toMSecsSinceEpoch();
    // The guest's cached copy is still current: no need to send it again.
    if (req.contains(S("size")) && req.contains(S("mtime"))
        && qint64(req.value(S("size")).toDouble(-1)) == fi.size()
        && qint64(req.value(S("mtime")).toDouble(-1)) == mtime) {
        send(g, { { S("op"), S("fileSame") }, { S("path"), path } });
        return;
    }
    g->files.push_back({ nullptr, path, fi.size(), 0, mtime });
    pumpFiles(g);
}

// A few chunks at a time: more are queued as the socket drains (bytesWritten),
// so a 500 MB file doesn't sit in memory or stall the event loop. Up to
// kMaxFileStreams files are streamed at once (round robin); the rest wait.
void CollabHost::pumpFiles(Guest *g)
{
    if (!m_guests.contains(g)) return;
    bool progress = true;
    while (progress && !g->files.empty() && g->sock->state() == QAbstractSocket::ConnectedState
           && g->sock->bytesToWrite() < kFileWriteAhead) {
        progress = false;
        size_t active = std::min<size_t>(g->files.size(), kMaxFileStreams);
        for (size_t i = 0; i < active && g->sock->bytesToWrite() < kFileWriteAhead;) {
            auto &o = g->files[i];
            if (!o.file) {
                auto *f = new QFile(o.path);
                if (!f->open(QIODevice::ReadOnly)) {
                    delete f;
                    send(g, { { S("op"), S("fileMissing") }, { S("path"), o.path } });
                    g->files.erase(g->files.begin() + qptrdiff(i));
                    active = std::min<size_t>(g->files.size(), kMaxFileStreams);
                    progress = true;
                    continue;
                }
                o.file = f;
                o.total = f->size();
            }
            const QByteArray bytes = o.file->read(Protocol::kFileChunk);
            if (bytes.isEmpty() && o.offset < o.total) {      // file shrank under us
                send(g, { { S("op"), S("fileMissing") }, { S("path"), o.path } });
                delete o.file;
                g->files.erase(g->files.begin() + qptrdiff(i));
                active = std::min<size_t>(g->files.size(), kMaxFileStreams);
                progress = true;
                continue;
            }
            g->sock->write(Protocol::encodeFileChunk({ { S("path"), o.path },
                                                       { S("offset"), double(o.offset) },
                                                       { S("total"), double(o.total) },
                                                       { S("size"), double(o.total) },
                                                       { S("mtime"), double(o.mtime) } }, bytes));
            o.offset += bytes.size();
            progress = true;
            if (o.offset >= o.total) {
                delete o.file;
                g->files.erase(g->files.begin() + qptrdiff(i));
                active = std::min<size_t>(g->files.size(), kMaxFileStreams);
            } else {
                ++i;
            }
        }
    }
}

} // namespace quewi::collab
