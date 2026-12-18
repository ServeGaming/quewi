// Collaboration over real sockets: one process, everything on 127.0.0.1.
#include <QDir>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QUdpSocket>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QStringList>
#include <QUuid>
#include <QVector>

#include "audio/AudioCue.h"
#include "collab/CollabGuest.h"
#include "collab/CollabHost.h"
#include "collab/CollabProtocol.h"
#include "collab/Identity.h"
#include "collab/Roles.h"
#include "collab/WorkspaceJson.h"
#include "core/CollabShare.h"
#include "core/CueList.h"
#include "core/OutputRoles.h"
#include "core/UndoCommands.h"
#include "core/Workspace.h"
#include "cues/FadeCue.h"
#include "cues/GroupCue.h"
#include "cues/MemoCue.h"
#include "cues/TargetingCue.h"
#include "video/VideoCue.h"

#include <memory>

using namespace quewi;
using core::CueList;
using core::Workspace;
using collab::CollabGuest;
using collab::CollabHost;
using collab::HostState;
namespace P = collab::Protocol;
namespace WJ = collab::WorkspaceJson;

Q_DECLARE_METATYPE(QUuid)
Q_DECLARE_METATYPE(quewi::collab::RunPart)

namespace {

constexpr quint16 kTestPort = 54100;
const QHostAddress kLocal = QHostAddress::LocalHost;

QString S(const char *s) { return QString::fromLatin1(s); }

// "Only there, the whole cue" (commas inside braces break QCOMPARE's macro args).
collab::RouteDest dest(const QUuid &machine, collab::RunPart part)
{
    return collab::RouteDest{ machine, part };
}
QList<collab::RouteDest> only(const QUuid &machine, collab::RunPart part = collab::RunPart::All)
{
    return QList<collab::RouteDest>{ collab::RouteDest{ machine, part } };
}

std::unique_ptr<cues::Cue> memo(const QString &name, double number = 0)
{
    auto c = std::make_unique<cues::MemoCue>();
    c->setField(S("name"), name);
    c->setField(S("number"), number);
    return c;
}

CueList *L(Workspace &w, int i = 0) { return w.cueLists()[size_t(i)].get(); }
QJsonObject J(Workspace &w) { return WJ::toJson(w); }

// A guest plus the workspace it has installed.
struct Rig {
    std::unique_ptr<CollabGuest> g = std::make_unique<CollabGuest>();
    std::unique_ptr<Workspace> ws;
    int snapshots = 0;
    QStringList notices;
    QStringList lefts;
    QStringList refusals;
    int undoResets = 0;

    QUuid machine = QUuid::createUuid();      // every "computer" in this process has its own id

    Rig()
    {
        g->setMachineId(machine);
        QObject::connect(g.get(), &CollabGuest::snapshotReady, g.get(), [this] {
            auto neu = g->takeWorkspace();
            g->attach(neu.get());        // the old mirror goes before the old workspace
            ws = std::move(neu);
            ++snapshots;
        });
        QObject::connect(g.get(), &CollabGuest::notice, g.get(), [this](const QString &t) { notices << t; });
        QObject::connect(g.get(), &CollabGuest::left, g.get(), [this](const QString &t) { lefts << t; });
        QObject::connect(g.get(), &CollabGuest::refused, g.get(), [this](const QString &t) { refusals << t; });
        QObject::connect(g.get(), &CollabGuest::undoReset, g.get(), [this] { ++undoResets; });
    }
};

// Speaks the protocol by hand: for what a well-behaved guest never does.
struct Raw {
    QTcpSocket sock;
    P::Decoder dec;
    QList<P::Frame> frames;

    bool connectTo(quint16 port)
    {
        sock.connectToHost(kLocal, port);
        return sock.waitForConnected(3000);
    }
    void send(const QJsonObject &o) { sock.write(P::encodeJson(o)); sock.flush(); }
    void pump()
    {
        QCoreApplication::processEvents();
        dec.feed(sock.readAll());
        while (auto f = dec.next()) frames.append(*f);
    }
    // First message with this op, waiting up to 3 s.
    bool waitFor(const QString &op, QJsonObject *out = nullptr)
    {
        for (int i = 0; i < 300; ++i) {
            pump();
            for (const auto &f : std::as_const(frames))
                if (f.kind == P::Frame::Json && f.json.value(S("op")).toString() == op) {
                    if (out) *out = f.json;
                    return true;
                }
            QTest::qWait(10);
        }
        return false;
    }
    int count(const QString &op)
    {
        pump();
        int n = 0;
        for (const auto &f : std::as_const(frames))
            if (f.kind == P::Frame::Json && f.json.value(S("op")).toString() == op) ++n;
        return n;
    }
    QJsonObject hello(const QString &code, int protocol = P::kVersion, const QString &name = S("Raw"))
    {
        return { { S("op"), S("hello") }, { S("name"), name }, { S("code"), code }, { S("protocol"), protocol } };
    }
};

} // namespace

class CollabNetTests : public QObject {
    Q_OBJECT

    QTemporaryDir m_identityDir;
    QUuid m_hostMachine = QUuid::createUuid();
    std::unique_ptr<Workspace> m_ws;
    std::unique_ptr<CollabHost> m_host;
    std::vector<std::unique_ptr<Rig>> m_rigs;
    QUuid idA, idB, idC;

    Rig *join(const QString &name)
    {
        m_rigs.push_back(std::make_unique<Rig>());
        Rig *r = m_rigs.back().get();
        r->g->connectTo(kLocal, m_host->port(), name, m_host->code());
        return r;
    }
    Rig *joined(const QString &name)
    {
        Rig *r = join(name);
        [&] { QTRY_VERIFY_WITH_TIMEOUT(r->snapshots >= 1, 5000); }();
        return r;
    }
    bool sameAsHost(Rig *r) { return r->ws && J(*r->ws) == J(*m_ws); }
    HostState st(bool locked = false, bool edit = true, bool go = false)
    {
        HostState s;
        s.locked = locked; s.allowEdit = edit; s.allowGo = go;
        return s;
    }
    void editName(cues::Cue *c, const QString &v)
    {
        m_ws->undoStack()->push(new core::EditCueFieldCommand(c, S("name"), c->field(S("name")), v));
    }

    static QString writeFile(const QTemporaryDir &dir, const QString &name, const QByteArray &data)
    {
        const QString p = dir.filePath(name);
        QFile f(p);
        if (f.open(QIODevice::WriteOnly)) f.write(data);
        return p;
    }
    static QJsonObject setPath(const QString &list, const QUuid &id, const QString &path)
    {
        return { { S("op"), S("cueSet") }, { S("list"), list }, { S("id"), id.toString() },
                 { S("fields"), QJsonObject{ { S("filePath"), path } } } };
    }
    cues::Cue *addAudio(const QString &path)
    {
        auto a = std::make_unique<audio::AudioCue>();
        if (!path.isEmpty()) a->setField(S("filePath"), path);
        auto *p = a.get();
        L(*m_ws)->insertCue(0, std::move(a));
        return p;
    }
    int chunks(Raw &raw)
    {
        raw.pump();
        int n = 0;
        for (const auto &f : std::as_const(raw.frames)) n += f.kind == P::Frame::FileChunk;
        return n;
    }

private slots:
    void initTestCase()
    {
        qRegisterMetaType<QUuid>();
        qRegisterMetaType<quewi::collab::RunPart>();
        QStandardPaths::setTestModeEnabled(true);
        // The user's real machine id / name must never be touched by tests.
        QVERIFY(m_identityDir.isValid());
        collab::Identity::setStorePath(m_identityDir.filePath(S("identity.ini")));
    }

    void cleanupTestCase()
    {
        audio::AudioCue::setPathResolver({});
        QDir(QFileInfo(CollabGuest::cachePathFor(S("x"))).absolutePath()).removeRecursively();
    }

    void init()
    {
        m_ws = std::make_unique<Workspace>();
        m_ws->setName(S("Test show"));
        auto list = std::make_unique<CueList>(S("Main"));
        auto a = memo(S("A"), 1), b = memo(S("B"), 2), c = memo(S("C"), 3);
        idA = a->id(); idB = b->id(); idC = c->id();
        list->insertCue(0, std::move(a));
        list->insertCue(1, std::move(b));
        list->insertCue(2, std::move(c));
        m_ws->addCueList(std::move(list));
        m_ws->markClean();

        m_host = std::make_unique<CollabHost>();
        m_host->setBeaconEnabled(false);
        m_host->setIdentity(m_hostMachine, S("HostPC"));
        QVERIFY(m_host->start(m_ws.get(), S("HostPC"), kTestPort, kLocal));
        m_host->setCode(S("123456"));
    }

    void cleanup()
    {
        m_rigs.clear();
        m_host.reset();
        m_ws.reset();
    }

    // ── protocol ────────────────────────────────────────────────────────

