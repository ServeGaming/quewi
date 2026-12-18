#include "record/BwfFile.h"

#include <QHash>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace quewi::record {

namespace {

void put16(QByteArray &b, quint16 v)
{
    b.append(char(v & 0xFF));
    b.append(char((v >> 8) & 0xFF));
}
void put32(QByteArray &b, quint32 v)
{
    for (int i = 0; i < 4; ++i) b.append(char((v >> (8 * i)) & 0xFF));
}
void put64(QByteArray &b, quint64 v)
{
    for (int i = 0; i < 8; ++i) b.append(char((v >> (8 * i)) & 0xFF));
}
quint16 get16(const char *p)
{
    return quint16(quint8(p[0]) | (quint16(quint8(p[1])) << 8));
}
quint32 get32(const char *p)
{
    return quint32(quint8(p[0])) | (quint32(quint8(p[1])) << 8) | (quint32(quint8(p[2])) << 16)
         | (quint32(quint8(p[3])) << 24);
}
quint64 get64(const char *p)
{
    return quint64(get32(p)) | (quint64(get32(p + 4)) << 32);
}

// UTF-8, cut to `n` bytes on a character boundary, NUL padded.
QByteArray fixedText(const QString &s, int n)
{
    QByteArray u = s.toUtf8();
    if (u.size() > n) {
        int cut = n;
        while (cut > 0 && (quint8(u[cut]) & 0xC0) == 0x80) --cut;   // don't split a character
        u.truncate(cut);
    }
    u.append(QByteArray(n - u.size(), '\0'));
    return u;
}

QString readText(const char *p, int n)
{
    int len = 0;
    while (len < n && p[len] != '\0') ++len;
    return QString::fromUtf8(p, len);
}

// A string sub-chunk (INFO / labl / note body): text, NUL, even.
QByteArray zstr(const QString &s)
{
    QByteArray b = s.toUtf8();
    b.append('\0');
    return b;
}

QByteArray chunk(const char id[4], const QByteArray &payload)
{
    QByteArray c(id, 4);
    put32(c, quint32(payload.size()));
    c.append(payload);
    if (payload.size() & 1) c.append('\0');
    return c;
}

bool plausibleId(const char *p)
{
    for (int i = 0; i < 4; ++i) {
        const quint8 c = quint8(p[i]);
        if (c < 0x20 || c > 0x7E) return false;
    }
    return true;
}

// KSDATAFORMAT_SUBTYPE_PCM / _IEEE_FLOAT = {0000000X-0000-0010-8000-00AA00389B71}:
// the format tag (put32) and these 12 bytes. (It had two zero bytes too many —
// a 50-byte fmt chunk with a GUID FFmpeg and other readers reject.)
const QByteArray kGuidTail = QByteArray::fromHex("00001000800000aa00389b71");

} // namespace

// ─── bext ─────────────────────────────────────────────────────────────────

QByteArray BextData::toPayload() const
{
    QByteArray p;
    p.reserve(kFixedSize + codingHistory.size() + 2);
    p += fixedText(description, 256);
    p += fixedText(originator, 32);
    p += fixedText(originatorReference, 32);
    p += fixedText(originationDate, 10);
    p += fixedText(originationTime, 8);
    put32(p, quint32(timeReference & 0xFFFFFFFFu));
    put32(p, quint32(timeReference >> 32));
    put16(p, version);
    QByteArray u = umid.left(64);
    u.append(QByteArray(64 - u.size(), '\0'));
    p += u;
    put16(p, quint16(loudnessValue));
    put16(p, quint16(loudnessRange));
    put16(p, quint16(maxTruePeakLevel));
    put16(p, quint16(maxMomentaryLoudness));
    put16(p, quint16(maxShortTermLoudness));
    p.append(QByteArray(180, '\0'));
    p += codingHistory.toLatin1();
    if (p.size() & 1) p.append('\0');
    return p;
}

