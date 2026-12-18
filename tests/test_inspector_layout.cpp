#include <QTest>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QUndoStack>
#include <QScrollArea>
#include <QSignalSpy>

#include "audio/AudioCue.h"
#include "core/CueList.h"
#include "core/Workspace.h"
#include "cues/FadeCue.h"
#include "cues/GroupCue.h"
#include "cues/MemoCue.h"
#include "video/VideoCue.h"
#include "ui/Inspector.h"

using namespace quewi;

// A long file name (and so a long cue name) mustn't make the Inspector wider:
// the cue pickers list every cue by name, and a combo box's natural width is
// its longest entry. On a Mac that pinned the panel open and squashed it.
class InspectorLayoutTests : public QObject {
    Q_OBJECT

    static int widthWith(const QString &cueName, bool fade)
    {
        core::Workspace ws;
        auto *list = ws.cueLists().empty()
                   ? ws.addCueList(std::make_unique<core::CueList>(QStringLiteral("Main")))
                   : ws.cueLists().front().get();
        auto audio = std::make_unique<audio::AudioCue>();
        audio->setField(QStringLiteral("name"), cueName);
        auto *audioPtr = audio.get();
        list->insertCue(list->cueCount(), std::move(audio));
        auto fadeCue = std::make_unique<cues::FadeCue>();
        auto *fadePtr = fadeCue.get();
        list->insertCue(list->cueCount(), std::move(fadeCue));

        ui::Inspector inspector;
        inspector.setWorkspace(&ws);
        inspector.setCue(fade ? static_cast<cues::Cue *>(fadePtr) : audioPtr);
        inspector.show();
        QCoreApplication::processEvents();
        // The panel is a scroll area with no sideways scrolling: what counts is
        // how narrow its contents can go, or the right-hand side is cut off.
        auto *scroll = inspector.findChild<QScrollArea *>(QStringLiteral("inspectorScroll"));
        // Both how narrow it can go and how wide it asks to be (the dock
        // follows the second).
        QWidget *body = scroll && scroll->widget() ? scroll->widget() : static_cast<QWidget *>(&inspector);
        const int w = std::max(body->minimumSizeHint().width(), body->sizeHint().width());
        if (qEnvironmentVariableIsSet("QUEWI_DEBUG_WIDTH"))
            for (auto *c : inspector.findChildren<QComboBox *>())
                if (c->isVisibleTo(&inspector) && c->count() > 1)
                    qInfo("combo %s items=%d min=%d hint=%d", qPrintable(c->objectName()), c->count(),
                          c->minimumSizeHint().width(), c->sizeHint().width());
        inspector.setCue(nullptr);
        return w;
    }

private slots:
    void aLongCueNameDoesntWidenTheInspector_data()
    {
        QTest::addColumn<bool>("fade");
        QTest::newRow("fade cue (target picker)") << true;
        QTest::newRow("audio cue (link picker)") << false;
    }
    void aLongCueNameDoesntWidenTheInspector()
    {
        QFETCH(bool, fade);
        const int shortW = widthWith(QStringLiteral("Song"), fade);
        const QString longName = QStringLiteral("01 - Overture (Full Orchestra, Final Mix, Revised for the "
                                                "Tuesday Matinee, Do Not Use the Old One) v12 FINAL FINAL.wav");
        const int longW = widthWith(longName, fade);
        QVERIFY2(longW <= shortW + 8, qPrintable(QStringLiteral("short %1 px, long %2 px").arg(shortW).arg(longW)));
    }

