#include <QJsonArray>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QSet>
#include <QFile>
#include <QTest>
#include <QColor>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QStringList>
#include <QUuid>
#include <QVariant>

#include "audio/AudioCue.h"
#include "collab/CollabTypes.h"
#include "collab/Identity.h"
#include "collab/Roles.h"
#include "core/CollabShare.h"
#include <QJsonDocument>
#include "collab/WorkspaceJson.h"
#include "collab/WorkspaceMirror.h"
#include "core/CartGrid.h"
#include "core/CueList.h"
#include "core/OutputRoles.h"
#include "core/PatchManager.h"
#include "core/ScriptModel.h"
#include "core/UndoCommands.h"
#include "core/Workspace.h"
#include "cues/FadeCue.h"
#include "cues/GroupCue.h"
#include "cues/MemoCue.h"
#include "mix/MixCue.h"
#include "mix/MixShow.h"
#include "show/ShowFile.h"

#include <functional>
#include <memory>

using namespace quewi;
using core::CueList;
using core::Workspace;
using collab::WorkspaceMirror;
namespace WJ = collab::WorkspaceJson;

namespace {

QJsonObject J(Workspace &w) { return WJ::toJson(w); }

std::unique_ptr<cues::Cue> memo(const QString &name, double number = 0)
{
    auto c = std::make_unique<cues::MemoCue>();
    c->setField(QStringLiteral("name"), name);
    c->setField(QStringLiteral("number"), number);
    return c;
}

// A show with a bit of everything.
void buildRich(Workspace &ws)
{
    ws.setName(QStringLiteral("Rich show"));

    auto main = std::make_unique<CueList>(QStringLiteral("Main"));
    auto m1 = memo(QStringLiteral("Preset"), 1);
    m1->setField(QStringLiteral("color"), QColor(QStringLiteral("#ff3366")));
    m1->setField(QStringLiteral("notes"), QStringLiteral("house open"));
    auto *m1p = m1.get();
    main->insertCue(0, std::move(m1));

    auto audio = std::make_unique<audio::AudioCue>();
    audio->setField(QStringLiteral("name"), QStringLiteral("Overture"));
    audio->setField(QStringLiteral("number"), 2.0);
    audio->setField(QStringLiteral("filePath"), QStringLiteral("C:/nowhere/overture.wav"));
    audio->setField(QStringLiteral("gainDb"), -3.5);
    audio->setField(QStringLiteral("loop"), true);
    audio->setField(QStringLiteral("color"), QColor(QStringLiteral("#2299ee")));
    audio->setField(QStringLiteral("linkedCueId"), QVariant::fromValue(m1p->id()));
    main->insertCue(1, std::move(audio));

    auto fade = std::make_unique<cues::FadeCue>();
    fade->setField(QStringLiteral("name"), QStringLiteral("Fade it"));
    fade->setField(QStringLiteral("number"), 3.0);
    main->insertCue(2, std::move(fade));

    auto group = std::make_unique<cues::GroupCue>();
    group->setField(QStringLiteral("name"), QStringLiteral("Group"));
    group->setField(QStringLiteral("number"), 4.0);
    group->setField(QStringLiteral("color"), QColor(QStringLiteral("#33cc66")));
    main->insertCue(3, std::move(group));
    main->insertCue(4, memo(QStringLiteral("Blackout"), 5));
    ws.addCueList(std::move(main));

    auto sb = std::make_unique<CueList>(QStringLiteral("Board"));
    sb->setKind(CueList::Kind::Soundboard);
    sb->insertCue(0, memo(QStringLiteral("Door slam")));
    sb->insertCue(1, memo(QStringLiteral("Phone")));
    ws.addCueList(std::move(sb));

    auto mixList = std::make_unique<CueList>(QStringLiteral("Mix"));
    mixList->setKind(CueList::Kind::Mix);
    auto mc = std::make_unique<mix::MixCue>();
    mc->setField(QStringLiteral("name"), QStringLiteral("Act 1"));
    mc->setDcaStrips(1, {1, 2});
    mixList->insertCue(0, std::move(mc));
    ws.addCueList(std::move(mixList));

    auto mat = std::make_unique<CueList>(QStringLiteral("Matrix"));
    mat->setKind(CueList::Kind::Matrix);
    core::matrix::Config cfg;
    cfg.sourceList = ws.cueLists().front()->id();
    cfg.deskList = QStringLiteral("7");
    cfg.collapsedScenes = {QStringLiteral("Act 1")};
    mat->setMatrixConfig(cfg);
    ws.addCueList(std::move(mat));

    // Sections
    ws.patches()->add(core::PatchManager::Category::OscDestination, QStringLiteral("Desk"),
                      { { QStringLiteral("host"), QStringLiteral("10.0.0.5") } });
    ws.scriptModel()->setAnnotation(m1p->id(), 12);
    ws.cart()->setCell(0, 0, m1p->id());
    ws.cart()->setCellLabel(0, 0, QStringLiteral("Pre"));
    mix::MixChannel ch; ch.strip = 1; ch.name = QStringLiteral("Elphaba"); ch.actor = QStringLiteral("Idina");
    ws.mixShow()->setChannel(ch);
    ws.mixShow()->setEnsemble(QStringLiteral("Chorus"), {3, 4});
    ws.outputRoles()->setRole(QStringLiteral("video"), QUuid::createUuid(), QStringLiteral("Velvet Heron"));
    ws.markClean();
}

std::unique_ptr<Workspace> cloneOf(Workspace &a)
{
    auto b = std::make_unique<Workspace>();
    WJ::fromJson(J(a), *b);
    return b;
}

// Everything the mirror said while `edit` ran.
QJsonArray collect(WorkspaceMirror &m, const std::function<void()> &edit)
{
    QSignalSpy spy(&m, &WorkspaceMirror::opsReady);
    edit();
    m.flush();
    QJsonArray all;
    for (const auto &args : spy)
        for (const auto &v : args.at(0).toJsonArray()) all.append(v);
    return all;
}

CueList *L(Workspace &w, int i) { return w.cueLists()[size_t(i)].get(); }

void edit(Workspace &w, cues::Cue *c, const QString &field, const QVariant &v)
{
    w.undoStack()->push(new core::EditCueFieldCommand(c, field, c->field(field), v));
}

} // namespace

