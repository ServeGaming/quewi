#include "audio/WavReader.h"

#include <QCoreApplication>
#include <QFile>
#include <QHash>
#include <QIODevice>

#include <cstring>
#include <limits>

namespace quewi::audio::wav {

namespace {

quint16 le16(const char *p) { return quint16(quint8(p[0]) | (quint16(quint8(p[1])) << 8)); }
quint32 le32(const char *p) { return quint32(le16(p)) | (quint32(le16(p + 2)) << 16); }
quint64 le64(const char *p) { return quint64(le32(p)) | (quint64(le32(p + 4)) << 32); }

bool plausibleId(const char *p)
{
    for (int i = 0; i < 4; ++i) {
        const quint8 c = quint8(p[i]);
        if (c < 0x20 || c > 0x7E) return false;
    }
    return true;
}

QString tr(const char *s) { return QCoreApplication::translate("WavReader", s); }

Layout malformed(Layout l, const QString &why)
{
    l.probe = Probe::Malformed;
    l.error = why;
    return l;
}

} // namespace

QByteArray standardGuidTail()
{
    return QByteArray::fromHex("00001000800000aa00389b71");
}

bool sniff(const QByteArray &h)
{
    if (h.size() < 12) return false;
    const QByteArray id = h.left(4);
    return (id == "RIFF" || id == "RF64" || id == "BW64") && h.mid(8, 4) == "WAVE";
}

Layout probe(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        Layout l;   // can't even read it: let the caller's normal path report that
        return l;
    }
    return probe(f);
}

