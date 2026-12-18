#include "record/RecordingSession.h"

// Show Recorder phase 2: open a take, work with its stems, play, edit, export.
// See docs/dev/show-recorder.md ("Phase 2 in detail" and "Phase 2 — the engine").
//
// Threads: every public method and every signal is GUI-thread. Work that
// touches lots of audio (the peak cache, rendering a stem's edits, extracting a
// stem for the editor, exports) runs on the session's own QThreadPool; results
// come back to the GUI thread as queued calls, dropped if the take was closed
// meanwhile (`gen`). Playback: a reader thread streams the WAV into a block
// ring; the audio device's thread (or a test's pull) mixes it with the live
// gains (atomics) — nothing on that path locks or allocates.

#include "audio/AudioEditorModel.h"
#include "audio/AudioEditorRenderer.h"
#include "audio/AudioFile.h"
#include "record/BwfFile.h"
#include "record/CaptureSource.h"
#include "record/FmtRepair.h"
#include "record/ShowRecorder.h"
#include "record/Timecode.h"

#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QMediaDevices>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <QUndoCommand>
#include <QUndoStack>
#include <QUuid>
#include <QXmlStreamReader>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <thread>

namespace quewi::record {

namespace {

// ═════════════════════════════════════════════════════════════════════════
// The WAV: any RIFF/RF64 WAVE with 16/24/32-bit PCM or 32/64-bit float.
// ═════════════════════════════════════════════════════════════════════════

struct WavLayout {
    QString path;
    qint64  dataOffset = -1;
    qint64  frames = 0;
    int     channels = 0;
    int     sampleRate = 0;
    int     bits = 0;
    bool    isFloat = false;
    int bytesPerSample() const { return bits / 8; }
    int blockAlign() const { return channels * bytesPerSample(); }
};

quint16 le16(const char *p) { return quint16(quint8(p[0]) | (quint16(quint8(p[1])) << 8)); }
quint32 le32(const char *p) { return quint32(le16(p)) | (quint32(le16(p + 2)) << 16); }

bool probeWav(const QString &path, BwfInfo *info, WavLayout *l, QString *err)
{
    *info = BwfReader::read(path);
    const QString name = QFileInfo(path).fileName();
    if (info->dataOffset < 0 || info->format.channels <= 0 || info->format.sampleRate <= 0) {
        if (err)
            *err = QObject::tr("“%1” isn't a WAV file quewi can read (%2).")
                       .arg(name, info->error.isEmpty() ? QObject::tr("there's no audio in it") : info->error);
        return false;
    }
    // The bit depth (BwfReader only reads quewi's own 24-bit / float takes).
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (err) *err = QObject::tr("Couldn't open “%1”.").arg(name);
        return false;
    }
    int bits = 0;
    const qint64 size = f.size();
    qint64 off = 12;
    while (off + 8 <= size) {
        if (!f.seek(off)) break;
        const QByteArray h = f.read(8);
        if (h.size() < 8) break;
        const quint32 cs = le32(h.constData() + 4);
        if (h.left(4) == "fmt ") {
            const QByteArray p = f.read(qMin<qint64>(cs, 64));
            if (p.size() >= 16) bits = le16(p.constData() + 14);
            break;
        }
        if (h.left(4) == "data") break;
        off += 8 + qint64(cs) + qint64(cs & 1);
    }
    l->isFloat = info->format.isFloat;
    l->bits = bits;
    const bool supported = l->isFloat ? (bits == 32 || bits == 64) : (bits == 16 || bits == 24 || bits == 32);
    if (!supported) {
        if (err)
            *err = QObject::tr("“%1” is %2-bit audio, which quewi can't open (16-, 24- and 32-bit PCM and "
                               "32- or 64-bit float are fine).").arg(name).arg(bits);
        return false;
    }
    l->path = path;
    l->channels = info->format.channels;
    l->sampleRate = info->format.sampleRate;
    l->dataOffset = info->dataOffset;
    const qint64 avail = qMax<qint64>(0, info->fileSize - info->dataOffset);
    const qint64 bytes = qMin(info->dataBytes, avail);   // a cut-short file: what's there
    l->frames = l->blockAlign() > 0 ? bytes / l->blockAlign() : 0;
    return true;
}

void toFloat(const char *p, qint64 samples, float *o, int bits, bool isFloat)
{
    if (isFloat && bits == 32) {
        std::memcpy(o, p, size_t(samples) * sizeof(float));
        return;
    }
    if (isFloat) {
        for (qint64 i = 0; i < samples; ++i) {
            double v;
            std::memcpy(&v, p + i * 8, 8);
            o[i] = float(v);
        }
        return;
    }
    switch (bits) {
    case 16:
        for (qint64 i = 0; i < samples; ++i) o[i] = float(qint16(le16(p + i * 2))) / 32768.f;
        break;
    case 24:
        for (qint64 i = 0; i < samples; ++i, p += 3) {
            qint32 v = qint32(quint32(quint8(p[0])) | (quint32(quint8(p[1])) << 8) | (quint32(quint8(p[2])) << 16));
            if (v & 0x800000) v -= 0x1000000;
            o[i] = float(v) / 8388608.f;
        }
        break;
    case 32:
        for (qint64 i = 0; i < samples; ++i) o[i] = float(double(qint32(le32(p + i * 4))) / 2147483648.0);
        break;
    default:
        std::fill(o, o + samples, 0.f);
    }
}

// One open handle on the WAV; thread-confined (each thread makes its own).
class WavReader {
public:
    bool open(const WavLayout &l)
    {
        m_l = l;
        m_f.setFileName(l.path);
        return m_f.open(QIODevice::ReadOnly);
    }
    // Frames [start, start + n) as interleaved floats; outside the take → silence.
    bool read(qint64 start, qint64 n, float *out)
    {
        const int ch = m_l.channels;
        std::fill(out, out + n * ch, 0.f);
        const qint64 a = std::clamp<qint64>(start, 0, m_l.frames);
        const qint64 b = std::clamp<qint64>(start + n, 0, m_l.frames);
        if (b <= a) return true;
        const qint64 bytes = (b - a) * m_l.blockAlign();
        if (qint64(m_buf.size()) < bytes) m_buf.resize(size_t(bytes));
        if (!m_f.seek(m_l.dataOffset + a * m_l.blockAlign())) return false;
        const qint64 got = m_f.read(m_buf.data(), bytes);
        if (got < 0) return false;
        toFloat(m_buf.data(), got / m_l.bytesPerSample(), out + (a - start) * ch, m_l.bits, m_l.isFloat);
        return got == bytes;
    }

private:
    WavLayout m_l;
    QFile m_f;
    std::vector<char> m_buf;
};

// One channel of [from, to) as mono floats.
bool readChannel(const WavLayout &l, int ch, qint64 from, qint64 to, std::vector<float> *out,
                 const std::atomic<bool> *cancel, const std::function<void(double)> &progress)
{
    WavReader r;
    if (!r.open(l)) return false;
    out->assign(size_t(std::max<qint64>(0, to - from)), 0.f);
    constexpr qint64 kChunk = 16384;
    std::vector<float> buf(size_t(kChunk) * size_t(l.channels));
    for (qint64 p = from; p < to; p += kChunk) {
        if (cancel && cancel->load()) return false;
        const qint64 n = std::min(kChunk, to - p);
        if (!r.read(p, n, buf.data())) return false;
        float *o = out->data() + (p - from);
        for (qint64 f = 0; f < n; ++f) o[f] = buf[size_t(f * l.channels + ch)];
        if (progress) progress(double(p + n - from) / double(to - from));
    }
    return true;
}

bool sameFile(const QString &a, const QString &b)
{
    const QFileInfo fa(a), fb(b);
    const QString ca = fa.canonicalFilePath(), cb = fb.canonicalFilePath();
    if (!ca.isEmpty() && !cb.isEmpty()) return ca == cb;
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    return fa.absoluteFilePath().compare(fb.absoluteFilePath(), Qt::CaseInsensitive) == 0;
#else
    return fa.absoluteFilePath() == fb.absoluteFilePath();
#endif
}

// ═════════════════════════════════════════════════════════════════════════
// Caches
// ═════════════════════════════════════════════════════════════════════════

QString cacheRoot()
{
    const QString h = testing::hooks().sessionCacheDir;
    if (!h.isEmpty()) return h;
    QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (base.isEmpty()) base = QDir::tempPath() + QStringLiteral("/quewi");
    return base + QStringLiteral("/recordings");
}

// "<cache>/recordings/<take name> <hash of path+size+time>": a different take
// (or the same name re-recorded) never reuses another's files.
QString takeCacheDir(const QString &wavPath)
{
    const QFileInfo fi(wavPath);
    const QByteArray key = (fi.absoluteFilePath() + QLatin1Char('|') + QString::number(fi.size()) + QLatin1Char('|')
                            + QString::number(fi.lastModified().toMSecsSinceEpoch())).toUtf8();
    const QString hash = QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Md5).toHex().left(12));
    const QString dir = cacheRoot() + QLatin1Char('/') + meta::fileSafe(fi.completeBaseName()).left(48)
                      + QLatin1Char(' ') + hash;
    QDir().mkpath(dir);
    return dir;
}

// ── Peak cache file ───────────────────────────────────────────────────────
//
// Header (little-endian, 120 bytes), then for each level its blocks: per block
// per channel an int16 min and max (×32767). Levels: 256, 4096 and 65536
// samples per block. Valid only for the WAV size + modification time it was
// built from; written to "<file>.tmp" and renamed, so a half-built cache is
// never read.

constexpr int    kPeakLevels = 3;
constexpr qint64 kPeakBlock[kPeakLevels] = { 256, 4096, 65536 };
constexpr quint32 kPeakVersion = 1;
constexpr char   kPeakMagic[8] = { 'Q', 'W', 'P', 'E', 'A', 'K', 'S', '1' };

struct PeakHeader {
    char    magic[8];
    quint32 version;
    quint32 channels;
    qint64  frames;
    qint64  wavSize;
    qint64  wavMtime;
    quint32 levels;
    quint32 reserved;
    qint64  block[kPeakLevels];
    qint64  blocks[kPeakLevels];
    qint64  offset[kPeakLevels];
};
static_assert(sizeof(PeakHeader) == 120, "peak cache header layout");

qint16 q16(float v)
{
    if (!(v == v)) v = 0.f;
    return qint16(std::clamp<long>(std::lround(double(v) * 32767.0), -32768L, 32767L));
}

PeakHeader peakHeaderFor(const WavLayout &l, qint64 wavSize, qint64 mtime)
{
    PeakHeader h{};
    std::memcpy(h.magic, kPeakMagic, 8);
    h.version = kPeakVersion;
    h.channels = quint32(l.channels);
    h.frames = l.frames;
    h.wavSize = wavSize;
    h.wavMtime = mtime;
    h.levels = kPeakLevels;
    qint64 off = qint64(sizeof(PeakHeader));
    for (int k = 0; k < kPeakLevels; ++k) {
        h.block[k] = kPeakBlock[k];
        h.blocks[k] = (l.frames + kPeakBlock[k] - 1) / kPeakBlock[k];
        h.offset[k] = off;
        off += h.blocks[k] * l.channels * 4;
    }
    return h;
}

