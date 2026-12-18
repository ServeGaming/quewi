// The Recording window (ui::RecordingWindow, Show Recorder phase 2) over
// record::RecordingSession.
//
// What's checked here is the window's own behaviour — a lane per stem, what it
// tells the session when a stem is muted / soloed / levelled, jumping to
// markers, the selection reaching the export request and the audio editor,
// what it shows when it can't export — against a MADE-UP engine
// (src/record/RecordingSessionStub.cpp: synthetic stems, markers and playback,
// no audio and no files). openTake() is the one place that depends on it: with
// the real engine in place, give it a real take to open instead.
//
// Nothing here touches the real QSettings (setRemembersState(false), or an ini
// in a temporary folder).
//
// Set QUEWI_RENDER_DIR to a folder to also write PNGs of the window with the
// app's theme, to check the look:
//   QT_QPA_PLATFORM=offscreen QT_QPA_FONTDIR=C:\Windows\Fonts
//   QUEWI_RENDER_DIR=<folder> test_recording_window renderForLooking

#include "ui/RecordingWindow.h"         // first (QUndoStack before the session header)

#include "audio/AudioEditorModel.h"
#include "record/RecordingSession.h"
#include "ui/RecordingWidgets.h"
#include "ui/Theme.h"

#include <QAbstractButton>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>
#include <QUndoStack>
#include <QWheelEvent>
#include <QtTest/QtTest>

#include <cmath>

using namespace quewi;
using record::ExportRequest;
using record::RecordingSession;
using ui::RecordingWindow;
using ui::StemLane;

namespace {

template <class T>
T *child(QWidget *w, const char *name)
{
    return w->findChild<T *>(QLatin1String(name));
}

// A made-up take with this many stems. False = this build has the real engine,
// which can't make one up.
bool openTake(RecordingSession &session, int stems, int minutes = 151)
{
    return session.open(QStringLiteral("stub:%1:%2").arg(stems).arg(minutes));
}

#define OPEN_TAKE(session, ...) \
    do { \
        if (!openTake(session, __VA_ARGS__)) \
            QSKIP("needs the made-up engine (src/record/RecordingSessionStub.cpp)"); \
    } while (false)

// Press, move, release — sent straight to the widget, so it doesn't depend on
// how the platform tracks held buttons.
void drag(QWidget *w, QPoint from, QPoint to, Qt::KeyboardModifiers mods = Qt::NoModifier)
{
    const auto send = [&](QEvent::Type type, QPoint at, Qt::MouseButton button, Qt::MouseButtons held) {
        QMouseEvent e(type, QPointF(at), QPointF(w->mapToGlobal(at)), button, held, mods);
        QApplication::sendEvent(w, &e);
    };
    send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
}

void click(QWidget *w, QPoint at)
{
    drag(w, at, at);
}

void showOffscreen(QWidget &w, QSize size = QSize(1320, 820))
{
    w.resize(size);
    w.show();                           // offscreen: nothing appears on the desktop
    QVERIFY(QTest::qWaitForWindowExposed(&w));
}

} // namespace

class TestRecordingWindow : public QObject {
    Q_OBJECT
private slots:
    void aLanePerStem()
    {
        RecordingSession session;
        OPEN_TAKE(session, 6);
        RecordingWindow w(&session);
        w.setRemembersState(false);
        showOffscreen(w);

        QCOMPARE(w.lanes().size(), 6);
        for (int i = 0; i < 6; ++i) {
            StemLane *lane = w.laneFor(i);
            QVERIFY(lane);
            QCOMPARE(child<QLineEdit>(lane, "stemName")->text(), session.stem(i).name);
        }
        QCOMPARE(child<QLabel>(&w, "rwStemTotal")->text(), QStringLiteral("6"));
        QCOMPARE(child<QLabel>(&w, "rwStartsAt")->text(), session.timecodeAt(0));
        QVERIFY(child<QLabel>(&w, "rwName")->text().contains(QStringLiteral("Into the Woods")));
        // The one the stub marks as edited wears the badge; the others don't.
        QVERIFY(child<QAbstractButton>(w.laneFor(1), "stemEdited")->isVisible());
        QVERIFY(!child<QAbstractButton>(w.laneFor(0), "stemEdited")->isVisible());
        // The ruler is exactly as wide as the waveforms under it.
        QCOMPARE(w.timeline()->viewWidth(), w.laneFor(0)->waveRect().width());
    }

    void manyStemsStartCompact()
    {
        RecordingSession session;
        OPEN_TAKE(session, 64);
        RecordingWindow w(&session);
        w.setRemembersState(false);
        showOffscreen(w);
        QCOMPARE(w.lanes().size(), 64);
        QVERIFY(w.laneHeight() < ui::kLaneTwoRowHeight);
        QCOMPARE(w.lanes().first()->height(), w.laneHeight());
        w.setLaneHeight(60);
        QCOMPARE(w.lanes().last()->height(), 60);
        QVERIFY(child<QWidget>(w.lanes().first(), "stemPan")->isVisible());
        w.setLaneHeight(ui::kLaneHeightMin);
        QVERIFY(!child<QWidget>(w.lanes().first(), "stemPan")->isVisible());
    }

