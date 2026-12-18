// Show Recorder phase 2 in the app (docs/dev/show-recorder.md, "Phase 2"): opening a
// recording (File → Open Recording…, Tools → Recordings…, dropping or double-clicking a
// .quewirec), the Recording window, the hand-off to the audio editor for a stem, and
// "Make a cue from the selection".
//
// Each open take gets its own window, which owns its record::RecordingSession. The take
// itself (the WAV) is never changed; the mix is saved in its .quewirec.
//
// Test hooks (QUEWI_TEST_HOOKS, tests/e2e/recordings.py):
//   /quewi/test/openRecording s path          open a take (no file dialog)
//   /quewi/test/recordingExport s folder      export every stem of the newest window
//   /quewi/test/recordingMakeCue s path f f   mix seconds [from, to) to path, add a cue
//   /quewi/query/recordings                   → /quewi/reply/recordings s JSON
//       {windows:[{wav, stems:[names], frames, rate, markers, exporting, lastExport:
//         {ok, message, files}}]}

#include "MainWindow.h"

#include "core/CueList.h"
#include "core/Workspace.h"
#include "osc/OscEngine.h"
#include "record/RecordingSession.h"
#include "record/ShowRecorder.h"
#include "ui/AudioEditorWindow.h"
#include "ui/RecordingWindow.h"

#include <QAction>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QSettings>
#include <QStatusBar>
#include <QUrl>

using namespace quewi;

namespace {

// What the e2e query reports about the last export / make-cue of a window.
const char *kLastExport = "quewiLastExport";

QString recordingsStartFolder()
{
    QSettings st;
    QString dir = st.value(QStringLiteral("recordings/lastFolder")).toString();
    if (dir.isEmpty() || !QDir(dir).exists()) dir = record::ShowRecorder::loadSettings().folder;
    if (dir.isEmpty() || !QDir(dir).exists()) dir = QDir::homePath();
    return dir;
}

} // namespace

void MainWindow::setupRecordings(QMenu *fileMenu, QMenu *toolsMenu)
{
    auto pick = [this] {
        const QString path = QFileDialog::getOpenFileName(
            this, tr("Open Recording"), recordingsStartFolder(),
            tr("Recordings (*.quewirec *.wav);;quewi recordings (*.quewirec);;WAV files (*.wav)"));
        if (!path.isEmpty()) openRecording(path);
    };
    if (fileMenu) {
        // Under the other "open" items: after Import QLab workspace…
        auto *act = new QAction(tr("Open Recor&ding…"), fileMenu);
        connect(act, &QAction::triggered, this, pick);
        act->setObjectName(QStringLiteral("actOpenRecording"));
        act->setStatusTip(tr("Open a recorded show: hear, mix, edit and export its stems"));
        const auto acts = fileMenu->actions();
        QAction *before = nullptr;
        for (int i = 0; i < acts.size(); ++i)
            if (acts[i]->text().contains(QLatin1String("QLab"))) { before = acts.value(i + 1); break; }
        if (before) fileMenu->insertAction(before, act);
        else fileMenu->addAction(act);
    }
    if (toolsMenu) {
        auto *act = toolsMenu->addAction(tr("Recordin&gs…"), this, pick);
        act->setObjectName(QStringLiteral("actRecordings"));
    }
    registerRecordingTestHooks();
}

