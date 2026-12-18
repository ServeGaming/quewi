#include "record/FmtRepair.h"

#include "audio/WavReader.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QFile>

#ifdef Q_OS_WIN
#  include <io.h>
#else
#  include <unistd.h>
#endif

namespace quewi::record {

namespace {

constexpr int kOldPayload = 42;            // 1.4.0's fmt payload size
constexpr int kGuidAt = 24;                // the sub-format GUID within it
constexpr int kRewrite = kOldPayload - kGuidAt;   // 18 bytes rewritten

quint16 le16(const char *p) { return quint16(quint8(p[0]) | (quint16(quint8(p[1])) << 8)); }
quint32 le32(const char *p) { return quint32(le16(p)) | (quint32(le16(p + 2)) << 16); }

QString tr(const char *s) { return QCoreApplication::translate("FmtRepair", s); }

// The exact 50 bytes (chunk header + payload) 1.4.0's BwfWriter::open wrote.
bool isQuewi140Fmt(const QByteArray &c)
{
    if (c.size() != 8 + kOldPayload) return false;
    if (c.left(4) != "fmt " || le32(c.constData() + 4) != quint32(kOldPayload)) return false;
    const char *p = c.constData() + 8;
    const int ch = le16(p + 2);
    const quint32 sr = le32(p + 4);
    const int align = le16(p + 12);
    const int bits = le16(p + 14);
    if (le16(p) != 0xFFFE || ch <= 0 || sr == 0) return false;
    if (bits != 24 && bits != 32) return false;          // 24-bit PCM or 32-bit float
    if (align != ch * bits / 8 || le32(p + 8) != sr * quint32(align)) return false;
    if (le16(p + 16) != 22 || le16(p + 18) != bits || le32(p + 20) != 0) return false;
    const quint32 sub = bits == 24 ? 1u : 3u;
    if (le32(p + kGuidAt) != sub) return false;
    return QByteArray(p + kGuidAt + 4, 14) == QByteArray::fromHex("000000001000800000aa00389b71");
}

bool syncToDisk(QFile &f)
{
    if (!f.flush()) return false;
    const int fd = f.handle();
    if (fd < 0) return true;                   // flushed; nothing more we can ask for
#ifdef Q_OS_WIN
    return _commit(fd) == 0;
#else
    return ::fsync(fd) == 0;
#endif
}

} // namespace

FmtRepair repairFmtChunk(const QString &path, bool dryRun, QString *error)
{
    auto failed = [&](const QString &e) {
        if (error) *error = e;
        return FmtRepair::Failed;
    };

    const audio::wav::Layout l = audio::wav::probe(path);
    if (l.probe == audio::wav::Probe::NotWav || l.fmtChunkOffset < 0) return FmtRepair::NotNeeded;

    QByteArray before;
    {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly) || !f.seek(l.fmtChunkOffset))
            return FmtRepair::NotNeeded;
        before = f.read(8 + kOldPayload);
    }
    if (!isQuewi140Fmt(before)) return FmtRepair::NotNeeded;
    if (dryRun) return FmtRepair::Repaired;

    // Data1 (the codec: 1 PCM / 3 float) as it was, then the standard tail,
    // then the two spare bytes zeroed.
    QByteArray fresh = before.mid(8 + kGuidAt, 4);
    fresh += audio::wav::standardGuidTail();
    fresh += QByteArray(2, '\0');
    Q_ASSERT(fresh.size() == kRewrite);
    const qint64 at = l.fmtChunkOffset + 8 + kGuidAt;

    {
        QFile f(path);
        if (!f.open(QIODevice::ReadWrite))     // no Truncate: the file stays as it is
            return failed(tr("Couldn't open the recording to repair it (%1).").arg(f.errorString()));
        // Look again with the file open for writing, in case it changed.
        if (!f.seek(l.fmtChunkOffset) || !isQuewi140Fmt(f.read(8 + kOldPayload)))
            return FmtRepair::NotNeeded;
        if (!f.seek(at) || f.write(fresh) != fresh.size() || !syncToDisk(f))
            return failed(tr("Couldn't write the repaired header (%1).").arg(f.errorString()));
    }

    // Verify: everything before the GUID unchanged, the new bytes in place,
    // and the file now reads as the standard format.
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || !f.seek(l.fmtChunkOffset))
        return failed(tr("Couldn't read the recording back after repairing it."));
    const QByteArray after = f.read(8 + kOldPayload);
    f.close();
    if (after.left(8 + kGuidAt) != before.left(8 + kGuidAt) || after.mid(8 + kGuidAt) != fresh)
        return failed(tr("The repaired header didn't read back correctly."));
    const audio::wav::Layout v = audio::wav::probe(path);
    if (v.probe != audio::wav::Probe::Native || !v.standardGuid || v.dataOffset != l.dataOffset
        || v.dataBytes != l.dataBytes)
        return failed(tr("The repaired recording didn't read back correctly."));
    return FmtRepair::Repaired;
}

} // namespace quewi::record