    void protocolRoundTrip()
    {
        const QJsonObject a{ { S("op"), S("x") }, { S("n"), 1 } };
        const QJsonObject b{ { S("op"), S("y") }, { S("s"), S("héllo") } };
        const QByteArray bytes = P::encodeJson(a) + P::encodeJson(b);

        // Whole, then one byte at a time, then all merged.
        P::Decoder whole;
        QVERIFY(whole.feed(bytes));
        QCOMPARE(whole.next()->json, a);
        QCOMPARE(whole.next()->json, b);
        QVERIFY(!whole.next());

        P::Decoder drip;
        int got = 0;
        for (char ch : bytes) {
            QVERIFY(drip.feed(QByteArray(1, ch)));
            while (auto f = drip.next()) { QCOMPARE(f->kind, P::Frame::Json); ++got; }
        }
        QCOMPARE(got, 2);

        // Two frames split mid-way through the second.
        P::Decoder split;
        const int cut = P::encodeJson(a).size() + 3;
        QVERIFY(split.feed(bytes.left(cut)));
        QCOMPARE(split.next()->json, a);
        QVERIFY(!split.next());
        QVERIFY(split.feed(bytes.mid(cut)));
        QCOMPARE(split.next()->json, b);

        // File chunk with binary bytes.
        QByteArray bin;
        for (int i = 0; i < 1000; ++i) bin.append(char(i * 7));
        const QJsonObject hdr{ { S("path"), S("C:/a.wav") }, { S("offset"), 0 }, { S("total"), 1000 } };
        P::Decoder d;
        QVERIFY(d.feed(P::encodeFileChunk(hdr, bin)));
        const auto f = d.next();
        QVERIFY(f);
        QCOMPARE(f->kind, P::Frame::FileChunk);
        QCOMPARE(f->json, hdr);
        QCOMPARE(f->data, bin);
    }

    void protocolRejectsBadStreams()
    {
        // Frame bigger than the limit.
        QByteArray big;
        const quint32 len = quint32(P::kMaxFrame + 1);
        big.append(char(len >> 24)); big.append(char(len >> 16)); big.append(char(len >> 8)); big.append(char(len));
        big.append(char(0));
        P::Decoder d1;
        QVERIFY(!d1.feed(big));
        QVERIFY(!d1.error().isEmpty());
        QVERIFY(!d1.feed(QByteArray("more")));     // stays broken

        // Not JSON.
        QByteArray junk;
        junk.append(char(0)); junk.append(char(0)); junk.append(char(0)); junk.append(char(4));
        junk.append(char(0)); junk.append("abc");
        P::Decoder d2;
        QVERIFY(!d2.feed(junk));

        // Unknown kind.
        QByteArray kind = P::encodeJson({ { S("op"), S("x") } });
        kind[4] = char(9);
        P::Decoder d3;
        QVERIFY(!d3.feed(kind));

        // Zero length.
        P::Decoder d4;
        QVERIFY(!d4.feed(QByteArray(4, '\0')));
    }

    void beaconMakeAndParse()
    {
        const auto o = P::makeBeacon(S("FOH-PC"), S("Hamlet"), 53562);
        const auto b = P::parseBeacon(QJsonDocument(o).toJson(QJsonDocument::Compact));
        QVERIFY(b);
        QCOMPARE(b->name, S("FOH-PC"));
        QCOMPARE(b->show, S("Hamlet"));
        QCOMPARE(b->port, quint16(53562));
        QVERIFY(!P::parseBeacon("not json"));
        QVERIFY(!P::parseBeacon("{\"hello\":1}"));
        QVERIFY(!P::parseBeacon("{\"quewiCollab\":1,\"port\":0}"));
    }

    // ── discovery ───────────────────────────────────────────────────────

    void discoveryHearsBeacon()
    {
        // A port the OS says is free right now (a fixed one fell inside a
        // range Windows had reserved on one PC, and the test failed there).
        quint16 port = 0;
        {
            QUdpSocket probe;
            QVERIFY(probe.bind(QHostAddress::AnyIPv4, 0));
            port = probe.localPort();
        }
        collab::CollabDiscovery disc;
        QVERIFY(disc.start(port));
        QSignalSpy changed(&disc, &collab::CollabDiscovery::hostsChanged);

        QUdpSocket tx;
        const auto beacon = QJsonDocument(P::makeBeacon(S("Zed"), S("Show Z"), 5000)).toJson(QJsonDocument::Compact);
        const auto beacon2 = QJsonDocument(P::makeBeacon(S("Amy"), S("Show A"), 5001)).toJson(QJsonDocument::Compact);
        tx.writeDatagram(beacon, kLocal, port);
        tx.writeDatagram(beacon2, kLocal, port);
        tx.writeDatagram("garbage", kLocal, port);
        QTRY_COMPARE_WITH_TIMEOUT(disc.hosts().size(), 2, 3000);
        QVERIFY(changed.count() >= 1);
        const auto hosts = disc.hosts();
        QCOMPARE(hosts[0].name, S("Amy"));          // sorted by name
        QCOMPARE(hosts[0].port, quint16(5001));
        QCOMPARE(hosts[0].show, S("Show A"));
        QCOMPARE(hosts[0].address, QHostAddress(QHostAddress::LocalHost));
        QCOMPARE(hosts[1].name, S("Zed"));

        // They go quiet: gone after kHostStaleMs.
        QTRY_COMPARE_WITH_TIMEOUT(disc.hosts().size(), 0, P::kHostStaleMs + 4000);
    }

    // ── joining ─────────────────────────────────────────────────────────

    void wrongCodeRefused()
    {
        Rig rig;
        rig.g->connectTo(kLocal, m_host->port(), S("Eve"), S("000000"));
        QTRY_VERIFY_WITH_TIMEOUT(!rig.lefts.isEmpty(), 5000);
        QCOMPARE(rig.refusals.size(), 1);
        QVERIFY(!rig.g->isJoined());
        QCOMPARE(rig.snapshots, 0);
        QCOMPARE(m_host->people().size(), 1);      // just the host
    }

    void wrongProtocolRefused()
    {
        Raw raw;
        QVERIFY(raw.connectTo(m_host->port()));
        raw.send(raw.hello(m_host->code(), 99));
        QJsonObject r;
        QVERIFY(raw.waitFor(S("refused"), &r));
        QVERIFY(!r.value(S("why")).toString().isEmpty());
        QCOMPARE(raw.count(S("welcome")), 0);
        QTRY_COMPARE_WITH_TIMEOUT(raw.sock.state(), QAbstractSocket::UnconnectedState, 3000);
    }

    void tooManyWrongCodesBlocksAddress()
    {
        for (int i = 0; i < 5; ++i) {
            Rig rig;
            rig.g->connectTo(kLocal, m_host->port(), S("Eve"), S("00000%1").arg(i));
            QTRY_VERIFY_WITH_TIMEOUT(!rig.lefts.isEmpty(), 5000);
            QCOMPARE(rig.refusals.size(), 1);
        }
        // Now even the right code gets silence: closed, no refusal, no welcome.
        Rig good;
        good.g->connectTo(kLocal, m_host->port(), S("Real"), m_host->code());
        QTRY_VERIFY_WITH_TIMEOUT(!good.lefts.isEmpty(), 5000);
        QCOMPARE(good.refusals.size(), 0);
        QCOMPARE(good.snapshots, 0);
        QVERIFY(!good.g->isJoined());
    }

    void joinGivesSnapshot()
    {
        QSignalSpy joinedSpy(m_host.get(), &CollabHost::guestJoined);
        Rig *a = joined(S("Alice"));
        QVERIFY(a->g->isJoined());
        QCOMPARE(a->g->hostName(), S("HostPC"));
        QCOMPARE(a->g->showName(), S("Test show"));
        QCOMPARE(J(*a->ws), J(*m_ws));
        QCOMPARE(a->ws->undoStack()->count(), 0);
        QCOMPARE(joinedSpy.count(), 1);
        QCOMPARE(joinedSpy.first().first().toString(), S("Alice"));
        QCOMPARE(m_host->people().size(), 2);
        QTRY_COMPARE_WITH_TIMEOUT(a->g->people().size(), 2, 3000);
        QVERIFY(a->g->people().first().host);
    }

    // ── edits ───────────────────────────────────────────────────────────

    void hostEditsReachGuests()
    {
        Rig *a = joined(S("Alice"));
        Rig *b = joined(S("Bob"));
        QVERIFY(sameAsHost(a) && sameAsHost(b));

        editName(L(*m_ws)->cueAt(0), S("A renamed"));
        QTRY_VERIFY_WITH_TIMEOUT(sameAsHost(a) && sameAsHost(b), 5000);
        QCOMPARE(L(*a->ws)->cueAt(0)->field(S("name")).toString(), S("A renamed"));

        m_ws->undoStack()->push(new core::InsertCueCommand(L(*m_ws), 1, memo(S("New"), 9)));
        QTRY_VERIFY_WITH_TIMEOUT(sameAsHost(a) && sameAsHost(b), 5000);
        QCOMPARE(L(*a->ws)->cueCount(), 4);

        m_ws->undoStack()->push(new core::MoveCueCommand(L(*m_ws), 0, 3));
        QTRY_VERIFY_WITH_TIMEOUT(sameAsHost(a) && sameAsHost(b), 5000);

        m_ws->undoStack()->push(new core::RemoveCueCommand(L(*m_ws), 2));
        QTRY_VERIFY_WITH_TIMEOUT(sameAsHost(a) && sameAsHost(b), 5000);
        QCOMPARE(L(*a->ws)->cueCount(), 3);
        QCOMPARE(a->undoResets > 0, true);     // structural host change cleared the guest's undo stack
    }