BextData BextData::fromPayload(const QByteArray &p)
{
    BextData b;
    if (p.size() < kFixedSize) return b;
    const char *d = p.constData();
    b.description = readText(d, 256);
    b.originator = readText(d + 256, 32);
    b.originatorReference = readText(d + 288, 32);
    b.originationDate = readText(d + 320, 10);
    b.originationTime = readText(d + 330, 8);
    b.timeReference = quint64(get32(d + 338)) | (quint64(get32(d + 342)) << 32);
    b.version = get16(d + 346);
    b.umid = p.mid(348, 64);
    b.loudnessValue = qint16(get16(d + 412));
    b.loudnessRange = qint16(get16(d + 414));
    b.maxTruePeakLevel = qint16(get16(d + 416));
    b.maxMomentaryLoudness = qint16(get16(d + 418));
    b.maxShortTermLoudness = qint16(get16(d + 420));
    b.codingHistory = readText(d + kFixedSize, int(p.size()) - kFixedSize);
    return b;
}

// ─── Writer ───────────────────────────────────────────────────────────────

BwfWriter::BwfWriter() = default;

BwfWriter::~BwfWriter()
{
    if (m_file.isOpen()) m_file.close();
}

bool BwfWriter::fail(const QString &what)
{
    m_error = what;
    if (m_file.error() != QFileDevice::NoError && !m_file.errorString().isEmpty())
        m_error += QStringLiteral(" (%1)").arg(m_file.errorString());
    return false;
}

bool BwfWriter::open(const QString &path, const BwfFormat &fmt, const BextData &bext,
                     const QByteArray &ixml, int ixmlReserve, const InfoList &info, QString *error)
{
    m_error.clear();
    m_fmt = fmt;
    m_dataBytes = 0;
    m_rf64 = false;
    m_file.setFileName(path);
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        fail(QStringLiteral("Couldn't create %1").arg(path));
        if (error) *error = m_error;
        return false;
    }

    QByteArray h("RIFF");
    put32(h, 0);
    h += "WAVE";

    // ds64 slot: riff64, data64, sampleCount64, table length.
    m_ds64Offset = h.size();
    h += chunk("JUNK", QByteArray(28, '\0'));

    QByteArray f;
    put16(f, 0xFFFE);
    put16(f, quint16(fmt.channels));
    put32(f, quint32(fmt.sampleRate));
    put32(f, quint32(fmt.sampleRate) * quint32(fmt.blockAlign()));
    put16(f, quint16(fmt.blockAlign()));
    put16(f, quint16(fmt.bitsPerSample()));
    put16(f, 22);
    put16(f, quint16(fmt.bitsPerSample()));
    put32(f, 0);                                    // dwChannelMask: stems, not speakers
    put32(f, fmt.isFloat ? 3u : 1u);
    f += kGuidTail;
    h += chunk("fmt ", f);

    m_bextOffset = h.size();
    h += chunk("bext", bext.toPayload());

    m_ixmlReserve = qMax<qint64>(ixmlReserve, ixml.size());
    if (m_ixmlReserve & 1) ++m_ixmlReserve;
    m_ixmlOffset = h.size();
    QByteArray x = ixml;
    x.append(QByteArray(int(m_ixmlReserve - x.size()), ' '));
    h += chunk("iXML", x);

    if (!info.isEmpty()) {
        QByteArray l("INFO");
        for (const auto &e : info) {
            if (e.second.isEmpty()) continue;
            l += chunk(e.first.left(4).constData(), zstr(e.second));
        }
        h += chunk("LIST", l);
    }

    // JUNK so the audio starts on a 4 KiB boundary.
    qint64 need = (4096 - (h.size() + 8) % 4096) % 4096;
    if (need > 0 && need < 8) need += 4096;
    if (need > 0) h += chunk("JUNK", QByteArray(int(need - 8), '\0'));

    m_dataOffset = h.size();
    h += "data";
    put32(h, 0);

    if (m_file.write(h) != h.size()) {
        fail(QStringLiteral("Couldn't write the header"));
        if (error) *error = m_error;
        m_file.close();
        return false;
    }
    if (!patchSizes()) {
        if (error) *error = m_error;
        return false;
    }
    return true;
}