class CollabMirrorTests : public QObject {
    Q_OBJECT

    struct Step { QString name; std::function<void(Workspace &)> run; };

    static QList<Step> steps()
    {
        QList<Step> s;
        auto add = [&](const QString &n, std::function<void(Workspace &)> f) { s.append({n, std::move(f)}); };
        const auto name = QStringLiteral("name");

        add("field edit name", [=](Workspace &w) { edit(w, L(w, 0)->cueAt(0), name, QStringLiteral("Renamed")); });
        add("field edit colour", [](Workspace &w) { edit(w, L(w, 0)->cueAt(0), QStringLiteral("color"), QColor(QStringLiteral("#123456"))); });
        add("field edit colour cleared", [](Workspace &w) { edit(w, L(w, 0)->cueAt(0), QStringLiteral("color"), QColor()); });
        add("field edit audio gain", [](Workspace &w) { edit(w, L(w, 0)->cueAt(1), QStringLiteral("gainDb"), -9.0); });
        add("field edit notes + number", [=](Workspace &w) {
            auto *c = L(w, 0)->cueAt(2);
            w.undoStack()->beginMacro(QStringLiteral("two"));
            edit(w, c, QStringLiteral("notes"), QStringLiteral("hello"));
            edit(w, c, QStringLiteral("number"), 33.0);
            w.undoStack()->endMacro();
        });
        add("insert top", [](Workspace &w) { w.undoStack()->push(new core::InsertCueCommand(L(w, 0), 0, memo(QStringLiteral("New top")))); });
        add("insert middle", [](Workspace &w) { w.undoStack()->push(new core::InsertCueCommand(L(w, 0), 2, memo(QStringLiteral("New mid")))); });
        add("insert end", [](Workspace &w) { w.undoStack()->push(new core::InsertCueCommand(L(w, 0), L(w, 0)->cueCount(), memo(QStringLiteral("New end")))); });
        add("insert into empty-ish list", [](Workspace &w) { w.undoStack()->push(new core::InsertCueCommand(L(w, 1), 1, memo(QStringLiteral("Pad")))); });
        add("insert audio", [](Workspace &w) {
            auto a = std::make_unique<audio::AudioCue>();
            a->setField(QStringLiteral("filePath"), QStringLiteral("D:/x/y.flac"));
            a->setField(QStringLiteral("fadeInSeconds"), 1.25);
            w.undoStack()->push(new core::InsertCueCommand(L(w, 0), 1, std::move(a)));
        });
        add("remove first", [](Workspace &w) { w.undoStack()->push(new core::RemoveCueCommand(L(w, 0), 0)); });
        add("remove middle", [](Workspace &w) { w.undoStack()->push(new core::RemoveCueCommand(L(w, 0), 2)); });
        add("remove last", [](Workspace &w) { w.undoStack()->push(new core::RemoveCueCommand(L(w, 0), L(w, 0)->cueCount() - 1)); });
        add("move down", [](Workspace &w) { w.undoStack()->push(new core::MoveCueCommand(L(w, 0), 0, 3)); });
        add("move up", [](Workspace &w) { w.undoStack()->push(new core::MoveCueCommand(L(w, 0), 3, 1)); });
        add("move to top", [](Workspace &w) { w.undoStack()->push(new core::MoveCueCommand(L(w, 0), 4, 0)); });
        add("move to bottom", [](Workspace &w) { w.undoStack()->push(new core::MoveCueCommand(L(w, 0), 0, 5)); });
        add("two moves in one macro", [](Workspace &w) {
            w.undoStack()->beginMacro(QStringLiteral("moves"));
            w.undoStack()->push(new core::MoveCueCommand(L(w, 0), 0, 4));
            w.undoStack()->push(new core::MoveCueCommand(L(w, 0), 3, 1));
            w.undoStack()->endMacro();
        });
        add("replace cue (type change)", [](Workspace &w) {
            auto fresh = std::make_unique<cues::FadeCue>();
            fresh->setId(L(w, 0)->cueAt(0)->id());
            w.undoStack()->push(new core::ReplaceCueCommand(L(w, 0), 0, std::move(fresh), QStringLiteral("Replace")));
        });
        add("output role assigned", [](Workspace &w) {
            w.outputRoles()->setRole(QStringLiteral("sound"), QUuid::createUuid(), QStringLiteral("Brave Otter"));
        });
        add("output role cleared", [](Workspace &w) {
            w.outputRoles()->setRole(QStringLiteral("video"), QUuid());
        });
        add("list add", [](Workspace &w) { w.addCueList(std::make_unique<CueList>(QStringLiteral("Second"))); });
        add("list add with cues", [](Workspace &w) {
            auto l = std::make_unique<CueList>(QStringLiteral("Pre-filled"));
            l->insertCue(0, memo(QStringLiteral("a")));
            l->insertCue(1, memo(QStringLiteral("b")));
            w.addCueList(std::move(l));
        });
        add("list remove", [](Workspace &w) { w.takeCueList(L(w, 1)->id()); });
        add("list rename", [](Workspace &w) { L(w, 1)->setName(QStringLiteral("Pads")); });
        add("list reorder", [](Workspace &w) { w.moveCueList(0, 2); });
        add("list kind", [](Workspace &w) { L(w, 1)->setKind(CueList::Kind::Normal); emit w.cueListsChanged(); });
        add("matrix config", [](Workspace &w) {
            auto cfg = L(w, 3)->matrixConfig();
            cfg.deskList = QStringLiteral("9");
            L(w, 3)->setMatrixConfig(cfg);
        });
        add("section name", [](Workspace &w) { w.setName(QStringLiteral("Other name")); });
        add("section patches", [](Workspace &w) { w.patches()->add(core::PatchManager::Category::MidiPort, QStringLiteral("Port")); });
        add("section script", [](Workspace &w) { w.scriptModel()->setAnnotation(L(w, 0)->cueAt(2)->id(), 40); });
        add("section cart", [](Workspace &w) { w.cart()->setCell(1, 2, L(w, 1)->cueAt(0)->id()); });
        add("section mix channel", [](Workspace &w) { mix::MixChannel c; c.strip = 5; c.name = QStringLiteral("Glinda"); w.mixShow()->setChannel(c); });
        add("section mix ensemble", [](Workspace &w) { w.mixShow()->setEnsemble(QStringLiteral("Men"), {7, 8}); });
        add("section mix dca count", [](Workspace &w) { w.mixShow()->setDcaCount(16); });
        return s;
    }

