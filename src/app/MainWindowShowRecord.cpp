// The Show Recorder in the app: Tools → Record Show…, the REC chip in the
// status bar, a marker in the recording at every GO / Panic / Fade All, and
// remote control over OSC. The engine is src/record (ShowRecorder), the
// window src/ui/RecorderWindow. See docs/dev/show-recorder.md.
//
// OSC:
//   /quewi/record/start            — record with the saved settings
//   /quewi/record/stop
//   /quewi/record/marker [s name]  — a manual marker
//   /quewi/query/record            → /quewi/reply/record s JSON
//       {state, recording, file, elapsed, timecode, dropouts, markers, why}
#include "MainWindow.h"

#include "GoEngine.h"
#include "core/CueList.h"
#include "core/Workspace.h"
#include "cues/Cue.h"
#include "midi/MidiInputEngine.h"
#include "mix/ConsoleLink.h"
#include "mix/MixShow.h"
#include "osc/OscEngine.h"
#include "record/CaptureSource.h"
#include "record/ShowRecorder.h"
#include "ui/MixView.h"
#include "ui/RecorderWindow.h"

#include <QAction>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QMessageBox>
#include <QStatusBar>
#include <QTimer>
#include <QToolButton>

#include <algorithm>
#include <cmath>

using namespace quewi;

namespace {
QString clockText(double s)
{
    const qint64 t = qint64(s);
    return QStringLiteral("%1:%2:%3").arg(t / 3600).arg((t / 60) % 60, 2, 10, QChar('0'))
                                     .arg(t % 60, 2, 10, QChar('0'));
}
QString numberText(double n)
{
    QString s = QString::number(n, 'f', 3);
    while (s.contains(QChar('.')) && (s.endsWith(QChar('0')) || s.endsWith(QChar('.')))) s.chop(1);
    return s;
}
} // namespace