    // The panel has no sideways scrolling, so its contents must be exactly as
    // wide as the panel whatever the cue: an audio cue's natural minimum is
    // 500 px, and what was past the panel's edge couldn't be reached.
    void nothingSticksOutPastThePanel_data()
    {
        QTest::addColumn<bool>("newDesign");
        QTest::addColumn<QString>("type");
        QTest::addColumn<int>("width");
        for (bool nd : { false, true })
            for (const char *t : { "audio", "video", "group", "fade", "memo" })
                for (int w : { 280, 300, 360, 420, 560 })
                    QTest::addRow("%s: %s at %d px", nd ? "new" : "classic", t, w)
                        << nd << QString::fromLatin1(t) << w;
    }
    void nothingSticksOutPastThePanel()
    {
        QFETCH(bool, newDesign);
        QFETCH(QString, type);
        QFETCH(int, width);
        const QString longName = QStringLiteral("01 - Overture (Full Orchestra, Final Mix, Revised for the "
                                                "Tuesday Matinee, Do Not Use the Old One) v12 FINAL FINAL.wav");
        core::Workspace ws;
        auto *list = ws.cueLists().empty()
                   ? ws.addCueList(std::make_unique<core::CueList>(QStringLiteral("Main")))
                   : ws.cueLists().front().get();
        std::unique_ptr<cues::Cue> cue;
        if (type == QLatin1String("audio")) cue = std::make_unique<audio::AudioCue>();
        else if (type == QLatin1String("video")) cue = std::make_unique<video::VideoCue>();
        else if (type == QLatin1String("group")) cue = std::make_unique<cues::GroupCue>();
        else if (type == QLatin1String("fade")) cue = std::make_unique<cues::FadeCue>();
        else cue = std::make_unique<cues::MemoCue>();
        cue->setField(QStringLiteral("name"), longName);
        cue->setField(QStringLiteral("filePath"), QStringLiteral("C:/a folder/another folder/") + longName);
        auto *ptr = cue.get();
        list->insertCue(list->cueCount(), std::move(cue));
        auto other = std::make_unique<audio::AudioCue>();
        other->setField(QStringLiteral("name"), longName);
        list->insertCue(list->cueCount(), std::move(other));

        ui::Inspector inspector(nullptr, newDesign ? ui::Inspector::Design::New
                                                   : ui::Inspector::Design::Classic);
        inspector.setWorkspace(&ws);
        inspector.resize(width, 700);
        inspector.show();
        inspector.setCue(ptr);
        for (int i = 0; i < 5; ++i) QCoreApplication::processEvents();

        QVERIFY2(inspector.minimumSizeHint().width() <= 300 && inspector.sizeHint().width() <= 480,
                 "the Inspector's own size hints must not depend on the cue");
        auto *scroll = inspector.findChild<QScrollArea *>(QStringLiteral("inspectorScroll"));
        QVERIFY(scroll && scroll->widget());
        QWidget *content = scroll->widget();
        const int edge = scroll->viewport()->width();
        QCOMPARE(content->width(), edge);
        for (auto *w : content->findChildren<QWidget *>()) {
            if (!w->isVisibleTo(content)) continue;
            const int right = w->mapTo(content, QPoint(w->width(), 0)).x();
            QVERIFY2(right <= edge, qPrintable(QStringLiteral("%1 %2 ends at %3 px, the panel at %4 px")
                                                   .arg(QString::fromLatin1(w->metaObject()->className()),
                                                        w->objectName()).arg(right).arg(edge)));
        }
        inspector.setCue(nullptr);
    }

    // The New design moves the common fields into new rows. They must still be
    // the same live controls: edits reach the cue through the undo stack.
    // "Plays on" (shared shows): a sound cue shows it once there's another
    // computer to choose, a memo never does, and a choice is asked for (the
    // window applies it as one undo step).
    void playsOnRow_data()
    {
        QTest::addColumn<bool>("newDesign");
        QTest::newRow("classic") << false;
        QTest::newRow("new") << true;
    }
    void playsOnRow()
    {
        QFETCH(bool, newDesign);
        core::Workspace ws;
        auto *list = ws.cueLists().empty()
                   ? ws.addCueList(std::make_unique<core::CueList>(QStringLiteral("Main")))
                   : ws.cueLists().front().get();
        auto sound = std::make_unique<audio::AudioCue>();
        auto memo = std::make_unique<cues::MemoCue>();
        auto *s = sound.get();
        auto *m = memo.get();
        list->insertCue(0, std::move(sound));
        list->insertCue(1, std::move(memo));

        ui::Inspector inspector(nullptr, newDesign ? ui::Inspector::Design::New
                                                   : ui::Inspector::Design::Classic);
        inspector.setWorkspace(&ws);
        inspector.resize(420, 700);
        inspector.show();
        auto *pick = inspector.findChild<ui::PlaysOnPicker *>(QStringLiteral("inspectorPlaysOn"));
        QVERIFY(pick);

        inspector.setCue(s);
        QVERIFY(!pick->isVisibleTo(&inspector));       // on its own: nothing to choose

        QList<ui::PlaysOnPicker::Machine> machines{ { QUuid::createUuid().toString(), QStringLiteral("Proud Crane"), true } };
        inspector.setPlaysOnProvider([&] { return machines; });
        QVERIFY(pick->isVisibleTo(&inspector));
        inspector.setCue(m);
        QVERIFY(!pick->isVisibleTo(&inspector));       // a memo plays nowhere
        inspector.setCue(s);
        QVERIFY(pick->isVisibleTo(&inspector));

        QSignalSpy chosen(&inspector, &ui::Inspector::playsOnChosen);
        const int idx = pick->findText(QStringLiteral("Proud Crane"), Qt::MatchContains);
        QVERIFY(idx >= 0);
        pick->setCurrentIndex(idx);
        if (chosen.isEmpty()) emit pick->activated(idx);
        QCOMPARE(chosen.size(), 1);
        QCOMPARE(chosen.first().at(1).toString(), machines.first().value);
    }