bool BwfWriter::openExisting(const QString &path, QString *error)
{
    m_error.clear();
    const BwfInfo info = BwfReader::read(path);
    if (info.dataChunkOffset < 0 || info.format.blockAlign() <= 0) {
        m_error = info.error.isEmpty() ? QStringLiteral("No audio data found in %1").arg(path) : info.error;
        if (error) *error = m_error;
        return false;
    }
    m_fmt = info.format;
    m_rf64 = info.rf64;
    m_ds64Offset = 12;
    m_bextOffset = info.bextChunkOffset;
    m_ixmlOffset = info.ixmlChunkOffset;
    m_ixmlReserve = info.ixmlChunkOffset >= 0 ? info.ixmlChunkSize : 0;
    m_dataOffset = info.dataChunkOffset;

    const qint64 payload = m_dataOffset + 8;
    const qint64 align = m_fmt.blockAlign();
    qint64 bytes = ((info.fileSize - payload) / align) * align;

    // A take that got as far as writing its trailing chunks: the header's
    // data size is exact (finalize patches it first) and a chunk follows.
    QFile f(path);
    if (info.dataBytes > 0 && f.open(QIODevice::ReadOnly)) {
        const qint64 next = payload + info.dataBytes + (info.dataBytes & 1);
        if (next + 8 <= info.fileSize && f.seek(next)) {
            const QByteArray id = f.read(4);
            if (id == "cue " || id == "LIST" || id == "iXML" || id == "JUNK")
                bytes = info.dataBytes;
        }
        f.close();
    }
    if (bytes < 0) bytes = 0;

    m_file.setFileName(path);
    if (!m_file.open(QIODevice::ReadWrite)) {
        fail(QStringLiteral("Couldn't open %1").arg(path));
        if (error) *error = m_error;
        return false;
    }
    m_dataBytes = bytes;
    if (!m_file.resize(payload + bytes) || !m_file.seek(payload + bytes)) {
        fail(QStringLiteral("Couldn't trim %1").arg(path));
        if (error) *error = m_error;
        m_file.close();
        return false;
    }
    return true;
}

bool BwfWriter::writeFrames(const float *in, qint64 frames)
{
    if (!m_file.isOpen()) return fail(QStringLiteral("The file isn't open"));
    if (frames <= 0) return true;
    const qint64 samples = frames * m_fmt.channels;
    const qint64 bytes = frames * m_fmt.blockAlign();
    if (m_fmt.isFloat) {
        static_assert(sizeof(float) == 4);
        if (m_file.write(reinterpret_cast<const char *>(in), bytes) != bytes)
            return fail(QStringLiteral("Couldn't write audio"));
    } else {
        m_conv.resize(size_t(bytes));
        char *o = m_conv.data();
        for (qint64 i = 0; i < samples; ++i) {
            float v = in[i];
            if (!(v == v)) v = 0.f;                      // NaN
            long iv = std::lrint(double(v) * 8388608.0);
            iv = std::clamp(iv, -8388608L, 8388607L);
            const quint32 u = quint32(iv);
            o[0] = char(u & 0xFF);
            o[1] = char((u >> 8) & 0xFF);
            o[2] = char((u >> 16) & 0xFF);
            o += 3;
        }
        if (m_file.write(m_conv.data(), bytes) != bytes)
            return fail(QStringLiteral("Couldn't write audio"));
    }
    m_dataBytes += bytes;
    return true;
}

bool BwfWriter::writeSilence(qint64 frames)
{
    if (!m_file.isOpen()) return fail(QStringLiteral("The file isn't open"));
    const qint64 chunkFrames = 4096;
    QByteArray zeros(int(chunkFrames * m_fmt.blockAlign()), '\0');
    while (frames > 0) {
        const qint64 n = qMin(frames, chunkFrames);
        const qint64 bytes = n * m_fmt.blockAlign();
        if (m_file.write(zeros.constData(), bytes) != bytes)
            return fail(QStringLiteral("Couldn't write audio"));
        m_dataBytes += bytes;
        frames -= n;
    }
    return true;
}

