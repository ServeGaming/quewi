#pragma once

// Repair for Show Recorder takes written by quewi 1.4.0.
//
// 1.4.0's BwfWriter wrote the WAVE_FORMAT_EXTENSIBLE sub-format GUID with two
// zero bytes too many: a 42-byte fmt payload (50 bytes with its header) whose
// GUID reads {0000000X-0000-0000-1000-800000AA0038} followed by "9B 71".
// FFmpeg doesn't recognise it (and Qt's FFmpeg plugin crashed on it); quewi's
// own readers cope. Fixed for new takes in 8949e6e.
//
// The repair rewrites just the 18 bytes from the GUID to the end of that fmt
// payload — the standard KSDATAFORMAT_SUBTYPE_PCM / _IEEE_FLOAT GUID, then two
// zero bytes — in place. The chunk keeps its 42-byte size (cbSize stays 22;
// readers skip bytes past the structure), so nothing moves and the audio is
// never touched. (A JUNK chunk can't fill the 2 spare bytes: its header alone
// is 8.)
//
// Never run automatically: opening a recording never modifies the WAV.

#include <QString>

namespace quewi::record {

enum class FmtRepair {
    NotNeeded,   // not the 1.4.0 layout (or already repaired, or not a WAV)
    Repaired,    // fixed — or, for a dry run, would be fixed (nothing written)
    Failed,      // it needed fixing but couldn't be: see *error
};

FmtRepair repairFmtChunk(const QString &path, bool dryRun, QString *error = nullptr);

inline bool fmtNeedsRepair(const QString &path)
{
    return repairFmtChunk(path, /*dryRun*/ true) == FmtRepair::Repaired;
}

} // namespace quewi::record
