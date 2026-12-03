// The edit history: ops in, one human sentence per change out.
#include <QJsonArray>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTest>
#include <QUuid>

#include "core/CueList.h"
#include "core/EditHistory.h"
#include "core/OpsText.h"
#include "core/Workspace.h"
#include "cues/MemoCue.h"

#include <memory>

using namespace quewi;
using core::CueList;
using core::EditHistory;
using core::Workspace;

namespace {

QString S(const char *s) { return QString::fromLatin1(s); }

std::unique_ptr<cues::Cue> memo(const QString &name, double number)
{
    auto c = std::make_unique<cues::MemoCue>();
    c->setField(S("name"), name);
    c->setField(S("number"), number);
    return c;
}

QJsonObject cueSet(const QUuid &list, const QUuid &id, const QJsonObject &fields)
{
    return { { S("op"), S("cueSet") }, { S("list"), list.toString() }, { S("id"), id.toString() }, { S("fields"), fields } };
}

QJsonObject insertOp(const QUuid &list, const QUuid &id, const QString &name, double number)
{
    return { { S("op"), S("cueInsert") }, { S("list"), list.toString() }, { S("after"), QJsonValue::Null },
             { S("id"), id.toString() }, { S("type"), S("memo") },
             { S("payload"), QJsonObject{ { S("name"), name }, { S("number"), number } } } };
}

QJsonObject removeOp(const QUuid &list, const QUuid &id)
{
    return { { S("op"), S("cueRemove") }, { S("list"), list.toString() }, { S("id"), id.toString() } };
}

QJsonObject listsOp(const QList<QPair<QUuid, QString>> &lists)
{
    QJsonArray a;
    for (const auto &l : lists)
        a.append(QJsonObject{ { S("id"), l.first.toString() }, { S("name"), l.second }, { S("kind"), S("normal") } });
    return { { S("op"), S("lists") }, { S("lists"), a } };
}

} // namespace

class EditHistoryTests : public QObject {
    Q_OBJECT

    std::unique_ptr<Workspace> m_ws;
    CueList *list = nullptr;
    QUuid listId, c12, c3;
    const QUuid me = QUuid::createUuid();
    const QUuid other = QUuid::createUuid();

private slots:
    void init()
    {
        m_ws = std::make_unique<Workspace>();
        auto l = std::make_unique<CueList>(S("Main"));
        auto a = memo(S("Thunder"), 12), b = memo(S("Rain"), 3);
        c12 = a->id();
        c3 = b->id();
        l->insertCue(0, std::move(a));
        l->insertCue(1, std::move(b));
        listId = l->id();
        list = m_ws->addCueList(std::move(l));
    }

    void texts()
    {
        Workspace &ws = *m_ws;
        EditHistory h;
        h.setWorkspace(&ws);
        h.addOps({ cueSet(listId, c12, { { S("name"), S("Storm") } }) }, &ws, me, S("Brave Otter"));
        h.addOps({ cueSet(listId, c12, { { S("gainDb"), -6 } }) }, &ws, me, S("Brave Otter"));
        h.addOps({ cueSet(listId, c12, { { S("gainDb"), -3 }, { S("filePath"), S("x.wav") } }) }, &ws, me, S("Brave Otter"));
        h.addOps({ cueSet(listId, c3, { { S("preWait"), 1 }, { S("postWait"), 2 } }) }, &ws, me, S("Brave Otter"));
        h.addOps({ cueSet(listId, c3, { { S("trimInSeconds"), 1 }, { S("trimOutSeconds"), 2 }, { S("weird"), 1 } }) }, &ws, me, S("Brave Otter"));
        h.addOps({ insertOp(listId, QUuid::createUuid(), S("Rain"), 14) }, &ws, other, S("Velvet Heron"));
        QCOMPARE(h.count(), 6);
        const auto &e = h.entries();
        QCOMPARE(e[0].text, S("Renamed cue 12 to Storm"));
        QCOMPARE(e[1].text, S("Changed level on cue 12 Storm"));
        QCOMPARE(e[2].text, S("Changed file, level on cue 12 Storm"));
        QCOMPARE(e[3].text, S("Changed pre-wait/post-wait on cue 3 Rain"));
        QCOMPARE(e[4].text, S("Changed trim, weird on cue 3 Rain"));
        QCOMPARE(e[5].text, S("Added cue 14 Rain"));
        QCOMPARE(e[0].whoId, me);
        QCOMPARE(e[0].whoName, S("Brave Otter"));
        QCOMPARE(e[0].cueId, c12);
        QCOMPARE(e[0].listId, listId);
        QVERIFY(e[0].when.isValid());
        QCOMPARE(e[5].whoName, S("Velvet Heron"));
        // Friendly field names, in one place.
        QCOMPARE(core::OpsDescriber::friendlyField(S("color")), S("colour"));
        QCOMPARE(core::OpsDescriber::friendlyField(S("continueMode")), S("continue"));
        QCOMPARE(core::OpsDescriber::friendlyField(S("armed")), S("armed"));
        QCOMPARE(core::OpsDescriber::friendlyField(S("loop")), S("loop"));
        QCOMPARE(core::OpsDescriber::friendlyField(S("somethingNew")), S("somethingNew"));
    }

