#include "collab/CollabProtocol.h"

#include <QJsonDocument>
#include <QtEndian>
#include <QJsonObject>

namespace quewi::collab::Protocol {

namespace {

void putU32(QByteArray &b, quint32 v)
{
    char t[4];
    qToBigEndian<quint32>(v, t);
    b.append(t, 4);
}

} // namespace

QByteArray encodeJson(const QJsonObject &msg)
{
    const QByteArray body = QJsonDocument(msg).toJson(QJsonDocument::Compact);
    QByteArray out;
    out.reserve(5 + body.size());
    putU32(out, quint32(1 + body.size()));
    out.append(char(Frame::Json));
    out.append(body);
    return out;
}

QByteArray encodeFileChunk(const QJsonObject &header, const QByteArray &bytes)
{
    const QByteArray h = QJsonDocument(header).toJson(QJsonDocument::Compact);
    QByteArray out;
    out.reserve(7 + h.size() + bytes.size());
    putU32(out, quint32(1 + 2 + h.size() + bytes.size()));
    out.append(char(Frame::FileChunk));
    char t[2];
    qToBigEndian<quint16>(quint16(h.size()), t);
    out.append(t, 2);
    out.append(h);
    out.append(bytes);
    return out;
}

bool Decoder::fail(const QString &why)
{
    m_broken = true;
    m_error = why;
    m_buf.clear();
    return false;
}

bool Decoder::feed(const QByteArray &bytes)
{
    if (m_broken) return false;
    m_buf.append(bytes);

    qsizetype pos = 0;
    while (m_buf.size() - pos >= 4) {
        const quint32 len = qFromBigEndian<quint32>(m_buf.constData() + pos);
        if (len < 1 || qint64(len) > m_max)
            return fail(QStringLiteral("frame size %1 not allowed").arg(len));
        if (qint64(m_buf.size() - pos) < 4 + qint64(len)) break;   // wait for the rest

        const quint8 kind = quint8(m_buf.at(pos + 4));
        const QByteArray body = m_buf.mid(pos + 5, qsizetype(len) - 1);
        pos += 4 + qsizetype(len);

        Frame f;
        if (kind == Frame::Json) {
            QJsonParseError pe;
            const auto doc = QJsonDocument::fromJson(body, &pe);
            if (pe.error != QJsonParseError::NoError || !doc.isObject())
                return fail(QStringLiteral("bad JSON frame"));
            f.kind = Frame::Json;
            f.json = doc.object();
        } else if (kind == Frame::FileChunk) {
            if (body.size() < 2) return fail(QStringLiteral("short file chunk"));
            const quint16 hl = qFromBigEndian<quint16>(body.constData());
            if (qsizetype(hl) + 2 > body.size()) return fail(QStringLiteral("bad file chunk header"));
            QJsonParseError pe;
            const auto doc = QJsonDocument::fromJson(body.mid(2, hl), &pe);
            if (pe.error != QJsonParseError::NoError || !doc.isObject())
                return fail(QStringLiteral("bad file chunk header"));
            f.kind = Frame::FileChunk;
            f.json = doc.object();
            f.data = body.mid(2 + hl);
        } else {
            return fail(QStringLiteral("unknown frame kind %1").arg(kind));
        }
        m_frames.push_back(std::move(f));
    }
    if (pos > 0) m_buf.remove(0, pos);
    return true;
}

std::optional<Frame> Decoder::next()
{
    if (m_frames.empty()) return std::nullopt;
    Frame f = std::move(m_frames.front());
    m_frames.pop_front();
    return f;
}

QJsonObject makeBeacon(const QString &computerName, const QString &showName, quint16 tcpPort)
{
    return {
        { QStringLiteral("quewiCollab"), kVersion },
        { QStringLiteral("name"), computerName },
        { QStringLiteral("show"), showName },
        { QStringLiteral("port"), int(tcpPort) },
    };
}

std::optional<Beacon> parseBeacon(const QByteArray &datagram)
{
    if (datagram.size() > 4096) return std::nullopt;
    const auto doc = QJsonDocument::fromJson(datagram);
    if (!doc.isObject()) return std::nullopt;
    const auto o = doc.object();
    if (!o.contains(QStringLiteral("quewiCollab"))) return std::nullopt;
    const int port = o.value(QStringLiteral("port")).toInt(0);
    if (port <= 0 || port > 65535) return std::nullopt;
    Beacon b;
    b.name = o.value(QStringLiteral("name")).toString();
    b.show = o.value(QStringLiteral("show")).toString();
    b.port = quint16(port);
    return b;
}

} // namespace quewi::collab::Protocol
