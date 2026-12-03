#pragma once

// Reading a QLab workspace (.qlab5; a .qlab4 with the same layout also works)
// into a new quewi workspace.
//
// A QLab workspace is an Apple binary property list written by
// NSKeyedArchiver. Its root dictionary holds the workspace name and "cueLists",
// which is itself (as NSData) a second NSKeyedArchiver archive: a container
// GroupCue whose children are the cue lists, each a GroupCue whose children are
// the cues (groups nest further).
//
// What comes across: cue lists (names and order), every cue's number / name /
// notes / armed / pre-wait / post-wait / continue mode / colour, and per type:
// audio (file, trims, master level, loop), fade, wait, memo, group (as quewi's
// flat group + child rows), start / stop / pause / load / reset / goto / devamp
// (with their targets), OSC network cues, MIDI and MSC, video, image and text.
// Cue ids are kept (QLab's uniqueID), so targets map directly.
// What doesn't: light, script, mic, camera, timecode, MIDI file, arm, disarm and
// target cues become memos that say what they were; audio routing and effects,
// slices, rate, video geometry and QLab's hot keys / triggers are left behind.
// Each loss is counted in QLabImport::notes.

#include <QMap>
#include <QString>
#include <QStringList>
#include <memory>

namespace quewi::core { class Workspace; }

namespace quewi::show {

struct QLabImport {
    std::unique_ptr<core::Workspace> workspace;   // new, clean, empty undo stack
    int cues = 0;                                 // quewi cues created (group children included)
    int filesFound = 0;                           // file cues whose file exists here
    int filesMissing = 0;                         // file cues whose file wasn't found (Tools > Relink)
    QMap<QString, int> unsupported;               // QLab class -> count imported as a memo
    QStringList notes;                            // human-readable summary of what changed or was lost
    QString qlabVersion;                          // e.g. "5.6.5"
};

// Reads `path`. On failure returns false and says why in plain words
// ("That isn't a QLab workspace file.", ...). `out` is only filled on success.
bool importQLab(const QString &path, QLabImport *out, QString *error);

} // namespace quewi::show