    // Replays `step` on A, ships the ops to a clone, compares.
    void checkStep(const Step &st, bool undo)
    {
        Workspace a;
        buildRich(a);
        auto b = cloneOf(a);
        WorkspaceMirror ma(&a), mb(b.get());
        QVERIFY(J(a) == J(*b));

        const auto run = [&](const QString &what) {
            const auto ops = collect(ma, [&] { st.run(a); });
            const auto r = mb.applyOps(ops, undo, QStringLiteral("Edit by Test"));
            QVERIFY2(r.ok, qPrintable(QStringLiteral("%1 [%2] undo=%3: %4").arg(st.name, what).arg(undo).arg(r.error)));
            QVERIFY2(J(a) == J(*b), qPrintable(QStringLiteral("%1 [%2] undo=%3 diverged").arg(st.name, what).arg(undo)));
        };
        run(QStringLiteral("do"));

        // Undo then redo on A (not for steps that bypass the undo stack).
        if (a.undoStack()->count() > 0) {
            const auto ops1 = collect(ma, [&] { a.undoStack()->undo(); });
            QVERIFY(mb.applyOps(ops1, undo, QStringLiteral("x")).ok);
            QVERIFY2(J(a) == J(*b), qPrintable(st.name + " undo diverged"));
            const auto ops2 = collect(ma, [&] { a.undoStack()->redo(); });
            QVERIFY(mb.applyOps(ops2, undo, QStringLiteral("x")).ok);
            QVERIFY2(J(a) == J(*b), qPrintable(st.name + " redo diverged"));
        }

        // The receiver's mirror stayed in step: a further edit on B says only that.
        mb.flush();   // (undo=true queued the echo of what it applied)
        const auto more = collect(mb, [&] { edit(*b, L(*b, 0)->cueAt(0), QStringLiteral("name"), QStringLiteral("after")); });
        QCOMPARE(more.size(), 1);
        QCOMPARE(more.at(0).toObject().value("op").toString(), QStringLiteral("cueSet"));
    }

private slots:
    void roundTripEverything()
    {
        Workspace a;
        buildRich(a);
        const auto json = J(a);
        QCOMPARE(json.value("lists").toArray().size(), 4);
        QCOMPARE(json.value("lists").toArray().at(3).toObject().value("kind").toString(), QStringLiteral("matrix"));
        QVERIFY(json.value("lists").toArray().at(3).toObject().contains("matrix"));
        QVERIFY(!json.value("lists").toArray().at(0).toObject().contains("matrix"));

        Workspace b;
        QVERIFY(WJ::fromJson(json, b));
        QCOMPARE(J(b), json);
        QVERIFY(!b.isDirty());
        QCOMPARE(b.undoStack()->count(), 0);
        QCOMPARE(b.name(), QStringLiteral("Rich show"));
        QCOMPARE(L(b, 1)->kind(), CueList::Kind::Soundboard);
        QCOMPARE(L(b, 2)->kind(), CueList::Kind::Mix);
        QCOMPARE(L(b, 3)->matrixConfig().deskList, QStringLiteral("7"));
        // ids and types survive
        QCOMPARE(L(b, 0)->cueAt(1)->id(), L(a, 0)->cueAt(1)->id());
        QCOMPARE(L(b, 0)->cueAt(1)->typeKey(), QStringLiteral("audio"));
        QCOMPARE(L(b, 0)->cueAt(1)->field("linkedCueId").value<QUuid>(), L(a, 0)->cueAt(0)->id());
        QVERIFY(b.mixShow()->hasChannel(1));
        QVERIFY(!b.cart()->cell(0, 0).cueId.isNull());

        QVERIFY(!WJ::fromJson(QJsonObject(), *std::make_unique<Workspace>()));
    }

    void emptyMixSectionIsEmptyObject()
    {
        Workspace a;
        a.addCueList(std::make_unique<CueList>());
        QVERIFY(WJ::section(a, "mix").isEmpty());
        QVERIFY(WJ::section(a, "nope").isEmpty());
        QVERIFY(!WJ::applySection(a, "nope", {}));
        QCOMPARE(WJ::kindFromName("nonsense"), int(CueList::Kind::Normal));
    }

    void hostStateRoundTrip()
    {
        collab::HostState s;
        s.standby = QUuid::createUuid();
        s.playing = {QUuid::createUuid(), QUuid::createUuid()};
        s.locked = true; s.allowEdit = false; s.allowGo = true; s.dirty = true;
        s.path = QStringLiteral("C:/shows/a.quewi");
        QCOMPARE(collab::HostState::fromJson(s.toJson()), s);
        collab::HostState empty;
        QCOMPARE(collab::HostState::fromJson(empty.toJson()), empty);
        QVERIFY(collab::HostState::fromJson(empty.toJson()).standby.isNull());
        // Part 3: guests GO their own cue by default; "the host's" round-trips;
        // a 1.3.5 host (no "guestGo") reads as the host's.
        QVERIFY(empty.guestGoOwn);
        s.guestGoOwn = false;
        QCOMPARE(collab::HostState::fromJson(s.toJson()), s);
        QJsonObject old = empty.toJson();
        old.remove(QStringLiteral("guestGo"));
        QVERIFY(!collab::HostState::fromJson(old).guestGoOwn);
    }

    void everyEditKindConverges_data()
    {
        QTest::addColumn<int>("step");
        QTest::addColumn<bool>("undo");
        const auto all = steps();
        for (int i = 0; i < all.size(); ++i) {
            QTest::newRow(qPrintable(all[i].name + " (undo)")) << i << true;
            QTest::newRow(qPrintable(all[i].name + " (direct)")) << i << false;
        }
    }
    void everyEditKindConverges()
    {
        QFETCH(int, step);
        QFETCH(bool, undo);
        checkStep(steps().at(step), undo);
    }

