// The Record Show window (ui::RecorderWindow) over record::ShowRecorder.
//
// What's checked here is the window's own behaviour — what it puts in the
// RecorderSettings, what it prefills, what it shows when it can't record —
// with a made-up device list (setDevices) and settings that are never saved
// (setRemembersSettings(false)), so it doesn't depend on what's plugged in
// and doesn't touch the real QSettings.
//
// Set QUEWI_RENDER_DIR to a folder to also write PNGs of the window with
// the app's theme, to check the look:
//   QT_QPA_PLATFORM=offscreen QT_QPA_FONTDIR=C:\Windows\Fonts
//   QUEWI_RENDER_DIR=<folder> test_recorder_window renderForLooking

#include "record/CaptureSource.h"
#include "record/ShowRecorder.h"
#include "ui/RecorderWindow.h"
#include "ui/Theme.h"

#include <QAbstractButton>
#include <QComboBox>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include <atomic>
#include <cmath>

using namespace quewi;
using record::InputDevice;
using record::RecorderSettings;
using record::ShowRecorder;

namespace {

template <class T>
T *child(QWidget &w, const char *name)
{
    return w.findChild<T *>(QLatin1String(name));
}

QVector<InputDevice> devices()
{
    InputDevice dm7;
    dm7.id = "stub-dm7";
    dm7.name = QStringLiteral("Yamaha DM7");
    dm7.maxChannels = 128;
    dm7.sampleRates = {44100, 48000, 88200, 96000};
    InputDevice mic;
    mic.id = "stub-mic";
    mic.name = QStringLiteral("MacBook Pro Microphone");
    mic.maxChannels = 1;
    mic.sampleRates = {44100, 48000};
    mic.isDefault = true;
    return {dm7, mic};
}

QStringList bandNames()
{
    return {QStringLiteral("Lead Vox"), QStringLiteral("Baker"), QStringLiteral("Baker's Wife"),
            QStringLiteral("Witch"), QStringLiteral("Cinderella"), QStringLiteral("Jack"),
            QStringLiteral("Jack's Mother"), QStringLiteral("Little Red"), QStringLiteral("Rapunzel"),
            QStringLiteral("Cinderella's Prince"), QStringLiteral("Rapunzel's Prince"), QStringLiteral("Narrator"),
            QStringLiteral("Stepmother"), QStringLiteral("Florinda"), QStringLiteral("Lucinda"),
            QStringLiteral("Granny"), QStringLiteral("Ensemble L"), QStringLiteral("Ensemble R"),
            QStringLiteral("Keys 1 L"), QStringLiteral("Keys 1 R"), QStringLiteral("Keys 2 L"),
            QStringLiteral("Keys 2 R"), QStringLiteral("Violin"), QStringLiteral("Cello"),
            QStringLiteral("Reeds"), QStringLiteral("Horn"), QStringLiteral("Bass DI"),
            QStringLiteral("Kick"), QStringLiteral("Snare"), QStringLiteral("OH L"),
            QStringLiteral("OH R"), QStringLiteral("LTC")};
}

RecorderSettings base(const QString &folder)
{
    RecorderSettings s;
    s.deviceId = "stub-dm7";
    s.sampleRate = 48000;
    s.folder = folder;
    for (int ch = 1; ch <= 32; ++ch) s.channels << ch;
    return s;
}

// A window that never saves, with the made-up devices.
void prepare(ui::RecorderWindow &w, const RecorderSettings &s)
{
    w.setRemembersSettings(false);
    w.setDevices(devices());
    w.setSettings(s);
}

} // namespace

class TestRecorderWindow : public QObject {
    Q_OBJECT
    QTemporaryDir m_settingsDir;
private slots:
    // The real engine, with the same made-up devices the window is shown,
    // a fake capture source (a quiet tone on every channel) and settings in
    // a throwaway ini — nothing plugged in or saved is touched.
    void init()
    {
        record::testing::resetHooks();
        auto &h = record::testing::hooks();
        h.useDevices = true;
        h.devices = devices();
        h.settingsFile = m_settingsDir.filePath(QStringLiteral("recorder.ini"));
        h.sourceFactory = [] {
            return std::make_unique<record::FakeCaptureSource>(
                128, [](float *out, qint64 start, qint64 frames, int channels) {
                    for (qint64 f = 0; f < frames; ++f)
                        for (int c = 0; c < channels; ++c)
                            out[f * channels + c] = 0.1f * float(std::sin(double(start + f) * 0.05 * (c + 1)));
                });
        };
    }
    void cleanup() { record::testing::resetHooks(); }

