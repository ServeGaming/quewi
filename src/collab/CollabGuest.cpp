#include "collab/CollabGuest.h"

#include "collab/Identity.h"
#include "collab/WorkspaceJson.h"
#include "collab/WorkspaceMirror.h"
#include "core/Workspace.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTimer>
#include <QUdpSocket>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QUuid>
#include <QVector>

#include <algorithm>

namespace quewi::collab {

namespace {

QString S(const char *s) { return QString::fromLatin1(s); }

qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

QString hostKey(const QHostAddress &a, quint16 port)
{
    return QStringLiteral("%1:%2").arg(a.toString()).arg(port);
}

} // namespace

// ── CollabDiscovery ─────────────────────────────────────────────────────

CollabDiscovery::CollabDiscovery(QObject *parent)
    : QObject(parent)
{
    m_prune = new QTimer(this);
    m_prune->setInterval(1000);
    connect(m_prune, &QTimer::timeout, this, &CollabDiscovery::prune);
}

CollabDiscovery::~CollabDiscovery() = default;

bool CollabDiscovery::start(quint16 beaconPort)
{
    stop();
    auto *sock = new QUdpSocket(this);
    // Shared: other quewi instances on this machine listen too.
    if (!sock->bind(QHostAddress::AnyIPv4, beaconPort,
                    QAbstractSocket::ShareAddress | QAbstractSocket::ReuseAddressHint)) {
        delete sock;
        return false;
    }
    m_sock = sock;
    connect(m_sock, &QUdpSocket::readyRead, this, &CollabDiscovery::onReadyRead);
    m_prune->start();
    return true;
}

void CollabDiscovery::stop()
{
    m_prune->stop();
    delete m_sock;
    m_sock = nullptr;
    if (!m_hosts.isEmpty()) {
        m_hosts.clear();
        emit hostsChanged();
    }
}

QVector<CollabDiscovery::Host> CollabDiscovery::hosts() const
{
    QVector<Host> out;
    const qint64 now = nowMs();
    for (const Host &h : m_hosts)
        if (now - h.lastSeenMs <= Protocol::kHostStaleMs) out.append(h);
    std::sort(out.begin(), out.end(), [](const Host &a, const Host &b) {
        const int c = a.name.compare(b.name, Qt::CaseInsensitive);
        return c != 0 ? c < 0 : a.port < b.port;
    });
    return out;
}

void CollabDiscovery::onReadyRead()
{
    bool changed = false;
    while (m_sock && m_sock->hasPendingDatagrams()) {
        QByteArray data;
        data.resize(int(m_sock->pendingDatagramSize()));
        QHostAddress from;
        m_sock->readDatagram(data.data(), data.size(), &from);
        const auto b = Protocol::parseBeacon(data);
        if (!b) continue;

        bool ok = false;
        const quint32 v4 = from.toIPv4Address(&ok);
        const QHostAddress addr = ok ? QHostAddress(v4) : from;

        const QString key = hostKey(addr, b->port);
        auto it = m_hosts.find(key);
        if (it == m_hosts.end()) {
            m_hosts.insert(key, Host{ b->name, b->show, addr, b->port, nowMs() });
            changed = true;
        } else {
            if (it->name != b->name || it->show != b->show) changed = true;
            it->name = b->name;
            it->show = b->show;
            it->lastSeenMs = nowMs();
        }
    }
    if (changed) emit hostsChanged();
}

void CollabDiscovery::prune()
{
    const qint64 now = nowMs();
    bool changed = false;
    for (auto it = m_hosts.begin(); it != m_hosts.end();) {
        if (now - it->lastSeenMs > Protocol::kHostStaleMs) {
            it = m_hosts.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    if (changed) emit hostsChanged();
}

// ── CollabGuest ─────────────────────────────────────────────────────────

CollabGuest::CollabGuest(QObject *parent)
    : QObject(parent)
{
}

CollabGuest::~CollabGuest()
{
    if (m_sock) {
        m_sock->disconnect(this);
        if (m_sock->state() == QAbstractSocket::ConnectedState) {
            m_sock->write(Protocol::encodeJson({ { S("op"), S("bye") } }));
            m_sock->flush();
        }
        delete m_sock;
        m_sock = nullptr;
    }
    qDeleteAll(m_incoming);
}

void CollabGuest::connectTo(const QHostAddress &address, quint16 port,
                            const QString &myName, const QString &code)
{
    if (m_sock) {
        m_sock->disconnect(this);
        m_sock->abort();
        m_sock->deleteLater();
        m_sock = nullptr;
    }
    qDeleteAll(m_incoming);
    m_incoming.clear();
    m_requested.clear();
    m_inFlight.clear();
    m_fetchQueue.clear();
    m_missingAt.clear();
    m_missingTries.clear();
    m_incomingMeta.clear();
    m_lastResyncMs = 0;
    m_resyncQueued = false;
    delete m_mirror;
    m_mirror = nullptr;
    m_dec = Protocol::Decoder();
    m_joined = false;
    m_leaving = false;
    m_leftEmitted = false;
    m_byeWhy.clear();
    m_myName = myName;
    m_code = code;

    m_sock = new QTcpSocket(this);
    connect(m_sock, &QTcpSocket::connected, this, &CollabGuest::onConnected);
    connect(m_sock, &QTcpSocket::readyRead, this, &CollabGuest::onReadyRead);
    connect(m_sock, &QTcpSocket::disconnected, this, &CollabGuest::onDisconnected);
    connect(m_sock, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError e) {
        // A close by the host also lands here; onDisconnected words that one.
        if (e == QAbstractSocket::RemoteHostClosedError || m_leftEmitted || m_joined) return;
        finish(tr("Couldn't connect: %1").arg(m_sock ? m_sock->errorString() : QString()));
    });
    m_sock->connectToHost(address, port);
}

void CollabGuest::onConnected()
{
    send({ { S("op"), S("hello") },
           { S("name"), m_myName },
           { S("machineId"), myMachineId().toString() },
           { S("code"), m_code },
           { S("protocol"), Protocol::kVersion },
           { S("appVersion"), QCoreApplication::applicationVersion() } });
}

void CollabGuest::finish(const QString &why)
{
    if (m_leftEmitted) return;
    m_leftEmitted = true;
    m_joined = false;
    if (m_mirror) m_mirror->setMuted(true);    // nothing from a dead session goes anywhere
    emit left(why);
}

void CollabGuest::leave()
{
    if (!m_sock) { finish(QString()); return; }
    // Edits queued in this event-loop turn go out first (m_sock must still be
    // set for onMirrorOps -> send()).
    if (m_mirror && m_joined) m_mirror->flush();
    m_leaving = true;
    QTcpSocket *sock = m_sock;
    m_sock = nullptr;
    sock->disconnect(this);
    if (sock->state() == QAbstractSocket::ConnectedState) {
        sock->write(Protocol::encodeJson({ { S("op"), S("bye") } }));
        sock->flush();
        sock->disconnectFromHost();
    }
    if (sock->state() == QAbstractSocket::UnconnectedState) sock->deleteLater();
    else connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
    finish(QString());
}

void CollabGuest::onDisconnected()
{
    if (m_leaving) return;
    finish(m_byeWhy.isEmpty() ? tr("Disconnected from the host.") : m_byeWhy);
}

void CollabGuest::send(const QJsonObject &msg)
{
    if (!m_sock || m_sock->state() != QAbstractSocket::ConnectedState) return;
    m_sock->write(Protocol::encodeJson(msg));
}

QUuid CollabGuest::myMachineId() const
{
    return m_machineId.isNull() ? Identity::machineId() : m_machineId;
}

void CollabGuest::reportPlaying(const QList<QUuid> &cues)
{
    if (!m_joined) return;
    QJsonArray arr;
    for (const auto &id : cues) arr.append(id.toString());
    send({ { S("op"), S("playing") }, { S("cues"), arr } });
}

void CollabGuest::reportFinished(const QUuid &cue)
{
    if (!m_joined) return;
    send({ { S("op"), S("cueEvent") }, { S("cue"), cue.toString() }, { S("event"), S("finished") } });
}

bool CollabGuest::canEdit() const { return m_joined && m_state.allowEdit && !m_state.locked; }
bool CollabGuest::canGo() const { return m_joined && m_state.allowGo; }

void CollabGuest::setMyCue(const QUuid &cue)
{
    if (!m_joined) return;
    send({ { S("op"), S("presence") },
           { S("cue"), cue.isNull() ? QJsonValue(QJsonValue::Null) : QJsonValue(cue.toString()) } });
}

void CollabGuest::requestGo()    { if (m_joined) send({ { S("op"), S("go") } }); }
void CollabGuest::requestGo(const QUuid &cue, const QUuid &list)
{
    if (!m_joined) return;
    if (cue.isNull()) { requestGo(); return; }
    send({ { S("op"), S("go") }, { S("cue"), cue.toString() }, { S("list"), list.toString() } });
}
void CollabGuest::requestPanic() { if (m_joined) send({ { S("op"), S("panic") } }); }
void CollabGuest::requestSave()  { if (m_joined) send({ { S("op"), S("save") } }); }

// ── incoming ────────────────────────────────────────────────────────────

void CollabGuest::onReadyRead()
{
    QTcpSocket *sock = m_sock;
    if (!sock) return;
    const bool ok = m_dec.feed(sock->readAll());
    while (auto f = m_dec.next()) {
        if (f->kind == Protocol::Frame::FileChunk) handleChunk(f->json, f->data);
        else                                      handle(f->json);
        if (m_sock != sock) return;       // a handler ended the session
    }
    if (!ok) {
        sock->disconnect(this);
        sock->abort();
        finish(tr("The host sent data quewi couldn't read."));
    }
}

void CollabGuest::loadSnapshot(const QJsonObject &snap)
{
    auto ws = std::make_unique<core::Workspace>();
    if (!WorkspaceJson::fromJson(snap, *ws)) {
        emit notice(tr("The host's show couldn't be read."));
        return;
    }
    // The workspace being replaced may be torn down by whoever handles the
    // signal; whatever its mirror sees then isn't an edit.
    if (m_mirror) m_mirror->setMuted(true);
    m_pendingWs = std::move(ws);
    emit snapshotReady();
}

void CollabGuest::handle(const QJsonObject &msg)
{
    const QString op = msg.value(S("op")).toString();

    if (op == QLatin1String("welcome")) {
        m_myId = QUuid(msg.value(S("guestId")).toString());
        m_hostName = msg.value(S("hostName")).toString();
        m_showName = msg.value(S("showName")).toString();
        m_state = HostState::fromJson(msg.value(S("state")).toObject());
        m_joined = true;
        auto readPeople = [&](const QJsonArray &arr) {
            QVector<Person> out;
            for (const auto &v : arr) {
                const auto o = v.toObject();
                out.append({ QUuid(o.value(S("id")).toString()), o.value(S("name")).toString(),
                             QUuid(o.value(S("cue")).toString()), o.value(S("host")).toBool(),
                             QUuid(o.value(S("machineId")).toString()) });
            }
            return out;
        };
        m_people = readPeople(msg.value(S("people")).toArray());
        emit stateChanged();
        emit peopleChanged();
        loadSnapshot(msg.value(S("snapshot")).toObject());
    } else if (op == QLatin1String("refused")) {
        const QString why = msg.value(S("why")).toString();
        emit refused(why);
        if (m_sock) {
            m_sock->disconnect(this);
            m_sock->abort();
        }
        finish(why);
    } else if (op == QLatin1String("resync")) {
        loadSnapshot(msg.value(S("snapshot")).toObject());
    } else if (op == QLatin1String("ops")) {
        const QJsonArray ops = msg.value(S("ops")).toArray();
        if (m_pendingWs) {
            // A snapshot nobody has taken yet: keep it current.
            WorkspaceMirror tmp(m_pendingWs.get());
            tmp.applyOps(ops, false);
        } else if (m_mirror) {
            // ok=false is not fatal here: an echo of our own edit can name a
            // cue the same batch removed later.
            const auto r = m_mirror->applyOps(ops, false);
            if (r.structural && m_ws) {
                m_ws->undoStack()->clear();
                emit undoReset();
            }
            fetchFilesIn(QJsonValue(ops));
            // Someone else's change (not the echo of one of mine): history.
            // (Lists the host started or stopped sharing aren't edits.)
            const QUuid byId(msg.value(S("byId")).toString());
            if (msg.value(S("share")).toBool()) return;
            if (byId.isNull() || byId != myMachineId())
                emit changesReceived(ops, byId, msg.value(S("by")).toString());
        }
    } else if (op == QLatin1String("run")) {
        const QUuid cue(msg.value(S("cue")).toString());
        if (!cue.isNull())
            emit runRequested(cue, partFromName(msg.value(S("part")).toString()));
    } else if (op == QLatin1String("transport")) {
        emit transportRequested(msg.value(S("what")).toString(), msg.value(S("seconds")).toDouble());
    } else if (op == QLatin1String("state")) {
        const auto s = HostState::fromJson(msg.value(S("state")).toObject());
        if (!(s == m_state)) {
            m_state = s;
            emit stateChanged();
        }
    } else if (op == QLatin1String("people")) {
        QVector<Person> out;
        for (const auto &v : msg.value(S("people")).toArray()) {
            const auto o = v.toObject();
            out.append({ QUuid(o.value(S("id")).toString()), o.value(S("name")).toString(),
                         QUuid(o.value(S("cue")).toString()), o.value(S("host")).toBool(),
                         QUuid(o.value(S("machineId")).toString()) });
        }
        m_people = out;
        emit peopleChanged();
    } else if (op == QLatin1String("notice")) {
        emit notice(msg.value(S("text")).toString());
    } else if (op == QLatin1String("fileMissing")) {
        const QString path = msg.value(S("path")).toString();
        // Let a later resolve() ask again, but not more than once per 10 s.
        m_requested.remove(path);
        m_missingAt.insert(path, nowMs());
        delete m_incoming.take(path);
        fetchDone(path);
        // It may only be missing for a moment (being copied in, a drive
        // waking up): try again a few times before giving up on it.
        const int tries = ++m_missingTries[path];
        if (tries == 1)
            emit notice(tr("The host doesn't have the file %1.").arg(QFileInfo(path).fileName()));
        if (tries <= 3) {
            QTimer::singleShot(10500, this, [this, path] {
                if (m_joined && !m_requested.contains(path)) resolve(path);
            });
        }
    } else if (op == QLatin1String("fileSame")) {
        // Our cached copy is current; nothing to do.
        fetchDone(msg.value(S("path")).toString());
    } else if (op == QLatin1String("bye")) {
        m_byeWhy = msg.value(S("why")).toString();
    }
}

void CollabGuest::onMirrorOps(const QJsonArray &ops)
{
    if (canEdit()) {
        send({ { S("op"), S("ops") }, { S("ops"), ops } });
        emit changesReceived(ops, myMachineId(), m_myName);
        return;
    }
    // Not sent: the host would refuse. If something the user could edit was
    // dropped, put the guest's copy back in step (rate limited). A change that
    // is only derived data (an audio file finishing decoding) is no edit.
    if (!m_mirror || !m_mirror->hasRealChange(ops)) return;
    emit notice(tr("Editing is off — the host's show is locked or read-only."));
    requestResync();
}

void CollabGuest::requestResync()
{
    const qint64 since = nowMs() - m_lastResyncMs;
    if (since >= 2000) {
        m_lastResyncMs = nowMs();
        send({ { S("op"), S("resyncReq") } });
        return;
    }
    if (m_resyncQueued) return;
    m_resyncQueued = true;
    QTimer::singleShot(int(2000 - since) + 20, this, [this] {
        m_resyncQueued = false;
        if (!m_joined) return;
        m_lastResyncMs = nowMs();
        send({ { S("op"), S("resyncReq") } });
    });
}

std::unique_ptr<core::Workspace> CollabGuest::takeWorkspace()
{
    return std::move(m_pendingWs);
}

void CollabGuest::attach(core::Workspace *ws)
{
    delete m_mirror;
    m_mirror = nullptr;
    m_ws = ws;
    if (!ws) return;
    m_mirror = new WorkspaceMirror(ws, this);
    connect(m_mirror, &WorkspaceMirror::opsReady, this, &CollabGuest::onMirrorOps);
    if (m_leftEmitted) m_mirror->setMuted(true);
    // Ask for every file the show uses now, not when a cue first loads: a
    // cue nobody has selected yet would otherwise have no waveform and no
    // audition until someone did, and the file could arrive mid-scene.
    fetchFilesIn(QJsonValue(WorkspaceJson::toJson(*ws)));
}

void CollabGuest::fetchFilesIn(const QJsonValue &v)
{
    if (!m_joined) return;
    if (v.isObject()) {
        const QJsonObject o = v.toObject();
        for (auto it = o.begin(); it != o.end(); ++it) {
            if (it.key() == QLatin1String("filePath") && it.value().isString())
                resolve(it.value().toString());      // asks the host once if needed
            else if (it.value().isObject() || it.value().isArray())
                fetchFilesIn(it.value());
        }
    } else if (v.isArray()) {
        for (const auto &e : v.toArray()) fetchFilesIn(e);
    }
}

// ── files ───────────────────────────────────────────────────────────────

QString CollabGuest::cachePathFor(const QString &hostPath)
{
    const QString hash = QString::fromLatin1(
        QCryptographicHash::hash(hostPath.toUtf8(), QCryptographicHash::Sha1).toHex());
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
           + QStringLiteral("/collab/") + hash + QLatin1Char('/') + QFileInfo(hostPath).fileName();
}

QString CollabGuest::resolve(const QString &hostPath)
{
    if (hostPath.isEmpty()) return {};
    // A same-path local file is used as is: we can't know the host's size
    // before fetching, so a different file at the same path on this machine
    // wins (documented limitation; real guests are other computers).
    if (m_useLocal && QFileInfo::exists(hostPath)) return hostPath;
    const QString cached = cachePathFor(hostPath);
    const bool have = QFileInfo::exists(cached);       // only ever renamed into place when complete
    // Once per connection per path: ask. With a cached copy the request says
    // what we have; the host answers fileSame (nothing to do) or sends the
    // newer file, which then replaces ours. After "the host doesn't have it",
    // not again within 10 s.
    if (m_joined && !m_requested.contains(hostPath)
        && nowMs() - m_missingAt.value(hostPath, -1000000) >= 10000) {
        m_requested.insert(hostPath);
        QJsonObject req{ { S("op"), S("fileReq") }, { S("path"), hostPath } };
        if (have) {
            QFile meta(metaPathFor(cached));
            if (meta.open(QIODevice::ReadOnly)) {
                const auto o = QJsonDocument::fromJson(meta.readAll()).object();
                if (o.contains(S("size")) && o.contains(S("mtime"))) {
                    req.insert(S("size"), o.value(S("size")));
                    req.insert(S("mtime"), o.value(S("mtime")));
                }
            }
        }
        queueFetch(req);
    }
    return have ? cached : QString();
}

void CollabGuest::queueFetch(const QJsonObject &req)
{
    if (m_inFlight.size() < kMaxInFlight) {
        m_inFlight.insert(req.value(S("path")).toString());
        send(req);
    } else {
        m_fetchQueue.append(req);
    }
}

void CollabGuest::fetchDone(const QString &path)
{
    m_inFlight.remove(path);
    while (m_inFlight.size() < kMaxInFlight && !m_fetchQueue.isEmpty()) {
        const QJsonObject next = m_fetchQueue.takeFirst();
        m_inFlight.insert(next.value(S("path")).toString());
        send(next);
    }
}

void CollabGuest::handleChunk(const QJsonObject &header, const QByteArray &bytes)
{
    const QString path = header.value(S("path")).toString();
    const qint64 offset = qint64(header.value(S("offset")).toDouble());
    const qint64 total = qint64(header.value(S("total")).toDouble());
    if (path.isEmpty() || !m_requested.contains(path)) return;     // never asked for it

    const QString finalPath = cachePathFor(path);
    QFile *f = m_incoming.value(path, nullptr);
    if (!f) {
        if (offset != 0) return;
        QDir().mkpath(QFileInfo(finalPath).absolutePath());
        // Our own .part: two copies of quewi sharing one cache (two guests on
        // one computer) must never write into the same half-file.
        f = new QFile(finalPath + QStringLiteral(".%1.part").arg(QCoreApplication::applicationPid()));
        if (!f->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            if (m_saveTries.value(path) == 0)
                emit notice(tr("Couldn't save %1: %2").arg(QFileInfo(path).fileName(), f->errorString()));
            delete f;
            // The rest of this transfer is ignored (not requested any more);
            // ask again shortly rather than never.
            m_requested.remove(path);
            fetchDone(path);
            retrySaveLater(path);
            return;
        }
        m_incoming.insert(path, f);
        m_incomingMeta.insert(path, QJsonObject{
            { S("size"),  header.contains(S("size")) ? header.value(S("size")) : QJsonValue(double(total)) },
            { S("mtime"), header.value(S("mtime")) } });
    }
    if (offset != f->size() || f->write(bytes) != bytes.size()) {
        if (m_saveTries.value(path) == 0)
            emit notice(tr("Receiving %1 failed; trying again.").arg(QFileInfo(path).fileName()));
        f->remove();
        delete m_incoming.take(path);
        m_incomingMeta.remove(path);
        m_requested.remove(path);
        fetchDone(path);
        retrySaveLater(path);
        return;
    }
    if (offset + bytes.size() >= total) {
        f->close();
        auto arrived = [&] {
            delete m_incoming.take(path);
            QFile meta(metaPathFor(finalPath));
            if (meta.open(QIODevice::WriteOnly | QIODevice::Truncate))
                meta.write(QJsonDocument(m_incomingMeta.value(path)).toJson(QJsonDocument::Compact));
            m_incomingMeta.remove(path);
            m_saveTries.remove(path);
            fetchDone(path);
            emit fileArrived(path, finalPath);
        };
        QFile::remove(finalPath);
        if (f->rename(finalPath)) {
            arrived();
        } else if (QFileInfo(finalPath).size() == total) {
            // The old copy couldn't be replaced because it's open (another
            // quewi on this computer is playing it, or just saved the same
            // file): it is this very file, so use it.
            f->remove();
            arrived();
        } else {
            f->remove();
            delete m_incoming.take(path);
            m_incomingMeta.remove(path);
            m_requested.remove(path);
            fetchDone(path);
            if (m_saveTries.value(path) == 0)
                emit notice(tr("Couldn't save %1; trying again.").arg(QFileInfo(path).fileName()));
            retrySaveLater(path);
        }
    }
}

void CollabGuest::retrySaveLater(const QString &path)
{
    const int tries = ++m_saveTries[path];
    if (tries > 4) {
        emit notice(tr("Couldn't get %1 from the host.").arg(QFileInfo(path).fileName()));
        m_missingAt.insert(path, nowMs());       // a later resolve may try again in 10 s
        return;
    }
    // 1, 2, 4, 8 s: a locked file or a busy disk usually clears quickly.
    QTimer::singleShot(1000 * (1 << (tries - 1)), this, [this, path] {
        if (m_joined && !m_requested.contains(path)) resolve(path);
    });
}

} // namespace quewi::collab