    void removeUsesTheNumberFromBefore()
    {
        Workspace &ws = *m_ws;
        EditHistory h;
        h.setWorkspace(&ws);
        // The cue is already gone from the workspace by the time the op is described.
        auto taken = list->takeCue(1);
        QVERIFY(taken);
        h.addOps({ removeOp(listId, c3) }, &ws, me, S("Me"));
        QCOMPARE(h.entries().last().text, S("Removed cue 3 Rain"));
        // An op that names the cue says it even to a describer that never saw it.
        QJsonObject op = removeOp(listId, QUuid::createUuid());
        op.insert(S("number"), 9);
        op.insert(S("name"), S("Gone"));
        const auto d = core::describeOps({ op }, &ws);
        QCOMPARE(d.size(), 1);
        QCOMPARE(d[0].text, S("Removed cue 9 Gone"));
    }

    void movesAreOneEntry()
    {
        Workspace &ws = *m_ws;
        EditHistory h;
        h.setWorkspace(&ws);
        h.addOps({ removeOp(listId, c12), insertOp(listId, c12, S("Thunder"), 12) }, &ws, me, S("Me"));
        QCOMPARE(h.count(), 1);
        QCOMPARE(h.entries()[0].text, S("Moved cue 12 Thunder"));
    }

    void listsAndSections()
    {
        Workspace &ws = *m_ws;
        EditHistory h;
        h.setWorkspace(&ws);
        const QUuid second = QUuid::createUuid();
        h.addOps({ listsOp({ { listId, S("Act 1") } }) }, &ws, me, S("Me"));
        QCOMPARE(h.entries().last().text, S("Renamed list Main to Act 1"));
        h.addOps({ listsOp({ { listId, S("Act 1") }, { second, S("Act 2") } }) }, &ws, me, S("Me"));
        QCOMPARE(h.entries().last().text, S("Added list Act 2"));
        h.addOps({ listsOp({ { second, S("Act 2") }, { listId, S("Act 1") } }) }, &ws, me, S("Me"));
        QCOMPARE(h.entries().last().text, S("Reordered the lists"));
        h.addOps({ listsOp({ { second, S("Act 2") } }) }, &ws, me, S("Me"));
        QCOMPARE(h.entries().last().text, S("Removed list Act 1"));
        // An unchanged list set says nothing.
        const int n = h.count();
        h.addOps({ listsOp({ { second, S("Act 2") } }) }, &ws, me, S("Me"));
        QCOMPARE(h.count(), n);

        h.addOps({ QJsonObject{ { S("op"), S("section") }, { S("name"), S("mix") }, { S("data"), QJsonObject() } } }, &ws, me, S("Me"));
        QCOMPARE(h.entries().last().text, S("Changed the mix channels"));
        h.addOps({ QJsonObject{ { S("op"), S("section") }, { S("name"), S("name") },
                                { S("data"), QJsonObject{ { S("name"), S("Hamlet") } } } } }, &ws, me, S("Me"));
        QCOMPARE(h.entries().last().text, S("Renamed the show to Hamlet"));
        h.addOps({ QJsonObject{ { S("op"), S("section") }, { S("name"), S("patches") }, { S("data"), QJsonObject() } } }, &ws, me, S("Me"));
        QCOMPARE(h.entries().last().text, S("Changed the patches"));
    }