bool buildPeaks(const WavLayout &l, qint64 wavSize, qint64 mtime, const QString &out,
                const std::atomic<bool> &cancel, std::atomic<double> &progress)
{
    WavReader rd;
    if (!rd.open(l)) return false;
    const int C = l.channels;
    const PeakHeader h = peakHeaderFor(l, wavSize, mtime);
    const QString tmp = out + QStringLiteral(".tmp");
    QFile::remove(tmp);
    QFile f(tmp);
    if (!f.open(QIODevice::WriteOnly)) return false;
    PeakHeader blank = h;
    std::memset(blank.magic, 0, sizeof(blank.magic));
    if (f.write(reinterpret_cast<const char *>(&blank), sizeof(blank)) != qint64(sizeof(blank))) {
        f.close();
        QFile::remove(tmp);
        return false;
    }
    std::vector<qint16> l1(size_t(h.blocks[1] * C * 2)), l2(size_t(h.blocks[2] * C * 2));
    for (size_t i = 0; i < l1.size(); i += 2) { l1[i] = 32767; l1[i + 1] = -32768; }
    for (size_t i = 0; i < l2.size(); i += 2) { l2[i] = 32767; l2[i + 1] = -32768; }

    constexpr qint64 kChunk = 65536;     // a whole number of every level's blocks
    std::vector<float> buf(size_t(kChunk) * size_t(C));
    std::vector<qint16> l0;
    l0.reserve(size_t(kChunk / 256) * size_t(C) * 2);
    bool ok = true;
    for (qint64 pos = 0; pos < l.frames; pos += kChunk) {
        if (cancel.load()) { ok = false; break; }
        const qint64 n = std::min(kChunk, l.frames - pos);
        if (!rd.read(pos, n, buf.data())) { ok = false; break; }
        l0.clear();
        for (qint64 b0 = 0; b0 < n; b0 += 256) {
            const qint64 bn = std::min<qint64>(256, n - b0);
            const qint64 blk = (pos + b0) / 256;
            for (int c = 0; c < C; ++c) {
                float lo = std::numeric_limits<float>::max(), hi = -std::numeric_limits<float>::max();
                const float *p = buf.data() + b0 * C + c;
                for (qint64 i = 0; i < bn; ++i, p += C) {
                    const float v = (*p == *p) ? *p : 0.f;
                    lo = std::min(lo, v);
                    hi = std::max(hi, v);
                }
                const qint16 ql = q16(lo), qh = q16(hi);
                l0.push_back(ql);
                l0.push_back(qh);
                qint16 *e1 = l1.data() + ((blk / 16) * C + c) * 2;
                e1[0] = std::min(e1[0], ql);
                e1[1] = std::max(e1[1], qh);
                qint16 *e2 = l2.data() + ((blk / 256) * C + c) * 2;
                e2[0] = std::min(e2[0], ql);
                e2[1] = std::max(e2[1], qh);
            }
        }
        const qint64 bytes = qint64(l0.size() * sizeof(qint16));
        if (f.write(reinterpret_cast<const char *>(l0.data()), bytes) != bytes) { ok = false; break; }
        progress = double(pos + n) / double(l.frames);
    }
    auto fix = [](std::vector<qint16> &v) {
        for (size_t i = 0; i < v.size(); i += 2)
            if (v[i] > v[i + 1]) v[i] = v[i + 1] = 0;
    };
    if (ok) {
        fix(l1);
        fix(l2);
        ok = f.write(reinterpret_cast<const char *>(l1.data()), qint64(l1.size() * 2)) == qint64(l1.size() * 2)
          && f.write(reinterpret_cast<const char *>(l2.data()), qint64(l2.size() * 2)) == qint64(l2.size() * 2)
          && f.seek(0)
          && f.write(reinterpret_cast<const char *>(&h), sizeof(h)) == qint64(sizeof(h));
    }
    f.close();
    if (!ok || f.error() != QFile::NoError) {
        QFile::remove(tmp);
        return false;
    }
    QFile::remove(out);
    if (!QFile::rename(tmp, out)) {
        QFile::remove(tmp);
        return false;
    }
    return true;
}

class PeakCache {
public:
    bool load(const QString &path, const WavLayout &l, qint64 wavSize, qint64 mtime)
    {
        close();
        auto f = std::make_unique<QFile>(path);
        if (!f->open(QIODevice::ReadOnly)) return false;
        PeakHeader h{};
        if (f->read(reinterpret_cast<char *>(&h), sizeof(h)) != qint64(sizeof(h))) return false;
        const PeakHeader want = peakHeaderFor(l, wavSize, mtime);
        if (std::memcmp(h.magic, kPeakMagic, 8) != 0 || h.version != kPeakVersion || h.channels != want.channels
            || h.frames != want.frames || h.wavSize != wavSize || h.wavMtime != mtime || h.levels != want.levels)
            return false;
        for (int k = 0; k < kPeakLevels; ++k)
            if (h.block[k] != want.block[k] || h.blocks[k] != want.blocks[k] || h.offset[k] != want.offset[k])
                return false;
        const qint64 size = want.offset[kPeakLevels - 1] + want.blocks[kPeakLevels - 1] * l.channels * 4;
        if (f->size() < size) return false;
        uchar *m = f->map(0, size);
        if (!m) return false;
        m_h = h;
        m_map = m;
        m_file = std::move(f);
        m_path = path;
        return true;
    }
    void close()
    {
        if (m_file && m_map) m_file->unmap(m_map);
        m_map = nullptr;
        m_file.reset();
        m_path.clear();
    }
    bool ready() const { return m_map != nullptr; }
    QString path() const { return m_path; }

    // Fold channel `ch` over [a, b) into *mn / *mx, at the coarsest level
    // whose blocks are no longer than `spb` samples.
    bool minMax(int ch, qint64 a, qint64 b, double spb, float *mn, float *mx) const
    {
        if (!m_map || ch < 0 || ch >= int(m_h.channels) || b <= a) return false;
        int L = 0;
        for (int k = kPeakLevels - 1; k >= 0; --k)
            if (double(m_h.block[k]) <= spb) { L = k; break; }
        const qint64 bs = m_h.block[L];
        const qint64 i0 = std::max<qint64>(0, a / bs);
        const qint64 i1 = std::min<qint64>(m_h.blocks[L], (b + bs - 1) / bs);
        if (i0 >= i1) return false;
        const qint16 *p = reinterpret_cast<const qint16 *>(m_map + m_h.offset[L]);
        const int C = int(m_h.channels);
        qint16 lo = 32767, hi = -32768;
        for (qint64 i = i0; i < i1; ++i) {
            const qint16 *e = p + (i * C + ch) * 2;
            lo = std::min(lo, e[0]);
            hi = std::max(hi, e[1]);
        }
        if (lo > hi) return false;
        *mn = std::min(*mn, float(lo) / 32767.f);
        *mx = std::max(*mx, float(hi) / 32767.f);
        return true;
    }

    ~PeakCache() { close(); }

private:
    std::unique_ptr<QFile> m_file;
    uchar *m_map = nullptr;
    PeakHeader m_h{};
    QString m_path;
};

// ═════════════════════════════════════════════════════════════════════════
// Stem edits
// ═════════════════════════════════════════════════════════════════════════
//
// StemMix::edits = { "version": 1, "from": F, "to": T, "model": <AudioEditorModel
// JSON> }: the editor worked on the stem's samples [F, T) of the take (its
// timeline 0 = take sample F; its regions point at the extracted file, whose
// sample 0 is take sample F). Applied, the editor's render replaces [F, T) of
// the stem; outside that range the stem is the raw channel.

struct EditRange {
    qint64 from = 0, to = 0;
    QJsonObject model;
};

bool parseEdits(const QJsonObject &e, EditRange *r)
{
    if (e.isEmpty()) return false;
    r->from = qint64(e.value(QStringLiteral("from")).toDouble());
    r->to = qint64(e.value(QStringLiteral("to")).toDouble());
    r->model = e.value(QStringLiteral("model")).toObject();
    return r->to > r->from && !r->model.isEmpty();
}

QJsonObject makeEdits(qint64 from, qint64 to, const QJsonObject &model)
{
    return QJsonObject{ { QStringLiteral("version"), 1 },
                        { QStringLiteral("from"), double(from) },
                        { QStringLiteral("to"), double(to) },
                        { QStringLiteral("model"), model } };
}

// The model's regions with their file paths replaced (or blanked).
QJsonObject withRegionPaths(QJsonObject model, const QString &path)
{
    QJsonArray tracks = model.value(QStringLiteral("tracks")).toArray();
    for (int t = 0; t < tracks.size(); ++t) {
        QJsonObject to = tracks[t].toObject();
        QJsonArray regs = to.value(QStringLiteral("regions")).toArray();
        for (int r = 0; r < regs.size(); ++r) {
            QJsonObject ro = regs[r].toObject();
            ro[QStringLiteral("path")] = path;
            regs[r] = ro;
        }
        to[QStringLiteral("regions")] = regs;
        tracks[t] = to;
    }
    model[QStringLiteral("tracks")] = tracks;
    return model;
}

QJsonObject plainRegion(const QString &path, qint64 tPos, qint64 srcIn, qint64 srcOut, const QString &name)
{
    return QJsonObject{ { QStringLiteral("id"), QUuid::createUuid().toString() },
                        { QStringLiteral("name"), name },
                        { QStringLiteral("path"), path },
                        { QStringLiteral("tPos"), double(tPos) },
                        { QStringLiteral("srcIn"), double(srcIn) },
                        { QStringLiteral("srcOut"), double(srcOut) },
                        { QStringLiteral("gainDb"), 0.0 },
                        { QStringLiteral("fiDur"), 0.0 },
                        { QStringLiteral("fiType"), 0 },
                        { QStringLiteral("foDur"), 0.0 },
                        { QStringLiteral("foType"), 0 },
                        { QStringLiteral("color"), QStringLiteral("#3c82c8") } };
}

// Existing edits over [er.from, er.to) moved onto an editor range [F, T) ⊇ it,
// whose extracted file is `path`: regions shift by the difference, and the new
// parts on either side come in untouched.
QJsonObject remapEdits(const EditRange &er, qint64 F, qint64 T, const QString &path, const QString &name)
{
    const qint64 delta = er.from - F;
    const qint64 oldLen = er.to - er.from;
    QJsonObject model = er.model;
    QJsonArray tracks = model.value(QStringLiteral("tracks")).toArray();
    for (int t = 0; t < tracks.size(); ++t) {
        QJsonObject to = tracks[t].toObject();
        QJsonArray regs = to.value(QStringLiteral("regions")).toArray();
        for (int r = 0; r < regs.size(); ++r) {
            QJsonObject ro = regs[r].toObject();
            const qint64 srcOut = qint64(ro.value(QStringLiteral("srcOut")).toDouble(-1));
            ro[QStringLiteral("path")] = path;
            ro[QStringLiteral("tPos")] = double(qint64(ro.value(QStringLiteral("tPos")).toDouble()) + delta);
            ro[QStringLiteral("srcIn")] = double(qint64(ro.value(QStringLiteral("srcIn")).toDouble()) + delta);
            ro[QStringLiteral("srcOut")] = double((srcOut < 0 ? oldLen : srcOut) + delta);
            regs[r] = ro;
        }
        if (t == 0) {
            if (delta > 0) regs.prepend(plainRegion(path, 0, 0, delta, name));
            if (T > er.to) regs.append(plainRegion(path, er.to - F, er.to - F, T - F, name));
        }
        to[QStringLiteral("regions")] = regs;
        tracks[t] = to;
    }
    model[QStringLiteral("tracks")] = tracks;
    return model;
}

// An editor session that changes nothing: one track at unity, one region
// covering the whole extract, no gain, fades or effects.
bool isPristine(const QJsonObject &model, qint64 length)
{
    const QJsonArray tracks = model.value(QStringLiteral("tracks")).toArray();
    if (tracks.size() != 1) return false;
    const QJsonObject t = tracks[0].toObject();
    if (std::fabs(t.value(QStringLiteral("volume")).toDouble(1.0) - 1.0) > 1e-6) return false;
    if (t.value(QStringLiteral("muted")).toBool()) return false;
    if (!t.value(QStringLiteral("effects")).toArray().isEmpty()) return false;
    const QJsonArray regs = t.value(QStringLiteral("regions")).toArray();
    if (regs.size() != 1) return false;
    const QJsonObject r = regs[0].toObject();
    const qint64 srcOut = qint64(r.value(QStringLiteral("srcOut")).toDouble(-1));
    return qint64(r.value(QStringLiteral("tPos")).toDouble()) == 0
        && qint64(r.value(QStringLiteral("srcIn")).toDouble()) == 0
        && (srcOut < 0 || srcOut == length)
        && std::fabs(r.value(QStringLiteral("gainDb")).toDouble()) < 1e-6
        && qint64(r.value(QStringLiteral("fiDur")).toDouble()) == 0
        && qint64(r.value(QStringLiteral("foDur")).toDouble()) == 0;
}

