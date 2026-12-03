// File → Import QLab workspace…: a .qlab5 becomes a new quewi show
// (show/QLabImport). What couldn't come across is listed, not dropped.
#include "MainWindow.h"

#include "core/Workspace.h"
#include "show/QLabImport.h"
#include "ui/Notifications.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QSettings>
#include <QStatusBar>

using namespace quewi;

void MainWindow::importQLabWorkspace()
{
    if (collabGuestRefusesSwap()) return;
    if (!maybeSaveChanges()) return;

    QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Import QLab workspace"),
        s.value(QStringLiteral("qlab/lastDir")).toString(),
        tr("QLab workspaces (*.qlab5 *.qlab4);;All files (*)"));
    if (path.isEmpty()) return;
    s.setValue(QStringLiteral("qlab/lastDir"), QFileInfo(path).absolutePath());

    QString summary, error;
    if (!importQLabFrom(path, &summary, &error)) {
        QMessageBox::warning(this, tr("Import QLab workspace"), error);
        return;
    }
    QMessageBox::information(this, tr("Import QLab workspace"), summary);
}

bool MainWindow::importQLabFrom(const QString &path, QString *summary, QString *errorOut)
{
    show::QLabImport result;
    QString error;
    if (!show::importQLab(path, &result, &error) || !result.workspace) {
        if (errorOut) *errorOut = error.isEmpty() ? tr("That workspace couldn't be read.") : error;
        return false;
    }

    installWorkspace(std::move(result.workspace));
    // A new, unsaved show: Save asks where (the QLab file stays as it was).
    m_currentPath.clear();
    updateTitle();
    onSelectionChanged();
    prewarmAudioCues();
    wireOscNotifications();
    collabWorkspaceSwapped();
    // Not saved anywhere yet: closing or opening another show must ask.
    m_workspace->markModified();

    QStringList lines;
    lines << tr("Imported %n cue(s) from %1.", nullptr, result.cues).arg(QFileInfo(path).fileName());
    if (result.filesFound + result.filesMissing > 0) {
        if (result.filesMissing == 0)
            lines << tr("All %n audio/video file(s) were found.", nullptr, result.filesFound);
        else
            lines << tr("%1 of %2 files were found. For the rest, use Tools → Relink missing files… "
                        "and point it at the folder they're in.")
                         .arg(result.filesFound).arg(result.filesFound + result.filesMissing);
    }
    if (!result.unsupported.isEmpty()) {
        QStringList kinds;
        for (auto it = result.unsupported.cbegin(); it != result.unsupported.cend(); ++it)
            kinds << QStringLiteral("%1 × %2").arg(it.value()).arg(it.key());
        lines << tr("Came in as memo cues (quewi doesn't have these): %1.").arg(kinds.join(QStringLiteral(", ")));
    }
    for (const QString &n : result.notes) lines << n;
    lines << tr("This is a new show: save it to keep it.");

    for (const QString &n : result.notes)
        ui::Notifications::instance().post(ui::Notifications::Level::Info, tr("QLab import"), n);
    if (summary) *summary = lines.join(QStringLiteral("\n\n"));
    statusBar()->showMessage(tr("Imported %1 from QLab").arg(QFileInfo(path).fileName()), 5000);
    return true;
}