void MainWindow::setupShowRecorder(QMenu *toolsMenu)
{
    // End-to-end tests (tests/e2e/show_recorder.py): with QUEWI_TEST_HOOKS and
    // QUEWI_RECORD_FAKE=<channels>, a made-up "Test Console" input feeding a
    // quiet tone per channel, and settings in QUEWI_RECORD_SETTINGS (an ini),
    // so no audio hardware or the real preferences are involved.
    if (qEnvironmentVariableIsSet("QUEWI_TEST_HOOKS") && qEnvironmentVariableIsSet("QUEWI_RECORD_FAKE")) {
        const int chans = std::clamp(qEnvironmentVariableIntValue("QUEWI_RECORD_FAKE"), 1, 128);
        auto &h = record::testing::hooks();
        record::InputDevice dev;
        dev.id = "test-console";
        dev.name = QStringLiteral("Test Console");
        dev.maxChannels = chans;
        dev.sampleRates = { 48000 };
        dev.isDefault = true;
        h.useDevices = true;
        h.devices = { dev };
        h.settingsFile = qEnvironmentVariable("QUEWI_RECORD_SETTINGS");
        h.sourceFactory = [chans] {
            return std::make_unique<record::FakeCaptureSource>(
                chans, [](float *out, qint64 start, qint64 frames, int channels) {
                    for (qint64 f = 0; f < frames; ++f)
                        for (int c = 0; c < channels; ++c)
                            out[f * channels + c] = 0.05f * float(std::sin(double(start + f) * 0.02 * (c + 1)));
                });
        };
    }

    m_showRecorder = std::make_unique<record::ShowRecorder>(this);
    auto *rec = m_showRecorder.get();

    // [s folder] — e2e only: saved settings that record every channel of the
    // test console into that folder, with some metadata to check for.
    if (m_oscEngine && qEnvironmentVariableIsSet("QUEWI_TEST_HOOKS") && qEnvironmentVariableIsSet("QUEWI_RECORD_FAKE"))
        m_oscEngine->subscribe(QStringLiteral("/quewi/test/recordSetup"), [this](const osc::Message &m) {
            if (m.args.empty() || !std::holds_alternative<QString>(m.args[0].value)) return;
            const QString folder = std::get<QString>(m.args[0].value);
            QMetaObject::invokeMethod(this, [folder] {
                record::RecorderSettings s;
                s.deviceId = "test-console";
                s.sampleRate = 48000;
                s.folder = folder;
                s.info.show = QStringLiteral("E2E Show");
                s.info.venue = QStringLiteral("Test Stage");
                s.info.performance = QStringLiteral("Perf 1");
                s.info.engineer = QStringLiteral("Tester");
                s.channelNames = { QStringLiteral("Lead Vox"), QStringLiteral("Kick") };
                record::ShowRecorder::saveSettings(s);
            }, Qt::QueuedConnection);
        });

    if (toolsMenu) {
        auto *act = toolsMenu->addAction(tr("&Record Show…"), this, &MainWindow::showRecorderWindow);
        act->setObjectName(QStringLiteral("actRecordShow"));
    }

    // ● REC 1:02:33 in the status bar while recording; click → the window.
    m_recChip = new QToolButton(this);
    m_recChip->setObjectName(QStringLiteral("recChip"));
    m_recChip->setAutoRaise(true);
    m_recChip->setToolTip(tr("Recording the show — click for the recorder"));
    m_recChip->setStyleSheet(QStringLiteral("QToolButton#recChip { color: #FF5A5A; font-weight: 700; }"));
    m_recChip->hide();
    statusBar()->addPermanentWidget(m_recChip);
    connect(m_recChip, &QToolButton::clicked, this, &MainWindow::showRecorderWindow);
    m_recChipTimer = new QTimer(this);
    m_recChipTimer->setInterval(500);
    connect(m_recChipTimer, &QTimer::timeout, this, &MainWindow::refreshRecChip);
    connect(rec, &record::ShowRecorder::stateChanged, this, [this](record::ShowRecorder::State) {
        refreshRecChip();
        if (m_showRecorder->isRecording()) m_recChipTimer->start();
        else m_recChipTimer->stop();
    });
    connect(rec, &record::ShowRecorder::stopped, this, [this](const QString &path, const QString &reason) {
        statusBar()->showMessage(reason.isEmpty() ? tr("Recording saved: %1").arg(path)
                                                  : tr("Recording stopped (%1): %2").arg(reason, path), 8000);
    });
    connect(rec, &record::ShowRecorder::diskLow, this, [this](double secondsLeft) {
        statusBar()->showMessage(tr("Recording drive is nearly full — about %1 min left")
                                     .arg(int(secondsLeft / 60)), 15000);
    });

    // Markers: every GO that runs a cue, Panic, Fade All.
    connect(m_goEngine.get(), &GoEngine::cueFired, this, &MainWindow::recordMarkerForCue);
    if (m_actPanic)
        connect(m_actPanic, &QAction::triggered, this, [this] {
            if (m_showRecorder && m_showRecorder->isRecording())
                m_showRecorder->addMarker(QStringLiteral("panic"), tr("PANIC"));
        });
    if (m_actFadeAll)
        connect(m_actFadeAll, &QAction::triggered, this, [this] {
            if (m_showRecorder && m_showRecorder->isRecording())
                m_showRecorder->addMarker(QStringLiteral("fadeAll"), tr("Fade All"));
        });

    // Remote control.
    if (m_oscEngine) {
        auto onGui = [this](auto fn) { QMetaObject::invokeMethod(this, fn, Qt::QueuedConnection); };
        m_oscEngine->subscribe(QStringLiteral("/quewi/record/start"), [this, onGui](const osc::Message &) {
            onGui([this] {
                if (m_showRecorder->isRecording()) return;
                const auto s = record::ShowRecorder::loadSettings();
                if (!m_showRecorder->start(s))
                    statusBar()->showMessage(tr("Couldn't start recording: %1").arg(m_showRecorder->lastError()), 8000);
            });
        });
        m_oscEngine->subscribe(QStringLiteral("/quewi/record/stop"), [this, onGui](const osc::Message &) {
            onGui([this] { if (m_showRecorder->isRecording()) m_showRecorder->stop(); });
        });
        m_oscEngine->subscribe(QStringLiteral("/quewi/record/marker"), [this, onGui](const osc::Message &m) {
            QString name;
            if (!m.args.empty() && std::holds_alternative<QString>(m.args[0].value))
                name = std::get<QString>(m.args[0].value);
            onGui([this, name] {
                if (m_showRecorder->isRecording())
                    m_showRecorder->addMarker(QStringLiteral("manual"), name.isEmpty() ? tr("Marker") : name);
            });
        });
        m_oscEngine->subscribe(QStringLiteral("/quewi/query/record"), [this](const osc::Message &) {
            osc::Destination to;
            to.host = m_oscEngine->lastSenderHost();
            to.port = m_oscEngine->lastSenderPort();
            to.transport = osc::Destination::Udp;
            QMetaObject::invokeMethod(this, [this, to] {
                auto *r = m_showRecorder.get();
                const auto s = record::ShowRecorder::loadSettings();
                const QJsonObject o{
                    { QStringLiteral("state"), int(r->state()) },
                    { QStringLiteral("recording"), r->isRecording() },
                    { QStringLiteral("file"), r->filePath() },
                    { QStringLiteral("elapsed"), r->elapsedSeconds() },
                    { QStringLiteral("timecode"), r->currentTimecode() },
                    { QStringLiteral("dropouts"), r->dropouts() },
                    { QStringLiteral("markers"), int(r->markers().size()) },
                    { QStringLiteral("error"), r->lastError() },
                    { QStringLiteral("why"), r->whyNot(s) } };
                osc::Message reply;
                reply.address = QStringLiteral("/quewi/reply/record");
                reply.args = { osc::Argument::s(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact))) };
                m_oscEngine->sendReply(to, reply);
            }, Qt::QueuedConnection);
        });
    }

    // A take a crash or a pulled cable left unfinished is made playable at once.
    const auto saved = record::ShowRecorder::loadSettings();
    if (!saved.folder.isEmpty()) {
        const QStringList fixed = record::ShowRecorder::recoverUnfinished(saved.folder);
        if (!fixed.isEmpty())
            QTimer::singleShot(1500, this, [this, fixed] {
                statusBar()->showMessage(tr("Recovered %n unfinished recording(s) — e.g. %1", nullptr,
                                            int(fixed.size())).arg(fixed.first()), 15000);
            });
    }
}