    void lastEditorPerCue()
    {
        Workspace &ws = *m_ws;
        EditHistory h;
        h.setWorkspace(&ws);
        QVERIFY(h.lastEditor(c12).id.isNull());
        h.addOps({ cueSet(listId, c12, { { S("notes"), S("x") } }) }, &ws, me, S("Me"));
        h.addOps({ cueSet(listId, c12, { { S("notes"), S("y") } }) }, &ws, other, S("Them"));
        h.addOps({ cueSet(listId, c3, { { S("notes"), S("z") } }) }, &ws, me, S("Me"));
        QCOMPARE(h.lastEditor(c12).id, other);
        QCOMPARE(h.lastEditor(c12).name, S("Them"));
        QCOMPARE(h.lastEditor(c3).id, me);
        // A list edit has no cue.
        h.addOps({ listsOp({ { listId, S("Renamed") } }) }, &ws, other, S("Them"));
        QCOMPARE(h.lastEditor(c3).id, me);
    }

    void signalsCapAndClear()
    {
        Workspace &ws = *m_ws;
        EditHistory h;
        h.setWorkspace(&ws);
        QSignalSpy added(&h, &EditHistory::entryAdded);
        QSignalSpy trimmed(&h, &EditHistory::trimmed);
        QSignalSpy cleared(&h, &EditHistory::cleared);
        h.addOps({ cueSet(listId, c12, { { S("notes"), S("x") } }) }, &ws, me, S("Me"));
        QCOMPARE(added.count(), 1);
        QCOMPARE(added[0].at(0).toInt(), 0);

        for (int i = 0; i < EditHistory::kCap + 20; ++i)
            h.addEntry({ {}, me, S("Me"), c12, listId, S("Changed notes on cue 12 #%1").arg(i) });
        QCOMPARE(h.count(), EditHistory::kCap);
        QVERIFY(trimmed.count() > 0);
        int dropped = 0;
        for (const auto &a : trimmed) dropped += a.at(0).toInt();
        QCOMPARE(dropped, 21);                            // 1 + 5020 - 5000
        QVERIFY(h.entries().first().text.endsWith(S("#20")));   // the oldest are gone
        QVERIFY(h.entries().last().text.endsWith(QString::number(EditHistory::kCap + 19)));
        QVERIFY(h.lastEditor(c12).id == me);              // still known after the cap

        h.clear();
        QCOMPARE(cleared.count(), 1);
        QCOMPARE(h.count(), 0);
        QVERIFY(h.lastEditor(c12).id.isNull());
    }

    void describerStaysCurrentThroughABatch()
    {
        // Rename then change: the second sentence uses the new name.
        Workspace &ws = *m_ws;
        EditHistory h;
        h.setWorkspace(&ws);
        h.addOps({ cueSet(listId, c3, { { S("name"), S("Drizzle") } }),
                   cueSet(listId, c12, { { S("loop"), true } }) }, &ws, me, S("Me"));
        QCOMPARE(h.count(), 2);
        h.addOps({ cueSet(listId, c3, { { S("armed"), false } }) }, &ws, me, S("Me"));
        QCOMPARE(h.entries().last().text, S("Changed armed on cue 3 Drizzle"));
    }
};

QTEST_MAIN(EditHistoryTests)
#include "test_edit_history.moc"