    void noChangeEmitsNothing()
    {
        Workspace a;
        buildRich(a);
        WorkspaceMirror m(&a);
        QSignalSpy spy(&m, &WorkspaceMirror::opsReady);
        auto *cue = static_cast<audio::AudioCue *>(L(a, 0)->cueAt(1));
        cue->notifyChanged();
        cue->notifyChanged();
        m.flush();
        QCOMPARE(spy.count(), 0);
        // setField to the same value doesn't emit either, and a real change does.
        cue->setField("gainDb", -3.5);
        m.flush();
        QCOMPARE(spy.count(), 0);
        cue->setField("gainDb", -4.0);
        m.flush();
        QCOMPARE(spy.count(), 1);
        const auto op = spy.at(0).at(0).toJsonArray().at(0).toObject();
        QCOMPARE(op.value("fields").toObject().keys(), QStringList{"gainDb"});
    }

    void zeroMsTimerFlushes()
    {
        Workspace a;
        buildRich(a);
        WorkspaceMirror m(&a);
        QSignalSpy spy(&m, &WorkspaceMirror::opsReady);
        edit(a, L(a, 0)->cueAt(0), "name", "x");
        edit(a, L(a, 0)->cueAt(0), "notes", "y");
        QCOMPARE(spy.count(), 0);
        QTRY_COMPARE(spy.count(), 1);
        // coalesced into one cueSet carrying both fields
        const auto batch = spy.at(0).at(0).toJsonArray();
        QCOMPARE(batch.size(), 1);
        const auto fields = batch.at(0).toObject().value("fields").toObject();
        QVERIFY(fields.contains("name") && fields.contains("notes"));
    }

    void removedKeyTravelsAsNull()
    {
        Workspace a;
        buildRich(a);
        WorkspaceMirror m(&a);
        const auto ops = collect(m, [&] { edit(a, L(a, 0)->cueAt(0), "color", QColor()); });
        QCOMPARE(ops.size(), 1);
        const auto fields = ops.at(0).toObject().value("fields").toObject();
        QVERIFY(fields.contains("color"));
        QVERIFY(fields.value("color").isNull());
    }

    void insertAfterField()
    {
        Workspace a;
        buildRich(a);
        WorkspaceMirror m(&a);
        const auto ops = collect(m, [&] {
            a.undoStack()->push(new core::InsertCueCommand(L(a, 0), 0, memo("top")));
            a.undoStack()->push(new core::InsertCueCommand(L(a, 0), 3, memo("mid")));
        });
        QCOMPARE(ops.size(), 2);
        QVERIFY(ops.at(0).toObject().value("after").isNull());
        QCOMPARE(ops.at(1).toObject().value("after").toString(), L(a, 0)->cueAt(2)->id().toString());
    }

    void guestApplyEmitsNothing()
    {
        Workspace a;
        buildRich(a);
        auto b = cloneOf(a);
        WorkspaceMirror ma(&a), mb(b.get());
        const auto ops = collect(ma, [&] {
            edit(a, L(a, 0)->cueAt(0), "name", "z");
            a.undoStack()->push(new core::InsertCueCommand(L(a, 0), 1, memo("n")));
            a.undoStack()->push(new core::MoveCueCommand(L(a, 0), 0, 3));
            a.undoStack()->push(new core::RemoveCueCommand(L(a, 0), 2));
            L(a, 1)->setName("renamed");
            a.setName("sec");
        });
        QVERIFY(ops.size() >= 6);
        QSignalSpy spy(&mb, &WorkspaceMirror::opsReady);
        QVERIFY(mb.applyOps(ops, false).ok);
        mb.flush();
        QTest::qWait(5);
        QCOMPARE(spy.count(), 0);
        QCOMPARE(J(a), J(*b));
        // And replaying the same batch (an echo) changes nothing.
        // (A cueSet for a cue the batch later removed reports unknown-cue; the
        // state is still unchanged.)
        mb.applyOps(ops, false);
        QCOMPARE(J(a), J(*b));
        QCOMPARE(spy.count(), 0);
    }

    void mutedEmitsNothingButKeepsCaches()
    {
        Workspace a;
        buildRich(a);
        WorkspaceMirror m(&a);
        QSignalSpy spy(&m, &WorkspaceMirror::opsReady);
        m.setMuted(true);
        edit(a, L(a, 0)->cueAt(0), "name", "silent");
        m.flush();
        QCOMPARE(spy.count(), 0);
        m.setMuted(false);
        // The change already counted as seen: setting it again is no news...
        const auto same = collect(m, [&] { L(a, 0)->cueAt(0)->notifyChanged(); });
        QCOMPARE(same.size(), 0);
        // ...but the next one is.
        const auto next = collect(m, [&] { edit(a, L(a, 0)->cueAt(0), "name", "loud"); });
        QCOMPARE(next.size(), 1);
    }

    void hostUndoOfAppliedBatchIsOneStep()
    {
        Workspace host;
        buildRich(host);
        auto guest = cloneOf(host);
        const auto original = J(host);
        WorkspaceMirror mh(&host), mg(guest.get());

        const auto ops = collect(mg, [&] {
            edit(*guest, L(*guest, 0)->cueAt(0), "name", "G1");
            edit(*guest, L(*guest, 0)->cueAt(2), "notes", "G2");
            guest->undoStack()->push(new core::InsertCueCommand(L(*guest, 0), 1, memo("G3")));
            guest->undoStack()->push(new core::MoveCueCommand(L(*guest, 0), 0, 4));
        });
        QVERIFY(ops.size() >= 4);
        QCOMPARE(host.undoStack()->count(), 0);
        QVERIFY(mh.applyOps(ops, true, QStringLiteral("Edit by Ada")).ok);
        QCOMPARE(host.undoStack()->count(), 1);
        QCOMPARE(host.undoStack()->undoText(), QStringLiteral("Edit by Ada"));
        QCOMPARE(J(host), J(*guest));
        QVERIFY(host.isDirty());

        host.undoStack()->undo();
        QCOMPARE(J(host), original);
        host.undoStack()->redo();
        QCOMPARE(J(host), J(*guest));
    }