bool BwfWriter::writeHeaderSizes(qint64 riffSize)
{
    const qint64 pos = m_file.pos();
    QByteArray b;
    if (m_rf64) {
        if (!m_file.seek(0)) return fail(QStringLiteral("Seek failed"));
        b = "RF64";
        put32(b, 0xFFFFFFFFu);
        if (m_file.write(b) != b.size()) return fail(QStringLiteral("Couldn't write the header"));
        b = "ds64";
        put32(b, 28);
        put64(b, quint64(riffSize));
        put64(b, quint64(m_dataBytes));
        put64(b, quint64(framesWritten()));
        put32(b, 0);
        if (!m_file.seek(m_ds64Offset) || m_file.write(b) != b.size())
            return fail(QStringLiteral("Couldn't write ds64"));
        b.clear();
        put32(b, 0xFFFFFFFFu);
        if (!m_file.seek(m_dataOffset + 4) || m_file.write(b) != b.size())
            return fail(QStringLiteral("Couldn't write the data size"));
    } else {
        b.clear();
        put32(b, quint32(riffSize));
        if (!m_file.seek(4) || m_file.write(b) != b.size())
            return fail(QStringLiteral("Couldn't write the RIFF size"));
        b.clear();
        put32(b, quint32(m_dataBytes));
        if (!m_file.seek(m_dataOffset + 4) || m_file.write(b) != b.size())
            return fail(QStringLiteral("Couldn't write the data size"));
    }
    if (!m_file.seek(pos)) return fail(QStringLiteral("Seek failed"));
    return true;
}

bool BwfWriter::patchSizes()
{
    if (!m_file.isOpen()) return fail(QStringLiteral("The file isn't open"));
    const qint64 end = m_dataOffset + 8 + m_dataBytes;
    const qint64 riff = end - 8;
    if (!m_rf64 && (riff > m_rf64Threshold || m_dataBytes > 0xFFFFFFFFLL)) m_rf64 = true;
    if (!writeHeaderSizes(riff)) return false;
    if (!m_file.flush()) return fail(QStringLiteral("Couldn't flush"));
    return true;
}

bool BwfWriter::patchBext(const BextData &bext)
{
    if (!m_file.isOpen() || m_bextOffset < 0) return fail(QStringLiteral("No bext chunk"));
    // Only the fixed part: the coding history (and so the chunk size) stays.
    const qint64 pos = m_file.pos();
    const QByteArray p = bext.toPayload();
    if (!m_file.seek(m_bextOffset + 8) || m_file.write(p.constData(), BextData::kFixedSize) != BextData::kFixedSize)
        return fail(QStringLiteral("Couldn't rewrite bext"));
    if (!m_file.seek(pos)) return fail(QStringLiteral("Seek failed"));
    return true;
}

bool BwfWriter::finalize(const QVector<CuePoint> &markers, const QByteArray &finalIxml)
{
    if (!m_file.isOpen()) return fail(QStringLiteral("The file isn't open"));
    // Exact data size first: if we die below, recovery finds where the
    // trailing chunks begin.
    if (!patchSizes()) { m_file.close(); return false; }

    const qint64 end = m_dataOffset + 8 + m_dataBytes;
    if (!m_file.seek(end)) { fail(QStringLiteral("Seek failed")); m_file.close(); return false; }
    QByteArray t;
    if (m_dataBytes & 1) t.append('\0');

    if (!markers.isEmpty()) {
        QByteArray c;
        put32(c, quint32(markers.size()));
        for (const auto &m : markers) {
            put32(c, m.id);
            put32(c, m.sample);         // dwPosition
            c += "data";
            put32(c, 0);                // dwChunkStart
            put32(c, 0);                // dwBlockStart
            put32(c, m.sample);         // dwSampleOffset
        }
        t += chunk("cue ", c);

        QByteArray a("adtl");
        for (const auto &m : markers) {
            QByteArray l;
            put32(l, m.id);
            l += zstr(m.label);
            a += chunk("labl", l);
            if (!m.note.isEmpty()) {
                QByteArray n;
                put32(n, m.id);
                n += zstr(m.note);
                a += chunk("note", n);
            }
        }
        t += chunk("LIST", a);
    }

    if (!finalIxml.isEmpty()) {
        if (m_ixmlOffset >= 0 && finalIxml.size() <= m_ixmlReserve) {
            QByteArray x = finalIxml;
            x.append(QByteArray(int(m_ixmlReserve - x.size()), ' '));
            const qint64 pos = m_file.pos();
            if (!m_file.seek(m_ixmlOffset + 8) || m_file.write(x) != x.size() || !m_file.seek(pos)) {
                fail(QStringLiteral("Couldn't rewrite iXML"));
                m_file.close();
                return false;
            }
        } else {
            // Outgrew its slot: the old one becomes JUNK, the new one goes last.
            if (m_ixmlOffset >= 0) {
                const qint64 pos = m_file.pos();
                if (!m_file.seek(m_ixmlOffset) || m_file.write("JUNK", 4) != 4 || !m_file.seek(pos)) {
                    fail(QStringLiteral("Couldn't retire the old iXML"));
                    m_file.close();
                    return false;
                }
            }
            t += chunk("iXML", finalIxml);
        }
    }

    if (!t.isEmpty() && m_file.write(t) != t.size()) {
        fail(QStringLiteral("Couldn't write the markers"));
        m_file.close();
        return false;
    }
    const qint64 riff = end + t.size() - 8;
    if (!m_rf64 && (riff > m_rf64Threshold || riff > 0xFFFFFFFFLL || m_dataBytes > 0xFFFFFFFFLL))
        m_rf64 = true;
    const bool ok = writeHeaderSizes(riff) && m_file.flush();
    m_file.close();
    return ok;
}