    void picksTheConsoleNotTheMicrophone()
    {
        QTemporaryDir dir;
        ShowRecorder rec;
        ui::RecorderWindow w(&rec);
        RecorderSettings s = base(dir.path());
        s.deviceId.clear();            // first run: nothing remembered
        s.channels.clear();
        prepare(w, s);
        QCOMPARE(w.settings().deviceId, QByteArray("stub-dm7"));
        QCOMPARE(w.settings().channels.size(), 128);     // empty = all
        QCOMPARE(w.settings().sampleRate, 48000);
    }

    void settingsRoundTrip()
    {
        QTemporaryDir dir;
        ShowRecorder rec;
        ui::RecorderWindow w(&rec);
        RecorderSettings s = base(dir.path());
        s.channels = {1, 2, 5};
        s.channelNames = {QStringLiteral("Lead Vox"), QString(), QStringLiteral("Keys")};
        s.sampleRate = 96000;
        s.format = record::SampleFormat::Float32;
        s.tcSource = record::TimecodeSource::Ltc;
        s.tcRate = record::Timecode::Rate::Fps25;
        s.ltcChannel = 32;
        s.info.show = QStringLiteral("Into the Woods");
        s.info.venue = QStringLiteral("Main Stage");
        s.info.performance = QStringLiteral("Fri eve");
        s.info.engineer = QStringLiteral("Sam");
        s.info.console = QStringLiteral("Yamaha DM7");
        s.info.notes = QStringLiteral("Understudy on for the Witch.");
        prepare(w, s);

        const RecorderSettings out = w.settings();
        QCOMPARE(out.deviceId, s.deviceId);
        QCOMPARE(out.channels, s.channels);
        QCOMPARE(out.channelNames, s.channelNames);
        QCOMPARE(out.sampleRate, 96000);
        QCOMPARE(out.format, record::SampleFormat::Float32);
        QCOMPARE(out.tcSource, record::TimecodeSource::Ltc);
        QCOMPARE(out.tcRate, record::Timecode::Rate::Fps25);
        QCOMPARE(out.ltcChannel, 32);
        QCOMPARE(QDir(out.folder), QDir(dir.path()));
        QCOMPARE(out.info.show, s.info.show);
        QCOMPARE(out.info.venue, s.info.venue);
        QCOMPARE(out.info.performance, s.info.performance);
        QCOMPARE(out.info.engineer, s.info.engineer);
        QCOMPARE(out.info.console, s.info.console);
        QCOMPARE(out.info.notes, s.info.notes);
    }

    void quickArmButtons()
    {
        QTemporaryDir dir;
        ShowRecorder rec;
        ui::RecorderWindow w(&rec);
        prepare(w, base(dir.path()));
        QCOMPARE(w.settings().channels.size(), 32);

        QPushButton *all = nullptr, *none = nullptr, *first = nullptr;
        for (QPushButton *b : w.findChildren<QPushButton *>()) {
            const QString role = b->property("recRole").toString();
            if (role == QLatin1String("all")) all = b;
            if (role == QLatin1String("none")) none = b;
            if (role == QLatin1String("first32")) first = b;
        }
        QVERIFY(all && none && first);

        all->click();
        QCOMPARE(w.settings().channels.size(), 128);
        QCOMPARE(child<QLabel>(w, "recChannelCount")->text(), QStringLiteral("all 128 armed"));

        none->click();
        QVERIFY(w.settings().channels.isEmpty());
        // Nothing armed must never reach the engine as "empty = all".
        QVERIFY(!w.whyNot().isEmpty());
        QVERIFY(!child<QAbstractButton>(w, "recRecordButton")->isEnabled());

        first->click();
        QCOMPARE(w.settings().channels.size(), 32);
        QCOMPARE(w.settings().channels.first(), 1);
        QCOMPARE(w.settings().channels.last(), 32);

        // One channel off by hand.
        child<QAbstractButton>(w, "recArm7")->click();
        QVERIFY(!w.settings().channels.contains(7));
        QCOMPARE(child<QLabel>(w, "recChannelCount")->text(), QStringLiteral("31 of 128 armed"));
    }