    void undoApplyEchoesToEveryone()
    {
        Workspace host;
        buildRich(host);
        auto guest = cloneOf(host);
        WorkspaceMirror mh(&host), mg(guest.get());
        const auto ops = collect(mg, [&] { edit(*guest, L(*guest, 0)->cueAt(0), "name", "E"); });
        QSignalSpy spy(&mh, &WorkspaceMirror::opsReady);
        QVERIFY(mh.applyOps(ops, true, "x").ok);
        mh.flush();
        QCOMPARE(spy.count(), 1);   // the host's mirror reports it (to all guests, sender included)
        QCOMPARE(spy.at(0).at(0).toJsonArray().at(0).toObject().value("op").toString(), QStringLiteral("cueSet"));
    }

    void moveIsOneMoveCommandAndKeepsTheObject()
    {
        Workspace host;
        buildRich(host);
        auto guest = cloneOf(host);
        WorkspaceMirror mh(&host), mg(guest.get());
        auto *cue = L(host, 0)->cueAt(1);

        const auto ops = collect(mg, [&] { guest->undoStack()->push(new core::MoveCueCommand(L(*guest, 0), 1, 4)); });
        QCOMPARE(ops.size(), 2);   // remove + insert
        const auto r = mh.applyOps(ops, true, "Edit by Bo");
        QVERIFY(r.ok);
        QVERIFY(r.structural);
        QCOMPARE(J(host), J(*guest));
        QCOMPARE(L(host, 0)->rowOf(cue), 3);   // same object, new row
        QCOMPARE(host.undoStack()->count(), 1);
        const auto *macro = host.undoStack()->command(0);
        QCOMPARE(macro->childCount(), 1);
        QVERIFY(dynamic_cast<const core::MoveCueCommand *>(macro->child(0)) != nullptr);
        host.undoStack()->undo();
        QCOMPARE(L(host, 0)->rowOf(cue), 1);
    }

    void unknownIdsReportButContinue()
    {
        Workspace b;
        buildRich(b);
        WorkspaceMirror m(&b);
        const QJsonArray ops {
            QJsonObject{{"op", "cueSet"}, {"list", QUuid::createUuid().toString()}, {"id", QUuid::createUuid().toString()}, {"fields", QJsonObject{{"name", "x"}}}},
            QJsonObject{{"op", "cueSet"}, {"list", L(b, 0)->id().toString()}, {"id", QUuid::createUuid().toString()}, {"fields", QJsonObject{{"name", "x"}}}},
            QJsonObject{{"op", "cueSet"}, {"list", L(b, 0)->id().toString()}, {"id", L(b, 0)->cueAt(0)->id().toString()}, {"fields", QJsonObject{{"name", "ok"}}}},
            QJsonObject{{"op", "cueInsert"}, {"list", QUuid::createUuid().toString()}, {"after", QJsonValue()}, {"id", QUuid::createUuid().toString()}, {"type", "memo"}, {"payload", QJsonObject{}}},
        };
        for (bool undo : {false, true}) {
            const auto r = m.applyOps(ops, undo);
            QVERIFY(!r.ok);
            QVERIFY(!r.error.isEmpty());
            QCOMPARE(L(b, 0)->cueAt(0)->field("name").toString(), QStringLiteral("ok"));
            edit(b, L(b, 0)->cueAt(0), "name", "reset");
        }
        // Unknown "after": appended, still ok.
        const QJsonArray ins { QJsonObject{{"op", "cueInsert"}, {"list", L(b, 0)->id().toString()}, {"after", QUuid::createUuid().toString()},
                                           {"id", QUuid::createUuid().toString()}, {"type", "memo"}, {"payload", QJsonObject{{"name", "tail"}}}} };
        const int n = L(b, 0)->cueCount();
        QVERIFY(m.applyOps(ins, true).ok);
        QCOMPARE(L(b, 0)->cueCount(), n + 1);
        QCOMPARE(L(b, 0)->cueAt(n)->field("name").toString(), QStringLiteral("tail"));
    }

    void neverRemovesTheLastList()
    {
        Workspace b;
        b.addCueList(std::make_unique<CueList>("Only"));
        WorkspaceMirror m(&b);
        QVERIFY(m.applyOps(QJsonArray{ QJsonObject{{"op", "lists"}, {"lists", QJsonArray{}}} }, false).ok);
        QCOMPARE(int(b.cueLists().size()), 1);
        // Replacing the only list with a different one is fine (add first, then remove).
        const QJsonArray lists { QJsonObject{{"id", QUuid::createUuid().toString()}, {"name", "New"}, {"kind", "normal"}} };
        QVERIFY(m.applyOps(QJsonArray{ QJsonObject{{"op", "lists"}, {"lists", lists}} }, false).ok);
        QCOMPARE(int(b.cueLists().size()), 1);
        QCOMPARE(b.cueLists().front()->name(), QStringLiteral("New"));
    }