    void bothDesignsEditTheCue_data()
    {
        QTest::addColumn<bool>("newDesign");
        QTest::newRow("classic") << false;
        QTest::newRow("new") << true;
    }
    void bothDesignsEditTheCue()
    {
        QFETCH(bool, newDesign);
        core::Workspace ws;
        auto *list = ws.cueLists().empty()
                   ? ws.addCueList(std::make_unique<core::CueList>(QStringLiteral("Main")))
                   : ws.cueLists().front().get();
        auto owned = std::make_unique<audio::AudioCue>();
        owned->setField(QStringLiteral("name"), QStringLiteral("Overture"));
        owned->setField(QStringLiteral("number"), 12.5);
        auto *cue = owned.get();
        list->insertCue(list->cueCount(), std::move(owned));

        ui::Inspector inspector(nullptr, newDesign ? ui::Inspector::Design::New
                                                   : ui::Inspector::Design::Classic);
        QCOMPARE(inspector.design() == ui::Inspector::Design::New, newDesign);
        inspector.setWorkspace(&ws);
        inspector.resize(420, 700);
        inspector.show();
        inspector.setCue(cue);
        QCoreApplication::processEvents();

        QLineEdit *name = nullptr;
        for (auto *e : inspector.findChildren<QLineEdit *>())
            if (e->text() == QLatin1String("Overture") && !e->isReadOnly()) name = e;
        QVERIFY(name && name->isVisibleTo(&inspector));
        name->setText(QStringLiteral("Overture (reprise)"));
        emit name->editingFinished();
        QCOMPARE(cue->name(), QStringLiteral("Overture (reprise)"));
        ws.undoStack()->undo();
        QCOMPARE(cue->name(), QStringLiteral("Overture"));
        QCOMPARE(name->text(), QStringLiteral("Overture"));

        QCheckBox *armed = nullptr;
        for (auto *c : inspector.findChildren<QCheckBox *>())
            if (c->text() == QLatin1String("Armed")) armed = c;
        QVERIFY(armed && armed->isVisibleTo(&inspector) && armed->isChecked());
        armed->click();
        QVERIFY(!cue->isArmed());

        auto *notes = inspector.findChild<QPlainTextEdit *>();
        QVERIFY(notes && notes->isVisibleTo(&inspector));
        notes->setPlainText(QStringLiteral("Wait for the SM"));
        QCOMPARE(cue->notes(), QStringLiteral("Wait for the SM"));

        // The type label is still there for anything that looks it up, and
        // the New design's header says the same things, larger.
        auto *type = inspector.findChild<QLabel *>(QStringLiteral("typeLabel"));
        QVERIFY(type);
        QCOMPARE(type->text(), cue->typeName());
        if (newDesign) {
            QCOMPARE(inspector.findChild<QLabel *>(QStringLiteral("ndNumber"))->text(), QStringLiteral("12.5"));
            QCOMPARE(inspector.findChild<QLabel *>(QStringLiteral("ndName"))->text(), QStringLiteral("Overture"));
            QCOMPARE(inspector.findChild<QLabel *>(QStringLiteral("ndBadge"))->text(), QStringLiteral("AUDIO"));
            QVERIFY(inspector.findChild<QLabel *>(QStringLiteral("ndState"))->isVisibleTo(&inspector));   // disarmed
        } else {
            QVERIFY(!inspector.findChild<QLabel *>(QStringLiteral("ndNumber")));
            QVERIFY(type->isVisibleTo(&inspector));
        }
        inspector.setCue(nullptr);
    }
};

QTEST_MAIN(InspectorLayoutTests)
#include "test_inspector_layout.moc"