    void prefillKeepsWhatWasTyped()
    {
        QTemporaryDir dir;
        ShowRecorder rec;
        ui::RecorderWindow w(&rec);
        RecorderSettings s = base(dir.path());
        s.channelNames = QStringList(32);
        s.channelNames[1] = QStringLiteral("My own name");
        prepare(w, s);

        w.setChannelNames(bandNames());
        w.setConsoleName(QStringLiteral("Yamaha DM7"));
        w.setShowName(QStringLiteral("Into the Woods"));
        RecorderSettings out = w.settings();
        QCOMPARE(out.channelNames.value(0), QStringLiteral("Lead Vox"));
        QCOMPARE(out.channelNames.value(1), QStringLiteral("My own name"));
        QCOMPARE(out.channelNames.value(31), QStringLiteral("LTC"));
        QCOMPARE(out.info.console, QStringLiteral("Yamaha DM7"));
        QCOMPARE(out.info.show, QStringLiteral("Into the Woods"));

        // The console renames a channel: the prefilled one follows, the
        // typed one doesn't.
        QStringList renamed = bandNames();
        renamed[0] = QStringLiteral("Witch Vox");
        renamed[1] = QStringLiteral("Something else");
        w.setChannelNames(renamed);
        w.setConsoleName(QStringLiteral("DM7 Compact"));
        out = w.settings();
        QCOMPARE(out.channelNames.value(0), QStringLiteral("Witch Vox"));
        QCOMPARE(out.channelNames.value(1), QStringLiteral("My own name"));
        QCOMPARE(out.info.console, QStringLiteral("DM7 Compact"));

        child<QLineEdit>(w, "recConsole")->setText(QStringLiteral("Typed"));
        w.setConsoleName(QStringLiteral("Avantis"));
        QCOMPARE(w.settings().info.console, QStringLiteral("Typed"));
    }