void BwfWriter::abandon()
{
    if (m_file.isOpen()) {
        m_file.flush();
        m_file.close();
    }
}

// ─── Reader ───────────────────────────────────────────────────────────────

BwfInfo BwfReader::read(const QString &path)
{
    BwfInfo r;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        r.error = QStringLiteral("Couldn't open %1").arg(path);
        return r;
    }
    r.fileSize = f.size();
    const QByteArray head = f.read(12);
    if (head.size() < 12 || (head.left(4) != "RIFF" && head.left(4) != "RF64") || head.mid(8, 4) != "WAVE") {
        r.error = QStringLiteral("Not a WAV file");
        return r;
    }
    r.rf64 = head.left(4) == "RF64";
    r.riffSize32 = get32(head.constData() + 4);

    QHash<quint32, QString> labels, notes;
    bool haveFmt = false;
    qint64 off = 12;
    while (off + 8 <= r.fileSize) {
        if (!f.seek(off)) break;
        const QByteArray ch = f.read(8);
        if (ch.size() < 8 || !plausibleId(ch.constData())) break;
        const QByteArray id = ch.left(4);
        quint64 size = get32(ch.constData() + 4);
        r.chunks << QString::fromLatin1(id);
        const qint64 payload = off + 8;

        if (id == "data") {
            r.dataChunkOffset = off;
            r.dataOffset = payload;
            if (r.rf64 && size == 0xFFFFFFFFu) size = r.ds64Data;
            r.dataBytes = qint64(size);
        } else {
            if (qint64(payload + size) > r.fileSize) break;   // truncated / not a chunk
            const QByteArray p = f.read(qint64(size));
            if (id == "ds64" && p.size() >= 24) {
                r.ds64Riff = get64(p.constData());
                r.ds64Data = get64(p.constData() + 8);
                r.ds64Samples = get64(p.constData() + 16);
            } else if (id == "fmt " && p.size() >= 16) {
                r.formatTag = get16(p.constData());
                r.format.channels = get16(p.constData() + 2);
                r.format.sampleRate = int(get32(p.constData() + 4));
                const int bits = get16(p.constData() + 14);
                quint16 sub = r.formatTag;
                if (r.formatTag == 0xFFFE && p.size() >= 40) {
                    r.channelMask = get32(p.constData() + 20);
                    sub = get16(p.constData() + 24);
                }
                r.subFormat = sub;
                r.format.isFloat = (sub == 3);
                if (!r.format.isFloat && bits != 24) {
                    r.error = QStringLiteral("Only 24-bit PCM / 32-bit float are read");
                }
                haveFmt = true;
            } else if (id == "bext") {
                r.hasBext = true;
                r.bextChunkOffset = off;
                r.bext = BextData::fromPayload(p);
            } else if (id == "iXML") {
                r.ixmlChunkOffset = off;
                r.ixmlChunkSize = qint64(size);
                QByteArray x = p;
                while (!x.isEmpty() && (x.back() == ' ' || x.back() == '\0' || x.back() == '\n' || x.back() == '\r'))
                    x.chop(1);
                r.ixml = x;
            } else if (id == "LIST" && p.size() >= 4) {
                const QByteArray type = p.left(4);
                int o = 4;
                while (o + 8 <= p.size()) {
                    const QByteArray sid = p.mid(o, 4);
                    const int ssize = int(get32(p.constData() + o + 4));
                    if (ssize < 0 || o + 8 + ssize > p.size()) break;
                    const QByteArray body = p.mid(o + 8, ssize);
                    if (type == "INFO") {
                        r.info.append({ sid, readText(body.constData(), int(body.size())) });
                    } else if (type == "adtl" && body.size() >= 4) {
                        const quint32 cid = get32(body.constData());
                        const QString text = readText(body.constData() + 4, int(body.size()) - 4);
                        if (sid == "labl") labels.insert(cid, text);
                        else if (sid == "note") notes.insert(cid, text);
                    }
                    o += 8 + ssize + (ssize & 1);
                }
            } else if (id == "cue " && p.size() >= 4) {
                const quint32 n = get32(p.constData());
                for (quint32 i = 0; i < n && 4 + qint64(i + 1) * 24 <= p.size(); ++i) {
                    const char *c = p.constData() + 4 + i * 24;
                    CuePoint cp;
                    cp.id = get32(c);
                    cp.sample = get32(c + 20);
                    r.cues.append(cp);
                }
            }
        }
        off = payload + qint64(size) + qint64(size & 1);
    }
    for (auto &c : r.cues) {
        c.label = labels.value(c.id);
        c.note = notes.value(c.id);
    }
    if (!haveFmt || r.dataOffset < 0) {
        if (r.error.isEmpty()) r.error = QStringLiteral("Missing fmt or data chunk");
        r.ok = false;
        return r;
    }
    const int align = r.format.blockAlign();
    r.frames = align > 0 ? r.dataBytes / align : 0;
    r.ok = r.error.isEmpty();
    return r;
}