ui::RecordingWindow *MainWindow::openRecording(const QString &path)
{
    // Already open: bring that window forward.
    const QString want = QFileInfo(path).absoluteFilePath();
    for (const auto &w : std::as_const(m_recordingWindows)) {
        if (!w) continue;
        auto *s = w->session();
        if (!s) continue;
        if (QFileInfo(s->wavPath()).absoluteFilePath() == want
            || QFileInfo(s->sidecarPath()).absoluteFilePath() == want) {
            w->showNormal();
            w->raise();
            w->activateWindow();
            return w;
        }
    }

    auto session = std::make_unique<record::RecordingSession>();
    QString error;
    if (!session->open(path, &error)) {
        QMessageBox::warning(this, tr("Open Recording"),
                             tr("%1 couldn't be opened.\n\n%2").arg(QFileInfo(path).fileName(), error));
        return nullptr;
    }
    QSettings().setValue(QStringLiteral("recordings/lastFolder"), QFileInfo(path).absolutePath());

    auto *win = new ui::RecordingWindow(session.get(), nullptr);
    session->setParent(win);                   // the window owns its take
    auto *s = session.release();
    win->setAttribute(Qt::WA_DeleteOnClose);
    win->setWindowTitle(tr("%1 — Recording").arg(QFileInfo(s->wavPath()).completeBaseName()));
    m_recordingWindows.append(win);

    // A stem in quewi's audio editor; its edits go back onto the stem when it closes.
    connect(win, &ui::RecordingWindow::editStemRequested, this,
            [s, win](int stem, std::shared_ptr<audio::AudioEditorModel> model) {
        if (!model) return;
        const QString title = tr("%1 — %2").arg(s->stem(stem).name,
                                                 QFileInfo(s->wavPath()).completeBaseName());
        auto *ed = new ui::AudioEditorWindow(model, title, nullptr);
        ed->setAttribute(Qt::WA_DeleteOnClose);
        QPointer<record::RecordingSession> guard(s);
        connect(ed, &ui::AudioEditorWindow::editingFinished, win,
                [guard, stem](std::shared_ptr<audio::AudioEditorModel> m) {
            if (guard && m) guard->commitStemEdits(stem, *m);
        });
        ed->show();
    });

    // The selection, mixed to a file, as a new audio cue in the show.
    connect(win, &ui::RecordingWindow::makeCueRequested, this, [this, s, win](qint64 from, qint64 to) {
        const QFileInfo take(s->wavPath());
        const QString suggested = QDir(take.absolutePath()).filePath(
            tr("%1 at %2.wav").arg(take.completeBaseName(), s->timecodeAt(from).replace(QLatin1Char(':'), QLatin1Char('.'))));
        const QString path = QFileDialog::getSaveFileName(win, tr("Make a Cue from the Selection"),
                                                          suggested, tr("WAV files (*.wav)"));
        if (path.isEmpty()) return;
        makeCueFromRecording(s, from, to, path);
    });

    connect(s, &record::RecordingSession::exportFinished, win,
            [win](bool ok, const QString &message, const QStringList &files) {
        win->setProperty(kLastExport, QJsonObject{ { QStringLiteral("ok"), ok },
                                                  { QStringLiteral("message"), message },
                                                  { QStringLiteral("files"), QJsonArray::fromStringList(files) } }
                                      .toVariantMap());
    });

    win->show();
    statusBar()->showMessage(tr("Opened %1 (%2 stems)").arg(QFileInfo(s->wavPath()).fileName()).arg(s->stemCount()), 4000);
    return win;
}

void MainWindow::makeCueFromRecording(record::RecordingSession *s, qint64 from, qint64 to, const QString &path)
{
    QPointer<MainWindow> self(this);
    auto conn = std::make_shared<QMetaObject::Connection>();
    *conn = connect(s, &record::RecordingSession::exportFinished, this,
                    [self, conn, path](bool ok, const QString &message, const QStringList &files) {
        QObject::disconnect(*conn);
        if (!self) return;
        if (!ok) {
            self->statusBar()->showMessage(message, 6000);
            return;
        }
        const QString made = files.isEmpty() ? path : files.first();
        const int n = self->insertCuesFromUrls({ QUrl::fromLocalFile(made) });
        self->statusBar()->showMessage(n > 0 ? tr("Added a cue for %1").arg(QFileInfo(made).fileName())
                                             : tr("Saved %1, but no cue could be made from it").arg(QFileInfo(made).fileName()),
                                       5000);
    });
    s->startMakeCueFile(from, to, path);
}