    // "Names from desk": auto-fill on connect fills only blanks / "Ch n";
    // the button replaces typed names; the offset maps input n to desk
    // channel first + n − 1; nothing works without a desk.
    void namesFromDesk()
    {
        QTemporaryDir dir;
        ShowRecorder rec;
        ui::RecorderWindow w(&rec);
        RecorderSettings s = base(dir.path());
        s.channelNames = QStringList(32);
        s.channelNames[1] = QStringLiteral("Typed");
        s.channelNames[2] = QStringLiteral("ch 3");      // looks unnamed
        prepare(w, s);

        QPushButton *button = nullptr;
        for (QPushButton *b : w.findChildren<QPushButton *>())
            if (b->property("recRole").toString() == QLatin1String("deskNames")) button = b;
        QVERIFY(button);
        auto *first = child<QSpinBox>(w, "recDeskFirst");
        QVERIFY(first);
        QCOMPARE(first->value(), 1);
        QVERIFY(!button->isEnabled());                    // no desk yet

        QSignalSpy asked(&w, &ui::RecorderWindow::namesFromDeskRequested);
        w.setDeskAvailable(true, QStringLiteral("DM7"));
        QVERIFY(button->isEnabled());
        QVERIFY(button->toolTip().contains(QStringLiteral("DM7")));
        QCOMPARE(asked.size(), 1);                        // auto-request on connect
        QCOMPARE(asked[0][0].toInt(), 1);
        QCOMPARE(asked[0][1].toInt(), 128);

        // Answers: blanks and "ch 3" fill; the typed one is kept.
        w.applyDeskChannelName(1, QStringLiteral("Lead Vox"));
        w.applyDeskChannelName(2, QStringLiteral("Baker"));
        w.applyDeskChannelName(3, QStringLiteral("Witch"));
        w.applyDeskChannelName(4, QString());             // empty desk name: nothing
        w.applyDeskChannelName(5, QStringLiteral("Jäger ☆"));   // UTF-8 survives
        RecorderSettings out = w.settings();
        QCOMPARE(out.channelNames.value(0), QStringLiteral("Lead Vox"));
        QCOMPARE(out.channelNames.value(1), QStringLiteral("Typed"));
        QCOMPARE(out.channelNames.value(2), QStringLiteral("Witch"));
        QCOMPARE(out.channelNames.value(3), QString());
        QCOMPARE(out.channelNames.value(4), QStringLiteral("Jäger ☆"));

        // A rename on the desk follows into a name the desk gave us.
        w.applyDeskChannelName(1, QStringLiteral("Witch Vox"));
        QCOMPARE(w.settings().channelNames.value(0), QStringLiteral("Witch Vox"));

        // The button: asks again, and its answers replace typing.
        button->click();
        QCOMPARE(asked.size(), 2);
        w.applyDeskChannelName(1, QStringLiteral("Witch Vox"));
        w.applyDeskChannelName(2, QStringLiteral("Baker"));
        QCOMPARE(w.settings().channelNames.value(1), QStringLiteral("Baker"));
        // …only for that request: later unsolicited names don't.
        QLineEdit *row1 = nullptr;
        for (QLineEdit *e : w.findChildren<QLineEdit *>(QStringLiteral("recChannelName")))
            if (e->placeholderText() == QStringLiteral("Ch 1")) row1 = e;
        QVERIFY(row1);
        row1->setText(QStringLiteral("Mine"));
        w.applyDeskChannelName(1, QStringLiteral("Something"));
        QCOMPARE(w.settings().channelNames.value(0), QStringLiteral("Mine"));

        // Offset: input 1 is desk channel 3. Desk-given names move with it,
        // typed ones stay, and the new range is asked for.
        first->setValue(3);
        QCOMPARE(asked.size(), 3);
        QCOMPARE(asked.last()[0].toInt(), 3);
        out = w.settings();
        QCOMPARE(out.channelNames.value(0), QStringLiteral("Mine"));     // typed, kept
        QCOMPARE(out.channelNames.value(1), QString());                  // desk ch 4: empty
        QCOMPARE(out.channelNames.value(2), QStringLiteral("Jäger ☆"));  // desk ch 5
        QCOMPARE(out.channelNames.value(4), QString());                  // was desk ch 5's
        w.applyDeskChannelName(7, QStringLiteral("Cinderella"));
        QCOMPARE(w.settings().channelNames.value(4), QStringLiteral("Cinderella"));
        w.applyDeskChannelName(2, QStringLiteral("Below the range"));    // not on any input
        QCOMPARE(w.settings().channelNames.value(0), QStringLiteral("Mine"));

        // Disconnect: button off, no requests.
        w.setDeskAvailable(false);
        QVERIFY(!button->isEnabled());
        button->click();
        QCOMPARE(asked.size(), 3);
    }

    // Every channel at digital silence for a few seconds → the "No signal"
    // notice; it clears as soon as anything arrives.
    void noSignalNotice()
    {
        static std::atomic<bool> loud{false};
        loud = false;
        record::testing::hooks().sourceFactory = [] {
            return std::make_unique<record::FakeCaptureSource>(
                128, [](float *out, qint64 start, qint64 frames, int channels) {
                    const bool on = loud.load();
                    for (qint64 f = 0; f < frames; ++f)
                        for (int c = 0; c < channels; ++c)
                            out[f * channels + c] = (on && c == 9)
                                ? 0.2f * float(std::sin(double(start + f) * 0.05)) : 0.f;
                });
        };

        QTemporaryDir dir;
        ShowRecorder rec;
        ui::RecorderWindow w(&rec);
        prepare(w, base(dir.path()));
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QTRY_VERIFY_WITH_TIMEOUT(rec.isMonitoring(), 5000);

        auto *notice = child<QWidget>(w, "recNotice");
        auto *text = child<QLabel>(w, "recNoticeText");
        QVERIFY(notice && text);
        QVERIFY(!notice->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(notice->isVisible() && text->text() == ui::RecorderWindow::noSignalText(),
                                 ui::RecorderWindow::kSilenceNoticeMs + 8000);

        // One armed channel (10 of 1–32) has signal: that's enough.
        loud = true;
        QTRY_VERIFY_WITH_TIMEOUT(!notice->isVisible(), 5000);

        // It stays away while that channel keeps going, even though the
        // other 31 are silent.
        QTest::qWait(ui::RecorderWindow::kSilenceNoticeMs + 500);
        QVERIFY(!notice->isVisible());
        w.close();
    }

    void timecodeFields()
    {
        QTemporaryDir dir;
        ShowRecorder rec;
        ui::RecorderWindow w(&rec);
        RecorderSettings s = base(dir.path());
        s.tcSource = record::TimecodeSource::Mtc;
        s.mtcPort = QStringLiteral("DM7 MIDI");
        prepare(w, s);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));