Layout probe(QIODevice &dev)
{
    Layout l;
    l.fileSize = dev.size();
    if (!dev.seek(0)) return l;
    const QByteArray head = dev.read(12);
    if (!sniff(head)) return l;                 // NotWav
    l.rf64 = head.left(4) != "RIFF";

    // ds64 sizes (RF64/BW64): the data size, and a table for any other chunk
    // whose 32-bit size is 0xFFFFFFFF.
    quint64 ds64Data = 0;
    bool haveDs64 = false;
    QHash<QByteArray, quint64> ds64Table;

    QByteArray fmt;
    bool haveFmt = false, haveData = false;
    qint64 off = 12;
    while (off + 8 <= l.fileSize) {
        if (!dev.seek(off)) break;
        const QByteArray ch = dev.read(8);
        if (ch.size() < 8 || !plausibleId(ch.constData())) break;
        const QByteArray id = ch.left(4);
        const quint32 size32 = le32(ch.constData() + 4);
        quint64 size = size32;
        const qint64 payload = off + 8;
        const qint64 avail = l.fileSize - payload;

        if (l.rf64 && size32 == 0xFFFFFFFFu) {
            if (id == "data" && haveDs64) size = ds64Data;
            else if (ds64Table.contains(id)) size = ds64Table.value(id);
        }

        if (id == "data") {
            haveData = true;
            l.dataOffset = payload;
            qint64 declared = qint64(qMin<quint64>(size, quint64(std::numeric_limits<qint64>::max() / 2)));
            if (!l.rf64 && size32 == 0xFFFFFFFFu) {
                declared = avail;                   // streamed: "to the end"
            } else if (declared == 0 && avail >= 8) {
                // A size never patched (a take cut off by a crash): if what
                // follows isn't a chunk, it's audio.
                const QByteArray next = dev.read(8);
                if (next.size() < 8 || !plausibleId(next.constData())) declared = avail;
            }
            if (declared > avail) {
                l.truncated = true;
                declared = avail;
            }
            l.dataBytes = declared;
            if (haveFmt || declared >= avail) break;   // nothing more we need
            off = payload + declared + (declared & 1);
            continue;
        }

        if (qint64(size) > avail) break;            // a chunk cut short: stop here
        if (id == "ds64" && l.rf64 && size >= 24) {
            const QByteArray p = dev.read(qint64(qMin<quint64>(size, 28 + 12 * 256)));
            if (p.size() >= 24) {
                ds64Data = le64(p.constData() + 8);
                haveDs64 = true;
            }
            if (p.size() >= 28) {
                const quint32 n = le32(p.constData() + 24);
                for (quint32 i = 0; i < n && 28 + qint64(i + 1) * 12 <= p.size(); ++i) {
                    const char *e = p.constData() + 28 + i * 12;
                    ds64Table.insert(QByteArray(e, 4), le64(e + 4));
                }
            }
        } else if (id == "fmt " && !haveFmt) {
            fmt = dev.read(qint64(qMin<quint64>(size, 4096)));
            haveFmt = true;
            l.fmtChunkOffset = off;
            l.fmtChunkSize = quint32(qMin<quint64>(size, 0xFFFFFFFFu));
            if (haveData) break;
        }
        const qint64 next = payload + qint64(size) + qint64(size & 1);
        if (next <= off) break;
        off = next;
    }

    if (!haveFmt) return malformed(l, tr("it has no format chunk"));
    if (fmt.size() < 16) return malformed(l, tr("its format chunk is too short"));

    const char *p = fmt.constData();
    l.formatTag     = le16(p);
    l.channels      = le16(p + 2);
    l.sampleRate    = int(qMin<quint32>(le32(p + 4), 0x7FFFFFFFu));
    l.blockAlign    = le16(p + 12);
    l.bitsPerSample = le16(p + 14);
    if (l.channels <= 0 || l.sampleRate <= 0 || l.blockAlign <= 0)
        return malformed(l, tr("its format chunk says %1 channels at %2 Hz")
                                .arg(l.channels).arg(l.sampleRate));

    l.subFormat = l.formatTag;
    if (l.formatTag == 0xFFFE) {
        l.extensible = true;
        // cbSize-based: the 22 extension bytes must be there; anything after
        // them (quewi 1.4.0 wrote two extra GUID bytes) is ignored.
        if (fmt.size() < 40 || le16(p + 16) < 22)
            return malformed(l, tr("its extended format header is too short"));
        const char *guid = p + 24;
        // The sub-format's codec is the GUID's first two bytes (Data1).
        l.subFormat = le16(guid);
        l.standardGuid = le16(guid + 2) == 0
                      && QByteArray(guid + 4, 12) == standardGuidTail();
        if (l.subFormat != 1 && l.subFormat != 3) {
            if (!l.standardGuid)
                return malformed(l, tr("its format GUID isn't one quewi recognises"));
            l.probe = Probe::Compressed;
            return l;
        }
    }

    if (l.subFormat != 1 && l.subFormat != 3) {
        if (l.subFormat == 0) return malformed(l, tr("its format is marked unknown"));
        if (!haveData) return malformed(l, tr("there's no audio in it"));
        l.probe = Probe::Compressed;              // ADPCM, MP3-in-WAV, A-law, …
        return l;
    }

    if (l.blockAlign % l.channels != 0)
        return malformed(l, tr("its frame size doesn't match its channel count"));
    l.bytesPerSample = l.blockAlign / l.channels;
    if (l.bitsPerSample > l.bytesPerSample * 8 || l.bitsPerSample <= 0)
        return malformed(l, tr("its bit depth doesn't match its frame size"));

    if (l.subFormat == 1) {
        switch (l.bytesPerSample) {
        case 1: l.sample = SampleType::U8;  break;
        case 2: l.sample = SampleType::S16; break;
        case 3: l.sample = SampleType::S24; break;
        case 4: l.sample = SampleType::S32; break;
        default:
            return malformed(l, tr("it's %1-bit PCM").arg(l.bytesPerSample * 8));
        }
    } else {
        switch (l.bytesPerSample) {
        case 4: l.sample = SampleType::F32; break;
        case 8: l.sample = SampleType::F64; break;
        default:
            return malformed(l, tr("it's %1-bit floating point").arg(l.bytesPerSample * 8));
        }
    }

    if (!haveData) return malformed(l, tr("there's no audio in it"));
    l.frames = l.dataBytes / l.blockAlign;
    l.dataBytes = l.frames * l.blockAlign;
    l.probe = Probe::Native;
    return l;
}

void toFloat(const char *s, qint64 frames, const Layout &l, float *o)
{
    const qint64 n = frames * l.channels;
    switch (l.sample) {
    case SampleType::U8:
        for (qint64 i = 0; i < n; ++i) o[i] = (float(quint8(s[i])) - 128.0f) / 128.0f;
        break;
    case SampleType::S16:
        for (qint64 i = 0; i < n; ++i) o[i] = float(qint16(le16(s + i * 2))) / 32768.0f;
        break;
    case SampleType::S24:
        for (qint64 i = 0; i < n; ++i, s += 3) {
            qint32 v = qint32(quint32(quint8(s[0])) | (quint32(quint8(s[1])) << 8)
                              | (quint32(quint8(s[2])) << 16));
            if (v & 0x800000) v -= 0x1000000;
            o[i] = float(v) / 8388608.0f;
        }
        break;
    case SampleType::S32:
        for (qint64 i = 0; i < n; ++i)
            o[i] = float(double(qint32(le32(s + i * 4))) / 2147483648.0);
        break;
    case SampleType::F32:
        std::memcpy(o, s, size_t(n) * sizeof(float));
        break;
    case SampleType::F64:
        for (qint64 i = 0; i < n; ++i) {
            double v;
            std::memcpy(&v, s + i * 8, 8);
            o[i] = float(v);
        }
        break;
    }
}

} // namespace quewi::audio::wav