    void muteSoloAndTheFaderReachTheSession()
    {
        RecordingSession session;
        OPEN_TAKE(session, 6);
        RecordingWindow w(&session);
        w.setRemembersState(false);
        showOffscreen(w);
        StemLane *lane = w.laneFor(2);

        QTest::mouseClick(child<QAbstractButton>(lane, "stemMute"), Qt::LeftButton);
        QVERIFY(session.stem(2).mute);
        QVERIFY(!session.stem(1).mute);
        QTest::mouseClick(child<QAbstractButton>(lane, "stemMute"), Qt::LeftButton);
        QVERIFY(!session.stem(2).mute);

        QTest::mouseClick(child<QAbstractButton>(lane, "stemSolo"), Qt::LeftButton);
        QVERIFY(session.stem(2).solo);
        QCOMPARE(w.currentStem(), 2);

        // Dragging the level fader left turns the stem down, live; the whole
        // drag is one step to undo.
        auto *gain = child<ui::LaneSlider>(lane, "stemGain");
        QVERIFY(gain);
        const int undoBefore = session.undoStack()->index();
        const QPoint mid(gain->width() / 2, gain->height() / 2);
        drag(gain, mid, mid - QPoint(30, 0));
        QVERIFY(session.stem(2).gainDb < -5.0);
        QVERIFY(session.stem(2).gainDb > -60.0);
        QCOMPARE(session.undoStack()->index(), undoBefore + 1);
        session.undoStack()->undo();
        QCOMPARE(session.stem(2).gainDb, 0.0);
        QCOMPARE(gain->position(), ui::positionFromGain(0.0));

        // All the way left is "off".
        drag(gain, mid, mid - QPoint(gain->width() * 2, 0));
        QVERIFY(session.stem(2).gainDb <= -96.0);

        auto *pan = child<ui::LaneSlider>(lane, "stemPan");
        QVERIFY(pan->isVisible());
        const QPoint pmid(pan->width() / 2, pan->height() / 2);
        drag(pan, pmid, pmid + QPoint(20, 0));
        QVERIFY(session.stem(2).pan > 0.2);

        // The mouse wheel never changes a mix.
        const double before = session.stem(0).gainDb;
        auto *gain0 = child<ui::LaneSlider>(w.laneFor(0), "stemGain");
        QWheelEvent wheel(QPointF(5, 5), QPointF(gain0->mapToGlobal(QPoint(5, 5))), QPoint(), QPoint(0, 240),
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(gain0, &wheel);
        QCOMPARE(session.stem(0).gainDb, before);

        // A new name.
        auto *name = child<QLineEdit>(lane, "stemName");
        name->setFocus();
        name->selectAll();
        QTest::keyClicks(name, QStringLiteral("Baker's Wife (hand-held)"));
        QTest::keyClick(name, Qt::Key_Return);
        QCOMPARE(session.stem(2).name, QStringLiteral("Baker's Wife (hand-held)"));
        QVERIFY(session.isDirty());
    }

    void keysWorkOnTheCurrentStem()
    {
        RecordingSession session;
        OPEN_TAKE(session, 6);
        RecordingWindow w(&session);
        w.setRemembersState(false);
        showOffscreen(w);
        w.setCurrentStem(0);
        w.laneFor(0)->setFocus();
        QTest::keyClick(w.laneFor(0), Qt::Key_Down);
        QCOMPARE(w.currentStem(), 1);
        QVERIFY(w.laneFor(1)->isCurrent());
        QTest::keyClick(w.laneFor(1), Qt::Key_M);
        QVERIFY(session.stem(1).mute);
        QTest::keyClick(w.laneFor(1), Qt::Key_S);
        QVERIFY(session.stem(1).solo);
        QTest::keyClick(w.laneFor(1), Qt::Key_Up);
        QCOMPARE(w.currentStem(), 0);
        // Typing an M into a stem's name is just an M.
        auto *name = child<QLineEdit>(w.laneFor(0), "stemName");
        name->setFocus();
        QTest::keyClick(name, Qt::Key_M);
        QVERIFY(!session.stem(0).mute);
    }

    void hidingAndShowingStems()
    {
        RecordingSession session;
        OPEN_TAKE(session, 6);
        RecordingWindow w(&session);
        w.setRemembersState(false);
        showOffscreen(w);
        w.setCurrentStem(3);
        w.setStemHidden(3, true);
        QVERIFY(session.stem(3).hidden);
        QCOMPARE(w.lanes().size(), 5);
        QVERIFY(!w.laneFor(3));
        QCOMPARE(w.currentStem(), 4);
        auto *hidden = child<QPushButton>(&w, "rwHidden");
        QVERIFY(hidden->isVisible());
        QCOMPARE(hidden->text(), QStringLiteral("1 hidden"));
        w.showAllStems();
        QCOMPARE(w.lanes().size(), 6);
        QVERIFY(!hidden->isVisible());
        // Undo brings the hiding back, and the lanes follow.
        session.undoStack()->undo();
        QCOMPARE(w.lanes().size(), 5);
    }

    void clickingAMarkerJumpsThere()
    {
        RecordingSession session;
        OPEN_TAKE(session, 6);
        RecordingWindow w(&session);
        w.setRemembersState(false);
        showOffscreen(w, QSize(1600, 900));

        const auto &markers = w.markers();
        QVERIFY(markers.size() > 10);
        // GO markers read "Q n · Name"; dropouts are in the list too.
        QVERIFY(markers.first().label.startsWith(QStringLiteral("Q 1 ")));
        int dropouts = 0;
        for (const auto &m : markers) dropouts += m.kind == QLatin1String("dropout") ? 1 : 0;
        QCOMPARE(dropouts, 2);

        auto *ruler = child<ui::TimelineRuler>(&w, "rwRuler");
        const int target = 7;
        const QPoint flag = ruler->flagPoint(target);
        QCOMPARE(ruler->markerAt(flag), target);
        click(ruler, flag);
        QCOMPARE(w.timeline()->playhead(), markers[target].sample);
        QCOMPARE(child<QLabel>(&w, "rwTimecode")->text(), session.timecodeAt(markers[target].sample));

        // A click on the ruler that isn't on a flag moves the playhead there.
        const QPoint bare(ruler->width() / 2, ruler->height() - 6);
        QCOMPARE(ruler->markerAt(bare), -1);
        click(ruler, bare);
        QCOMPARE(w.timeline()->playhead(), w.timeline()->sampleForX(bare.x()));

        // The list: double-click jumps; searching narrows it.
        auto *list = child<QTreeWidget>(&w, "rwMarkers");
        QCOMPARE(list->topLevelItemCount(), int(markers.size()));
        QTreeWidgetItem *third = list->topLevelItem(2);
        QCOMPARE(third->text(0), markers[2].timecode);
        emit list->itemDoubleClicked(third, 1);
        QCOMPARE(w.timeline()->playhead(), markers[2].sample);

        auto *search = child<QLineEdit>(&w, "rwMarkerSearch");
        search->setText(QStringLiteral("agony"));
        int shown = 0;
        for (int i = 0; i < list->topLevelItemCount(); ++i) shown += list->topLevelItem(i)->isHidden() ? 0 : 1;
        QVERIFY(shown >= 1);
        QVERIFY(shown < markers.size());
        QVERIFY(child<QLabel>(&w, "rwMarkerCount")->text().contains(QStringLiteral(" of ")));

        // Previous / next marker walk the same list.
        w.jumpTo(markers[4].sample);
        w.nextMarker();
        QCOMPARE(w.timeline()->playhead(), markers[5].sample);
        w.previousMarker();
        QCOMPARE(w.timeline()->playhead(), markers[4].sample);
        w.returnToStart();
        QCOMPARE(w.timeline()->playhead(), qint64(0));
    }

    void aDraggedSelectionReachesTheExport()
    {
        RecordingSession session;
        OPEN_TAKE(session, 6);
        RecordingWindow w(&session);
        w.setRemembersState(false);
        showOffscreen(w, QSize(1600, 900));

        QVERIFY(!w.hasSelection());
        QVERIFY(!child<QPushButton>(&w, "rwMakeCue")->isEnabled());
        auto *ruler = child<ui::TimelineRuler>(&w, "rwRuler");
        const int y = ruler->height() - 6;
        drag(ruler, QPoint(300, y), QPoint(520, y));
        QVERIFY(w.hasSelection());
        QCOMPARE(w.selectionFrom(), w.timeline()->sampleForX(300));
        QCOMPARE(w.selectionTo(), w.timeline()->sampleForX(520));
        QVERIFY(child<QLabel>(&w, "rwSelectionText")->text().contains(session.timecodeAt(w.selectionFrom())));

        // A drag on a waveform selects too.
        StemLane *lane = w.laneFor(0);
        const int x0 = lane->waveRect().left();
        drag(lane, QPoint(x0 + 100, 10), QPoint(x0 + 180, 10));
        QCOMPARE(w.selectionFrom(), w.timeline()->sampleForX(100));
        QCOMPARE(w.selectionTo(), w.timeline()->sampleForX(180));
        const qint64 from = w.selectionFrom(), to = w.selectionTo();

        // "Export selection…": the request carries the range.
        QTest::mouseClick(child<QPushButton>(&w, "rwExportSelection"), Qt::LeftButton);
        ui::RecordingExportDialog *dialog = w.exportDialog();
        QVERIFY(dialog->isVisible());
        ExportRequest r = w.exportRequest();
        QCOMPARE(r.kind, ExportRequest::Kind::Stems);
        QCOMPARE(r.fromSample, from);
        QCOMPARE(r.toSample, to);
        QCOMPARE(r.stems, (QVector<int>{0, 1, 2, 3, 4, 5}));
        QVERIFY(r.applyEdits);
        QVERIFY(!r.float32);
        QVERIFY(!r.folder.isEmpty());

        // Choices land in the request.
        dialog->setChosenStems({1, 4});
        dialog->setApplyEdits(false);
        dialog->setFloat32(true);
        dialog->setFolder(QStringLiteral("E:/Stems for Sam"));
        r = dialog->request();
        QCOMPARE(r.stems, (QVector<int>{1, 4}));
        QVERIFY(!r.applyEdits);
        QVERIFY(r.float32);
        QCOMPARE(r.folder, QStringLiteral("E:/Stems for Sam"));

        // The whole take: no range.
        child<QAbstractButton>(dialog, "exportRangeWhole")->click();
        QCOMPARE(dialog->request().toSample, qint64(-1));
        child<QAbstractButton>(dialog, "exportRangeSelection")->click();

        // A stereo mix has no stem list and always has the edits.
        dialog->setKind(ExportRequest::Kind::Mixdown);
        r = dialog->request();
        QCOMPARE(r.kind, ExportRequest::Kind::Mixdown);
        QVERIFY(r.stems.isEmpty());
        QVERIFY(r.applyEdits);
        QVERIFY(r.path.endsWith(QStringLiteral(".wav")));
        QVERIFY(!child<QListWidget>(dialog, "exportStemList")->isVisible());

        // Export: what the session is asked for, progress, then where it went.
        dialog->setKind(ExportRequest::Kind::Stems);
        QSignalSpy finished(&session, &RecordingSession::exportFinished);
        QTest::mouseClick(child<QPushButton>(dialog, "exportGo"), Qt::LeftButton);
        QCOMPARE(session.property("stub.export.count").toInt(), 1);
        QCOMPARE(session.property("stub.export.kind").toInt(), int(ExportRequest::Kind::Stems));
        QCOMPARE(session.property("stub.export.from").toLongLong(), from);
        QCOMPARE(session.property("stub.export.to").toLongLong(), to);
        QCOMPARE(session.property("stub.export.stems").toList().size(), 2);
        QCOMPARE(session.property("stub.export.folder").toString(), QStringLiteral("E:/Stems for Sam"));
        QVERIFY(child<QProgressBar>(dialog, "exportProgress")->isVisible());
        QVERIFY(!child<QPushButton>(dialog, "exportGo")->isEnabled());
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(!child<QProgressBar>(dialog, "exportProgress")->isVisible());
        QVERIFY(child<QPushButton>(dialog, "exportReveal")->isVisible());
        QCOMPARE(dialog->finishedFolder(), QStringLiteral("E:/Stems for Sam"));
        QVERIFY(child<QPushButton>(dialog, "exportGo")->isEnabled());

        // Clearing the selection in the window takes "only the selected part" away.
        w.clearSelection();
        QVERIFY(!child<QAbstractButton>(dialog, "exportRangeSelection")->isEnabled());
        QCOMPARE(dialog->request().toSample, qint64(-1));
    }

    void anExportCanBeStopped()
    {
        RecordingSession session;
        OPEN_TAKE(session, 6);
        session.setProperty("stub.exportHold", true);
        RecordingWindow w(&session);
        w.setRemembersState(false);
        showOffscreen(w);
        w.showExport(ExportRequest::Kind::Multitrack);
        ui::RecordingExportDialog *dialog = w.exportDialog();
        QCOMPARE(dialog->kind(), ExportRequest::Kind::Multitrack);
        QSignalSpy finished(&session, &RecordingSession::exportFinished);
        dialog->startExport();
        QVERIFY(session.isExporting());
        auto *close = child<QPushButton>(dialog, "exportClose");
        QCOMPARE(close->text(), QStringLiteral("Stop the export"));
        QTest::mouseClick(close, Qt::LeftButton);
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(finished.first().at(0).toBool(), false);
        QVERIFY(!session.isExporting());
        QVERIFY(dialog->isVisible());
        QVERIFY(!child<QPushButton>(dialog, "exportReveal")->isVisible());
        QVERIFY(child<QLabel>(dialog, "exportStatus")->text().contains(QStringLiteral("stopped")));
        QCOMPARE(close->text(), QStringLiteral("Close"));
    }

    void whyItCannotExportIsShown()
    {
        RecordingSession session;
        OPEN_TAKE(session, 6);
        RecordingWindow w(&session);
        w.setRemembersState(false);
        showOffscreen(w);
        w.showExport();
        ui::RecordingExportDialog *dialog = w.exportDialog();
        auto *why = child<QLabel>(dialog, "exportWhyNot");
        auto *go = child<QPushButton>(dialog, "exportGo");
        QVERIFY(!why->isVisible());
        QVERIFY(go->isEnabled());

        // The session's reason, word for word, next to the button.
        const QString reason = QStringLiteral("There isn't enough room on E: for these files (needs 12 GB, 3 GB free).");
        session.setProperty("stub.whyNot", reason);
        dialog->refresh();
        QVERIFY(why->isVisible());
        QCOMPARE(why->text(), reason);
        QCOMPARE(dialog->whyNot(), reason);
        QVERIFY(!go->isEnabled());
        dialog->startExport();
        QCOMPARE(session.property("stub.export.count").toInt(), 0);

        session.setProperty("stub.whyNot", QString());
        dialog->refresh();
        QVERIFY(!why->isVisible());
        QVERIFY(go->isEnabled());

        // No stems ticked is the window's own reason (an empty list would mean "all").
        dialog->setChosenStems({});
        QVERIFY(why->isVisible());
        QVERIFY(why->text().contains(QStringLiteral("at least one stem")));
        QVERIFY(!go->isEnabled());
        dialog->setFolder(QString());
        dialog->setChosenStems({0});
        QVERIFY(why->isVisible());
        QVERIFY(why->text().contains(QStringLiteral("folder")));
    }

    void editingAStemAsksTheApp()
    {
        RecordingSession session;
        OPEN_TAKE(session, 6);
        RecordingWindow w(&session);
        w.setRemembersState(false);
        showOffscreen(w);

        int askedStem = -1;
        int asked = 0;
        std::shared_ptr<audio::AudioEditorModel> model;
        connect(&w, &RecordingWindow::editStemRequested, this,
                [&](int stem, std::shared_ptr<audio::AudioEditorModel> m) { ++asked; askedStem = stem; model = m; });

        // Double-click a waveform, nothing selected: the whole take.
        StemLane *lane = w.laneFor(3);
        QTest::mouseDClick(lane, Qt::LeftButton, Qt::NoModifier, lane->waveRect().center());
        QCOMPARE(session.property("stub.editor.count").toInt(), 1);
        QCOMPARE(session.property("stub.editor.stem").toInt(), 3);
        QCOMPARE(session.property("stub.editor.to").toLongLong(), qint64(-1));
        // While the stem is being got ready: a line that says so, with progress.
        auto *notice = child<QLabel>(&w, "rwNoticeText");
        QVERIFY(notice->isVisible());
        QVERIFY(notice->text().contains(session.stem(3).name));
        QVERIFY(child<QProgressBar>(&w, "rwNoticeProgress")->isVisible());
        QVERIFY(!child<QPushButton>(&w, "rwEditStem")->isEnabled());
        QCOMPARE(asked, 0);
        QTRY_COMPARE(asked, 1);
        QCOMPARE(askedStem, 3);
        QVERIFY(model);
        QVERIFY(!notice->isVisible());
        QVERIFY(child<QPushButton>(&w, "rwEditStem")->isEnabled());

        // With a range selected, the button edits that range of the current stem.
        w.setCurrentStem(1);
        w.setSelection(48000 * 60, 48000 * 90);
        QVERIFY(child<QPushButton>(&w, "rwEditStem")->text().contains(session.stem(1).name));
        QTest::mouseClick(child<QPushButton>(&w, "rwEditStem"), Qt::LeftButton);
        QCOMPARE(session.property("stub.editor.stem").toInt(), 1);
        QCOMPARE(session.property("stub.editor.from").toLongLong(), qint64(48000 * 60));
        QCOMPARE(session.property("stub.editor.to").toLongLong(), qint64(48000 * 90));
        QTRY_COMPARE(asked, 2);
        QCOMPARE(askedStem, 1);

        // The editor's edits come back as a badge; taking them off clears it.
        session.commitStemEdits(3, *model);
        QVERIFY(child<QAbstractButton>(w.laneFor(3), "stemEdited")->isVisible());
        w.revertStemEdits(3);
        QVERIFY(!session.stem(3).edited());
        QVERIFY(!child<QAbstractButton>(w.laneFor(3), "stemEdited")->isVisible());

        // A stem that can't be opened says so, and asks for nothing.
        session.setProperty("stub.editorFails", true);
        w.editStem(2);
        QTRY_VERIFY(notice->isVisible() && notice->text().contains(QStringLiteral("couldn't be opened")));
        QCOMPARE(asked, 2);
    }

    void makingACueAsksTheApp()
    {
        RecordingSession session;
        OPEN_TAKE(session, 6);
        RecordingWindow w(&session);
        w.setRemembersState(false);
        showOffscreen(w);
        QSignalSpy cue(&w, &RecordingWindow::makeCueRequested);
        w.makeCueFromSelection();
        QCOMPARE(cue.size(), 0);                    // nothing selected
        w.setSelection(96000, 480000);
        auto *button = child<QPushButton>(&w, "rwMakeCue");
        QVERIFY(button->isEnabled());
        QTest::mouseClick(button, Qt::LeftButton);
        QCOMPARE(cue.size(), 1);
        QCOMPARE(cue.first().at(0).toLongLong(), qint64(96000));
        QCOMPARE(cue.first().at(1).toLongLong(), qint64(480000));
    }

    void transport()
    {
        RecordingSession session;
        OPEN_TAKE(session, 6);
        RecordingWindow w(&session);
        w.setRemembersState(false);
        showOffscreen(w);
        auto *play = child<QToolButton>(&w, "rwPlay");

        w.jumpTo(48000 * 600);
        QTest::mouseClick(play, Qt::LeftButton);
        QVERIFY(session.isPlaying());
        QCOMPARE(session.property("stub.play.from").toLongLong(), qint64(48000 * 600));
        QVERIFY(play->toolTip().startsWith(QStringLiteral("Stop")));
        // The playhead and the clock follow the session.
        QTRY_VERIFY(w.timeline()->playhead() > 48000 * 600);
        QTRY_COMPARE(child<QLabel>(&w, "rwTimecode")->text(), session.timecodeAt(w.timeline()->playhead()));
        // Jumping while playing keeps playing, from there.
        w.jumpTo(48000 * 30);
        QVERIFY(session.isPlaying());
        QCOMPARE(session.property("stub.play.from").toLongLong(), qint64(48000 * 30));
        w.togglePlay();
        QVERIFY(!session.isPlaying());
        QVERIFY(play->toolTip().startsWith(QStringLiteral("Play")));

        // Loop: the selection goes to the session, and playing starts inside it.
        w.setSelection(48000 * 100, 48000 * 110);
        QTest::mouseClick(child<QToolButton>(&w, "rwLoop"), Qt::LeftButton);
        QVERIFY(w.loopsSelection());
        QCOMPARE(session.property("stub.loop.from").toLongLong(), qint64(48000 * 100));
        QCOMPARE(session.property("stub.loop.to").toLongLong(), qint64(48000 * 110));
        w.play();
        QCOMPARE(session.property("stub.play.from").toLongLong(), qint64(48000 * 100));
        w.clearSelection();
        QCOMPARE(session.property("stub.loop.to").toLongLong(), qint64(-1));
        w.stop();

        // Space plays and stops from anywhere in the window that isn't a text box.
        w.activateWindow();
        w.laneFor(0)->setFocus();
        if (w.isActiveWindow()) {
            QTest::keyClick(w.laneFor(0), Qt::Key_Space);
            QVERIFY(session.isPlaying());
            QTest::keyClick(w.laneFor(0), Qt::Key_Space);
            QVERIFY(!session.isPlaying());
        }
    }

    void followKeepsThePlayheadOnScreen()
    {
        RecordingSession session;
        OPEN_TAKE(session, 6);
        RecordingWindow w(&session);
        w.setRemembersState(false);
        showOffscreen(w);
        auto *tl = w.timeline();
        tl->zoomBy(4000.0, 0);                      // close in: a second is many pixels
        QVERIFY(!tl->isFitted());
        QVERIFY(w.followsPlayhead());
        w.jumpTo(48000 * 1200);                     // far off to the right
        QVERIFY(tl->xForSample(tl->playhead()) >= 0);
        QVERIFY(tl->xForSample(tl->playhead()) <= tl->viewWidth());
        // Playing off the right edge pages the view along.
        const qint64 nearEdge = tl->sampleForX(tl->viewWidth() - 2);
        w.jumpTo(nearEdge);
        const qint64 startBefore = tl->viewStart();
        w.play();
        QTRY_VERIFY(tl->viewStart() > startBefore);
        QVERIFY(tl->xForSample(tl->playhead()) < tl->viewWidth());
        // Follow off: the view stays where it's put.
        w.setFollowsPlayhead(false);
        tl->setViewStart(0);
        const qint64 parked = tl->viewStart();
        const qint64 playheadThen = tl->playhead();
        QTRY_VERIFY(tl->playhead() > playheadThen);
        QCOMPARE(tl->viewStart(), parked);
        w.stop();
    }

    void zoomAndScroll()
    {
        RecordingSession session;
        OPEN_TAKE(session, 6);
        RecordingWindow w(&session);
        w.setRemembersState(false);
        showOffscreen(w);
        auto *tl = w.timeline();
        QVERIFY(tl->isFitted());
        QCOMPARE(tl->viewStart(), qint64(0));
        QVERIFY(tl->viewEnd() >= session.frames() - qint64(tl->samplesPerPixel()) - 1);
        QVERIFY(!child<QToolButton>(&w, "rwZoomFit")->isEnabled());

        // Ctrl+wheel over a waveform zooms around the pointer.
        StemLane *lane = w.laneFor(0);
        const QPoint at(lane->waveRect().left() + 400, 10);
        const qint64 under = tl->sampleForX(400);
        const double before = tl->samplesPerPixel();
        QWheelEvent wheel(QPointF(at), QPointF(lane->mapToGlobal(at)), QPoint(), QPoint(0, 480), Qt::NoButton,
                          Qt::ControlModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(lane, &wheel);
        QVERIFY(tl->samplesPerPixel() < before);
        QVERIFY(std::abs(double(tl->sampleForX(400) - under)) <= tl->samplesPerPixel() * 2);
        QVERIFY(child<QToolButton>(&w, "rwZoomFit")->isEnabled());

        // The scroll bar moves the view.
        auto *bar = child<QScrollBar>(&w, "rwHScroll");
        QVERIFY(bar->maximum() > 0);
        bar->setValue(bar->maximum());
        QVERIFY(tl->viewEnd() >= session.frames() - qint64(tl->samplesPerPixel() * 20));

        // Zoom to selection fills the window with it; fit shows the lot again.
        w.setSelection(48000 * 300, 48000 * 360);
        w.zoomToSelection();
        QVERIFY(tl->xForSample(48000 * 300) >= 0);
        QVERIFY(tl->xForSample(48000 * 360) <= tl->viewWidth());
        QVERIFY(tl->xForSample(48000 * 360) - tl->xForSample(48000 * 300) > tl->viewWidth() * 0.8);
        // All the way in, a second is far wider than the window.
        for (int i = 0; i < 40; ++i) w.zoomIn();
        QVERIFY(tl->samplesPerPixel() <= 2.0);
        QVERIFY(!child<QToolButton>(&w, "rwZoomIn")->isEnabled());
        QTest::mouseClick(child<QToolButton>(&w, "rwZoomFit"), Qt::LeftButton);
        QVERIFY(tl->isFitted());
        QCOMPARE(tl->samplesPerPixel(), before);
    }

    void aWaveformStillBeingDrawnSaysSo()
    {
        RecordingSession session;
        OPEN_TAKE(session, 6);
        session.setProperty("stub.peakProgress", 0.4);
        RecordingWindow w(&session);
        w.setRemembersState(false);
        showOffscreen(w);
        w.grab();
        for (StemLane *lane : w.lanes()) QVERIFY(lane->isBuilding());
        session.setProperty("stub.peakProgress", 1.0);
        emit session.peakCacheChanged(1.0);
        w.grab();
        for (StemLane *lane : w.lanes()) QVERIFY(!lane->isBuilding());
    }

    void unsavedChangesAndSave()
    {
        RecordingSession session;
        OPEN_TAKE(session, 6);
        RecordingWindow w(&session);
        w.setRemembersState(false);
        showOffscreen(w);
        auto *save = child<QPushButton>(&w, "rwSave");
        auto *text = child<QLabel>(&w, "rwDirtyText");
        QVERIFY(!save->isEnabled());
        QVERIFY(text->text().isEmpty());
        w.soloOnly(4);
        QVERIFY(session.stem(4).solo);
        QVERIFY(save->isEnabled());
        QCOMPARE(text->text(), QStringLiteral("Unsaved changes"));
        QTest::mouseClick(save, Qt::LeftButton);
        QCOMPARE(session.property("stub.save.count").toInt(), 1);
        QVERIFY(!save->isEnabled());
        QVERIFY(text->text().isEmpty());
        // Closing keeps what changed since.
        w.setStemColor(0, QColor(0x4F, 0x8E, 0xAF));
        QVERIFY(session.isDirty());
        w.close();
        QCOMPARE(session.property("stub.save.count").toInt(), 2);
        QVERIFY(!session.isDirty());
    }

    void theWindowRemembersItsState()
    {
        QTemporaryDir dir;
        const QString ini = dir.filePath(QStringLiteral("window.ini"));
        RecordingSession session;
        OPEN_TAKE(session, 6);
        {
            RecordingWindow w(&session);
            w.setSettingsFile(ini);
            showOffscreen(w, QSize(1500, 860));
            w.setLaneHeight(33);
            w.setFollowsPlayhead(false);
            w.timeline()->setView(0, 480.0);        // 10 ms a pixel
            w.close();
        }
        {
            QSettings s(ini, QSettings::IniFormat);
            QCOMPARE(s.value(QStringLiteral("recordingWindow/laneHeight")).toInt(), 33);
        }
        {
            RecordingWindow w(&session);
            w.setSettingsFile(ini);
            w.show();
            QVERIFY(QTest::qWaitForWindowExposed(&w));
            QCOMPARE(w.laneHeight(), 33);
            QCOMPARE(w.lanes().first()->height(), 33);
            QVERIFY(!w.followsPlayhead());
            QCOMPARE(w.size(), QSize(1500, 860));
            QVERIFY(!w.timeline()->isFitted());
            QCOMPARE(w.timeline()->samplesPerPixel(), 480.0);
        }
    }

    // QUEWI_RENDER_DIR=<folder>: write PNGs of the window with the app's
    // theme, to check the look.
    void renderForLooking()
    {
        const QString out = qEnvironmentVariable("QUEWI_RENDER_DIR");
        if (out.isEmpty()) QSKIP("QUEWI_RENDER_DIR not set");
        {
            RecordingSession probe;
            OPEN_TAKE(probe, 6);
        }
        QDir().mkpath(out);
        Q_INIT_RESOURCE(resources);
        qApp->setStyleSheet(ui::Theme::load(QStringLiteral("quewi-dark")));
        const auto save = [&](QWidget &w, const char *name) {
            QTest::qWait(250);              // a few meter ticks
            QVERIFY(w.grab().save(QDir(out).filePath(QLatin1String(name))));
        };
        // A mix someone has been working on.
        const auto dress = [](RecordingSession &session) {
            const auto set = [&](int i, auto change) {
                if (i >= session.stemCount()) return;
                record::StemMix s = session.stem(i);
                change(s);
                session.setStem(i, s);
            };
            set(0, [](record::StemMix &s) { s.gainDb = 2.0; });
            set(2, [](record::StemMix &s) { s.gainDb = -6.5; s.pan = -0.4; });
            set(3, [](record::StemMix &s) { s.mute = true; });
            set(4, [](record::StemMix &s) { s.pan = 0.6; s.color = QColor(0xC4, 0x8A, 0x7A); });
            set(5, [](record::StemMix &s) { s.gainDb = -120.0; });
            set(11, [](record::StemMix &s) { s.edits = QJsonObject{{QStringLiteral("x"), 1}}; });
            set(27, [](record::StemMix &s) { s.hidden = true; });
            set(31, [](record::StemMix &s) { s.hidden = true; });
        };

        for (const int stems : {6, 32}) {
            for (const int width : {1600, 1100}) {
                RecordingSession session;
                QVERIFY(openTake(session, stems));
                dress(session);
                RecordingWindow w(&session);
                w.setRemembersState(false);
                showOffscreen(w, QSize(width, width == 1600 ? 940 : 760));
                const auto &markers = w.markers();
                // A song selected, playing from just before it.
                w.setSelection(markers[9].sample, markers[10].sample);
                w.setCurrentStem(2);
                w.jumpTo(markers[8].sample + 48000 * 40);
                w.play();
                save(w, qPrintable(QStringLiteral("recording-%1-stems-%2.png").arg(stems).arg(width)));
                w.stop();
            }
        }

        {   // Close in on a song: the selection, marker names, taller lanes.
            RecordingSession session;
            QVERIFY(openTake(session, 12));
            dress(session);
            RecordingWindow w(&session);
            w.setRemembersState(false);
            showOffscreen(w, QSize(1600, 940));
            const auto &markers = w.markers();
            w.setLaneHeight(64);
            w.setSelection(markers[5].sample + 48000 * 12, markers[6].sample - 48000 * 5);
            w.timeline()->zoomToRange(markers[4].sample, markers[8].sample);
            w.soloOnly(1);
            w.setCurrentStem(1);
            w.setLoopSelection(true);
            w.jumpTo(markers[5].sample + 48000 * 30);
            w.play();
            save(w, "recording-zoomed-12-stems-1600.png");
            w.stop();
        }

        {   // 64 stems, as short as the lanes go.
            RecordingSession session;
            QVERIFY(openTake(session, 64));
            RecordingWindow w(&session);
            w.setRemembersState(false);
            showOffscreen(w, QSize(1600, 1000));
            w.setLaneHeight(ui::kLaneHeightMin);
            w.jumpTo(48000 * 2000);
            w.play();
            save(w, "recording-64-stems-1600.png");
            w.stop();
        }

        {   // Just opened: the waveforms are still being drawn.
            RecordingSession session;
            QVERIFY(openTake(session, 6));
            session.setProperty("stub.peakProgress", 0.42);
            RecordingWindow w(&session);
            w.setRemembersState(false);
            showOffscreen(w, QSize(1320, 700));
            save(w, "recording-drawing-waveforms-1320.png");
        }

        {   // Getting a stem ready for the audio editor.
            RecordingSession session;
            QVERIFY(openTake(session, 6));
            RecordingWindow w(&session);
            w.setRemembersState(false);
            showOffscreen(w, QSize(1320, 700));
            w.editStem(1);
            QTest::qWait(25);
            QVERIFY(w.grab().save(QDir(out).filePath(QStringLiteral("recording-opening-editor-1320.png"))));
            QTRY_VERIFY(!child<QLabel>(&w, "rwNoticeText")->isVisible());
        }

        {   // The export dialog: ready, blocked, and finished.
            RecordingSession session;
            QVERIFY(openTake(session, 12));
            dress(session);
            RecordingWindow w(&session);
            w.setRemembersState(false);
            showOffscreen(w, QSize(1320, 820));
            w.setSelection(48000 * 600, 48000 * 852);
            w.showExport(ExportRequest::Kind::Stems, true);
            ui::RecordingExportDialog *dialog = w.exportDialog();
            QVERIFY(QTest::qWaitForWindowExposed(dialog));
            save(*dialog, "export-stems.png");
            session.setProperty("stub.whyNot",
                                QStringLiteral("There isn't enough room on E: for these files (needs 12 GB, 3 GB free)."));
            dialog->refresh();
            save(*dialog, "export-cannot.png");
            session.setProperty("stub.whyNot", QString());
            dialog->setKind(ExportRequest::Kind::Mixdown);
            save(*dialog, "export-mix.png");
            dialog->setKind(ExportRequest::Kind::Stems);
            QSignalSpy finished(&session, &RecordingSession::exportFinished);
            dialog->startExport();
            QVERIFY(dialog->grab().save(QDir(out).filePath(QStringLiteral("export-running.png"))));
            QTRY_COMPARE(finished.size(), 1);
            save(*dialog, "export-finished.png");
        }
    }
};

QTEST_MAIN(TestRecordingWindow)
#include "test_recording_window.moc"
