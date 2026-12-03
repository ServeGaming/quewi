#include "collab/CollabHost.h"

#include "collab/CollabProtocol.h"
#include "collab/WorkspaceJson.h"
#include "collab/WorkspaceMirror.h"
#include "core/CueList.h"
#include "core/Workspace.h"
#include "cues/Cue.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QJsonDocument>
#include <QJsonValue>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUdpSocket>

#include <deque>

namespace quewi::collab {

namespace {

constexpr int kMaxGuests = 32;
constexpr int kBadCodeLimit = 5;
constexpr qint64 kBadCodeWindowMs = 60 * 1000;
constexpr int kStateMinMs = 100;
constexpr qint64 kFileWriteAhead = 2 * Protocol::kFileChunk;   // don't queue more than this per guest

QString S(const char *s) { return QString::fromLatin1(s); }

qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

QString addressKey(const QHostAddress &a)
{
    bool ok = false;
    const quint32 v4 = a.toIPv4Address(&ok);   // ::ffff:a.b.c.d too
    return ok ? QHostAddress(v4).toString() : a.toString();
}

// Does any "filePath" string anywhere in this payload equal `path`? Generic so
// video cues' sounds (a nested payload) count without naming every cue type.
bool payloadUses(const QJsonValue &v, const QString &path)
{
    if (v.isObject()) {
        const auto o = v.toObject();
        for (auto it = o.begin(); it != o.end(); ++it) {
            if (it.key() == QLatin1String("filePath") && it.value().toString() == path) return true;
            if (it.value().isObject() && payloadUses(it.value(), path)) return true;
        }
    }
    return false;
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
        });
    return arr;
}

} // namespace

struct CollabHost::Guest {
    struct Out { QFile *file; QString path; qint64 total; qint64 offset; };

    QTcpSocket *sock = nullptr;
    Protocol::Decoder dec;
    QString addr;
    bool joined = false;
    bool dropping = false;      // being closed; ignore anything more
    QUuid id;
    QString name;
    QUuid cue;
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
    m_code = QStringLiteral("%1").arg(QRandomGenerator::system()->bounded(1000000), 6, 10, QLatin1Char('0'));
    m_badCodes.clear();
    m_stateSent = false;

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
    m_server->close();

    const auto guests = m_guests;
    m_guests.clear();
    for (Guest *g : guests) {
        g->sock->disconnect();     // no callbacks into half-torn-down state
        if (g->sock->state() == QAbstractSocket::ConnectedState) {
            g->sock->write(Protocol::encodeJson({ { S("op"), S("bye") }, { S("why"), tr("The host stopped sharing.") } }));
            g->sock->flush();
            g->sock->waitForBytesWritten(200);
            g->sock->disconnectFromHost();
        }
        g->sock->deleteLater();
        delete g;
    }

    delete m_server;   m_server = nullptr;
    delete m_beacon;   m_beacon = nullptr;
    delete m_mirror;   m_mirror = nullptr;
    m_ws = nullptr;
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
    m_ws = ws;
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
    if (m_server) sendPeople();
}

QVector<Person> CollabHost::people() const
{
    QVector<Person> out;
    if (!m_server) return out;
    out.append({ m_hostId, m_hostName, m_hostCue, true });
    for (const Guest *g : m_guests)
        if (g->joined) out.append({ g->id, g->name, g->cue, false });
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

        auto *g = new Guest;
        g->sock = sock;
        g->addr = addr;
        m_guests.append(g);
        connect(sock, &QTcpSocket::readyRead, sock, [this, g] { onReadyRead(g); });
        connect(sock, &QTcpSocket::disconnected, sock, [this, g] { onDisconnected(g); });
        connect(sock, &QTcpSocket::bytesWritten, sock, [this, g] { pumpFiles(g); });
    }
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
    g->sock->deleteLater();
    delete g;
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

void CollabHost::sendPeople()
{
    broadcast({ { S("op"), S("people") }, { S("people"), peopleJson(people()) } });
    emit peopleChanged();
}

void CollabHost::sendResync(Guest *g)
{
    if (!m_ws || !m_mirror) return;
    m_mirror->flush();     // anything queued goes out as ops first, then the snapshot supersedes it
    if (!m_guests.contains(g)) return;
    send(g, { { S("op"), S("resync") }, { S("snapshot"), WorkspaceJson::toJson(*m_ws) } });
}

void CollabHost::onMirrorOps(const QJsonArray &ops)
{
    broadcast({ { S("op"), S("ops") },
                { S("ops"), ops },
                { S("by"), m_lastEditor.isEmpty() ? S("host") : m_lastEditor } });
}

// ── messages ────────────────────────────────────────────────────────────