void MainWindow::registerRecordingTestHooks()
{
    if (!m_oscEngine || !qEnvironmentVariableIsSet("QUEWI_TEST_HOOKS")) return;
    auto str = [](const osc::Message &m, size_t i) {
        return (m.args.size() > i && std::holds_alternative<QString>(m.args[i].value))
                   ? std::get<QString>(m.args[i].value) : QString();
    };
    auto num = [](const osc::Message &m, size_t i) {
        if (m.args.size() <= i) return 0.0;
        if (std::holds_alternative<float>(m.args[i].value)) return double(std::get<float>(m.args[i].value));
        if (std::holds_alternative<qint32>(m.args[i].value)) return double(std::get<qint32>(m.args[i].value));
        return 0.0;
    };
    auto newest = [this]() -> ui::RecordingWindow * {
        for (auto it = m_recordingWindows.crbegin(); it != m_recordingWindows.crend(); ++it)
            if (*it) return *it;
        return nullptr;
    };

    m_oscEngine->subscribe(QStringLiteral("/quewi/test/openRecording"), [this, str](const osc::Message &m) {
        const QString path = str(m, 0);
        QMetaObject::invokeMethod(this, [this, path] { if (!path.isEmpty()) openRecording(path); },
                                  Qt::QueuedConnection);
    });
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/recordingExport"), [this, str, newest](const osc::Message &m) {
        const QString folder = str(m, 0);
        QMetaObject::invokeMethod(this, [newest, folder] {
            auto *w = newest();
            if (!w || !w->session()) return;
            QDir().mkpath(folder);
            record::ExportRequest r;
            r.kind = record::ExportRequest::Kind::Stems;
            r.folder = folder;
            w->session()->startExport(r);
        }, Qt::QueuedConnection);
    });
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/recordingMakeCue"),
                           [this, str, num, newest](const osc::Message &m) {
        const QString path = str(m, 0);
        const double from = num(m, 1), to = num(m, 2);
        QMetaObject::invokeMethod(this, [this, newest, path, from, to] {
            auto *w = newest();
            if (!w || !w->session()) return;
            auto *s = w->session();
            makeCueFromRecording(s, qint64(from * s->sampleRate()), qint64(to * s->sampleRate()), path);
        }, Qt::QueuedConnection);
    });
    m_oscEngine->subscribe(QStringLiteral("/quewi/query/recordings"), [this](const osc::Message &) {
        osc::Destination to;
        to.host = m_oscEngine->lastSenderHost();
        to.port = m_oscEngine->lastSenderPort();
        to.transport = osc::Destination::Udp;
        QMetaObject::invokeMethod(this, [this, to] {
            QJsonArray wins;
            for (const auto &w : std::as_const(m_recordingWindows)) {
                if (!w || !w->session()) continue;
                auto *s = w->session();
                QJsonArray names;
                for (int i = 0; i < s->stemCount(); ++i) names.append(s->stem(i).name);
                wins.append(QJsonObject{
                    { QStringLiteral("wav"), s->wavPath() },
                    { QStringLiteral("stems"), names },
                    { QStringLiteral("frames"), double(s->frames()) },
                    { QStringLiteral("rate"), s->sampleRate() },
                    { QStringLiteral("markers"), int(s->meta().markers.size()) },
                    { QStringLiteral("exporting"), s->isExporting() },
                    { QStringLiteral("lastExport"), QJsonObject::fromVariantMap(w->property(kLastExport).toMap()) } });
            }
            osc::Message reply;
            reply.address = QStringLiteral("/quewi/reply/recordings");
            reply.args = { osc::Argument::s(QString::fromUtf8(
                QJsonDocument(QJsonObject{ { QStringLiteral("windows"), wins } }).toJson(QJsonDocument::Compact))) };
            m_oscEngine->sendReply(to, reply);
        }, Qt::QueuedConnection);
    });
}