        auto *source = child<QComboBox>(w, "recTcSource");
        auto *start = child<QLineEdit>(w, "recFreeRunStart");
        auto *ltc = child<QSpinBox>(w, "recLtcChannel");
        auto *mtc = child<QComboBox>(w, "recMtcPort");
        QCOMPARE(child<QComboBox>(w, "recTcRate")->count(), int(record::Timecode::allRates().size()));

        // The remembered port isn't plugged in: still chosen, and it says so.
        QVERIFY(mtc->isVisible());
        QVERIFY(mtc->currentText().contains(QStringLiteral("not connected")));
        QCOMPARE(w.settings().mtcPort, QStringLiteral("DM7 MIDI"));
        w.setMidiPorts({QStringLiteral("IAC Driver Bus 1"), QStringLiteral("DM7 MIDI")});
        QCOMPARE(mtc->currentText(), QStringLiteral("DM7 MIDI"));
        QCOMPARE(mtc->count(), 2);

        source->setCurrentIndex(source->findData(int(record::TimecodeSource::Ltc)));
        QVERIFY(ltc->isVisible() && !mtc->isVisible() && !start->isVisible());
        QCOMPARE(ltc->maximum(), 128);
        ltc->setValue(32);
        QCOMPARE(w.settings().ltcChannel, 32);

        source->setCurrentIndex(source->findData(int(record::TimecodeSource::FreeRun)));
        QVERIFY(start->isVisible() && !ltc->isVisible());
        start->setText(QStringLiteral("10:00:00:00"));
        QCOMPARE(w.settings().freeRunStart, QStringLiteral("10:00:00:00"));
        // Not a timecode: Record is off and says why, before the engine is asked.
        start->setText(QStringLiteral("ten o'clock"));
        emit start->textEdited(start->text());
        QVERIFY(!w.whyNot().isEmpty());
        QVERIFY(!child<QAbstractButton>(w, "recRecordButton")->isEnabled());