// A stem's edits rendered: what [from, to) of the stem sounds like.
constexpr qint64 kBakePeak = 256;

struct EditBake {
    QJsonObject edits;              // what this was rendered from
    qint64 from = 0, to = 0;
    std::vector<float> mono;        // to - from samples
    std::vector<float> peaks;       // min, max per kBakePeak samples
};

std::shared_ptr<const EditBake> renderEdits(const WavLayout &l, int ch, const QJsonObject &edits,
                                            const std::atomic<bool> *cancel)
{
    EditRange er;
    if (!parseEdits(edits, &er)) return nullptr;
    const qint64 F = std::clamp<qint64>(er.from, 0, l.frames);
    const qint64 T = std::clamp<qint64>(er.to, F, l.frames);
    if (T <= F) return nullptr;
    std::vector<float> raw;
    if (!readChannel(l, ch, F, T, &raw, cancel, {})) return nullptr;

    // The editor's own renderer, with the take's samples standing in for the
    // extracted file (the same audio), so nothing depends on the cache.
    auto file = std::make_shared<audio::AudioFile>();
    file->loadFromSamples(std::move(raw), 1, l.sampleRate);
    if (file->state() != audio::AudioFile::State::Loaded) return nullptr;
    audio::AudioEditorModel model;
    model.fromJson(withRegionPaths(er.model, QString()));
    model.setSampleRate(l.sampleRate);
    for (int t = 0; t < model.trackCount(); ++t)
        for (auto &r : model.track(t)->regions()) r.sourceFile = file;
    audio::AudioEditorRenderer ren(&model);
    std::vector<float> st;
    if (!ren.render(st, true)) return nullptr;
    if (cancel && cancel->load()) return nullptr;

    auto b = std::make_shared<EditBake>();
    b->edits = edits;
    b->from = F;
    b->to = T;
    b->mono.assign(size_t(T - F), 0.f);
    const size_t n = std::min(b->mono.size(), st.size() / 2);
    for (size_t i = 0; i < n; ++i) b->mono[i] = 0.5f * (st[2 * i] + st[2 * i + 1]);
    const size_t blocks = (b->mono.size() + kBakePeak - 1) / kBakePeak;
    b->peaks.resize(blocks * 2);
    for (size_t k = 0; k < blocks; ++k) {
        float lo = 0.f, hi = 0.f;
        bool first = true;
        for (size_t i = k * kBakePeak; i < std::min(b->mono.size(), (k + 1) * kBakePeak); ++i) {
            const float v = b->mono[i];
            if (first) { lo = hi = v; first = false; }
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        b->peaks[2 * k] = lo;
        b->peaks[2 * k + 1] = hi;
    }
    return b;
}

using Bakes = std::vector<std::shared_ptr<const EditBake>>;

// Replace [pos, pos + n) of channel `ch` in interleaved `frames` (N channels) by
// the bake where they overlap.
void applyBake(const EditBake *b, qint64 pos, qint64 n, float *frames, int N, int ch)
{
    if (!b) return;
    const qint64 a = std::max(pos, b->from), e = std::min(pos + n, b->to);
    for (qint64 t = a; t < e; ++t) frames[(t - pos) * N + ch] = b->mono[size_t(t - b->from)];
}

// ═════════════════════════════════════════════════════════════════════════
// The mix
// ═════════════════════════════════════════════════════════════════════════

double dbToLin(double db) { return db <= -96.0 ? 0.0 : std::pow(10.0, db / 20.0); }

bool anySolo(const QVector<StemMix> &stems)
{
    for (const auto &s : stems)
        if (s.solo) return true;
    return false;
}

// Gain to L / R of stem i in the stereo mix: fader, mute / solo, and a
// constant-power pan (-3 dB in the centre).
void mixGains(const QVector<StemMix> &stems, int i, bool solo, float *l, float *r)
{
    const StemMix &s = stems[i];
    const bool off = s.mute || (solo && !s.solo);
    const double g = off ? 0.0 : dbToLin(s.gainDb);
    constexpr double kPi = 3.14159265358979323846;
    const double th = (std::clamp(s.pan, -1.0, 1.0) + 1.0) * kPi / 4.0;
    *l = float(g * std::cos(th));
    *r = float(g * std::sin(th));
}

QJsonObject stemJson(const StemMix &s)
{
    QJsonObject o{
        { QStringLiteral("channel"), s.channel },
        { QStringLiteral("name"), s.name },
        { QStringLiteral("color"), s.color.isValid() ? s.color.name(QColor::HexArgb) : QString() },
        { QStringLiteral("gainDb"), s.gainDb <= -96.0 ? -144.0 : s.gainDb },
        { QStringLiteral("pan"), s.pan },
        { QStringLiteral("mute"), s.mute },
        { QStringLiteral("solo"), s.solo },
        { QStringLiteral("hidden"), s.hidden },
    };
    if (!s.edits.isEmpty()) o[QStringLiteral("edits")] = s.edits;
    return o;
}

void stemFromJson(const QJsonObject &o, StemMix *s)
{
    if (o.contains(QStringLiteral("name"))) s->name = o.value(QStringLiteral("name")).toString();
    const QString c = o.value(QStringLiteral("color")).toString();
    s->color = c.isEmpty() ? QColor() : QColor(c);
    const double g = o.value(QStringLiteral("gainDb")).toDouble(0.0);
    s->gainDb = g <= -96.0 ? -std::numeric_limits<double>::infinity() : std::min(g, 12.0);
    s->pan = std::clamp(o.value(QStringLiteral("pan")).toDouble(0.0), -1.0, 1.0);
    s->mute = o.value(QStringLiteral("mute")).toBool();
    s->solo = o.value(QStringLiteral("solo")).toBool();
    s->hidden = o.value(QStringLiteral("hidden")).toBool();
    s->edits = o.value(QStringLiteral("edits")).toObject();
}

bool sameStem(const StemMix &a, const StemMix &b)
{
    auto sameGain = [](double x, double y) { return (x <= -96.0 && y <= -96.0) || x == y; };
    return a.channel == b.channel && a.name == b.name && a.color == b.color && sameGain(a.gainDb, b.gainDb)
        && a.pan == b.pan && a.mute == b.mute && a.solo == b.solo && a.hidden == b.hidden && a.edits == b.edits;
}

bool onlyFaderOrPan(const StemMix &a, const StemMix &b)
{
    StemMix x = a;
    x.gainDb = b.gainDb;
    x.pan = b.pan;
    return sameStem(x, b) && !sameStem(a, b);
}

// ═════════════════════════════════════════════════════════════════════════
// Playback
// ═════════════════════════════════════════════════════════════════════════

void atomicMax(std::atomic<float> &a, float v)
{
    float cur = a.load(std::memory_order_relaxed);
    while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {}
}

class Player {
public:
    static constexpr int kBlock = 1024;
    static constexpr int kBlocks = 24;          // ~0.5 s at 48 kHz of read-ahead
    static constexpr int kCache = 256;

    Player(const WavLayout &l, qint64 start, int outRate)
        : m_l(l), m_n(l.channels), m_ratio(outRate > 0 ? double(l.sampleRate) / double(outRate) : 1.0)
    {
        m_blocks.resize(kBlocks);
        for (auto &b : m_blocks) b.data.assign(size_t(kBlock) * size_t(m_n), 0.f);
        m_gl = std::make_unique<std::atomic<float>[]>(size_t(m_n));
        m_gr = std::make_unique<std::atomic<float>[]>(size_t(m_n));
        m_meter = std::make_unique<std::atomic<float>[]>(size_t(m_n));
        m_level = std::make_unique<std::atomic<float>[]>(size_t(m_n));
        for (int i = 0; i < m_n; ++i) {
            m_gl[size_t(i)] = 0.f;
            m_gr[size_t(i)] = 0.f;
            m_meter[size_t(i)] = 0.f;
            m_level[size_t(i)] = 0.f;
        }
        m_lg.assign(size_t(m_n), 0.f);
        m_rg.assign(size_t(m_n), 0.f);
        m_mg.assign(size_t(m_n), 0.f);
        m_pk.assign(size_t(m_n), 0.f);
        m_cache.assign(size_t(kCache) * 2, 0.f);
        m_cacheAt.assign(size_t(kCache), 0);
        playhead = start;
        m_start = start;
        m_srcHead = start;
    }
    ~Player() { stopReader(); }

    void start() { m_reader = std::thread([this] { readerLoop(m_start); }); }
    void stopReader()
    {
        m_run = false;
        if (m_reader.joinable()) m_reader.join();
    }
    void setGains(int i, float l, float r, float meter)
    {
        if (i < 0 || i >= m_n) return;
        m_gl[size_t(i)].store(l, std::memory_order_relaxed);
        m_gr[size_t(i)].store(r, std::memory_order_relaxed);
        m_meter[size_t(i)].store(meter, std::memory_order_relaxed);
    }
    void setBakes(Bakes b)
    {
        std::lock_guard lk(m_bakeMutex);
        m_bakes = std::move(b);
        ++m_bakesVersion;
    }
    void setLoop(qint64 a, qint64 b)
    {
        m_loopFrom = a;
        m_loopTo = b;
    }
    float takeLevel(int i) { return (i >= 0 && i < m_n) ? m_level[size_t(i)].exchange(0.f) : 0.f; }

    // The device's (or a test's) pull: `frames` frames of `outCh` channels
    // (L/R into the first two). Returns the frames that had audio.
    qint64 render(float *out, qint64 frames, int outCh)
    {
        qint64 real = 0;
        std::fill(m_pk.begin(), m_pk.end(), 0.f);
        for (qint64 i = 0; i < frames; ++i) {
            float l = 0.f, r = 0.f;
            bool have = true;
            if (m_ratio == 1.0) {
                // Mix only what's asked for, so a fader move is heard on the next pull.
                have = nextSource(&l, &r, int(std::min<qint64>(kCache, frames - i)));
            } else {
                while (m_frac >= 1.0) {
                    float nl, nr;
                    if (!nextSource(&nl, &nr, kCache)) { have = false; break; }
                    m_prevL = m_curL;
                    m_prevR = m_curR;
                    m_curL = nl;
                    m_curR = nr;
                    m_frac -= 1.0;
                }
                if (have) {
                    const float t = float(m_frac);
                    l = m_prevL + (m_curL - m_prevL) * t;
                    r = m_prevR + (m_curR - m_prevR) * t;
                    m_frac += m_ratio;
                }
            }
            if (!have) {
                std::fill(out + i * outCh, out + frames * outCh, 0.f);
                break;
            }
            float *o = out + i * outCh;
            if (outCh >= 2) {
                o[0] = l;
                o[1] = r;
                for (int c = 2; c < outCh; ++c) o[c] = 0.f;
            } else {
                o[0] = 0.5f * (l + r);
            }
            ++real;
        }
        for (int s = 0; s < m_n; ++s) atomicMax(m_level[size_t(s)], m_pk[size_t(s)]);
        // What's been heard: the next frame not yet played (frames already
        // mixed into the cache haven't been).
        playhead.store(m_cachePos < m_cacheLen ? m_cacheAt[size_t(m_cachePos)] : m_srcHead,
                       std::memory_order_relaxed);
        return real;
    }

    std::atomic<qint64> playhead{ 0 };
    std::atomic<bool> finished{ false };

private:
    struct Block {
        qint64 pos = 0;
        int frames = 0;
        std::vector<float> data;
    };

    bool nextSource(float *l, float *r, int want)
    {
        if (m_cachePos >= m_cacheLen) {
            m_cacheLen = pull(m_cache.data(), m_cacheAt.data(), std::clamp(want, 1, int(kCache)));
            m_cachePos = 0;
            if (m_cacheLen == 0) return false;
        }
        *l = m_cache[size_t(m_cachePos) * 2];
        *r = m_cache[size_t(m_cachePos) * 2 + 1];
        ++m_cachePos;
        return true;
    }

    // Mixed stereo at the take's rate, straight from the ring; at[] = the take
    // sample each frame came from.
    int pull(float *st, qint64 *at, int n)
    {
        int done = 0;
        while (done < n) {
            const quint64 r = m_r.load(std::memory_order_relaxed);
            const quint64 w = m_w.load(std::memory_order_acquire);
            if (r == w) {
                if (m_eof.load(std::memory_order_acquire) && m_w.load(std::memory_order_acquire) == r)
                    finished = true;
                break;
            }
            Block &b = m_blocks[r % kBlocks];
            for (int s = 0; s < m_n; ++s) {
                m_lg[size_t(s)] = m_gl[size_t(s)].load(std::memory_order_relaxed);
                m_rg[size_t(s)] = m_gr[size_t(s)].load(std::memory_order_relaxed);
                m_mg[size_t(s)] = m_meter[size_t(s)].load(std::memory_order_relaxed);
            }
            const int take = std::min(b.frames - m_off, n - done);
            for (int f = 0; f < take; ++f) {
                const float *fr = b.data.data() + size_t(m_off + f) * size_t(m_n);
                float L = 0.f, R = 0.f;
                for (int s = 0; s < m_n; ++s) {
                    const float v = fr[s];
                    L += v * m_lg[size_t(s)];
                    R += v * m_rg[size_t(s)];
                    const float a = std::fabs(v * m_mg[size_t(s)]);
                    if (a > m_pk[size_t(s)]) m_pk[size_t(s)] = a;
                }
                st[2 * (done + f)] = L;
                st[2 * (done + f) + 1] = R;
                at[done + f] = b.pos + m_off + f;
            }
            m_off += take;
            done += take;
            m_srcHead = b.pos + m_off;
            if (m_off >= b.frames) {
                m_off = 0;
                m_r.store(r + 1, std::memory_order_release);
            }
        }
        return done;
    }

    void readerLoop(qint64 pos)
    {
        WavReader rd;
        if (!rd.open(m_l)) {
            m_eof = true;
            return;
        }
        Bakes bakes;
        int seen = -1;
        while (m_run.load()) {
            const quint64 w = m_w.load(std::memory_order_relaxed);
            const quint64 r = m_r.load(std::memory_order_acquire);
            if (w - r >= quint64(kBlocks)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                continue;
            }
            const qint64 lf = m_loopFrom.load(), lt = m_loopTo.load();
            const bool looping = lt > lf;
            if (looping && pos >= lt) pos = lf;
            if (pos >= m_l.frames) {
                if (looping) { pos = lf; continue; }
                m_eof.store(true, std::memory_order_release);
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
            m_eof.store(false, std::memory_order_release);
            qint64 n = std::min<qint64>(kBlock, m_l.frames - pos);
            if (looping && pos < lt) n = std::min(n, lt - pos);
            Block &b = m_blocks[w % kBlocks];
            if (!rd.read(pos, n, b.data.data())) std::fill(b.data.begin(), b.data.end(), 0.f);
            if (const int v = m_bakesVersion.load(); v != seen) {
                std::lock_guard lk(m_bakeMutex);
                bakes = m_bakes;
                seen = m_bakesVersion.load();
            }
            for (int s = 0; s < m_n && s < int(bakes.size()); ++s) applyBake(bakes[size_t(s)].get(), pos, n, b.data.data(), m_n, s);
            b.pos = pos;
            b.frames = int(n);
            m_w.store(w + 1, std::memory_order_release);
            pos += n;
        }
    }

    WavLayout m_l;
    int m_n;
    double m_ratio;
    qint64 m_start = 0;
    std::vector<Block> m_blocks;
    std::atomic<quint64> m_w{ 0 }, m_r{ 0 };
    int m_off = 0;
    std::atomic<bool> m_run{ true }, m_eof{ false };
    std::atomic<qint64> m_loopFrom{ 0 }, m_loopTo{ -1 };
    std::thread m_reader;
    std::unique_ptr<std::atomic<float>[]> m_gl, m_gr, m_meter, m_level;
    std::vector<float> m_lg, m_rg, m_mg, m_pk;
    std::mutex m_bakeMutex;
    Bakes m_bakes;
    std::atomic<int> m_bakesVersion{ 0 };
    // Resampler (device rate ≠ take rate): linear.
    std::vector<float> m_cache;
    std::vector<qint64> m_cacheAt;
    qint64 m_srcHead = 0;
    int m_cacheLen = 0, m_cachePos = 0;
    double m_frac = 1.0;
    float m_prevL = 0.f, m_prevR = 0.f, m_curL = 0.f, m_curR = 0.f;
};

class PlayerDevice : public QIODevice {
public:
    PlayerDevice(std::shared_ptr<Player> p, int outCh) : m_p(std::move(p)), m_ch(std::max(1, outCh)) {}
    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return (qint64(1) << 30) + QIODevice::bytesAvailable(); }

protected:
    qint64 readData(char *data, qint64 maxlen) override
    {
        const qint64 frameBytes = qint64(sizeof(float)) * m_ch;
        const qint64 frames = maxlen / frameBytes;
        if (frames <= 0) return 0;
        m_p->render(reinterpret_cast<float *>(data), frames, m_ch);
        return frames * frameBytes;
    }
    qint64 writeData(const char *, qint64) override { return -1; }

private:
    std::shared_ptr<Player> m_p;
    int m_ch;
};

QAudioDevice findOutput(const QByteArray &id)
{
    QByteArray want = id;
    if (want.isEmpty()) {
        // quewi's main output (Preferences → Audio), as MainWindow reads it.
        QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
        want = s.value(QStringLiteral("audio/defaultOutputDeviceId")).toByteArray();
    }
    if (!want.isEmpty())
        for (const auto &d : QMediaDevices::audioOutputs())
            if (d.id() == want) return d;
    return QMediaDevices::defaultAudioOutput();
}

// ═════════════════════════════════════════════════════════════════════════
// Export
// ═════════════════════════════════════════════════════════════════════════

void exportRange(const ExportRequest &r, qint64 frames, qint64 *F, qint64 *T)
{
    *F = std::clamp<qint64>(r.fromSample, 0, frames);
    *T = r.toSample < 0 ? frames : std::clamp<qint64>(r.toSample, 0, frames);
}

QVector<int> chosenStems(const ExportRequest &r, const QVector<StemMix> &stems)
{
    QVector<int> out;
    if (r.stems.isEmpty()) {
        for (int i = 0; i < stems.size(); ++i)
            if (!stems[i].hidden) out << i;
    } else {
        for (int i : r.stems)
            if (i >= 0 && i < stems.size() && !out.contains(i)) out << i;
    }
    return out;
}

// The take's metadata for a file of [F, T): timecode moved to F, the markers
// inside the range (moved too), the current stem names.
TakeMeta exportMeta(const TakeMeta &m, const QVector<StemMix> &stems, qint64 F, qint64 T, bool isFloat)
{
    TakeMeta e = m;
    e.timeReference = m.timeReference + quint64(F);
    e.frames = T - F;
    e.format = isFloat ? SampleFormat::Float32 : SampleFormat::Pcm24;
    if (e.channels.size() != stems.size()) {
        e.channels.clear();
        for (int i = 0; i < stems.size(); ++i) e.channels << i + 1;
    }
    e.channelNames.clear();
    for (const auto &s : stems) e.channelNames << s.name;
    e.markers.clear();
    for (Marker mk : m.markers) {
        if (mk.sample < F || mk.sample >= T) continue;
        mk.sample -= F;
        mk.seconds = e.sampleRate > 0 ? double(mk.sample) / e.sampleRate : 0.0;
        mk.timecode = meta::timecodeAt(e, mk.sample);
        e.markers << mk;
    }
    e.dropouts.clear();
    for (DropoutEvent dr : m.dropouts)
        if (dr.sample >= F && dr.sample < T) {
            dr.sample -= F;
            e.dropouts << dr;
        }
    e.channelFiles.clear();
    e.fileUid = meta::makeUid();
    e.originatorReference = (QStringLiteral("QW") + meta::makeUid()).left(32);
    e.umid = meta::makeUmid();
    if (e.familyUid.isEmpty()) e.familyUid = meta::makeUid();
    if (e.startLocal.isValid() && e.sampleRate > 0) {
        e.startLocal = e.startLocal.addMSecs(F * 1000 / e.sampleRate);
        e.startUtc = e.startLocal.toUTC();
    }
    e.finalized = true;
    e.recovered = false;
    return e;
}

QString codingLine(int sr, bool isFloat, const char *mode)
{
    return QStringLiteral("A=PCM,F=%1,W=%2,M=%3,T=quewi %4 export\r\n")
        .arg(sr)
        .arg(isFloat ? 32 : 24)
        .arg(QLatin1String(mode),
             QCoreApplication::applicationVersion().isEmpty() ? QStringLiteral("dev") : QCoreApplication::applicationVersion());
}

// One output file: written to "<path>.part", renamed into place when done.
struct OutFile {
    QString path;
    TakeMeta meta;
    std::unique_ptr<BwfWriter> w;
    QString part() const { return path + QStringLiteral(".part"); }
};

bool openOut(OutFile &o, int channels, int sr, bool isFloat, QString *err)
{
    BwfFormat fmt;
    fmt.channels = channels;
    fmt.sampleRate = sr;
    fmt.isFloat = isFloat;
    o.w = std::make_unique<BwfWriter>();
    if (testing::hooks().rf64Threshold > 0) o.w->setRf64Threshold(testing::hooks().rf64Threshold);
    QFile::remove(o.part());
    const QByteArray ixml = meta::ixml(o.meta);
    return o.w->open(o.part(), fmt, meta::bext(o.meta), ixml, int(ixml.size()) + 4096, meta::infoChunk(o.meta), err);
}

QString uniquePath(const QString &p, const QSet<QString> &taken)
{
    auto free = [&](const QString &x) { return !QFileInfo::exists(x) && !taken.contains(x.toLower()); };
    if (free(p)) return p;
    const QFileInfo fi(p);
    for (int k = 2;; ++k) {
        const QString c = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName()
                        + QStringLiteral(" (%1).wav").arg(k);
        if (free(c)) return c;
    }
}

struct ExportJob {
    ExportRequest r;
    WavLayout l;
    TakeMeta meta;
    QVector<StemMix> stems;
    Bakes bakes;
};

struct ExportOutcome {
    bool ok = false;
    QString message;
    QStringList files;
};

ExportOutcome runExport(const ExportJob &job, const std::atomic<bool> &cancel, const std::atomic<bool> &closing,
                        const std::function<void(double, const QString &)> &progress)
{
    ExportOutcome res;
    const ExportRequest &r = job.r;
    const WavLayout &l = job.l;
    qint64 F, T;
    exportRange(r, l.frames, &F, &T);
    const QVector<int> chosen = chosenStems(r, job.stems);
    const bool mix = r.kind == ExportRequest::Kind::Mixdown;
    const bool edits = mix || r.applyEdits;
    const bool solo = anySolo(job.stems);
    auto stopped = [&] { return cancel.load() || closing.load(); };

    // Mix gains, and the stems that matter.
    std::vector<float> gl(size_t(job.stems.size()), 0.f), gr(size_t(job.stems.size()), 0.f);
    QVector<int> used = chosen;
    if (mix) {
        used.clear();
        for (int i : chosen) {
            mixGains(job.stems, i, solo, &gl[size_t(i)], &gr[size_t(i)]);
            if (gl[size_t(i)] != 0.f || gr[size_t(i)] != 0.f) used << i;
        }
    }

    // Edits: the session's render when it's current, else render now.
    Bakes bakes(size_t(job.stems.size()));
    if (edits) {
        for (int i : used) {
            if (!job.stems[i].edited()) continue;
            if (size_t(i) < job.bakes.size() && job.bakes[size_t(i)] && job.bakes[size_t(i)]->edits == job.stems[i].edits) {
                bakes[size_t(i)] = job.bakes[size_t(i)];
                continue;
            }
            progress(0.0, QObject::tr("Rendering the edits on %1…").arg(job.stems[i].name));
            bakes[size_t(i)] = renderEdits(l, i, job.stems[i].edits, &cancel);
            if (stopped()) break;
        }
    }

    const TakeMeta base = exportMeta(job.meta, job.stems, F, T, r.float32);
    const QString takeName = QFileInfo(l.path).completeBaseName();
    std::vector<OutFile> outs;
    QString err;
    auto cleanup = [&] {
        for (auto &o : outs) {
            if (o.w) o.w->abandon();
            QFile::remove(o.part());
        }
    };
    if (stopped()) {
        res.message = QObject::tr("Export cancelled.");
        return res;
    }

    switch (r.kind) {
    case ExportRequest::Kind::Stems: {
        QSet<QString> taken;
        for (int i : chosen) {
            OutFile o;
            QString name = meta::fileSafe(job.stems[i].name);
            if (name.isEmpty()) name = QStringLiteral("Ch %1").arg(i + 1);
            o.path = uniquePath(QDir(r.folder).absoluteFilePath(
                                    QStringLiteral("%1 - %2 %3.wav").arg(takeName).arg(i + 1, 2, 10, QLatin1Char('0')).arg(name)),
                                taken);
            taken.insert(o.path.toLower());
            o.meta = meta::channelFileMeta(base, i, o.path);
            o.meta.codingHistory += codingLine(l.sampleRate, r.float32, "mono");
            outs.push_back(std::move(o));
        }
        break;
    }
    case ExportRequest::Kind::Mixdown: {
        OutFile o;
        o.path = QFileInfo(r.path).absoluteFilePath();
        o.meta = base;
        o.meta.wavPath = o.path;
        o.meta.channels = { 1, 2 };
        o.meta.channelNames = { QObject::tr("Mix L"), QObject::tr("Mix R") };
        o.meta.codingHistory += codingLine(l.sampleRate, r.float32, "stereo");
        outs.push_back(std::move(o));
        break;
    }
    case ExportRequest::Kind::Multitrack: {
        OutFile o;
        o.path = QFileInfo(r.path).absoluteFilePath();
        o.meta = base;
        o.meta.wavPath = o.path;
        o.meta.channels.clear();
        o.meta.channelNames.clear();
        for (int i : chosen) {
            o.meta.channels << base.channels.value(i, i + 1);
            o.meta.channelNames << base.channelNames.value(i);
        }
        o.meta.codingHistory += codingLine(l.sampleRate, r.float32, "multi");
        outs.push_back(std::move(o));
        break;
    }
    }

    const int outCh = r.kind == ExportRequest::Kind::Stems ? 1
                    : mix ? 2 : int(chosen.size());
    for (auto &o : outs) {
        if (!openOut(o, outCh, l.sampleRate, r.float32, &err)) {
            cleanup();
            res.message = QObject::tr("Couldn't create “%1”: %2").arg(QDir::toNativeSeparators(o.path), err);
            return res;
        }
    }

    WavReader rd;
    if (!rd.open(l)) {
        cleanup();
        res.message = QObject::tr("Couldn't read the recording “%1”.").arg(QDir::toNativeSeparators(l.path));
        return res;
    }
    constexpr qint64 kChunk = 32768;
    const int N = l.channels;
    std::vector<float> raw(size_t(kChunk) * size_t(N));
    std::vector<float> outBuf(size_t(kChunk) * size_t(std::max(outCh, 1)));
    std::vector<float> mono(static_cast<size_t>(kChunk));
    double lastP = -1.0;
    const QString what = mix ? QObject::tr("Mixing down") : QObject::tr("Exporting");
    for (qint64 pos = F; pos < T; pos += kChunk) {
        if (stopped()) {
            cleanup();
            res.message = QObject::tr("Export cancelled.");
            return res;
        }
        const qint64 n = std::min(kChunk, T - pos);
        if (!rd.read(pos, n, raw.data())) {
            cleanup();
            res.message = QObject::tr("Couldn't read the recording “%1” — is the drive still connected?")
                              .arg(QDir::toNativeSeparators(l.path));
            return res;
        }
        if (edits)
            for (int i : used) applyBake(bakes[size_t(i)].get(), pos, n, raw.data(), N, i);
        bool ok = true;
        if (r.kind == ExportRequest::Kind::Stems) {
            for (int k = 0; k < chosen.size() && ok; ++k) {
                const int i = chosen[k];
                for (qint64 f = 0; f < n; ++f) mono[size_t(f)] = raw[size_t(f * N + i)];
                ok = outs[size_t(k)].w->writeFrames(mono.data(), n);
                if (!ok) err = outs[size_t(k)].w->errorString();
            }
        } else if (mix) {
            for (qint64 f = 0; f < n; ++f) {
                float L = 0.f, R = 0.f;
                const float *fr = raw.data() + f * N;
                for (int i : used) {
                    L += fr[i] * gl[size_t(i)];
                    R += fr[i] * gr[size_t(i)];
                }
                outBuf[size_t(2 * f)] = L;
                outBuf[size_t(2 * f + 1)] = R;
            }
            ok = outs[0].w->writeFrames(outBuf.data(), n);
            if (!ok) err = outs[0].w->errorString();
        } else {
            const int C = int(chosen.size());
            for (qint64 f = 0; f < n; ++f)
                for (int k = 0; k < C; ++k) outBuf[size_t(f * C + k)] = raw[size_t(f * N + chosen[k])];
            ok = outs[0].w->writeFrames(outBuf.data(), n);
            if (!ok) err = outs[0].w->errorString();
        }
        if (!ok) {
            cleanup();
            res.message = QObject::tr("Couldn't write the export — is the drive full? (%1)").arg(err);
            return res;
        }
        const double p = double(pos + n - F) / double(T - F);
        if (p - lastP >= 0.01 || pos + n >= T) {
            lastP = p;
            progress(p, what);
        }
    }

    for (auto &o : outs) {
        if (!o.w->finalize(meta::cuePoints(o.meta), meta::ixml(o.meta))) {
            err = o.w->errorString();
            cleanup();
            res.message = QObject::tr("Couldn't finish “%1” — is the drive full? (%2)").arg(QDir::toNativeSeparators(o.path), err);
            return res;
        }
        o.w.reset();
    }
    for (auto &o : outs) {
        if (QFileInfo::exists(o.path) && !QFile::remove(o.path)) {
            cleanup();
            res.message = QObject::tr("Couldn't replace “%1” — is it open in another program?").arg(QDir::toNativeSeparators(o.path));
            return res;
        }
        if (!QFile::rename(o.part(), o.path)) {
            cleanup();
            res.message = QObject::tr("Couldn't write “%1”.").arg(QDir::toNativeSeparators(o.path));
            return res;
        }
        res.files << o.path;
    }
    res.ok = true;
    switch (r.kind) {
    case ExportRequest::Kind::Stems:
        res.message = QObject::tr("Exported %1 stem(s) to %2.").arg(res.files.size()).arg(QDir::toNativeSeparators(r.folder));
        break;
    case ExportRequest::Kind::Mixdown:
        res.message = QObject::tr("Mixed down to %1.").arg(QFileInfo(r.path).fileName());
        break;
    case ExportRequest::Kind::Multitrack:
        res.message = QObject::tr("Exported %1 stem(s) to %2.").arg(chosen.size()).arg(QFileInfo(r.path).fileName());
        break;
    }
    return res;
}

// Extract one stem's [F, T) to a mono BWF for the audio editor.
bool extractStem(const WavLayout &l, int ch, qint64 F, qint64 T, const QString &path, const TakeMeta &m,
                 const QVector<StemMix> &stems, const std::atomic<bool> &cancel,
                 const std::function<void(double)> &progress)
{
    const bool isFloat = l.isFloat || l.bits > 24;
    OutFile o;
    o.path = path;
    o.meta = meta::channelFileMeta(exportMeta(m, stems, F, T, isFloat), ch, path);
    if (!openOut(o, 1, l.sampleRate, isFloat, nullptr)) return false;
    WavReader rd;
    if (!rd.open(l)) {
        o.w->abandon();
        QFile::remove(o.part());
        return false;
    }
    constexpr qint64 kChunk = 32768;
    std::vector<float> raw(size_t(kChunk) * size_t(l.channels)), mono(static_cast<size_t>(kChunk));
    for (qint64 pos = F; pos < T; pos += kChunk) {
        const qint64 n = std::min(kChunk, T - pos);
        if (cancel.load() || !rd.read(pos, n, raw.data())) {
            o.w->abandon();
            QFile::remove(o.part());
            return false;
        }
        for (qint64 f = 0; f < n; ++f) mono[size_t(f)] = raw[size_t(f * l.channels + ch)];
        if (!o.w->writeFrames(mono.data(), n)) {
            o.w->abandon();
            QFile::remove(o.part());
            return false;
        }
        if (progress) progress(double(pos + n - F) / double(T - F));
    }
    if (!o.w->finalize({}, meta::ixml(o.meta))) {
        QFile::remove(o.part());
        return false;
    }
    o.w.reset();
    QFile::remove(path);
    return QFile::rename(o.part(), path);
}

// ═════════════════════════════════════════════════════════════════════════
// A WAV with no sidecar: what it says about itself
// ═════════════════════════════════════════════════════════════════════════

struct IxmlBits {
    QHash<int, QString> trackNames;     // interleave index (1-based) → name
    QStringList orderedNames;
    QString project, scene, note, fileUid, familyUid, tcRate, tcFlag;
};

IxmlBits parseIxml(const QByteArray &x)
{
    IxmlBits b;
    if (x.isEmpty()) return b;
    QXmlStreamReader r(x);
    QStringList path;
    int interleave = 0;
    QString name;
    while (!r.atEnd()) {
        r.readNext();
        if (r.isStartElement()) {
            path << r.name().toString().toUpper();
            const QString el = path.last();
            const QString parent = path.size() >= 2 ? path[path.size() - 2] : QString();
            if (el == QLatin1String("TRACK")) {
                interleave = 0;
                name.clear();
                continue;
            }
            const bool leaf = el != QLatin1String("TRACK_LIST") && el != QLatin1String("SPEED")
                           && el != QLatin1String("BWFXML") && el != QLatin1String("FILE_SET")
                           && el != QLatin1String("HISTORY") && el != QLatin1String("LOCATION");
            if (!leaf) continue;
            const QString text = r.readElementText(QXmlStreamReader::IncludeChildElements).trimmed();
            path.removeLast();
            if (parent == QLatin1String("TRACK")) {
                if (el == QLatin1String("INTERLEAVE_INDEX")) interleave = text.toInt();
                else if (el == QLatin1String("NAME")) name = text;
            } else if (parent == QLatin1String("BWFXML")) {
                if (el == QLatin1String("PROJECT")) b.project = text;
                else if (el == QLatin1String("SCENE")) b.scene = text;
                else if (el == QLatin1String("NOTE")) b.note = text;
                else if (el == QLatin1String("FILE_UID")) b.fileUid = text;
            } else if (parent == QLatin1String("SPEED")) {
                if (el == QLatin1String("TIMECODE_RATE")) b.tcRate = text;
                else if (el == QLatin1String("TIMECODE_FLAG")) b.tcFlag = text;
            } else if (parent == QLatin1String("FILE_SET")) {
                if (el == QLatin1String("FAMILY_UID")) b.familyUid = text;
            }
        } else if (r.isEndElement()) {
            if (!path.isEmpty()) {
                if (path.last() == QLatin1String("TRACK")) {
                    if (interleave > 0) b.trackNames.insert(interleave, name);
                    b.orderedNames << name;
                }
                path.removeLast();
            }
        }
    }
    return b;
}

QString infoValue(const InfoList &info, const char *id)
{
    for (const auto &p : info)
        if (p.first == id) return p.second;
    return {};
}

TakeMeta metaFromWav(const QString &wav, const BwfInfo &info, const WavLayout &l, const IxmlBits &x)
{
    TakeMeta m;
    m.wavPath = wav;
    m.sampleRate = l.sampleRate;
    m.format = l.isFloat ? SampleFormat::Float32 : SampleFormat::Pcm24;
    m.frames = l.frames;
    m.dataBytes = l.frames * l.blockAlign();
    for (int i = 0; i < l.channels; ++i) m.channels << i + 1;
    m.info.show = x.project.isEmpty() ? infoValue(info.info, "IPRD") : x.project;
    m.info.performance = x.scene;
    m.info.engineer = infoValue(info.info, "IART");
    m.info.notes = x.note.isEmpty() ? infoValue(info.info, "ICMT") : x.note;
    if (info.hasBext) {
        m.timeReference = info.bext.timeReference;
        m.codingHistory = info.bext.codingHistory;
        m.umid = info.bext.umid;
        m.originatorReference = info.bext.originatorReference;
        m.startLocal = QDateTime(QDate::fromString(info.bext.originationDate, QStringLiteral("yyyy-MM-dd")),
                                 QTime::fromString(info.bext.originationTime, QStringLiteral("hh:mm:ss")));
        if (m.startLocal.isValid()) m.startUtc = m.startLocal.toUTC();
    }
    m.tcUsed = m.tcChosen = TimecodeSource::FreeRun;
    m.tcRate = Timecode::Rate::Fps30;
    if (!x.tcRate.isEmpty()) {
        for (auto r : Timecode::allRates())
            if (Timecode::ixmlRate(r) == x.tcRate
                && (x.tcFlag.isEmpty() || Timecode::ixmlFlag(r).compare(x.tcFlag, Qt::CaseInsensitive) == 0)) {
                m.tcRate = r;
                break;
            }
    }
    m.fileUid = x.fileUid.isEmpty() ? meta::makeUid() : x.fileUid;
    m.familyUid = x.familyUid.isEmpty() ? meta::makeUid() : x.familyUid;
    for (const auto &c : info.cues) {
        if (qint64(c.sample) > l.frames) continue;     // past the end of the audio
        Marker mk;
        mk.sample = qint64(c.sample);
        mk.seconds = l.sampleRate > 0 ? double(mk.sample) / l.sampleRate : 0.0;
        mk.timecode = meta::timecodeAt(m, mk.sample);
        mk.kind = QStringLiteral("manual");
        mk.name = c.label.isEmpty() ? QObject::tr("Marker %1").arg(c.id) : c.label;
        m.markers << mk;
    }
    std::stable_sort(m.markers.begin(), m.markers.end(), [](const Marker &a, const Marker &b) { return a.sample < b.sample; });
    m.finalized = true;
    m.endReason = QObject::tr("Opened from %1").arg(QFileInfo(wav).fileName());
    return m;
}

// Undo: one stem's settings, before → after.
class SetStemCommand : public QUndoCommand {
public:
    using Apply = std::function<void(int, const StemMix &)>;
    SetStemCommand(Apply apply, int i, StemMix before, StemMix after, const QString &text)
        : m_apply(std::move(apply)), m_i(i), m_before(std::move(before)), m_after(std::move(after)),
          m_fader(onlyFaderOrPan(m_before, m_after))
    {
        setText(text);
    }
    int id() const override { return m_fader ? 0x5157 : -1; }
    bool mergeWith(const QUndoCommand *other) override
    {
        const auto *c = static_cast<const SetStemCommand *>(other);
        if (c->m_i != m_i || !c->m_fader) return false;
        m_after = c->m_after;
        return true;
    }
    void redo() override { m_apply(m_i, m_after); }
    void undo() override { m_apply(m_i, m_before); }

private:
    Apply m_apply;
    int m_i;
    StemMix m_before, m_after;
    bool m_fader;
};

} // namespace