void MainWindow::showRecorderWindow()
{
    if (!m_showRecorder) return;
    if (!m_recorderWindow) {
        m_recorderWindow = new ui::RecorderWindow(m_showRecorder.get(), this);
        m_recorderWindow->setAttribute(Qt::WA_DeleteOnClose);
        // Prefill: the Mix show's channel names (strip n → name), the MIDI ports.
        if (m_workspace && m_workspace->mixShow()) {
            QStringList names;
            for (const auto &ch : m_workspace->mixShow()->channels()) {
                if (ch.strip < 1 || ch.strip > 256) continue;
                while (names.size() < ch.strip) names << QString();
                names[ch.strip - 1] = ch.name;
            }
            if (!names.isEmpty()) m_recorderWindow->setChannelNames(names);
        }
        if (m_midiInput) m_recorderWindow->setMidiPorts(m_midiInput->inputPortNames());

        // Names from the desk: quewi Mix's console, when one is connected.
        // The window asks (on connect, or its button); we pass the question
        // to the link and the answers back. It follows connect/disconnect.
        connect(m_recorderWindow, &ui::RecorderWindow::namesFromDeskRequested, this,
                [this](int first, int count) {
                    auto *link = m_mixView ? m_mixView->activeLink() : nullptr;
                    if (link && link->state() == mix::ConsoleLink::State::Connected)
                        link->requestChannelNames(first, first + count - 1);
                });
        if (m_mixView)
            connect(m_mixView, &ui::MixView::mixStateChanged, m_recorderWindow,
                    [this] { syncRecorderDesk(); });
        m_recorderDeskLink = nullptr;
        syncRecorderDesk();
    }
    m_recorderWindow->show();
    m_recorderWindow->raise();
    m_recorderWindow->activateWindow();
}

void MainWindow::syncRecorderDesk()
{
    if (!m_recorderWindow) return;
    mix::ConsoleLink *link = m_mixView ? m_mixView->activeLink() : nullptr;
    const bool up = link && link->state() == mix::ConsoleLink::State::Connected
                 && link->capabilities().channelNames;

    if (link != m_recorderDeskLink.data()) {
        QObject::disconnect(m_recorderDeskNames);
        m_recorderDeskLink = link;
        if (link)
            m_recorderDeskNames = connect(link, &mix::ConsoleLink::channelNameReceived,
                                          m_recorderWindow.data(), &ui::RecorderWindow::applyDeskChannelName);
    }
    if (!up) {
        m_recorderWindow->setDeskAvailable(false);
        return;
    }
    const QString model = link->capabilities().model;
    // Going available makes the window ask for every row's name (blanks only).
    m_recorderWindow->setDeskAvailable(true, model.isEmpty() ? link->protocolName() : model);
}

void MainWindow::recordMarkerForCue(cues::Cue *cue)
{
    if (!cue || !m_showRecorder || !m_showRecorder->isRecording()) return;
    record::Marker m;
    m.kind = QStringLiteral("go");
    m.cueNumber = numberText(cue->number());
    m.cueName = cue->name().isEmpty() ? cue->typeName() : cue->name();
    if (m_workspace)
        for (const auto &list : m_workspace->cueLists())
            for (int r = 0; r < list->cueCount(); ++r)
                if (list->cueAt(r) == cue) { m.cueList = list->name(); break; }
    m.name = QStringLiteral("Q %1 · %2").arg(m.cueNumber, m.cueName);
    m_showRecorder->addMarker(m);
}

void MainWindow::refreshRecChip()
{
    if (!m_recChip || !m_showRecorder) return;
    const bool on = m_showRecorder->isRecording();
    m_recChip->setVisible(on);
    if (on) {
        QString t = QStringLiteral("● REC %1").arg(clockText(m_showRecorder->elapsedSeconds()));
        if (m_showRecorder->dropouts() > 0) t += tr("  ⚠ %1 dropouts").arg(m_showRecorder->dropouts());
        m_recChip->setText(t);
    }
}

// Closing quewi while recording: ask, then stop cleanly so the file is whole.
bool MainWindow::confirmStopRecordingOnClose()
{
    if (!m_showRecorder || !m_showRecorder->isRecording()) return true;
    const auto answer = QMessageBox::question(
        this, tr("Still recording"),
        tr("quewi is recording the show. Stop the recording and quit?"),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (answer != QMessageBox::Yes) return false;
    m_showRecorder->stop();
    return true;
}