bool BwfReader::readFrames(const QString &path, const BwfInfo &info, qint64 start, qint64 frames,
                           std::vector<float> *out)
{
    if (!out || info.dataOffset < 0) return false;
    const int align = info.format.blockAlign();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || !f.seek(info.dataOffset + start * align)) return false;
    const QByteArray b = f.read(frames * align);
    const qint64 got = b.size() / align;
    const qint64 samples = got * info.format.channels;
    out->resize(size_t(samples));
    const char *p = b.constData();
    if (info.format.isFloat) {
        std::memcpy(out->data(), p, size_t(samples) * sizeof(float));
    } else {
        for (qint64 i = 0; i < samples; ++i, p += 3) {
            qint32 v = qint32(quint32(quint8(p[0])) | (quint32(quint8(p[1])) << 8) | (quint32(quint8(p[2])) << 16));
            if (v & 0x800000) v -= 0x1000000;
            (*out)[size_t(i)] = float(v) / 8388608.f;
        }
    }
    return got == frames;
}

bool BwfReader::readInt24(const QString &path, const BwfInfo &info, qint64 start, qint64 frames,
                          std::vector<qint32> *out)
{
    if (!out || info.dataOffset < 0 || info.format.isFloat) return false;
    const int align = info.format.blockAlign();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || !f.seek(info.dataOffset + start * align)) return false;
    const QByteArray b = f.read(frames * align);
    const qint64 got = b.size() / align;
    const qint64 samples = got * info.format.channels;
    out->resize(size_t(samples));
    const char *p = b.constData();
    for (qint64 i = 0; i < samples; ++i, p += 3) {
        qint32 v = qint32(quint32(quint8(p[0])) | (quint32(quint8(p[1])) << 8) | (quint32(quint8(p[2])) << 16));
        if (v & 0x800000) v -= 0x1000000;
        (*out)[size_t(i)] = v;
    }
    return got == frames;
}

} // namespace quewi::record