// ═════════════════════════════════════════════════════════════════════════

struct RecordingSession::Impl {
    explicit Impl(RecordingSession *owner) : q(owner)
    {
        pool.setMaxThreadCount(std::max(2, std::min(4, QThread::idealThreadCount())));
        peakTimer.setInterval(100);
        playTimer.setInterval(33);
    }

    RecordingSession *q;

    bool isOpen = false;
    quint64 gen = 0;                   // bumped on open / close
    WavLayout layout;
    BwfInfo info;
    TakeMeta meta;
    QString wav, side;
    bool sideExists = false;
    bool fmtRepair = false;       // a 1.4.0 take with the bad fmt GUID (FmtRepair.h)
    QVector<StemMix> stems;
    QUndoStack undo;

    // Peaks
    PeakCache peaks;
    std::atomic<double> peakProgress{ 0.0 };
    bool peakBuilding = false;
    QTimer peakTimer;

    // Edits
    Bakes bakes;
    std::vector<quint64> bakeGen;
    struct EditorRange { qint64 from = 0, to = 0; QString path; };
    QHash<int, EditorRange> editorRanges;

    // Fine zoom: the samples of the range last asked for.
    mutable qint64 detailFrom = -1, detailTo = -1;
    mutable std::vector<float> detail;
    mutable std::unique_ptr<WavReader> detailReader;