    void threeWayConvergence()
    {
        Workspace host;
        buildRich(host);
        auto gb = cloneOf(host);
        auto gc = cloneOf(host);
        WorkspaceMirror mh(&host), mb(gb.get()), mc(gc.get());

        // The "network": a guest's ops go to the host (undo), the host's ops go to everyone (direct).
        QJsonArray toGuests;
        QSignalSpy hostSpy(&mh, &WorkspaceMirror::opsReady);
        QSignalSpy bSpy(&mb, &WorkspaceMirror::opsReady);
        QSignalSpy cSpy(&mc, &WorkspaceMirror::opsReady);
        auto settle = [&] {
            for (int round = 0; round < 4; ++round) {
                mb.flush(); mc.flush();
                for (const auto &a : std::as_const(bSpy)) QVERIFY(mh.applyOps(a.at(0).toJsonArray(), true, "Edit by B").ok);
                for (const auto &a : std::as_const(cSpy)) QVERIFY(mh.applyOps(a.at(0).toJsonArray(), true, "Edit by C").ok);
                bSpy.clear(); cSpy.clear();
                mh.flush();
                for (const auto &a : std::as_const(hostSpy)) {
                    QVERIFY(mb.applyOps(a.at(0).toJsonArray(), false).ok);
                    QVERIFY(mc.applyOps(a.at(0).toJsonArray(), false).ok);
                }
                hostSpy.clear();
            }
        };

        edit(*gb, L(*gb, 0)->cueAt(0), "name", "from B");
        gb->undoStack()->push(new core::InsertCueCommand(L(*gb, 0), 2, memo("B's cue")));
        settle();
        QCOMPARE(J(host), J(*gb)); QCOMPARE(J(host), J(*gc));
        QVERIFY(J(host).value("lists").toArray().at(0).toObject().value("cues").toArray().size() == 6);

        gc->undoStack()->push(new core::MoveCueCommand(L(*gc, 0), 0, 4));
        edit(*gc, L(*gc, 0)->cueAt(3), "notes", "from C");
        settle();
        QCOMPARE(J(host), J(*gb)); QCOMPARE(J(host), J(*gc));

        gb->undoStack()->push(new core::RemoveCueCommand(L(*gb, 0), 1));
        gb->addCueList(std::make_unique<CueList>("B list"));
        gb->mixShow()->setDcaCount(12);
        settle();
        QCOMPARE(J(host), J(*gb)); QCOMPARE(J(host), J(*gc));
        QCOMPARE(int(host.cueLists().size()), 5);

        // B and C edit the same field at once: last change wins, all agree.
        edit(*gb, L(*gb, 0)->cueAt(0), "name", "B wins?");
        edit(*gc, L(*gc, 0)->cueAt(0), "name", "C wins?");
        settle();
        QCOMPARE(J(host), J(*gb)); QCOMPARE(J(host), J(*gc));

        // Host edits too, including undoing a guest's change.
        host.undoStack()->undo();
        settle();
        QCOMPARE(J(host), J(*gb)); QCOMPARE(J(host), J(*gc));
        host.undoStack()->push(new core::RemoveCueCommand(L(host, 0), 0));
        settle();
        QCOMPARE(J(host), J(*gb)); QCOMPARE(J(host), J(*gc));
    }

    // ── review fixes ────────────────────────────────────────────────────

    // Derived payload keys never become ops, whatever the cue does at runtime.
    void derivedKeysAreNotEdits()
    {
        QCOMPARE(WorkspaceMirror::derivedKeys(QStringLiteral("audio")), QStringList{ QStringLiteral("durationSeconds") });
        QVERIFY(WorkspaceMirror::derivedKeys(QStringLiteral("fade")).isEmpty());   // a fade's duration IS an edit
        QJsonObject p{ { "durationSeconds", 3.0 }, { "gainDb", -1.0 } };
        QCOMPARE(WorkspaceMirror::stripDerived(QStringLiteral("audio"), p), (QJsonObject{ { "gainDb", -1.0 } }));
        QCOMPARE(WorkspaceMirror::stripDerived(QStringLiteral("fade"), p), p);
        QJsonObject v{ { "sound", QJsonObject{ { "durationSeconds", 2.0 }, { "pan", 0.5 } } } };
        QCOMPARE(WorkspaceMirror::stripDerived(QStringLiteral("video"), v),
                 (QJsonObject{ { "sound", QJsonObject{ { "pan", 0.5 } } } }));

        Workspace host;
        buildRich(host);
        WorkspaceMirror m(&host);
        auto *audioCue = L(host, 0)->cueAt(1);     // the "Overture" audio cue
        auto *fadeCue = L(host, 0)->cueAt(2);

        // A received durationSeconds on an audio cue: no undo step, no ops.
        const int undoBefore = host.undoStack()->count();
        const QJsonArray derivedOnly{ QJsonObject{ { "op", "cueSet" }, { "list", L(host, 0)->id().toString() },
                                                   { "id", audioCue->id().toString() },
                                                   { "fields", QJsonObject{ { "durationSeconds", 99.0 } } } } };
        QSignalSpy spy(&m, &WorkspaceMirror::opsReady);
        QVERIFY(m.applyOps(derivedOnly, true, "x").ok);
        m.flush();
        QCOMPARE(host.undoStack()->count(), undoBefore);
        QCOMPARE(spy.count(), 0);
        QVERIFY(!m.hasRealChange(derivedOnly));

        // The same key on a fade cue is a real edit.
        const QJsonArray fadeEdit{ QJsonObject{ { "op", "cueSet" }, { "list", L(host, 0)->id().toString() },
                                                { "id", fadeCue->id().toString() },
                                                { "fields", QJsonObject{ { "durationSeconds", 7.5 } } } } };
        QVERIFY(m.hasRealChange(fadeEdit));
        QVERIFY(m.applyOps(fadeEdit, true, "x").ok);
        QCOMPARE(fadeCue->field(QStringLiteral("durationSeconds")).toDouble(), 7.5);
    }