    void guestEditAppliesOnHostAndEchoes()
    {
        Rig *a = joined(S("Alice"));
        Rig *b = joined(S("Bob"));
        QSignalSpy edited(m_host.get(), &CollabHost::editedBy);
        const int before = m_ws->undoStack()->count();

        L(*a->ws)->cueAt(1)->setField(S("name"), S("B by Alice"));

        QTRY_COMPARE_WITH_TIMEOUT(L(*m_ws)->cueAt(1)->field(S("name")).toString(), S("B by Alice"), 5000);
        QCOMPARE(m_ws->undoStack()->count(), before + 1);      // one undo step
        QCOMPARE(m_ws->undoStack()->undoText(), S("Edit by Alice"));
        QTRY_VERIFY_WITH_TIMEOUT(sameAsHost(a) && sameAsHost(b), 5000);
        QCOMPARE(edited.count(), 1);
        QCOMPARE(edited.first().first().toString(), S("Alice"));

        // The host's undo undoes it for everyone.
        m_ws->undoStack()->undo();
        QTRY_COMPARE_WITH_TIMEOUT(L(*b->ws)->cueAt(1)->field(S("name")).toString(), S("B"), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(sameAsHost(a), 5000);
    }

    void twoGuestsDifferentFieldsConverge()
    {
        Rig *a = joined(S("Alice"));
        Rig *b = joined(S("Bob"));
        // Same turn, same cue, different fields.
        L(*a->ws)->cueAt(0)->setField(S("name"), S("Alice's name"));
        L(*b->ws)->cueAt(0)->setField(S("notes"), S("Bob's note"));
        QTRY_VERIFY_WITH_TIMEOUT(sameAsHost(a) && sameAsHost(b), 5000);
        auto *c = L(*m_ws)->cueAt(0);
        QCOMPARE(c->field(S("name")).toString(), S("Alice's name"));
        QCOMPARE(c->field(S("notes")).toString(), S("Bob's note"));

        // Same field: last one wins, everyone agrees.
        L(*a->ws)->cueAt(2)->setField(S("name"), S("from A"));
        L(*b->ws)->cueAt(2)->setField(S("name"), S("from B"));
        QTRY_VERIFY_WITH_TIMEOUT(sameAsHost(a) && sameAsHost(b), 5000);
    }

    void guestInsertMoveRemoveAndLists()
    {
        Rig *a = joined(S("Alice"));
        Rig *b = joined(S("Bob"));

        L(*a->ws)->insertCue(1, memo(S("From Alice"), 1.5));
        QTRY_VERIFY_WITH_TIMEOUT(sameAsHost(a) && sameAsHost(b), 5000);
        QCOMPARE(L(*m_ws)->cueCount(), 4);
        QCOMPARE(L(*m_ws)->cueAt(1)->field(S("name")).toString(), S("From Alice"));

        // Move C to the top (take + insert = a move).
        auto taken = L(*a->ws)->takeCue(3);
        L(*a->ws)->insertCue(0, std::move(taken));
        QTRY_VERIFY_WITH_TIMEOUT(sameAsHost(a) && sameAsHost(b), 5000);
        QCOMPARE(L(*m_ws)->cueAt(0)->id(), idC);

        L(*b->ws)->takeCue(2);       // remove whichever sits at row 2
        QTRY_VERIFY_WITH_TIMEOUT(sameAsHost(a) && sameAsHost(b), 5000);
        QCOMPARE(L(*m_ws)->cueCount(), 3);

        // A whole new list with a cue in it.
        auto extra = std::make_unique<CueList>(S("Extra"));
        extra->insertCue(0, memo(S("In extra")));
        a->ws->addCueList(std::move(extra));
        QTRY_VERIFY_WITH_TIMEOUT(sameAsHost(a) && sameAsHost(b), 5000);
        QCOMPARE(int(m_ws->cueLists().size()), 2);
        QCOMPARE(L(*m_ws, 1)->cueCount(), 1);
    }

    // ── permissions ─────────────────────────────────────────────────────

    void lockedHostRejectsGuestEditsAndResyncs()
    {
        Rig *a = joined(S("Alice"));
        const int undoBefore = m_ws->undoStack()->count();
        m_host->setState(st(/*locked*/ true));
        QTRY_VERIFY_WITH_TIMEOUT(a->g->state().locked, 3000);
        QVERIFY(!a->g->canEdit());

        const int snapsBefore = a->snapshots;
        L(*a->ws)->cueAt(0)->setField(S("name"), S("sneaky"));
        // Dropped on the guest, then the guest is put back in step.
        QTRY_VERIFY_WITH_TIMEOUT(a->snapshots > snapsBefore, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(sameAsHost(a), 5000);
        QVERIFY(!a->notices.isEmpty());
        QCOMPARE(m_ws->undoStack()->count(), undoBefore);
        QCOMPARE(L(*m_ws)->cueAt(0)->field(S("name")).toString(), S("A"));
    }

    void allowEditOffRejectsGuestEdits()
    {
        Rig *a = joined(S("Alice"));
        m_host->setState(st(false, /*edit*/ false));
        QTRY_VERIFY_WITH_TIMEOUT(!a->g->state().allowEdit, 3000);
        const int snapsBefore = a->snapshots;
        L(*a->ws)->cueAt(0)->setField(S("name"), S("nope"));
        QTRY_VERIFY_WITH_TIMEOUT(a->snapshots > snapsBefore, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(sameAsHost(a), 5000);

        // Back on: edits flow again.
        m_host->setState(st(false, true));
        QTRY_VERIFY_WITH_TIMEOUT(a->g->canEdit(), 3000);
        L(*a->ws)->cueAt(0)->setField(S("name"), S("yes"));
        QTRY_COMPARE_WITH_TIMEOUT(L(*m_ws)->cueAt(0)->field(S("name")).toString(), S("yes"), 5000);
    }

    // The host enforces it even if a guest ignores its own state.
    void hostEnforcesLockAgainstRawClient()
    {
        m_host->setState(st(true));
        Raw raw;
        QVERIFY(raw.connectTo(m_host->port()));
        raw.send(raw.hello(m_host->code()));
        QVERIFY(raw.waitFor(S("welcome")));
        const QJsonArray ops{ QJsonObject{ { S("op"), S("cueSet") },
                                           { S("list"), L(*m_ws)->id().toString() },
                                           { S("id"), idA.toString() },
                                           { S("fields"), QJsonObject{ { S("name"), S("hacked") } } } } };
        raw.send({ { S("op"), S("ops") }, { S("ops"), ops } });
        QVERIFY(raw.waitFor(S("notice")));
        QVERIFY(raw.waitFor(S("resync")));
        QCOMPARE(L(*m_ws)->cueAt(0)->field(S("name")).toString(), S("A"));
    }

    void goOnlyWhenAllowed()
    {
        Rig *a = joined(S("Alice"));
        QSignalSpy go(m_host.get(), &CollabHost::goRequested);
        QSignalSpy panic(m_host.get(), &CollabHost::panicRequested);

        a->g->requestGo();
        a->g->requestPanic();
        QTRY_VERIFY_WITH_TIMEOUT(a->notices.size() >= 2, 3000);   // host said no, twice
        QTest::qWait(150);
        QCOMPARE(go.count(), 0);
        QCOMPARE(panic.count(), 0);

        m_host->setState(st(false, true, /*go*/ true));
        QTRY_VERIFY_WITH_TIMEOUT(a->g->canGo(), 3000);
        a->g->requestGo();
        QTRY_COMPARE_WITH_TIMEOUT(go.count(), 1, 3000);
        QCOMPARE(go.first().first().toString(), S("Alice"));
        a->g->requestPanic();
        QTRY_COMPARE_WITH_TIMEOUT(panic.count(), 1, 3000);
        QCOMPARE(panic.first().first().toString(), S("Alice"));
    }

    void saveRequest()
    {
        Rig *a = joined(S("Alice"));
        QSignalSpy save(m_host.get(), &CollabHost::saveRequested);
        a->g->requestSave();
        QTRY_COMPARE_WITH_TIMEOUT(save.count(), 1, 3000);
        QCOMPARE(save.first().first().toString(), S("Alice"));
    }

    void hostStateReachesGuests()
    {
        Rig *a = joined(S("Alice"));
        QSignalSpy changed(a->g.get(), &CollabGuest::stateChanged);
        HostState s = st(false, true, true);
        s.standby = idB;
        s.playing = { idA, idC };
        s.dirty = true;
        s.path = S("C:/shows/x.quewi");
        m_host->setState(s);
        QTRY_VERIFY_WITH_TIMEOUT(a->g->state() == s, 3000);
        // Unchanged state is not re-sent.
        const int n = changed.count();
        m_host->setState(s);
        QTest::qWait(250);
        QCOMPARE(changed.count(), n);
    }

    // ── presence ────────────────────────────────────────────────────────

    void presenceShowsEveryoneEverywhere()
    {
        Rig *a = joined(S("Alice"));
        Rig *b = joined(S("Bob"));
        a->g->setMyCue(idA);
        b->g->setMyCue(idB);
        m_host->setHostCue(idC);

        auto check = [&](const QVector<collab::Person> &p) {
            if (p.size() != 3) return false;
            QHash<QString, collab::Person> by;
            for (const auto &x : p) by.insert(x.name, x);
            return by.value(S("HostPC")).host && by.value(S("HostPC")).cue == idC
                && by.value(S("Alice")).cue == idA && by.value(S("Bob")).cue == idB;
        };
        QTRY_VERIFY_WITH_TIMEOUT(check(m_host->people()), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(check(a->g->people()), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(check(b->g->people()), 3000);

        a->g->setMyCue(QUuid());
        QTRY_VERIFY_WITH_TIMEOUT(m_host->people().at(1).cue.isNull() || m_host->people().at(2).cue.isNull(), 3000);
    }

    void guestDisconnectShrinksPeople()
    {
        QSignalSpy leftSpy(m_host.get(), &CollabHost::guestLeft);
        Rig *a = joined(S("Alice"));
        Rig *b = joined(S("Bob"));
        QTRY_COMPARE_WITH_TIMEOUT(b->g->people().size(), 3, 3000);
        a->g->leave();
        QCOMPARE(a->lefts.size(), 1);
        QCOMPARE(a->lefts.first(), QString());
        QTRY_COMPARE_WITH_TIMEOUT(m_host->people().size(), 2, 3000);
        QTRY_COMPARE_WITH_TIMEOUT(b->g->people().size(), 2, 3000);
        QCOMPARE(leftSpy.count(), 1);
        QCOMPARE(leftSpy.first().first().toString(), S("Alice"));
    }

    void hostStopTellsGuests()
    {
        Rig *a = joined(S("Alice"));
        m_host->stop();
        QVERIFY(!m_host->isRunning());
        QTRY_VERIFY_WITH_TIMEOUT(!a->lefts.isEmpty(), 3000);
        QVERIFY(!a->lefts.first().isEmpty());       // told why
        QVERIFY(!a->g->isJoined());
    }

    // ── whole-show swap ─────────────────────────────────────────────────

    void hostSetWorkspaceResyncsGuests()
    {
        Rig *a = joined(S("Alice"));
        Rig *b = joined(S("Bob"));

        Workspace ws2;
        ws2.setName(S("Second show"));
        auto l = std::make_unique<CueList>(S("Other"));
        l->insertCue(0, memo(S("Only cue"), 1));
        ws2.addCueList(std::move(l));
        ws2.markClean();

        m_host->setWorkspace(&ws2);
        QTRY_VERIFY_WITH_TIMEOUT(a->snapshots >= 2 && b->snapshots >= 2, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(J(*a->ws) == J(ws2) && J(*b->ws) == J(ws2), 5000);

        // Edits on the new workspace still flow.
        ws2.undoStack()->push(new core::EditCueFieldCommand(
            L(ws2)->cueAt(0), S("name"), L(ws2)->cueAt(0)->field(S("name")), S("changed")));
        QTRY_VERIFY_WITH_TIMEOUT(J(*a->ws) == J(ws2) && J(*b->ws) == J(ws2), 5000);
        a->ws->cueLists();      // (keep rigs alive past ws2 below)
        m_rigs.clear();
        m_host->stop();
    }

    // ── files ───────────────────────────────────────────────────────────

    void fileTransfer()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(S("song.wav"));
        QByteArray data(1024 * 1024 + 123, 0);
        for (auto &ch : data) ch = char(QRandomGenerator::global()->bounded(256));
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(data);
        f.close();

        // One audio cue and one video cue whose sound uses it (nested payload).
        auto audio = std::make_unique<audio::AudioCue>();
        audio->setField(S("filePath"), path);
        L(*m_ws)->insertCue(0, std::move(audio));
        const QString videoSoundFile = dir.filePath(S("vsound.wav"));
        QFile vf(videoSoundFile);
        QVERIFY(vf.open(QIODevice::WriteOnly));
        vf.write("tiny");
        vf.close();
        auto video = std::make_unique<video::VideoCue>();
        video->setField(S("sound.filePath"), videoSoundFile);
        L(*m_ws)->insertCue(1, std::move(video));

        Rig *a = joined(S("Alice"));
        a->g->setUseLocalFiles(false);
        QSignalSpy arrived(a->g.get(), &CollabGuest::fileArrived);
        const QString cached = CollabGuest::cachePathFor(path);
        QFile::remove(cached);

        QCOMPARE(a->g->resolve(path), QString());         // not here yet → asked
        QCOMPARE(a->g->resolve(path), QString());         // asked only once
        QTRY_COMPARE_WITH_TIMEOUT(arrived.count(), 1, 10000);
        QCOMPARE(arrived.first().at(0).toString(), path);
        QCOMPARE(arrived.first().at(1).toString(), cached);
        QCOMPARE(a->g->resolve(path), cached);
        QFile got(cached);
        QVERIFY(got.open(QIODevice::ReadOnly));
        QCOMPARE(got.readAll(), data);
        QVERIFY(!QFile::exists(cached + S(".part")));

        // A video cue's soundtrack is also in the show.
        QCOMPARE(a->g->resolve(videoSoundFile), QString());
        QTRY_COMPARE_WITH_TIMEOUT(arrived.count(), 2, 5000);
        QFile vgot(CollabGuest::cachePathFor(videoSoundFile));
        QVERIFY(vgot.open(QIODevice::ReadOnly));
        QCOMPARE(vgot.readAll(), QByteArray("tiny"));
    }

    // A cue the host adds (or points at a new file) is fetched straight away,
    // without anyone on the guest loading it first.
    void newFilesAreFetchedWithoutAsking()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(S("added-later.wav"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QByteArray(70000, 'x'));
        f.close();
        Rig *a = joined(S("Alice"));
        a->g->setUseLocalFiles(false);
        QSignalSpy arrived(a->g.get(), &CollabGuest::fileArrived);
        QFile::remove(CollabGuest::cachePathFor(path));

        auto audio = std::make_unique<audio::AudioCue>();
        audio->setField(S("filePath"), path);
        L(*m_ws)->insertCue(0, std::move(audio));
        QTRY_COMPARE_WITH_TIMEOUT(arrived.count(), 1, 10000);
        QCOMPARE(arrived.first().at(0).toString(), path);
    }

    // A show with far more files than the host's per-guest queue: the guest
    // paces its requests, so every one arrives.
    void manyFilesAllArrive()
    {
        QTemporaryDir dir;
        constexpr int n = 100;
        for (int i = 0; i < n; ++i) {
            const QString path = writeFile(dir, S("f%1.wav").arg(i), QByteArray(2000 + i, char(i)));
            QFile::remove(CollabGuest::cachePathFor(path));
            auto audio = std::make_unique<audio::AudioCue>();
            audio->setField(S("filePath"), path);
            L(*m_ws)->insertCue(L(*m_ws)->cueCount(), std::move(audio));
        }
        m_rigs.push_back(std::make_unique<Rig>());
        Rig *r = m_rigs.back().get();
        r->g->setUseLocalFiles(false);          // fetch everything, as a real guest would
        QSignalSpy arrived(r->g.get(), &CollabGuest::fileArrived);
        r->g->connectTo(kLocal, m_host->port(), S("Many"), m_host->code());
        QTRY_COMPARE_WITH_TIMEOUT(arrived.count(), n, 30000);
    }

    void fileNotInShowIsMissing()
    {
        QTemporaryDir dir;
        const QString secret = dir.filePath(S("secret.txt"));
        QFile f(secret);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("secret");
        f.close();

        Raw raw;
        QVERIFY(raw.connectTo(m_host->port()));
        raw.send(raw.hello(m_host->code()));
        QVERIFY(raw.waitFor(S("welcome")));
        raw.send({ { S("op"), S("fileReq") }, { S("path"), secret } });
        QJsonObject miss;
        QVERIFY(raw.waitFor(S("fileMissing"), &miss));
        QCOMPARE(miss.value(S("path")).toString(), secret);
        QTest::qWait(100);
        raw.pump();
        for (const auto &fr : std::as_const(raw.frames)) QVERIFY(fr.kind != P::Frame::FileChunk);

        // Same through the guest: arrives as a notice, nothing cached.
        Rig *a = joined(S("Alice"));
        a->g->setUseLocalFiles(false);
        QCOMPARE(a->g->resolve(secret), QString());
        QTRY_VERIFY_WITH_TIMEOUT(!a->notices.isEmpty(), 3000);
        QVERIFY(!QFile::exists(CollabGuest::cachePathFor(secret)));
    }

    // ── review fixes ────────────────────────────────────────────────────

    // A guest can point a cue at any path through ops, then ask for it.
    void guestIntroducedPathIsNeverServed()
    {
        QTemporaryDir dir;
        const QString secret = writeFile(dir, S("secret.wav"), QByteArray(5000, 's'));
        const QString shown = writeFile(dir, S("shown.wav"), QByteArray(5000, 'h'));
        auto *cue = addAudio(QString());
        QTest::qWait(50);

        Raw raw;
        QVERIFY(raw.connectTo(m_host->port()));
        raw.send(raw.hello(m_host->code()));
        QVERIFY(raw.waitFor(S("welcome")));
        const QString list = L(*m_ws)->id().toString();

        // Guest sets filePath on an existing cue, and inserts a new one with a path.
        const QUuid newId = QUuid::createUuid();
        raw.send({ { S("op"), S("ops") }, { S("ops"), QJsonArray{
            setPath(list, cue->id(), secret),
            QJsonObject{ { S("op"), S("cueInsert") }, { S("list"), list }, { S("after"), QJsonValue() },
                         { S("id"), newId.toString() }, { S("type"), S("audio") },
                         { S("payload"), QJsonObject{ { S("filePath"), shown } } } } } } });
        QTRY_COMPARE_WITH_TIMEOUT(cue->field(S("filePath")).toString(), secret, 3000);   // it did apply

        raw.send({ { S("op"), S("fileReq") }, { S("path"), secret } });
        raw.send({ { S("op"), S("fileReq") }, { S("path"), shown } });
        QTRY_COMPARE_WITH_TIMEOUT(raw.count(S("fileMissing")), 2, 3000);
        QTest::qWait(100);
        QCOMPARE(chunks(raw), 0);
        QVERIFY(!m_host->canServe(secret));
        QVERIFY(!m_host->canServe(shown));
    }

    // What the host itself adds is served; a path that was already allowed is
    // still allowed when a guest uses it too.
    void hostAddedFileIsServed()
    {
        QTemporaryDir dir;
        const QByteArray data(300000, 'k');
        const QString path = writeFile(dir, S("added.WAV"), data);
        addAudio(path);

        Raw raw;
        QVERIFY(raw.connectTo(m_host->port()));
        raw.send(raw.hello(m_host->code()));
        QVERIFY(raw.waitFor(S("welcome")));
        raw.send({ { S("op"), S("fileReq") }, { S("path"), path } });
        QTRY_VERIFY_WITH_TIMEOUT(chunks(raw) >= 2, 3000);
        QCOMPARE(raw.count(S("fileMissing")), 0);
        QJsonObject hdr;
        for (const auto &f : std::as_const(raw.frames))
            if (f.kind == P::Frame::FileChunk) { hdr = f.json; break; }
        QCOMPARE(qint64(hdr.value(S("size")).toDouble()), qint64(data.size()));
        QVERIFY(hdr.value(S("mtime")).toDouble() > 0);
    }

    // Network paths, odd extensions, relative paths: never, even if the host put them there.
    void unsafeShowPathsAreNotServed()
    {
        QTemporaryDir dir;
        const QString txt = writeFile(dir, S("notes.txt"), "hello");
        const QString unc = S("\\\\127.0.0.1\\share\\a.wav");
        const QString unc2 = S("//127.0.0.1/share/a.wav");
        const QString rel = S("relative.wav");
        for (const QString &p : { txt, unc, unc2, rel }) addAudio(p);
        QTest::qWait(50);

        Raw raw;
        QVERIFY(raw.connectTo(m_host->port()));
        raw.send(raw.hello(m_host->code()));
        QVERIFY(raw.waitFor(S("welcome")));
        for (const QString &p : { txt, unc, unc2, rel })
            raw.send({ { S("op"), S("fileReq") }, { S("path"), p } });
        QTRY_COMPARE_WITH_TIMEOUT(raw.count(S("fileMissing")), 4, 3000);
        QCOMPARE(chunks(raw), 0);
    }

    void helloTimeoutClosesConnection()
    {
        m_host->setHelloTimeoutMs(300);
        Raw raw;
        QVERIFY(raw.connectTo(m_host->port()));
        QTRY_COMPARE_WITH_TIMEOUT(raw.sock.state(), QAbstractSocket::UnconnectedState, 3000);
    }

    void preAuthConnectionsAreCapped()
    {
        Raw a, b, c, d;
        QVERIFY(a.connectTo(m_host->port()));
        QVERIFY(b.connectTo(m_host->port()));
        QVERIFY(c.connectTo(m_host->port()));
        QTest::qWait(100);
        d.sock.connectToHost(kLocal, m_host->port());      // may connect at TCP level, then is closed
        QTRY_COMPARE_WITH_TIMEOUT(d.sock.state(), QAbstractSocket::UnconnectedState, 3000);
        QCOMPARE(a.sock.state(), QAbstractSocket::ConnectedState);
        QCOMPARE(c.sock.state(), QAbstractSocket::ConnectedState);
    }

    void preAuthFramesAreSmall()
    {
        Raw raw;
        QVERIFY(raw.connectTo(m_host->port()));
        QJsonObject h = raw.hello(m_host->code());
        h.insert(S("pad"), QString(80000, QLatin1Char('x')));
        raw.send(h);
        QTRY_COMPARE_WITH_TIMEOUT(raw.sock.state(), QAbstractSocket::UnconnectedState, 3000);
        QCOMPARE(raw.count(S("welcome")), 0);
    }

    // Connections that were already waiting when the address got blocked are
    // refused too, even with the right code.
    void blockAppliesToConnectionsAlreadyWaiting()
    {
        for (int i = 0; i < 4; ++i) {
            Rig rig;
            rig.g->connectTo(kLocal, m_host->port(), S("Eve"), S("00000%1").arg(i));
            QTRY_VERIFY_WITH_TIMEOUT(!rig.lefts.isEmpty(), 5000);
        }
        Raw w1, w2;
        QVERIFY(w1.connectTo(m_host->port()));
        QVERIFY(w2.connectTo(m_host->port()));
        QTest::qWait(100);
        w1.send(w1.hello(S("999999")));            // the 5th wrong code: blocked
        QVERIFY(w1.waitFor(S("refused")));
        w2.send(w2.hello(m_host->code()));
        QTRY_COMPARE_WITH_TIMEOUT(w2.sock.state(), QAbstractSocket::UnconnectedState, 3000);
        QCOMPARE(w2.count(S("welcome")), 0);
    }

    void saveNeedsEditRights()
    {
        Rig *a = joined(S("Alice"));
        QSignalSpy save(m_host.get(), &CollabHost::saveRequested);
        m_host->setState(st(/*locked*/ true));
        QTRY_VERIFY_WITH_TIMEOUT(a->g->state().locked, 3000);
        a->g->requestSave();
        QTRY_VERIFY_WITH_TIMEOUT(!a->notices.isEmpty(), 3000);
        m_host->setState(st(false, /*edit*/ false));
        QTRY_VERIFY_WITH_TIMEOUT(!a->g->state().locked, 3000);
        a->notices.clear();
        a->g->requestSave();
        QTRY_VERIFY_WITH_TIMEOUT(!a->notices.isEmpty(), 3000);
        QTest::qWait(100);
        QCOMPARE(save.count(), 0);
    }

    void resyncRequestsAreRateLimited()
    {
        Raw raw;
        QVERIFY(raw.connectTo(m_host->port()));
        raw.send(raw.hello(m_host->code()));
        QVERIFY(raw.waitFor(S("welcome")));
        for (int i = 0; i < 6; ++i) raw.send({ { S("op"), S("resyncReq") } });
        QTRY_COMPARE_WITH_TIMEOUT(raw.count(S("resync")), 1, 3000);
        QTest::qWait(300);
        QCOMPARE(raw.count(S("resync")), 1);
        QTRY_COMPARE_WITH_TIMEOUT(raw.count(S("resync")), 2, 4000);   // the queued one, after the window
        QTest::qWait(300);
        QCOMPARE(raw.count(S("resync")), 2);
    }

    void presenceIsCoalesced()
    {
        Raw a, b;
        QVERIFY(a.connectTo(m_host->port()));
        a.send(a.hello(m_host->code(), P::kVersion, S("A")));
        QVERIFY(a.waitFor(S("welcome")));
        QVERIFY(b.connectTo(m_host->port()));
        b.send(b.hello(m_host->code(), P::kVersion, S("B")));
        QVERIFY(b.waitFor(S("welcome")));
        QTest::qWait(300);
        const int before = a.count(S("people"));
        for (int i = 0; i < 30; ++i)
            b.send({ { S("op"), S("presence") }, { S("cue"), QUuid::createUuid().toString() } });
        QTest::qWait(800);
        const int got = a.count(S("people")) - before;
        QVERIFY2(got >= 1 && got <= 4, qPrintable(QString::number(got)));
    }

    // A read-only guest that keeps editing asks for a resync at most every 2 s.
    void readOnlyGuestResyncIsRateLimited()
    {
        Rig *a = joined(S("Alice"));
        m_host->setState(st(false, /*edit*/ false));
        QTRY_VERIFY_WITH_TIMEOUT(!a->g->state().allowEdit, 3000);
        const int base = a->snapshots;
        L(*a->ws)->cueAt(0)->setField(S("name"), S("one"));
        QTRY_COMPARE_WITH_TIMEOUT(a->snapshots, base + 1, 3000);
        L(*a->ws)->cueAt(0)->setField(S("name"), S("two"));
        QTest::qWait(500);
        QCOMPARE(a->snapshots, base + 1);                    // held back
        QTRY_COMPARE_WITH_TIMEOUT(a->snapshots, base + 2, 4000);   // sent once the window passed
        QTRY_VERIFY_WITH_TIMEOUT(sameAsHost(a), 3000);
    }

    // Edits queued in the same turn as leave() still reach the host.
    void leaveFlushesQueuedEdits()
    {
        Rig *a = joined(S("Alice"));
        L(*a->ws)->cueAt(0)->setField(S("name"), S("last words"));
        a->g->leave();
        QTRY_COMPARE_WITH_TIMEOUT(L(*m_ws)->cueAt(0)->field(S("name")).toString(), S("last words"), 3000);
    }

    // stop() doesn't wait on guests.
    void hostStopIsQuick()
    {
        Rig *a = joined(S("Alice"));
        Rig *b = joined(S("Bob"));
        QElapsedTimer t;
        t.start();
        m_host->stop();
        QVERIFY2(t.elapsed() < 150, qPrintable(QString::number(t.elapsed())));
        QTRY_VERIFY_WITH_TIMEOUT(!a->lefts.isEmpty() && !b->lefts.isEmpty(), 5000);
    }

    // A changed host file replaces the guest's cached copy; an unchanged one is not sent again.
    void changedHostFileIsFetchedAgain()
    {
        QTemporaryDir dir;
        const QString path = writeFile(dir, S("take.wav"), QByteArray(70000, 'a'));
        addAudio(path);
        QFile::remove(CollabGuest::cachePathFor(path));
        QFile::remove(CollabGuest::cachePathFor(path) + S(".meta"));
        {
            Rig *a = join(S("Alice"));
            a->g->setUseLocalFiles(false);
            QSignalSpy arrived(a->g.get(), &CollabGuest::fileArrived);
            QTRY_COMPARE_WITH_TIMEOUT(arrived.count(), 1, 10000);   // fetched up front
            QVERIFY(QFile::exists(CollabGuest::cachePathFor(path) + S(".meta")));
        }
        m_rigs.clear();

        // Unchanged: a new session validates, nothing is streamed.
        Rig *b = join(S("Bob"));
        b->g->setUseLocalFiles(false);
        QSignalSpy same(b->g.get(), &CollabGuest::fileArrived);
        QTRY_VERIFY_WITH_TIMEOUT(b->snapshots >= 1, 5000);
        QVERIFY(!b->g->resolve(path).isEmpty());                  // cached copy usable at once
        QTest::qWait(500);
        QCOMPARE(same.count(), 0);
        m_rigs.clear();

        // Changed on the host: the next session gets the new bytes.
        writeFile(dir, S("take.wav"), QByteArray(90000, 'b'));
        Rig *c = join(S("Cy"));
        c->g->setUseLocalFiles(false);
        QSignalSpy fresh(c->g.get(), &CollabGuest::fileArrived);
        QTRY_VERIFY_WITH_TIMEOUT(c->snapshots >= 1, 5000);
        QVERIFY(!c->g->resolve(path).isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(fresh.count(), 1, 10000);
        QFile got(CollabGuest::cachePathFor(path));
        QVERIFY(got.open(QIODevice::ReadOnly));
        QCOMPARE(got.readAll(), QByteArray(90000, 'b'));
    }

    // "The host doesn't have it" is not asked again at once.
    void missingFileIsNotHammered()
    {
        Rig *a = joined(S("Alice"));
        a->g->setUseLocalFiles(false);
        const QString nope = S("C:/definitely/not/in/show.wav");
        QCOMPARE(a->g->resolve(nope), QString());
        QTRY_COMPARE_WITH_TIMEOUT(a->notices.size(), 1, 3000);
        QCOMPARE(a->g->resolve(nope), QString());
        QTest::qWait(300);
        QCOMPARE(a->notices.size(), 1);
    }

    // ── Part 2: identity, history feed, shared outputs ─────────────────

    void machineIdsTravel()
    {
        Rig *a = joined(S("Alice"));
        Rig *b = joined(S("Bob"));
        QTRY_COMPARE_WITH_TIMEOUT(m_host->people().size(), 3, 3000);
        QHash<QString, collab::Person> byName;
        for (const auto &p : m_host->people()) byName.insert(p.name, p);
        QCOMPARE(byName.value(S("HostPC")).machineId, m_hostMachine);
        QCOMPARE(byName.value(S("Alice")).machineId, a->machine);
        QCOMPARE(byName.value(S("Bob")).machineId, b->machine);
        // ... and the guests see the same.
        auto guestSeesIds = [&] {
            QHash<QString, collab::Person> seen;
            for (const auto &p : a->g->people()) seen.insert(p.name, p);
            return seen.value(S("HostPC")).machineId == m_hostMachine
                && seen.value(S("Bob")).machineId == b->machine;
        };
        QTRY_VERIFY_WITH_TIMEOUT(guestSeesIds(), 3000);
        // A guest that sends no machineId (an older quewi) gets a unique one.
        Raw raw;
        QVERIFY(raw.connectTo(m_host->port()));
        raw.send(raw.hello(m_host->code(), P::kVersion, S("Old")));
        QVERIFY(raw.waitFor(S("welcome")));
        auto oldHasId = [&] {
            for (const auto &p : m_host->people())
                if (p.name == S("Old")) return !p.machineId.isNull();
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(oldHasId(), 3000);
    }

    void historyFeedHasAuthors()
    {
        Rig *a = joined(S("Alice"));
        Rig *b = joined(S("Bob"));
        qRegisterMetaType<QJsonArray>();
        QSignalSpy hostSpy(m_host.get(), &CollabHost::changesApplied);
        QSignalSpy aSpy(a->g.get(), &CollabGuest::changesReceived);
        QSignalSpy bSpy(b->g.get(), &CollabGuest::changesReceived);

        // The host's own edit: authored by the host, reaches both guests.
        editName(L(*m_ws)->cueAt(0), S("A by host"));
        QTRY_VERIFY_WITH_TIMEOUT(hostSpy.count() >= 1, 3000);
        QCOMPARE(hostSpy.last().at(1).toUuid(), m_hostMachine);
        QCOMPARE(hostSpy.last().at(2).toString(), S("HostPC"));
        QTRY_VERIFY_WITH_TIMEOUT(aSpy.count() >= 1 && bSpy.count() >= 1, 3000);
        QCOMPARE(aSpy.last().at(1).toUuid(), m_hostMachine);
        QCOMPARE(aSpy.last().at(2).toString(), S("HostPC"));

        // Alice edits: the host and Bob hear who; Alice hears it once, from her own mirror.
        hostSpy.clear(); aSpy.clear(); bSpy.clear();
        L(*a->ws)->cueAt(1)->setField(S("name"), S("B by Alice"));
        QTRY_VERIFY_WITH_TIMEOUT(hostSpy.count() >= 1 && bSpy.count() >= 1, 3000);
        QCOMPARE(hostSpy.last().at(1).toUuid(), a->machine);
        QCOMPARE(hostSpy.last().at(2).toString(), S("Alice"));
        QCOMPARE(bSpy.last().at(1).toUuid(), a->machine);
        QCOMPARE(bSpy.last().at(2).toString(), S("Alice"));
        QTest::qWait(300);                         // the host's echo to Alice has arrived by now
        int mine = 0;
        for (const auto &args : aSpy) mine += args.at(1).toUuid() == a->machine;
        QCOMPARE(mine, 1);                         // her own change, once, not twice
        QCOMPARE(aSpy.count(), 1);
    }

    void rolesRouteSendAndReport()
    {
        Rig *a = joined(S("Alice"));
        Rig *b = joined(S("Bob"));
        auto *audio = addAudio(QString());
        QTRY_VERIFY_WITH_TIMEOUT(a->ws && L(*a->ws)->cueCount() == 4 && L(*b->ws)->cueCount() == 4, 3000);
        auto *roles = m_ws->outputRoles();

        // Nothing assigned: the host plays it (today's behaviour).
        QVERIFY(m_host->route(audio).isEmpty());

        roles->setRole(S("sound"), a->machine, S("Alice"));
        const auto r = m_host->route(audio);
        QCOMPARE(r.size(), 1);
        QCOMPARE(r[0].machine, a->machine);
        // The assignment is a show section: the guests have it.
        QTRY_COMPARE_WITH_TIMEOUT(b->ws->outputRoles()->machineFor(S("sound")), a->machine, 3000);
        QCOMPARE(b->ws->outputRoles()->nameFor(a->machine), S("Alice"));
        // Logic stays on the host.
        QVERIFY(m_host->route(L(*m_ws)->cueAt(1)).isEmpty());     // a memo

        // Run goes to Alice only; Bob has no role.
        QSignalSpy runA(a->g.get(), &CollabGuest::runRequested);
        QSignalSpy runB(b->g.get(), &CollabGuest::runRequested);
        QVERIFY(m_host->sendRun(a->machine, audio->id(), collab::RunPart::Sound));
        QTRY_COMPARE_WITH_TIMEOUT(runA.count(), 1, 3000);
        QCOMPARE(runA[0].at(0).toUuid(), audio->id());
        QCOMPARE(runA[0].at(1).value<collab::RunPart>(), collab::RunPart::Sound);
        QVERIFY(!m_host->sendRun(QUuid::createUuid(), audio->id()));      // nobody by that id
        QTest::qWait(200);
        QCOMPARE(runB.count(), 0);

        // Panic and friends reach machines that hold a role, nobody else.
        QSignalSpy tA(a->g.get(), &CollabGuest::transportRequested);
        QSignalSpy tB(b->g.get(), &CollabGuest::transportRequested);
        m_host->sendTransport(S("fadeAll"), 2.5);
        QTRY_COMPARE_WITH_TIMEOUT(tA.count(), 1, 3000);
        QCOMPARE(tA[0].at(0).toString(), S("fadeAll"));
        QCOMPARE(tA[0].at(1).toDouble(), 2.5);
        QTest::qWait(200);
        QCOMPARE(tB.count(), 0);

        // What Alice says she is playing, and when something ends.
        QSignalSpy playing(m_host.get(), &CollabHost::remotePlayingChanged);
        QSignalSpy finished(m_host.get(), &CollabHost::remoteCueFinished);
        a->g->reportPlaying({ audio->id() });
        QTRY_COMPARE_WITH_TIMEOUT(playing.count(), 1, 3000);
        QVERIFY(m_host->remotePlaying().contains(audio->id()));
        // Bob holds no role: his reports are ignored.
        b->g->reportPlaying({ idA });
        b->g->reportFinished(audio->id());
        QTest::qWait(300);
        QVERIFY(m_host->remotePlaying() == QSet<QUuid>({ audio->id() }));
        QCOMPARE(finished.count(), 0);
        a->g->reportFinished(audio->id());
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);
        QCOMPARE(finished[0].at(0).toUuid(), audio->id());
        QCOMPARE(finished[0].at(1).toUuid(), a->machine);

        // She leaves: what she was playing goes with her.
        a->g->leave();
        QTRY_VERIFY_WITH_TIMEOUT(m_host->remotePlaying().isEmpty(), 3000);
    }

    void rolesAbsentMachinePlaysHere()
    {
        auto *audio = addAudio(QString());
        const QUuid ghost = QUuid::createUuid();
        m_ws->outputRoles()->setRole(S("sound"), ghost, S("Brave Otter"));
        QSignalSpy notice(m_host.get(), &CollabHost::notice);
        QVERIFY(m_host->route(audio).isEmpty());                  // plays here
        QCOMPARE(notice.count(), 1);                              // and says so
        QVERIFY(notice[0].at(0).toString().contains(S("Brave Otter")));
        QVERIFY(notice[0].at(0).toString().contains(S("Sound")));
        QVERIFY(m_host->route(audio).isEmpty());
        QCOMPARE(notice.count(), 1);                              // once per role
        // The assigned machine is known (not connected) to the role menu.
        bool listed = false;
        for (const auto &m : m_host->machines()) listed = listed || (m.id == ghost && !m.connected);
        QVERIFY(listed);
        // Assigning to the host itself means "here" too.
        m_ws->outputRoles()->setRole(S("sound"), m_hostMachine, S("HostPC"));
        QVERIFY(m_host->route(audio).isEmpty());
    }

    void rolesSplitVideoAndTargets()
    {
        Rig *a = joined(S("Alice"));
        Rig *b = joined(S("Bob"));
        auto video = std::make_unique<video::VideoCue>();
        auto *vid = video.get();
        L(*m_ws)->insertCue(0, std::move(video));
        auto *snd = addAudio(QString());
        auto mk = [&](auto cue, const QUuid &target) {
            auto *p = cue.get();
            p->setField(S("targetId"), QVariant::fromValue(target));
            L(*m_ws)->insertCue(0, std::move(cue));
            return static_cast<cues::Cue *>(p);
        };
        auto *stopSnd = mk(std::make_unique<cues::StopCue>(), snd->id());
        auto *stopVid = mk(std::make_unique<cues::StopCue>(), vid->id());
        auto *fadeOpacity = mk(std::make_unique<cues::FadeCue>(), vid->id());
        fadeOpacity->setField(S("parameter"), S("opacity"));
        auto *fadeGain = mk(std::make_unique<cues::FadeCue>(), vid->id());
        fadeGain->setField(S("parameter"), S("gainDb"));
        auto group = std::make_unique<cues::GroupCue>();
        auto *grp = group.get();
        L(*m_ws)->insertCue(0, std::move(group));
        auto *stopGroup = mk(std::make_unique<cues::StopCue>(), grp->id());
        auto *roles = m_ws->outputRoles();

        // Sound on Alice, picture on Bob: the video cue splits.
        roles->setRole(S("sound"), a->machine, S("Alice"));
        roles->setRole(S("video"), b->machine, S("Bob"));
        auto r = m_host->route(vid);
        QCOMPARE(r.size(), 2);
        QVERIFY(r.contains(dest(b->machine, collab::RunPart::Picture)));
        QVERIFY(r.contains(dest(a->machine, collab::RunPart::Sound)));
        // A targeting cue goes where its target plays.
        r = m_host->route(stopSnd);
        QVERIFY(r == only(a->machine));
        r = m_host->route(stopVid);                               // reaches both halves
        QCOMPARE(r.size(), 2);
        r = m_host->route(fadeOpacity);
        QVERIFY(r == only(b->machine));
        r = m_host->route(fadeGain);
        QVERIFY(r == only(a->machine));
        // Groups (and a Stop aimed at one) stay on the host.
        QVERIFY(m_host->route(grp).isEmpty());
        QVERIFY(m_host->route(stopGroup).isEmpty());

        // Both roles on one machine: one entry, the whole cue.
        roles->setRole(S("video"), a->machine, S("Alice"));
        r = m_host->route(vid);
        QVERIFY(r == only(a->machine));
        // Picture here, sound there: the host keeps the picture.
        roles->setRole(S("video"), QUuid());
        r = m_host->route(vid);
        QVERIFY(r.contains(dest(QUuid(), collab::RunPart::Picture)));
        QVERIFY(r.contains(dest(a->machine, collab::RunPart::Sound)));
    }

    void guestsCannotRunOrTransport()
    {
        Rig *a = joined(S("Alice"));
        auto *audio = addAudio(QString());
        m_ws->outputRoles()->setRole(S("sound"), a->machine, S("Alice"));
        QSignalSpy runA(a->g.get(), &CollabGuest::runRequested);
        QSignalSpy tA(a->g.get(), &CollabGuest::transportRequested);
        // A guest that tries to send run / transport: the host does nothing with them.
        Raw raw;
        QVERIFY(raw.connectTo(m_host->port()));
        raw.send(raw.hello(m_host->code(), P::kVersion, S("Mallory")));
        QVERIFY(raw.waitFor(S("welcome")));
        raw.send({ { S("op"), S("run") }, { S("cue"), audio->id().toString() } });
        raw.send({ { S("op"), S("transport") }, { S("what"), S("panic") } });
        raw.send({ { S("op"), S("playing") }, { S("cues"), QJsonArray{ audio->id().toString() } } });
        raw.send({ { S("op"), S("cueEvent") }, { S("cue"), audio->id().toString() }, { S("event"), S("finished") } });
        QTest::qWait(400);
        QCOMPARE(runA.count(), 0);
        QCOMPARE(tA.count(), 0);
        QVERIFY(m_host->remotePlaying().isEmpty());
        QCOMPARE(m_host->people().size(), 3);                     // still connected, nothing happened
    }

    void outputsSnapshotOnJoin()
    {
        const QUuid someone = QUuid::createUuid();
        m_ws->outputRoles()->setRole(S("video"), someone, S("Velvet Heron"));
        Rig *a = joined(S("Alice"));
        QCOMPARE(a->ws->outputRoles()->machineFor(S("video")), someone);
        QCOMPARE(a->ws->outputRoles()->nameFor(someone), S("Velvet Heron"));
        QVERIFY(sameAsHost(a));
        // Clearing it reaches the guest too.
        m_ws->outputRoles()->setRole(S("video"), QUuid());
        QTRY_VERIFY_WITH_TIMEOUT(a->ws->outputRoles()->machineFor(S("video")).isNull(), 3000);
    }

    // ── abuse ───────────────────────────────────────────────────────────

    // ── Part 3: guests GO their own cue ─────────────────────────────────

    void guestGoNamesItsOwnCue()
    {
        Rig *a = joined(S("Alice"));
        QSignalSpy go(m_host.get(), &CollabHost::goRequested);
        QSignalSpy goCue(m_host.get(), &CollabHost::goCueRequested);
        const QUuid list = L(*m_ws)->id();

        HostState s = st(false, true, /*go*/ true);
        m_host->setState(s);                      // guestGoOwn is the default
        QTRY_VERIFY_WITH_TIMEOUT(a->g->canGo() && a->g->goFiresOwnCue(), 3000);
        a->g->requestGo(idC, list);
        QTRY_COMPARE_WITH_TIMEOUT(goCue.count(), 1, 3000);
        QCOMPARE(goCue[0].at(0).toString(), S("Alice"));
        QCOMPARE(goCue[0].at(1).toUuid(), idC);
        QCOMPARE(goCue[0].at(2).toUuid(), list);
        QCOMPARE(go.count(), 0);
        // A guest that names no cue (a 1.3.5 guest): the host's standby.
        a->g->requestGo();
        QTRY_COMPARE_WITH_TIMEOUT(go.count(), 1, 3000);

        // The host's old behaviour, chosen in the host dialog: even a named
        // cue fires the host's standby, and the guest knows not to move.
        s.guestGoOwn = false;
        m_host->setState(s);
        QTRY_VERIFY_WITH_TIMEOUT(!a->g->goFiresOwnCue(), 3000);
        a->g->requestGo(idC, list);
        QTRY_COMPARE_WITH_TIMEOUT(go.count(), 2, 3000);
        QCOMPARE(goCue.count(), 1);

        // GO not allowed: neither.
        s.allowGo = false; s.guestGoOwn = true;
        m_host->setState(s);
        QTRY_VERIFY_WITH_TIMEOUT(!a->g->canGo(), 3000);
        a->g->requestGo(idC, list);
        QTest::qWait(200);
        QCOMPARE(goCue.count(), 1);
        QCOMPARE(go.count(), 2);
    }

    // ── Part 3: sharing only some lists ─────────────────────────────────

    CueList *addSecretList(const QString &filePath = {})
    {
        auto list = std::make_unique<CueList>(S("Secret"));
        list->insertCue(0, memo(S("S1"), 1));
        if (!filePath.isEmpty()) {
            auto a = std::make_unique<audio::AudioCue>();
            a->setField(S("filePath"), filePath);
            a->setField(S("name"), S("Secret sound"));
            list->insertCue(1, std::move(a));
        }
        return m_ws->addCueList(std::move(list));
    }
    static bool hasList(Workspace *ws, const QString &name)
    {
        if (!ws) return false;
        for (const auto &l : ws->cueLists()) if (l->name() == name) return true;
        return false;
    }

    void unsharedListNeverReachesGuests()
    {
        auto *secret = addSecretList();
        m_ws->collabShare()->setShared(secret->id(), false);
        QVERIFY(!m_host->isListShared(secret->id()));
        QVERIFY(m_host->isListShared(L(*m_ws)->id()));

        Rig *a = joined(S("Alice"));
        QCOMPARE(a->ws->cueLists().size(), size_t(1));
        QVERIFY(!hasList(a->ws.get(), S("Secret")));
        QVERIFY(!QJsonDocument(m_host->guestSnapshot()).toJson().contains("S1"));

        // Host edits in the secret list never travel; edits in the shared one do.
        editName(secret->cueAt(0), S("S1 renamed"));
        editName(L(*m_ws)->cueAt(0), S("A renamed"));
        QTRY_COMPARE_WITH_TIMEOUT(L(*a->ws)->cueAt(0)->name(), S("A renamed"), 3000);
        QVERIFY(!hasList(a->ws.get(), S("Secret")));

        // A guest renaming the shared list doesn't drop the secret one on the host.
        L(*a->ws)->setName(S("Main (Alice)"));
        QTRY_COMPARE_WITH_TIMEOUT(L(*m_ws)->name(), S("Main (Alice)"), 3000);
        QVERIFY(hasList(m_ws.get(), S("Secret")));
        QCOMPARE(m_ws->cueLists()[1]->cueAt(0)->name(), S("S1 renamed"));

        // A hand-made edit aimed at the secret list is refused and resynced.
        Raw raw;
        QVERIFY(raw.connectTo(m_host->port()));
        raw.send(raw.hello(m_host->code()));
        QVERIFY(raw.waitFor(S("welcome")));
        raw.send({ { S("op"), S("ops") },
                   { S("ops"), QJsonArray{ QJsonObject{
                         { S("op"), S("cueSet") }, { S("list"), secret->id().toString() },
                         { S("id"), secret->cueAt(0)->id().toString() },
                         { S("fields"), QJsonObject{ { S("name"), S("hacked") } } } } } } });
        QVERIFY(raw.waitFor(S("resync")));
        QCOMPARE(secret->cueAt(0)->name(), S("S1 renamed"));
        // ...and a GO on a cue in it does nothing.
        QSignalSpy goCue(m_host.get(), &CollabHost::goCueRequested);
        m_host->setState(st(false, true, true));
        raw.send({ { S("op"), S("go") }, { S("cue"), secret->cueAt(0)->id().toString() },
                   { S("list"), secret->id().toString() } });
        QTest::qWait(300);
        QCOMPARE(goCue.count(), 0);
    }

    void unsharingLiveRemovesAndResharingRestores()
    {
        auto *secret = addSecretList();
        Rig *a = joined(S("Alice"));
        QVERIFY(hasList(a->ws.get(), S("Secret")));
        QSignalSpy historyLines(a->g.get(), &CollabGuest::changesReceived);

        m_ws->collabShare()->setShared(secret->id(), false);
        QTRY_VERIFY_WITH_TIMEOUT(!hasList(a->ws.get(), S("Secret")), 3000);
        QCOMPARE(a->ws->cueLists().size(), size_t(1));
        QVERIFY(hasList(m_ws.get(), S("Secret")));               // the host keeps it

        editName(secret->cueAt(0), S("while hidden"));
        m_ws->collabShare()->setShared(secret->id(), true);
        QTRY_VERIFY_WITH_TIMEOUT(hasList(a->ws.get(), S("Secret")), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(sameAsHost(a), 3000);           // cues and all, up to date
        QCOMPARE(historyLines.count(), 0);                              // sharing isn't anyone's edit

        // Nothing shared at all: guests see one empty placeholder list, and
        // the host's lists are untouched by anything they do to it.
        m_ws->collabShare()->setShared(secret->id(), false);
        m_ws->collabShare()->setShared(L(*m_ws)->id(), false);
        QTRY_VERIFY_WITH_TIMEOUT(a->ws->cueLists().size() == size_t(1)
                                 && a->ws->cueLists()[0]->id() == CollabHost::placeholderListId(), 3000);
        QCOMPARE(L(*a->ws)->cueCount(), 0);
        a->ws->cueLists()[0]->insertCue(0, memo(S("into nothing"), 9));
        QTRY_VERIFY_WITH_TIMEOUT(L(*a->ws)->cueCount() == 0, 5000);   // refused, resynced
        QCOMPARE(m_ws->cueLists().size(), size_t(2));
        m_ws->collabShare()->setShared(L(*m_ws)->id(), true);
        QTRY_VERIFY_WITH_TIMEOUT(a->ws->cueLists().size() == size_t(1)
                                 && a->ws->cueLists()[0]->id() == L(*m_ws)->id(), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(L(*a->ws)->cueCount(), 3, 3000);
    }

    void unsharedFilesAreNotServed()
    {
        QTemporaryDir dir;
        const QString path = writeFile(dir, S("secret.wav"), QByteArray(1000, 's'));
        auto *secret = addSecretList(path);
        m_host->setWorkspace(m_ws.get());       // the file was in the show when hosting "started"
        QVERIFY(m_host->canServe(path));
        m_ws->collabShare()->setShared(secret->id(), false);
        QVERIFY(!m_host->canServe(path));

        Raw raw;
        QVERIFY(raw.connectTo(m_host->port()));
        raw.send(raw.hello(m_host->code()));
        QVERIFY(raw.waitFor(S("welcome")));
        raw.send({ { S("op"), S("fileReq") }, { S("path"), path } });
        QVERIFY(raw.waitFor(S("fileMissing")));
        QCOMPARE(chunks(raw), 0);

        m_ws->collabShare()->setShared(secret->id(), true);
        QVERIFY(m_host->canServe(path));
    }

    // ── Part 3: per-cue "plays on" ──────────────────────────────────────

    void playsOnRoutesEachCue()
    {
        Rig *a = joined(S("Alice"));
        Rig *b = joined(S("Bob"));
        auto *one = addAudio(QString());
        auto *two = addAudio(QString());
        auto *three = addAudio(QString());
        m_ws->outputRoles()->setRole(S("sound"), b->machine, S("Bob"));

        one->setField(S("playsOn"), a->machine.toString());
        one->setField(S("playsOnName"), S("Alice"));
        two->setField(S("playsOn"), S("host"));
        QVERIFY(m_host->route(one) == only(a->machine));        // its own choice beats the role
        QVERIFY(m_host->route(two).isEmpty());                 // here, on the host
        QVERIFY(m_host->route(three) == only(b->machine));      // by role
        two->setField(S("playsOn"), m_hostMachine.toString());
        QVERIFY(m_host->route(two).isEmpty());                 // the host by its id = here too

        // A fade (or stop) on a cue goes where that cue plays.
        auto fade = std::make_unique<cues::FadeCue>();
        fade->setField(S("targetId"), QVariant::fromValue(one->id()));
        auto *fp = fade.get();
        L(*m_ws)->insertCue(0, std::move(fade));
        QVERIFY(m_host->route(fp) == only(a->machine));

        // Logic cues never move, whatever they say.
        auto *memoCue = L(*m_ws)->cueAt(L(*m_ws)->cueCount() - 1);
        memoCue->setField(S("playsOn"), a->machine.toString());
        QVERIFY(m_host->route(memoCue).isEmpty());

        // Alice has no role, but she plays cue one for us now: what she
        // reports is listened to, and Panic reaches her.
        QSignalSpy finished(m_host.get(), &CollabHost::remoteCueFinished);
        a->g->reportFinished(one->id());
        QTest::qWait(250);
        QCOMPARE(finished.count(), 0);                          // not yet: nothing sent to her
        QVERIFY(m_host->sendRun(a->machine, one->id()));
        a->g->reportFinished(one->id());
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);
        QSignalSpy tA(a->g.get(), &CollabGuest::transportRequested);
        m_host->sendTransport(S("panic"));
        QTRY_COMPARE_WITH_TIMEOUT(tA.count(), 1, 3000);
    }

    void playsOnAbsentMachineFallsBackToRole()
    {
        Rig *b = joined(S("Bob"));
        auto *one = addAudio(QString());
        m_ws->outputRoles()->setRole(S("sound"), b->machine, S("Bob"));
        one->setField(S("number"), 7.0);
        one->setField(S("playsOn"), QUuid::createUuid().toString());
        one->setField(S("playsOnName"), S("Velvet Heron"));
        QSignalSpy notice(m_host.get(), &CollabHost::notice);
        QVERIFY(m_host->route(one) == only(b->machine));         // the role's machine
        QCOMPARE(notice.count(), 1);
        QVERIFY(notice[0].at(0).toString().contains(S("Velvet Heron")));
        QVERIFY(notice[0].at(0).toString().contains(S("7")));
        QVERIFY(m_host->route(one) == only(b->machine));
        QCOMPARE(notice.count(), 1);                            // once per cue
        // No role either: the host plays it.
        m_ws->outputRoles()->setRole(S("sound"), QUuid());
        QVERIFY(m_host->route(one).isEmpty());
    }

    void oversizeFrameDropsGuest()
    {
        Raw raw;
        QVERIFY(raw.connectTo(m_host->port()));
        raw.send(raw.hello(m_host->code()));
        QVERIFY(raw.waitFor(S("welcome")));
        QTRY_COMPARE_WITH_TIMEOUT(m_host->people().size(), 2, 3000);

        QByteArray big;
        const quint32 len = quint32(P::kMaxFrame + 1);
        big.append(char(len >> 24)); big.append(char(len >> 16)); big.append(char(len >> 8)); big.append(char(len));
        big.append(char(0));
        raw.sock.write(big);
        raw.sock.flush();
        QTRY_COMPARE_WITH_TIMEOUT(m_host->people().size(), 1, 3000);
    }

    void garbageDropsGuest()
    {
        Raw raw;
        QVERIFY(raw.connectTo(m_host->port()));
        raw.send(raw.hello(m_host->code()));
        QVERIFY(raw.waitFor(S("welcome")));
        QByteArray junk;
        junk.append(char(0)); junk.append(char(0)); junk.append(char(0)); junk.append(char(4));
        junk.append(char(0)); junk.append("abc");
        raw.sock.write(junk);
        raw.sock.flush();
        QTRY_COMPARE_WITH_TIMEOUT(m_host->people().size(), 1, 3000);
    }
};

QTEST_MAIN(CollabNetTests)
#include "test_collab_net.moc"