    // Playback
    std::shared_ptr<Player> player;
    std::unique_ptr<PlayerDevice> device;
    std::unique_ptr<QAudioSink> sink;
    bool usingHook = false;
    QByteArray outputId;
    qint64 loopFrom = 0, loopTo = -1;
    qint64 lastPlayhead = 0;
    QTimer playTimer;

    // Export
    std::atomic<bool> exportCancel{ false };
    bool exporting = false;

    std::atomic<bool> closing{ false };
    QThreadPool pool;

    // ── Stems ───────────────────────────────────────────────────────────

    void applyStem(int i, const StemMix &s)
    {
        if (i < 0 || i >= stems.size()) return;
        const bool editsChanged = stems[i].edits != s.edits;
        stems[i] = s;
        stems[i].channel = i;
        pushGains();
        if (editsChanged) scheduleBake(i);
        emit q->stemsChanged();
    }

    void pushGains()
    {
        if (!player) return;
        const bool solo = anySolo(stems);
        for (int i = 0; i < stems.size(); ++i) {
            float l, r;
            mixGains(stems, i, solo, &l, &r);
            player->setGains(i, l, r, float(dbToLin(stems[i].gainDb)));
        }
    }

    void pushBakes()
    {
        if (player) player->setBakes(bakes);
    }