        source->setCurrentIndex(source->findData(int(record::TimecodeSource::TimeOfDay)));
        QVERIFY(!start->isVisible() && !ltc->isVisible() && !mtc->isVisible());
        QCOMPARE(w.settings().tcSource, record::TimecodeSource::TimeOfDay);
    }

    void missingFolderSaysWhy()
    {
        QTemporaryDir dir;
        ShowRecorder rec;
        ui::RecorderWindow w(&rec);
        prepare(w, base(dir.filePath(QStringLiteral("unplugged/Show Recordings"))));
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));

        QVERIFY(!w.whyNot().isEmpty());
        QVERIFY(!child<QAbstractButton>(w, "recRecordButton")->isEnabled());
        auto *error = child<QLabel>(w, "recFolderError");
        QVERIFY(error->isVisible());
        QVERIFY(!error->text().isEmpty());
        QVERIFY(!child<QLabel>(w, "recDisk")->isVisible());
        // Record does nothing while it can't.
        w.startRecording();
        QVERIFY(!rec.isRecording());

        // The folder turns up (the drive is plugged in): it's noticed
        // without anything being clicked.
        QVERIFY(QDir().mkpath(dir.filePath(QStringLiteral("unplugged/Show Recordings"))));
        QTRY_VERIFY_WITH_TIMEOUT(w.whyNot().isEmpty(), 5000);
        QVERIFY(!error->isVisible());
        QVERIFY(child<QLabel>(w, "recDisk")->isVisible());
        QVERIFY(child<QLabel>(w, "recDisk")->text().contains(QStringLiteral("at 32 ch")));
    }

    void closingTheWindowEndsMeteringOnly()
    {
        QTemporaryDir dir;
        ShowRecorder rec;
        ui::RecorderWindow w(&rec);
        prepare(w, base(dir.path()));
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QTest::qWait(50);
        // With a made-up device the real engine may refuse to meter; what
        // matters is that a hidden window never leaves it running.
        w.close();
        QVERIFY(!rec.isMonitoring());
    }

    void recordMarkStop()
    {
        QTemporaryDir dir;
        ShowRecorder rec;
        ui::RecorderWindow w(&rec);
        prepare(w, base(dir.path()));
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QSignalSpy spy(&w, &ui::RecorderWindow::recordingStateChanged);

        auto *button = child<QAbstractButton>(w, "recRecordButton");
        auto *marker = child<QPushButton>(w, "recMarkerButton");
        QVERIFY(!marker->isEnabled());
        if (!w.whyNot().isEmpty()) QSKIP(qPrintable(QStringLiteral("can't record here: ") + w.whyNot()));
        QVERIFY(button->isEnabled());

        w.startRecording();
        if (!rec.isRecording() && rec.state() != ShowRecorder::State::Arming)
            QSKIP("the engine wouldn't start a take with the made-up device");
        QTRY_VERIFY(rec.isRecording());
        QTRY_COMPARE(spy.size(), 1);
        QCOMPARE(spy.first().first().toBool(), true);
        QCOMPARE(button->text(), QStringLiteral("Stop"));
        QVERIFY(marker->isEnabled());
        // Locked while it rolls: nothing that changes the file.
        QVERIFY(!child<QComboBox>(w, "recDevice")->isEnabled());
        QVERIFY(!child<QAbstractButton>(w, "recArm1")->isEnabled());

        // Markers: a named one, an unnamed one, and one from the app (a GO).
        auto *name = child<QLineEdit>(w, "recMarkerName");
        name->setText(QStringLiteral("Mic 4 crackle"));
        marker->click();
        QVERIFY(name->text().isEmpty());
        QTest::keyClick(&w, Qt::Key_M, Qt::ControlModifier);
        record::Marker go;
        go.kind = QStringLiteral("go");
        go.name = QStringLiteral("Q 23 · Last Midnight");
        rec.addMarker(go);
        auto *list = child<QTreeWidget>(w, "recMarkers");
        QTRY_COMPARE(list->topLevelItemCount(), 3);
        QCOMPARE(list->topLevelItem(0)->text(2), QStringLiteral("Mic 4 crackle"));
        QCOMPARE(list->topLevelItem(1)->text(2), QStringLiteral("Marker 2"));
        QCOMPARE(list->topLevelItem(2)->text(2), QStringLiteral("Q 23 · Last Midnight"));

        // Closing the window doesn't stop the take.
        w.close();
        QVERIFY(rec.isRecording());
        w.show();

        w.stopRecording(false);
        QTRY_VERIFY(!rec.isRecording());
        QTRY_COMPARE(spy.size(), 2);
        QCOMPARE(spy.last().first().toBool(), false);
        QTRY_COMPARE(button->text(), QStringLiteral("Record"));
        QCOMPARE(list->topLevelItemCount(), 3);     // still there to read
    }

    // QUEWI_RENDER_DIR=<folder>: write PNGs of the window with the app's
    // theme, to check the look.
    void renderForLooking()
    {
        const QString out = qEnvironmentVariable("QUEWI_RENDER_DIR");
        if (out.isEmpty()) QSKIP("QUEWI_RENDER_DIR not set");
        QDir().mkpath(out);
        Q_INIT_RESOURCE(resources);
        qApp->setStyleSheet(ui::Theme::load(QStringLiteral("quewi-dark")));
        const auto save = [&](QWidget &w, const char *name) {
            w.show();                    // offscreen: nothing appears on the desktop
            QVERIFY(QTest::qWaitForWindowExposed(&w));
            QTest::qWait(250);           // a few meter ticks
            QVERIFY(w.grab().save(QDir(out).filePath(QLatin1String(name))));
        };

        QTemporaryDir dir;
        RecorderSettings s = base(dir.path());
        s.info.show = QStringLiteral("Into the Woods");
        s.info.venue = QStringLiteral("Main Stage");
        s.info.performance = QStringLiteral("Fri eve");
        s.info.engineer = QStringLiteral("Sam Okafor");

        const auto dress = [&](ui::RecorderWindow &w, const RecorderSettings &with) {
            prepare(w, with);
            w.setMidiPorts({QStringLiteral("IAC Driver Bus 1"), QStringLiteral("DM7 MIDI")});
            w.setConsoleName(QStringLiteral("Yamaha DM7"));
            w.setChannelNames(bandNames());
        };

        {   // Idle, 32 named channels.
            ShowRecorder rec;
            ui::RecorderWindow w(&rec);
            dress(w, s);
            w.resize(1000, 780);
            save(w, "idle-32-channels.png");
            w.resize(1360, 860);
            save(w, "idle-wide.png");
        }
        {   // The drive isn't there.
            ShowRecorder rec;
            ui::RecorderWindow w(&rec);
            RecorderSettings gone = s;
            gone.folder = QStringLiteral("/Volumes/Show SSD/Into the Woods");
            dress(w, gone);
            w.resize(1000, 780);
            save(w, "folder-missing.png");
        }
        {   // Recording, with markers; then stopped.
            ShowRecorder rec;
            ui::RecorderWindow w(&rec);
            RecorderSettings ltc = s;
            ltc.tcSource = record::TimecodeSource::Ltc;
            ltc.tcRate = record::Timecode::Rate::Fps25;
            ltc.ltcChannel = 32;
            dress(w, ltc);
            w.resize(1000, 780);
            w.show();
            QVERIFY(QTest::qWaitForWindowExposed(&w));
            w.startRecording();
            if (!rec.isRecording()) {
                save(w, "recording-would-not-start.png");
            } else {
                // (QUEWI_RECORD_STUB_ELAPSED only moves the stub engine's clock.)
                const auto mark = [&](int at, const char *kind, const QString &name, const QString &who = {}) {
                    qputenv("QUEWI_RECORD_STUB_ELAPSED", QByteArray::number(at));
                    record::Marker m;
                    m.kind = QLatin1String(kind);
                    m.name = name;
                    m.who = who;
                    rec.addMarker(m);
                };
                mark(62, "go", QStringLiteral("Q 1 · House to half"));
                mark(95, "go", QStringLiteral("Q 2 · Prologue: Into the Woods"));
                mark(1214, "go", QStringLiteral("Q 14 · Hello, Little Girl"), QStringLiteral("Sam (lighting)"));
                mark(1502, "manual", QStringLiteral("Mic 4 crackle"));
                mark(2333, "go", QStringLiteral("Q 23 · Giants in the Sky"));
                mark(2410, "dropout", QStringLiteral("Dropout · 96 frames lost"));
                mark(2537, "go", QStringLiteral("Q 24 · Agony"));
                save(w, "recording-markers.png");
                w.resize(720, 600);
                save(w, "recording-narrow.png");
                w.resize(1000, 780);
                w.stopRecording(false);
                QTRY_VERIFY(!rec.isRecording());
                save(w, "stopped-saved.png");
                qunsetenv("QUEWI_RECORD_STUB_ELAPSED");
            }
        }
        {   // Narrow, idle.
            ShowRecorder rec;
            ui::RecorderWindow w(&rec);
            dress(w, s);
            w.resize(720, 600);
            save(w, "idle-narrow.png");
        }
    }
};

QTEST_MAIN(TestRecorderWindow)
#include "test_recorder_window.moc"