void CollabHost::handle(Guest *g, const QJsonObject &msg)
{
    const QString op = msg.value(S("op")).toString();

    if (!g->joined) {
        if (op != QLatin1String("hello")) { dropGuest(g); return; }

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
        g->id = QUuid::createUuid();
        m_badCodes.remove(g->addr);

        // Queued host changes go to the guests already here before the new
        // one's snapshot is taken (it already includes them).
        m_mirror->flush();
        g->joined = true;
        send(g, { { S("op"), S("welcome") },
                  { S("guestId"), g->id.toString() },
                  { S("hostName"), m_hostName },
                  { S("showName"), m_ws->name() },
                  { S("snapshot"), WorkspaceJson::toJson(*m_ws) },
                  { S("state"), m_state.toJson() },
                  { S("people"), peopleJson(people()) } });
        sendPeople();      // tell the others (the newcomer gets a second copy, harmless)
        emit guestJoined(g->name);
        return;
    }

    if (op == QLatin1String("ops")) {
        const QJsonArray ops = msg.value(S("ops")).toArray();
        if (!m_state.allowEdit || m_state.locked) {
            send(g, { { S("op"), S("notice") },
                      { S("text"), m_state.locked ? tr("The show is locked: editing is off.")
                                                  : tr("The host has turned guest editing off.") } });
            sendResync(g);
            return;
        }
        m_mirror->flush();                 // host changes still queued aren't the guest's
        m_lastEditor = g->name;
        const auto r = m_mirror->applyOps(ops, true, tr("Edit by %1").arg(g->name));
        m_mirror->flush();                 // emits the echo while m_lastEditor is set
        m_lastEditor.clear();
        if (!r.ok) {
            emit logMessage(tr("%1's edit didn't fit (%2); resyncing them").arg(g->name, r.error));
            sendResync(g);
        }
        emit editedBy(g->name);
    } else if (op == QLatin1String("resyncReq")) {
        sendResync(g);
    } else if (op == QLatin1String("presence")) {
        g->cue = QUuid(msg.value(S("cue")).toString());
        sendPeople();
    } else if (op == QLatin1String("go") || op == QLatin1String("panic")) {
        if (!m_state.allowGo) {
            send(g, { { S("op"), S("notice") }, { S("text"), tr("Guests can't GO on this show.") } });
            return;
        }
        if (op == QLatin1String("go")) emit goRequested(g->name);
        else                           emit panicRequested(g->name);
    } else if (op == QLatin1String("save")) {
        emit saveRequested(g->name);
    } else if (op == QLatin1String("fileReq")) {
        sendFile(g, msg.value(S("path")).toString());
    } else if (op == QLatin1String("bye")) {
        dropGuest(g, tr("Goodbye."));
    }
    // anything else: ignore (newer guest talking to older host)
}

// ── files ───────────────────────────────────────────────────────────────

bool CollabHost::fileIsInShow(const QString &path) const
{
    if (!m_ws || path.isEmpty()) return false;
    for (const auto &list : m_ws->cueLists())
        for (int r = 0; r < list->cueCount(); ++r)
            if (payloadUses(list->cueAt(r)->toPayload(), path)) return true;
    return false;
}

void CollabHost::sendFile(Guest *g, const QString &path)
{
    auto missing = [&] { send(g, { { S("op"), S("fileMissing") }, { S("path"), path } }); };
    if (!fileIsInShow(path)) { missing(); return; }
    for (const auto &o : g->files)
        if (o.path == path) return;          // already on its way
    auto *f = new QFile(path);
    if (!f->open(QIODevice::ReadOnly)) { delete f; missing(); return; }
    g->files.push_back({ f, path, f->size(), 0 });
    pumpFiles(g);
}

// A few chunks at a time: more are queued as the socket drains (bytesWritten),
// so a 500 MB file doesn't sit in memory or stall the event loop.
void CollabHost::pumpFiles(Guest *g)
{
    if (!m_guests.contains(g)) return;
    while (!g->files.empty() && g->sock->state() == QAbstractSocket::ConnectedState
           && g->sock->bytesToWrite() < kFileWriteAhead) {
        auto &o = g->files.front();
        const QByteArray bytes = o.file->read(Protocol::kFileChunk);
        if (bytes.isEmpty() && o.offset < o.total) {      // file shrank under us
            send(g, { { S("op"), S("fileMissing") }, { S("path"), o.path } });
            delete o.file;
            g->files.pop_front();
            continue;
        }
        g->sock->write(Protocol::encodeFileChunk({ { S("path"), o.path },
                                                   { S("offset"), double(o.offset) },
                                                   { S("total"), double(o.total) } }, bytes));
        o.offset += bytes.size();
        if (o.offset >= o.total) {
            delete o.file;
            g->files.pop_front();
        }
    }
}

} // namespace quewi::collab