    void scheduleBake(int i)
    {
        const quint64 g = ++bakeGen[size_t(i)];
        const QJsonObject edits = stems[i].edits;
        if (edits.isEmpty()) {
            bakes[size_t(i)].reset();
            pushBakes();
            return;
        }
        const WavLayout l = layout;
        const quint64 sg = gen;
        pool.start([this, l, i, edits, g, sg] {
            auto b = renderEdits(l, i, edits, &closing);
            QMetaObject::invokeMethod(q, [this, i, g, sg, b] {
                if (sg != gen || i >= int(bakeGen.size()) || bakeGen[size_t(i)] != g) return;
                bakes[size_t(i)] = b;
                pushBakes();
                emit q->stemsChanged();
            }, Qt::QueuedConnection);
        });
    }

    const EditBake *currentBake(int i) const
    {
        if (i < 0 || size_t(i) >= bakes.size() || !bakes[size_t(i)]) return nullptr;
        return bakes[size_t(i)]->edits == stems[i].edits ? bakes[size_t(i)].get() : nullptr;
    }

    // ── Peaks ───────────────────────────────────────────────────────────

    void startPeaks()
    {
        const QFileInfo fi(wav);
        const qint64 size = fi.size();
        const qint64 mtime = fi.lastModified().toMSecsSinceEpoch();
        const QString primary = sideExists ? side + QStringLiteral(".peaks") : wav + QStringLiteral(".peaks");
        const QString other = sideExists ? wav + QStringLiteral(".peaks") : side + QStringLiteral(".peaks");
        const QString cached = takeCacheDir(wav) + QStringLiteral("/take.peaks");
        for (const QString &c : { primary, other, cached })
            if (peaks.load(c, layout, size, mtime)) {
                peakProgress = 1.0;
                return;
            }
        peakProgress = 0.0;
        peakBuilding = true;
        peakTimer.start();
        const WavLayout l = layout;
        const quint64 sg = gen;
        pool.start([this, l, size, mtime, primary, cached, sg] {
            QString built;
            if (buildPeaks(l, size, mtime, primary, closing, peakProgress)) built = primary;
            else if (!closing.load() && buildPeaks(l, size, mtime, cached, closing, peakProgress)) built = cached;
            QMetaObject::invokeMethod(q, [this, built, l, size, mtime, sg] {
                if (sg != gen) return;
                peakBuilding = false;
                peakTimer.stop();
                if (!built.isEmpty()) peaks.load(built, l, size, mtime);
                peakProgress = 1.0;
                emit q->peakCacheChanged(1.0);
            }, Qt::QueuedConnection);
        });
    }

    // min/max of stem `i` over [a, b) into *mn/*mx, raw or edited.
    void bucket(int i, qint64 a, qint64 b, double spb, bool direct, float *mn, float *mx) const
    {
        const EditBake *bk = currentBake(i);
        auto raw = [&](qint64 x, qint64 y) {
            if (y <= x) return;
            if (direct) {
                for (qint64 t = std::max(x, detailFrom); t < std::min(y, detailTo); ++t) {
                    const float v = detail[size_t((t - detailFrom) * layout.channels + i)];
                    *mn = std::min(*mn, v);
                    *mx = std::max(*mx, v);
                }
            } else {
                peaks.minMax(i, x, y, spb, mn, mx);
            }
        };
        if (!bk || b <= bk->from || a >= bk->to) {
            raw(a, b);
            return;
        }
        raw(a, bk->from);
        raw(bk->to, b);
        const qint64 x = std::max(a, bk->from), y = std::min(b, bk->to);
        if (spb < double(kBakePeak)) {
            for (qint64 t = x; t < y; ++t) {
                const float v = bk->mono[size_t(t - bk->from)];
                *mn = std::min(*mn, v);
                *mx = std::max(*mx, v);
            }
        } else {
            const qint64 k0 = (x - bk->from) / kBakePeak, k1 = (y - bk->from + kBakePeak - 1) / kBakePeak;
            for (qint64 k = k0; k < k1 && size_t(2 * k + 1) < bk->peaks.size(); ++k) {
                *mn = std::min(*mn, bk->peaks[size_t(2 * k)]);
                *mx = std::max(*mx, bk->peaks[size_t(2 * k + 1)]);
            }
        }
    }

    // ── Playback ────────────────────────────────────────────────────────

    void stopPlayer()
    {
        playTimer.stop();
        if (sink) {
            sink->stop();
            sink.reset();
        }
        device.reset();
        if (usingHook) {
            testing::hooks().playbackPull = nullptr;
            usingHook = false;
        }
        if (player) {
            lastPlayhead = player->playhead.load();
            player->stopReader();
            player.reset();
        }
    }

    // ── Open / close ────────────────────────────────────────────────────

    void shutdown()
    {
        stopPlayer();
        closing = true;
        exportCancel = true;
        pool.waitForDone();
        closing = false;
        exportCancel = false;
        ++gen;
    }
};

// ═════════════════════════════════════════════════════════════════════════

RecordingSession::RecordingSession(QObject *parent)
    : QObject(parent), d(std::make_unique<Impl>(this))
{
    connect(&d->undo, &QUndoStack::cleanChanged, this, [this](bool clean) { emit dirtyChanged(!clean); });
    connect(&d->peakTimer, &QTimer::timeout, this, [this] {
        if (d->peakBuilding) emit peakCacheChanged(d->peakProgress.load());
    });
    connect(&d->playTimer, &QTimer::timeout, this, [this] {
        if (!d->player) return;
        if (d->player->finished.load()) {
            const qint64 end = d->player->playhead.load();
            d->stopPlayer();
            d->lastPlayhead = end;
            emit playheadMoved(end);
            emit playingChanged(false);
            return;
        }
        emit playheadMoved(d->player->playhead.load());
    });
}