    // The real thing: a file decoding fills in durationSeconds and emits changed().
    void decodingAFileEmitsNoOps()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString wav = dir.filePath(QStringLiteral("tone.wav"));
        {
            QByteArray pcm(16000, 0);                       // 0.5 s of silence, 16 kHz mono 16-bit
            QByteArray h;
            auto le32 = [&](quint32 v) { for (int i = 0; i < 4; ++i) h.append(char((v >> (8 * i)) & 0xff)); };
            auto le16 = [&](quint16 v) { for (int i = 0; i < 2; ++i) h.append(char((v >> (8 * i)) & 0xff)); };
            h.append("RIFF"); le32(36 + quint32(pcm.size())); h.append("WAVEfmt "); le32(16); le16(1); le16(1);
            le32(16000); le32(32000); le16(2); le16(16); h.append("data"); le32(quint32(pcm.size()));
            QFile f(wav);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(h + pcm);
        }
        Workspace host;
        auto list = std::make_unique<CueList>(QStringLiteral("Main"));
        auto a = std::make_unique<audio::AudioCue>();
        a->setField(QStringLiteral("filePath"), wav);
        auto *cue = a.get();
        list->insertCue(0, std::move(a));
        host.addCueList(std::move(list));
        WorkspaceMirror m(&host);
        QSignalSpy spy(&m, &WorkspaceMirror::opsReady);
        cue->prepare();
        QTRY_VERIFY_WITH_TIMEOUT(cue->toPayload().contains(QStringLiteral("durationSeconds")), 5000);
        QTest::qWait(100);
        m.flush();
        QCOMPARE(spy.count(), 0);
    }

    // A cue list removed by a batch takes the undo history with it (its
    // commands hold raw CueList pointers).
    void listRemovalClearsUndoInBothModes()
    {
        for (const bool undo : { true, false }) {
            Workspace host;
            buildRich(host);
            WorkspaceMirror m(&host);
            auto *listB = L(host, 1);
            const QUuid keep = L(host, 0)->id();
            QVERIFY(listB->cueCount() > 0);
            edit(host, listB->cueAt(0), "name", "in B");
            host.undoStack()->push(new core::InsertCueCommand(listB, 0, memo(QStringLiteral("B2"))));
            QVERIFY(host.undoStack()->count() >= 2);

            const QJsonArray ops{ QJsonObject{ { "op", "lists" },
                                               { "lists", QJsonArray{ WJ::listMeta(*L(host, 0)),
                                                                      WJ::listMeta(*L(host, 2)),
                                                                      WJ::listMeta(*L(host, 3)) } } } };
            const auto r = m.applyOps(ops, undo, "Edit by G");
            QVERIFY(r.ok);
            QVERIFY(r.listRemoved);
            QCOMPARE(host.cueLists().size(), size_t(3));
            QCOMPARE(host.undoStack()->count(), 0);
            host.undoStack()->undo();      // nothing to undo, and no dangling list
            host.undoStack()->redo();
            QCOMPARE(L(host, 0)->id(), keep);
        }
    }

    void audioPathResolverIsUsed()
    {
        QString seen;
        audio::AudioCue::setPathResolver([&](const QString &p) { seen = p; return QString(); });
        audio::AudioCue cue;
        cue.setField("filePath", "C:/host/only.wav");
        cue.prepare();
        QCOMPARE(seen, QStringLiteral("C:/host/only.wav"));
        QVERIFY(!cue.audioFile());   // resolver said "not here yet": nothing loaded
        audio::AudioCue::setPathResolver({});
    }

    // ── Part 2 ──────────────────────────────────────────────────────────

    void cueRemoveCarriesNumberAndName()
    {
        Workspace a;
        buildRich(a);
        WorkspaceMirror m(&a);
        auto *cue = L(a, 0)->cueAt(0);
        const double number = cue->number();
        const QString name = cue->name();
        const auto ops = collect(m, [&] { a.undoStack()->push(new core::RemoveCueCommand(L(a, 0), 0)); });
        QCOMPARE(ops.size(), 1);
        const auto o = ops.at(0).toObject();
        QCOMPARE(o.value("op").toString(), QStringLiteral("cueRemove"));
        QCOMPARE(o.value("number").toDouble(), number);
        QCOMPARE(o.value("name").toString(), name);
        // Appliers don't mind the extra keys.
        auto b = cloneOf(a);
        QVERIFY(WorkspaceMirror(b.get()).applyOps(QJsonArray{ o }, false).ok);
    }

    void outputsAreASection()
    {
        QVERIFY(WJ::sectionNames().contains(QStringLiteral("outputs")));
        Workspace a;
        const QUuid m = QUuid::createUuid();
        a.outputRoles()->setRole(QStringLiteral("sound"), m, QStringLiteral("Brave Otter"));
        const auto data = WJ::section(a, QStringLiteral("outputs"));
        QVERIFY(!data.isEmpty());
        Workspace b;
        QVERIFY(WJ::applySection(b, QStringLiteral("outputs"), data));
        QCOMPARE(b.outputRoles()->machineFor(QStringLiteral("sound")), m);
        QCOMPARE(b.outputRoles()->nameFor(m), QStringLiteral("Brave Otter"));
        // Nothing assigned = an empty object (an old host's snapshot reads the same).
        Workspace c;
        QVERIFY(WJ::section(c, QStringLiteral("outputs")).isEmpty());
        // Changing the roles marks the show unsaved.
        QVERIFY(!c.isDirty());
        c.outputRoles()->setRole(QStringLiteral("control"), QUuid::createUuid(), QStringLiteral("Zesty Fox"));
        QVERIFY(c.isDirty());
        // Roles sync both ways through the mirror, as a section op.
        Workspace host;
        auto guest = cloneOf(host);
        WorkspaceMirror hm(&host);
        const auto ops = collect(hm, [&] { host.outputRoles()->setRole(QStringLiteral("video"), m, QStringLiteral("Jolly Newt")); });
        QCOMPARE(ops.size(), 1);
        QCOMPARE(ops.at(0).toObject().value("name").toString(), QStringLiteral("outputs"));
        QVERIFY(WorkspaceMirror(guest.get()).applyOps(ops, false).ok);
        QCOMPARE(guest->outputRoles()->machineFor(QStringLiteral("video")), m);
        QCOMPARE(J(host), J(*guest));
    }

    void outputsSurviveTheShowFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QUuid m = QUuid::createUuid();
        {
            Workspace a;
            buildRich(a);
            a.outputRoles()->setRole(QStringLiteral("sound"), m, QStringLiteral("Brave Otter"));
            QVERIFY(show::ShowFile::save(dir.filePath("with.quewi"), a));
            Workspace b;
            QVERIFY(show::ShowFile::load(dir.filePath("with.quewi"), b));
            QCOMPARE(b.outputRoles()->machineFor(QStringLiteral("sound")), m);
            QCOMPARE(b.outputRoles()->nameFor(m), QStringLiteral("Brave Otter"));
            QCOMPARE(b.outputRoles()->machineFor(QStringLiteral("video")), a.outputRoles()->machineFor(QStringLiteral("video")));
        }
        {
            // A show saved with no assignments (and so, like an old file, with
            // no outputs_json at all) loads fine with none.
            Workspace a;
            a.addCueList(std::make_unique<CueList>(QStringLiteral("Main")));
            QVERIFY(show::ShowFile::save(dir.filePath("without.quewi"), a));
            Workspace b;
            QVERIFY(show::ShowFile::load(dir.filePath("without.quewi"), b));
            QVERIFY(b.outputRoles()->isEmpty());
        }
    }

    // Part 3: which lists a host shares is saved with the show (host-only,
    // not a synced section), and a cue's "plays on" is a field like any other.
    void shareAndPlaysOnSurviveTheShowFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QUuid m = QUuid::createUuid();
        QUuid hidden;
        {
            Workspace a;
            buildRich(a);
            hidden = a.cueLists()[1]->id();
            a.markClean();
            a.collabShare()->setShared(hidden, false);
            QVERIFY(a.isDirty());                         // unsaved, like any show change
            auto *cue = a.cueLists()[0]->cueAt(0);
            cue->setField(QStringLiteral("playsOn"), m.toString());
            cue->setField(QStringLiteral("playsOnName"), QStringLiteral("Brave Otter"));
            QVERIFY(show::ShowFile::save(dir.filePath("share.quewi"), a));
            Workspace b;
            QVERIFY(show::ShowFile::load(dir.filePath("share.quewi"), b));
            QVERIFY(!b.collabShare()->isShared(hidden));
            QVERIFY(b.collabShare()->isShared(b.cueLists()[0]->id()));
            QCOMPARE(b.cueLists()[0]->cueAt(0)->playsOn(), m.toString());
            QCOMPARE(b.cueLists()[0]->cueAt(0)->playsOnName(), QStringLiteral("Brave Otter"));
            QCOMPARE(b.cueLists()[0]->cueAt(1)->playsOn(), QString());
        }
        // Never part of the snapshot / sections a guest gets.
        Workspace c;
        c.addCueList(std::make_unique<CueList>(QStringLiteral("Main")));
        c.collabShare()->setShared(c.cueLists()[0]->id(), false);
        for (const auto &n : WJ::sectionNames())
            QVERIFY(!QJsonDocument(WJ::section(c, n)).toJson().contains("unshared"));
        // An unset choice isn't saved at all (older quewis read the same payload).
        cues::MemoCue memo;
        QVERIFY(!memo.toPayload().contains(QStringLiteral("playsOn")));
        memo.setField(QStringLiteral("playsOn"), QStringLiteral("host"));
        QCOMPARE(memo.toPayload().value(QStringLiteral("playsOn")).toString(), QStringLiteral("host"));
        QVERIFY(memo.field(QStringLiteral("playsOn")).isValid());   // the OSC /set/ path needs a valid field
    }

    void playsOnTravelsAsACueSet()
    {
        Workspace host;
        buildRich(host);
        auto guest = cloneOf(host);
        WorkspaceMirror hm(&host);
        auto *cue = host.cueLists()[0]->cueAt(0);
        const auto ops = collect(hm, [&] {
            edit(host, cue, QStringLiteral("playsOn"), QStringLiteral("host"));
        });
        QCOMPARE(ops.size(), 1);
        QCOMPARE(ops.at(0).toObject().value("op").toString(), QStringLiteral("cueSet"));
        QVERIFY(WorkspaceMirror(guest.get()).applyOps(ops, false).ok);
        QCOMPARE(guest->cueLists()[0]->cueAt(0)->playsOn(), QStringLiteral("host"));
        QCOMPARE(J(host), J(*guest));
        // Back to default travels as a removed key.
        const auto back = collect(hm, [&] { host.undoStack()->undo(); });
        QVERIFY(WorkspaceMirror(guest.get()).applyOps(back, false).ok);
        QCOMPARE(guest->cueLists()[0]->cueAt(0)->playsOn(), QString());
        QCOMPARE(J(host), J(*guest));
    }

    void parsePlaysOn()
    {
        QVERIFY(!collab::parsePlaysOn(QString()).has_value());
        QVERIFY(!collab::parsePlaysOn(QStringLiteral("garbage")).has_value());
        QVERIFY(collab::parsePlaysOn(QStringLiteral("host")).has_value());
        QVERIFY(collab::parsePlaysOn(QStringLiteral("host"))->isNull());
        const QUuid m = QUuid::createUuid();
        QCOMPARE(*collab::parsePlaysOn(m.toString()), m);
    }

    void identityIsStoredOnceAndNeverTouchesRealSettings()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString ini = dir.filePath("id.ini");
        collab::Identity::setStorePath(ini);
        const QUuid id = collab::Identity::machineId();
        QVERIFY(!id.isNull());
        QCOMPARE(collab::Identity::machineId(), id);               // fixed after the first call
        const QString name = collab::Identity::myName();
        QVERIFY(name.contains(QLatin1Char(' ')));
        QCOMPARE(collab::Identity::myName(), name);
        QVERIFY(QFile::exists(ini));                               // it went here
        collab::Identity::setMyName(QStringLiteral("  Stage Left  "));
        QCOMPARE(collab::Identity::myName(), QStringLiteral("Stage Left"));
        collab::Identity::setMyName(QStringLiteral("   "));        // ignored
        QCOMPARE(collab::Identity::myName(), QStringLiteral("Stage Left"));
        collab::Identity::setStorePath({});
    }

    void generatedNames()
    {
        const auto &adj = collab::Identity::adjectives();
        const auto &ani = collab::Identity::animals();
        QVERIFY(adj.size() >= 50);
        QVERIFY(ani.size() >= 50);
        QCOMPARE(QSet<QString>(adj.cbegin(), adj.cend()).size(), int(adj.size()));   // no repeats
        QCOMPARE(QSet<QString>(ani.cbegin(), ani.cend()).size(), int(ani.size()));
        for (const auto &w : adj + ani) QVERIFY2(w.size() > 2 && w.at(0).isUpper(), qPrintable(w));
        QCOMPARE(collab::Identity::generateName(7), collab::Identity::generateName(7));
        QSet<QString> seen;
        for (quint32 i = 0; i < 200; ++i) {
            const QString n = collab::Identity::generateName(i * 2654435761u);
            const auto parts = n.split(QLatin1Char(' '));
            QCOMPARE(parts.size(), 2);
            QVERIFY(adj.contains(parts[0]) && ani.contains(parts[1]));
            seen.insert(n);
        }
        QVERIFY(seen.size() > 100);                                // plenty of variety
    }
};

QTEST_MAIN(CollabMirrorTests)
#include "test_collab_mirror.moc"
