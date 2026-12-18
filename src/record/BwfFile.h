#pragma once

// Broadcast WAV (EBU Tech 3285 v2) writer with RF64 (EBU Tech 3306), iXML,
// LIST-INFO and cue/LIST-adtl markers, and a reader for every chunk it writes
// (tests and crash recovery). See docs/dev/show-recorder.md, "The file".
//
// Layout: RIFF/RF64 · WAVE · JUNK(ds64 slot) · fmt · bext · iXML(padded) ·
// LIST-INFO · JUNK (data payload on a 4 KiB boundary) · data … · cue ·
// LIST-adtl [· iXML when the final one outgrew its slot].

#include <QByteArray>
#include <QFile>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

#include <vector>

namespace quewi::record {

struct BwfFormat {
    int  channels = 1;
    int  sampleRate = 48000;
    bool isFloat = false;      // false = 24-bit PCM
    int bitsPerSample() const { return isFloat ? 32 : 24; }
    int bytesPerSample() const { return bitsPerSample() / 8; }
    int blockAlign() const { return channels * bytesPerSample(); }
};

struct BextData {
    QString description;            // ≤ 256
    QString originator;             // ≤ 32
    QString originatorReference;    // ≤ 32
    QString originationDate;        // "yyyy-MM-dd"
    QString originationTime;        // "hh:mm:ss"
    quint64 timeReference = 0;      // samples since midnight at the first sample
    quint16 version = 2;
    QByteArray umid;                // up to 64 bytes (SMPTE 330M basic = 32)
    qint16 loudnessValue = 0x7FFF;  // 0x7FFF = not computed
    qint16 loudnessRange = 0x7FFF;
    qint16 maxTruePeakLevel = 0x7FFF;
    qint16 maxMomentaryLoudness = 0x7FFF;
    qint16 maxShortTermLoudness = 0x7FFF;
    QString codingHistory;

    QByteArray toPayload() const;
    static BextData fromPayload(const QByteArray &p);
    static constexpr int kFixedSize = 602;
};

struct CuePoint {
    quint32 id = 0;
    quint32 sample = 0;         // frame offset in the data
    QString label;              // labl
    QString note;               // note
};

using InfoList = QList<QPair<QByteArray, QString>>;   // ("INAM", "…")

class BwfWriter {
public:
    // Past this many bytes of RIFF the header becomes RF64 (lowered by tests).
    static constexpr qint64 kDefaultRf64Threshold = 0xFFFFFFFFLL - 64LL * 1024 * 1024;

    BwfWriter();
    ~BwfWriter();
    BwfWriter(const BwfWriter &) = delete;
    BwfWriter &operator=(const BwfWriter &) = delete;

    void setRf64Threshold(qint64 bytes) { m_rf64Threshold = bytes; }

    bool open(const QString &path, const BwfFormat &fmt, const BextData &bext,
              const QByteArray &ixml, int ixmlReserve, const InfoList &info, QString *error);
    // Re-open a take left unfinished (crash): audio = everything after the
    // data header (whole frames), trailing junk cut off. Then finalize().
    bool openExisting(const QString &path, QString *error);

    bool isOpen() const { return m_file.isOpen(); }
    // Interleaved float frames (channels() per frame), converted on the way.
    bool writeFrames(const float *interleaved, qint64 frames);
    bool writeSilence(qint64 frames);
    // Header sizes from what's written so far (crash safety). Goes RF64 past
    // the threshold.
    bool patchSizes();
    // Rewrite the bext fixed fields in place (coding history must not grow).
    bool patchBext(const BextData &bext);
    // Markers + final iXML after the data, sizes final, file closed.
    bool finalize(const QVector<CuePoint> &markers, const QByteArray &finalIxml);
    // Close without finalizing (what a crash leaves; tests).
    void abandon();

    const BwfFormat &format() const { return m_fmt; }
    qint64 framesWritten() const { return m_dataBytes / qMax(1, m_fmt.blockAlign()); }
    qint64 dataBytes() const { return m_dataBytes; }
    bool isRf64() const { return m_rf64; }
    QString errorString() const { return m_error; }
    QString path() const { return m_file.fileName(); }

private:
    bool writeHeaderSizes(qint64 riffSize);
    bool fail(const QString &what);

    QFile m_file;
    BwfFormat m_fmt;
    qint64 m_rf64Threshold = kDefaultRf64Threshold;
    qint64 m_ds64Offset = 12;       // the JUNK/ds64 chunk header
    qint64 m_bextOffset = -1;       // chunk header
    qint64 m_ixmlOffset = -1;       // chunk header
    qint64 m_ixmlReserve = 0;       // payload size
    qint64 m_dataOffset = -1;       // chunk header (payload at +8)
    qint64 m_dataBytes = 0;
    bool m_rf64 = false;
    QString m_error;
    std::vector<char> m_conv;
};

// Everything the reader found.
struct BwfInfo {
    bool ok = false;
    QString error;
    bool rf64 = false;
    QStringList chunks;             // ids in file order ("fmt ", "bext", …)
    quint32 riffSize32 = 0;
    quint64 ds64Riff = 0, ds64Data = 0, ds64Samples = 0;
    quint16 formatTag = 0;          // 0xFFFE extensible
    quint16 subFormat = 0;          // 1 PCM, 3 float (from the GUID)
    quint32 channelMask = 0;
    BwfFormat format;
    bool hasBext = false;
    BextData bext;
    QByteArray ixml;                // trimmed of the padding
    InfoList info;
    QVector<CuePoint> cues;
    qint64 dataOffset = -1;         // payload
    qint64 dataBytes = 0;           // from the header (ds64 when RF64)
    qint64 frames = 0;
    // Where things are (chunk headers), for recovery.
    qint64 dataChunkOffset = -1, ixmlChunkOffset = -1, ixmlChunkSize = 0, bextChunkOffset = -1;
    qint64 fileSize = 0;
};

class BwfReader {
public:
    static BwfInfo read(const QString &path);
    // Frames as floats (24-bit → /8388608).
    static bool readFrames(const QString &path, const BwfInfo &info, qint64 start, qint64 frames,
                           std::vector<float> *out);
    // Raw 24-bit integers (exactness tests).
    static bool readInt24(const QString &path, const BwfInfo &info, qint64 start, qint64 frames,
                          std::vector<qint32> *out);
};

} // namespace quewi::record