RecordingSession::~RecordingSession()
{
    d->shutdown();
}

bool RecordingSession::open(const QString &path, QString *error)
{
    close();
    auto fail = [&](const QString &e) {
        if (error) *error = e;
        return false;
    };
    const QFileInfo fi(path);
    if (!fi.exists()) return fail(tr("“%1” isn't there.").arg(QDir::toNativeSeparators(path)));

    QString wav, side;
    QJsonObject sideJson;
    bool haveSide = false;
    if (fi.suffix().compare(QLatin1String("quewirec"), Qt::CaseInsensitive) == 0) {
        side = fi.absoluteFilePath();
        QFile f(side);
        if (!f.open(QIODevice::ReadOnly)) return fail(tr("Couldn't open “%1”.").arg(fi.fileName()));
        sideJson = QJsonDocument::fromJson(f.readAll()).object();
        haveSide = sideJson.value(QStringLiteral("format")).toString() == QLatin1String("quewirec");
        if (!haveSide) return fail(tr("“%1” isn't a quewi recording.").arg(fi.fileName()));
        // The audio sits next to its sidecar, whatever path the json remembers.
        wav = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QStringLiteral(".wav");
        if (!QFileInfo::exists(wav)) {
            const QString remembered = sideJson.value(QStringLiteral("path")).toString();
            if (!remembered.isEmpty() && QFileInfo::exists(remembered)) wav = remembered;
            else
                return fail(tr("The recording's audio (“%1”) is missing — it should be next to “%2”.")
                                .arg(fi.completeBaseName() + QStringLiteral(".wav"), fi.fileName()));
        }
    } else {
        wav = fi.absoluteFilePath();
        side = meta::sidecarPath(wav, QStringLiteral("quewirec"));
        QFile f(side);
        if (f.open(QIODevice::ReadOnly)) {
            sideJson = QJsonDocument::fromJson(f.readAll()).object();
            haveSide = sideJson.value(QStringLiteral("format")).toString() == QLatin1String("quewirec");
        }
    }

    BwfInfo info;
    WavLayout l;
    QString err;
    if (!probeWav(wav, &info, &l, &err)) return fail(err);

    const IxmlBits x = parseIxml(info.ixml);
    TakeMeta m;
    if (!haveSide || !meta::fromJson(sideJson, &m)) {
        m = metaFromWav(wav, info, l, x);
        haveSide = false;
    }
    m.wavPath = wav;
    m.sampleRate = l.sampleRate;
    m.frames = l.frames;
    m.dataBytes = l.frames * l.blockAlign();

    d->isOpen = true;
    d->layout = l;
    d->info = info;
    d->wav = wav;
    d->side = side;
    d->sideExists = haveSide;
    d->fmtRepair = fmtNeedsRepair(wav);   // only noted: the WAV isn't touched
    d->stems.clear();
    for (int i = 0; i < l.channels; ++i) {
        StemMix s;
        s.channel = i;
        QString n = m.channelNames.value(i).trimmed();
        if (n.isEmpty()) n = x.trackNames.value(i + 1).trimmed();
        if (n.isEmpty() && x.trackNames.isEmpty()) n = x.orderedNames.value(i).trimmed();
        if (n.isEmpty()) n = tr("Ch %1").arg(i + 1);
        s.name = n;
        d->stems << s;
    }
    // Names the take had (the metadata the exports write) follow the file.
    m.channelNames.clear();
    for (const auto &s : d->stems) m.channelNames << s.name;
    if (m.channels.size() != l.channels) {
        m.channels.clear();
        for (int i = 0; i < l.channels; ++i) m.channels << i + 1;
    }
    d->meta = m;

    const QJsonObject mix = sideJson.value(QStringLiteral("mix")).toObject();
    for (const auto &v : mix.value(QStringLiteral("stems")).toArray()) {
        const QJsonObject o = v.toObject();
        const int ch = o.value(QStringLiteral("channel")).toInt(-1);
        if (ch < 0 || ch >= d->stems.size()) continue;
        stemFromJson(o, &d->stems[ch]);
    }

    d->bakes.assign(size_t(l.channels), nullptr);
    d->bakeGen.assign(size_t(l.channels), 0);
    d->editorRanges.clear();
    d->detailFrom = d->detailTo = -1;
    d->detail.clear();
    d->detailReader.reset();
    d->loopFrom = 0;
    d->loopTo = -1;
    d->lastPlayhead = 0;
    d->undo.clear();
    d->undo.setClean();

    for (int i = 0; i < d->stems.size(); ++i)
        if (d->stems[i].edited()) d->scheduleBake(i);
    d->startPeaks();

    emit stemsChanged();
    emit dirtyChanged(false);
    emit peakCacheChanged(peakCacheProgress());
    emit playheadMoved(0);
    return true;
}

void RecordingSession::close()
{
    const bool wasPlaying = isPlaying();
    const bool wasOpen = d->isOpen;
    d->shutdown();
    d->peakTimer.stop();
    d->peakBuilding = false;
    d->peaks.close();
    d->exporting = false;
    d->isOpen = false;
    d->stems.clear();
    d->bakes.clear();
    d->bakeGen.clear();
    d->editorRanges.clear();
    d->detail.clear();
    d->detailReader.reset();
    d->detailFrom = d->detailTo = -1;
    d->meta = TakeMeta{};
    d->layout = WavLayout{};
    d->wav.clear();
    d->side.clear();
    d->sideExists = false;
    d->fmtRepair = false;
    d->undo.clear();
    d->undo.setClean();
    if (wasPlaying) emit playingChanged(false);
    if (wasOpen) emit stemsChanged();
}

bool RecordingSession::isOpen() const { return d->isOpen; }
bool RecordingSession::needsFmtRepair() const { return d->fmtRepair; }
QString RecordingSession::wavPath() const { return d->wav; }
QString RecordingSession::sidecarPath() const { return d->side; }
const TakeMeta &RecordingSession::meta() const { return d->meta; }
int RecordingSession::sampleRate() const { return d->layout.sampleRate; }
qint64 RecordingSession::frames() const { return d->layout.frames; }
double RecordingSession::seconds() const
{
    return d->layout.sampleRate > 0 ? double(d->layout.frames) / d->layout.sampleRate : 0.0;
}
QString RecordingSession::timecodeAt(qint64 sample) const { return meta::timecodeAt(d->meta, sample); }

// ── Stems ────────────────────────────────────────────────────────────────

int RecordingSession::stemCount() const { return int(d->stems.size()); }

const StemMix &RecordingSession::stem(int i) const
{
    static const StemMix none;
    return (i >= 0 && i < d->stems.size()) ? d->stems[i] : none;
}

void RecordingSession::setStem(int i, const StemMix &s)
{
    if (i < 0 || i >= d->stems.size()) return;
    StemMix next = s;
    next.channel = i;
    next.gainDb = std::min(next.gainDb, 12.0);
    next.pan = std::clamp(next.pan, -1.0, 1.0);
    const StemMix &cur = d->stems[i];
    if (sameStem(cur, next)) return;
    QString text;
    if (cur.edits != next.edits) text = next.edits.isEmpty() ? tr("Revert %1").arg(cur.name) : tr("Edit %1").arg(cur.name);
    else if (cur.name != next.name) text = tr("Rename %1").arg(cur.name);
    else if (cur.mute != next.mute) text = next.mute ? tr("Mute %1").arg(cur.name) : tr("Unmute %1").arg(cur.name);
    else if (cur.solo != next.solo) text = next.solo ? tr("Solo %1").arg(cur.name) : tr("Unsolo %1").arg(cur.name);
    else if (cur.gainDb != next.gainDb) text = tr("Fader %1").arg(cur.name);
    else if (cur.pan != next.pan) text = tr("Pan %1").arg(cur.name);
    else text = tr("Change %1").arg(cur.name);
    d->undo.push(new SetStemCommand([this](int k, const StemMix &v) { d->applyStem(k, v); }, i, cur, next, text));
}

bool RecordingSession::peaks(int stem, qint64 from, qint64 to, int buckets, QVector<float> *minMax) const
{
    if (!d->isOpen || !minMax || buckets <= 0 || stem < 0 || stem >= d->stems.size()) return false;
    if (!d->peaks.ready()) return false;
    const qint64 frames = d->layout.frames;
    if (to < 0) to = frames;
    from = std::max<qint64>(0, from);
    minMax->resize(buckets * 2);
    if (to <= from) {
        minMax->fill(0.f);
        return true;
    }
    const double spb = double(to - from) / buckets;
    // Zoomed right in: the samples themselves (read once for every lane).
    constexpr double kDirectSpb = 64.0;
    const bool direct = spb < kDirectSpb;
    if (direct) {
        const qint64 a = std::min(from, frames), b = std::min(to, frames);
        if (a != d->detailFrom || b != d->detailTo) {
            if (!d->detailReader) {
                d->detailReader = std::make_unique<WavReader>();
                if (!d->detailReader->open(d->layout)) {
                    d->detailReader.reset();
                    return false;
                }
            }
            d->detail.assign(size_t((b - a) * d->layout.channels), 0.f);
            if (b > a) d->detailReader->read(a, b - a, d->detail.data());
            d->detailFrom = a;
            d->detailTo = b;
        }
    }
    for (int k = 0; k < buckets; ++k) {
        const qint64 a = from + qint64(std::floor(k * spb));
        qint64 b = from + qint64(std::floor((k + 1) * spb));
        if (b <= a) b = a + 1;
        float mn = std::numeric_limits<float>::max(), mx = -std::numeric_limits<float>::max();
        if (a < frames) d->bucket(stem, a, std::min(b, frames), spb, direct, &mn, &mx);
        if (mn > mx) mn = mx = 0.f;
        (*minMax)[2 * k] = mn;
        (*minMax)[2 * k + 1] = mx;
    }
    return true;
}

double RecordingSession::peakCacheProgress() const
{
    if (!d->isOpen) return 0.0;
    return d->peaks.ready() ? 1.0 : std::min(0.999, d->peakProgress.load());
}

// ── Mix ──────────────────────────────────────────────────────────────────

bool RecordingSession::isDirty() const { return !d->undo.isClean(); }

bool RecordingSession::save(QString *error)
{
    if (!d->isOpen) {
        if (error) *error = tr("No recording is open.");
        return false;
    }
    QJsonObject o;
    QFile f(d->side);
    if (f.open(QIODevice::ReadOnly)) {
        o = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
    }
    if (o.value(QStringLiteral("format")).toString() != QLatin1String("quewirec")) {
        // A WAV from somewhere else: its own sidecar, finalized so recovery
        // never touches it.
        o = meta::toJson(d->meta);
    }
    QJsonArray stems;
    for (const auto &s : d->stems) stems.append(stemJson(s));
    o[QStringLiteral("mix")] = QJsonObject{ { QStringLiteral("version"), 1 },
                                            { QStringLiteral("stems"), stems },
                                            { QStringLiteral("saved"), QDateTime::currentDateTime().toString(Qt::ISODate) } };
    QSaveFile out(d->side);
    const QByteArray bytes = QJsonDocument(o).toJson(QJsonDocument::Indented);
    if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || !out.commit()) {
        if (error)
            *error = tr("Couldn't save the mix to “%1” (%2).").arg(QDir::toNativeSeparators(d->side), out.errorString());
        return false;
    }
    d->sideExists = true;
    d->undo.setClean();
    return true;
}

QUndoStack *RecordingSession::undoStack() const { return &d->undo; }

// ── Playback ─────────────────────────────────────────────────────────────

void RecordingSession::play(qint64 fromSample)
{
    if (!d->isOpen || d->layout.frames <= 0) return;
    const bool was = isPlaying();
    d->stopPlayer();
    if (fromSample < 0 || fromSample >= d->layout.frames) fromSample = 0;

    int outRate = d->layout.sampleRate, outCh = 2;
    const bool headless = testing::hooks().playbackWithoutDevice;
    QAudioDevice dev;
    QAudioFormat fmt;
    if (!headless) {
        dev = findOutput(d->outputId);
        if (dev.isNull()) {
            if (was) emit playingChanged(false);
            return;
        }
        fmt.setSampleFormat(QAudioFormat::Float);
        fmt.setChannelCount(2);
        fmt.setSampleRate(d->layout.sampleRate);
        if (!dev.isFormatSupported(fmt)) {
            const QAudioFormat pref = dev.preferredFormat();
            fmt.setChannelCount(std::max(2, pref.channelCount()));
            if (!dev.isFormatSupported(fmt)) fmt.setSampleRate(pref.sampleRate() > 0 ? pref.sampleRate() : 48000);
            if (!dev.isFormatSupported(fmt)) fmt.setChannelCount(2);
        }
        outRate = fmt.sampleRate();
        outCh = fmt.channelCount();
    }

    auto p = std::make_shared<Player>(d->layout, fromSample, outRate);
    if (d->loopTo > d->loopFrom) p->setLoop(d->loopFrom, d->loopTo);
    d->player = p;
    d->pushGains();
    d->pushBakes();
    p->start();

    if (headless) {
        d->usingHook = true;
        testing::hooks().playbackPull = [p](float *st, qint64 n) { return p->render(st, n, 2); };
    } else {
        d->device = std::make_unique<PlayerDevice>(p, outCh);
        d->device->open(QIODevice::ReadOnly);
        d->sink = std::make_unique<QAudioSink>(dev, fmt);
        d->sink->setBufferSize(std::max(16384, outRate * outCh * int(sizeof(float)) / 5));   // ~200 ms
        d->sink->start(d->device.get());
        if (d->sink->error() != QAudio::NoError) {
            d->stopPlayer();
            if (was) emit playingChanged(false);
            return;
        }
    }
    d->lastPlayhead = fromSample;
    d->playTimer.start();
    emit playheadMoved(fromSample);
    if (!was) emit playingChanged(true);
}

void RecordingSession::stop()
{
    if (!d->player) return;
    d->stopPlayer();
    emit playheadMoved(d->lastPlayhead);
    emit playingChanged(false);
}

bool RecordingSession::isPlaying() const { return d->player != nullptr; }

qint64 RecordingSession::playhead() const { return d->player ? d->player->playhead.load() : d->lastPlayhead; }

void RecordingSession::setLoop(qint64 from, qint64 to)
{
    const qint64 frames = d->layout.frames;
    if (to < 0 || to <= from) {
        d->loopFrom = 0;
        d->loopTo = -1;
    } else {
        d->loopFrom = std::clamp<qint64>(from, 0, frames);
        d->loopTo = std::clamp<qint64>(to, 0, frames);
        if (d->loopTo <= d->loopFrom) d->loopTo = -1;
    }
    if (d->player) d->player->setLoop(d->loopFrom, d->loopTo);
}

void RecordingSession::setOutputDevice(const QByteArray &deviceId)
{
    if (d->outputId == deviceId) return;
    d->outputId = deviceId;
    if (isPlaying()) play(playhead());
}

QVector<float> RecordingSession::takeLevels()
{
    QVector<float> out(d->stems.size(), 0.f);
    if (!d->player) return out;
    for (int i = 0; i < out.size(); ++i) out[i] = d->player->takeLevel(i);
    return out;
}

// ── The audio editor ─────────────────────────────────────────────────────

void RecordingSession::openStemInEditor(int stem, qint64 from, qint64 to,
                                        std::function<void(std::shared_ptr<audio::AudioEditorModel>)> ready,
                                        std::function<void(double)> progress)
{
    if (!d->isOpen || stem < 0 || stem >= d->stems.size()) {
        QMetaObject::invokeMethod(this, [ready] { if (ready) ready(nullptr); }, Qt::QueuedConnection);
        return;
    }
    const qint64 frames = d->layout.frames;
    qint64 F = std::clamp<qint64>(from, 0, frames);
    qint64 T = to < 0 ? frames : std::clamp<qint64>(to, 0, frames);
    if (T <= F) {
        F = 0;
        T = frames;
    }
    EditRange er;
    const bool hasEdits = parseEdits(d->stems[stem].edits, &er);
    if (hasEdits) {
        F = std::min(F, std::clamp<qint64>(er.from, 0, frames));
        T = std::max(T, std::clamp<qint64>(er.to, 0, frames));
    }
    const QString path = takeCacheDir(d->wav)
                       + QStringLiteral("/stem %1 %2-%3.wav").arg(stem + 1, 2, 10, QLatin1Char('0')).arg(F).arg(T);
    const WavLayout l = d->layout;
    const TakeMeta m = d->meta;
    const QVector<StemMix> stems = d->stems;
    const quint64 sg = d->gen;
    const QJsonObject editsAtStart = d->stems[stem].edits;

    d->pool.start([this, l, m, stems, stem, F, T, path, sg, ready, progress, editsAtStart] {
        bool ok = true;
        const BwfInfo have = BwfReader::read(path);
        if (!(have.ok && have.format.channels == 1 && have.frames == T - F && have.format.sampleRate == l.sampleRate)) {
            double last = -1.0;
            auto prog = [&](double p) {
                if (!progress || p - last < 0.01) return;
                last = p;
                QMetaObject::invokeMethod(this, [progress, p] { progress(p); }, Qt::QueuedConnection);
            };
            ok = extractStem(l, stem, F, T, path, m, stems, d->closing, prog);
        }
        QMetaObject::invokeMethod(this, [this, ok, stem, F, T, path, sg, ready, progress, editsAtStart] {
            if (sg != d->gen) return;
            if (!ok) {
                if (ready) ready(nullptr);
                return;
            }
            if (progress) progress(1.0);
            auto model = std::make_shared<audio::AudioEditorModel>();
            const QString name = d->stems[stem].name;
            EditRange cur;
            if (d->stems[stem].edits == editsAtStart && parseEdits(editsAtStart, &cur)) {
                model->fromJson(remapEdits(cur, F, T, path, name));
                model->setSampleRate(d->layout.sampleRate);
            } else {
                model->initFromFile(path, d->layout.sampleRate);
                if (auto *t = model->track(0)) {
                    t->setName(name);
                    if (!t->regions().empty()) t->regions().front().name = name;
                }
            }
            model->markClean();
            d->editorRanges.insert(stem, Impl::EditorRange{ F, T, path });
            if (ready) ready(model);
        }, Qt::QueuedConnection);
    });
}

void RecordingSession::commitStemEdits(int stem, const audio::AudioEditorModel &model)
{
    if (!d->isOpen || stem < 0 || stem >= d->stems.size()) return;
    const Impl::EditorRange range = d->editorRanges.value(stem, Impl::EditorRange{ 0, d->layout.frames, {} });
    const QJsonObject mj = model.toJson();
    StemMix s = d->stems[stem];
    if (isPristine(mj, range.to - range.from)) {
        if (!s.edited()) return;        // nothing was changed
        s.edits = QJsonObject();        // edited back to the original
    } else {
        s.edits = makeEdits(range.from, range.to, mj);
    }
    setStem(stem, s);
}

void RecordingSession::clearStemEdits(int stem)
{
    if (stem < 0 || stem >= d->stems.size() || !d->stems[stem].edited()) return;
    StemMix s = d->stems[stem];
    s.edits = QJsonObject();
    setStem(stem, s);
}

// ── Export ───────────────────────────────────────────────────────────────

QString RecordingSession::whyNotExport(const ExportRequest &r) const
{
    if (!d->isOpen) return tr("Open a recording first.");
    if (d->exporting) return tr("An export is already running — wait for it to finish, or cancel it.");
    qint64 F, T;
    exportRange(r, d->layout.frames, &F, &T);
    if (T <= F) return tr("The selection is empty — choose a part of the recording with some audio in it.");
    for (int i : r.stems)
        if (i < 0 || i >= d->stems.size()) return tr("Stem %1 isn't in this recording.").arg(i + 1);
    const QVector<int> chosen = chosenStems(r, d->stems);
    if (chosen.isEmpty())
        return r.stems.isEmpty() ? tr("Every stem is hidden — show the stems you want, or pick them.")
                                 : tr("Choose at least one stem to export.");
    if (r.kind == ExportRequest::Kind::Mixdown) {
        const bool solo = anySolo(d->stems);
        bool any = false;
        for (int i : chosen) {
            float l, g;
            mixGains(d->stems, i, solo, &l, &g);
            any = any || l != 0.f || g != 0.f;
        }
        if (!any) return tr("Every stem in the mix is muted (or soloed out), so it would be silent.");
    }
    QString folder;
    if (r.kind == ExportRequest::Kind::Stems) {
        folder = r.folder.trimmed();
        if (folder.isEmpty()) return tr("Choose a folder to export the stems to.");
    } else {
        if (r.path.trimmed().isEmpty()) return tr("Choose where to save the file.");
        if (sameFile(r.path, d->wav))
            return tr("That's the recording itself — choose another name so the original is kept.");
        if (sameFile(r.path, d->side)) return tr("That's the recording's .quewirec — choose another name.");
        folder = QFileInfo(r.path).absolutePath();
    }
    const QFileInfo fi(folder);
    if (!fi.exists() || !fi.isDir())
        return tr("The folder “%1” isn't there — is the drive plugged in?").arg(QDir::toNativeSeparators(folder));
    {
        QTemporaryFile probe(QDir(folder).filePath(QStringLiteral(".quewi-write-test-XXXXXX")));
        if (!probe.open() || probe.write("x", 1) != 1)
            return tr("quewi can't write to “%1” — check the drive isn't locked or read-only.")
                .arg(QDir::toNativeSeparators(folder));
    }
    const int outCh = r.kind == ExportRequest::Kind::Mixdown ? 2 : int(chosen.size());
    const int files = r.kind == ExportRequest::Kind::Stems ? int(chosen.size()) : 1;
    const qint64 need = (T - F) * outCh * (r.float32 ? 4 : 3) + qint64(files) * 128 * 1024;
    const qint64 free = ShowRecorder::freeBytes(folder);
    if (free >= 0 && need > free)
        return tr("There isn't enough space on that drive: the export needs about %1 and only %2 is free.")
            .arg(QLocale().formattedDataSize(need), QLocale().formattedDataSize(free));
    return {};
}

void RecordingSession::startExport(const ExportRequest &r)
{
    const QString why = whyNotExport(r);
    if (!why.isEmpty()) {
        QMetaObject::invokeMethod(this, [this, why] { emit exportFinished(false, why, {}); }, Qt::QueuedConnection);
        return;
    }
    ExportJob job{ r, d->layout, d->meta, d->stems, d->bakes };
    d->exporting = true;
    d->exportCancel = false;
    const quint64 sg = d->gen;
    d->pool.start([this, job, sg] {
        auto prog = [this, sg](double p, const QString &what) {
            QMetaObject::invokeMethod(this, [this, sg, p, what] {
                if (sg == d->gen && d->exporting) emit exportProgress(p, what);
            }, Qt::QueuedConnection);
        };
        const ExportOutcome o = runExport(job, d->exportCancel, d->closing, prog);
        QMetaObject::invokeMethod(this, [this, sg, o] {
            if (sg != d->gen) return;
            d->exporting = false;
            d->exportCancel = false;
            emit exportFinished(o.ok, o.message, o.files);
        }, Qt::QueuedConnection);
    });
}

void RecordingSession::cancelExport()
{
    if (d->exporting) d->exportCancel = true;
}

bool RecordingSession::isExporting() const { return d->exporting; }

void RecordingSession::startMakeCueFile(qint64 from, qint64 to, const QString &path)
{
    ExportRequest r;
    r.kind = ExportRequest::Kind::Mixdown;
    r.fromSample = from;
    r.toSample = to;
    r.path = path;
    r.float32 = false;
    startExport(r);
}

} // namespace quewi::record
