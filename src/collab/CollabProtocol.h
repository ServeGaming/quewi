#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <deque>
#include <optional>

class QIODevice;

namespace quewi::collab {

// Wire format (docs/dev/collaboration.md): every frame is
//   u32 length (big-endian, counts kind + body), u8 kind, body
// kind 0: body = UTF-8 compact JSON object (has "op")
// kind 1: body = u16 headerLen (BE), header JSON {path, offset, total}, bytes
namespace Protocol {

constexpr int     kVersion        = 1;
constexpr quint16 kDefaultPort    = 53560;   // TCP, the host listens here (or the next free)
constexpr quint16 kBeaconPort     = 53561;   // UDP broadcast
constexpr qint64  kMaxFrame       = 64LL * 1024 * 1024;
constexpr qint64  kFileChunk      = 256 * 1024;
constexpr int     kBeaconMs       = 1000;
constexpr int     kHostStaleMs    = 4000;    // a beacon older than this = gone

struct Frame {
    enum Kind : quint8 { Json = 0, FileChunk = 1 };
    Kind        kind = Json;
    QJsonObject json;      // kind Json: the message; kind FileChunk: the header
    QByteArray  data;      // kind FileChunk: the bytes
};

QByteArray encodeJson(const QJsonObject &msg);
QByteArray encodeFileChunk(const QJsonObject &header, const QByteArray &bytes);

// Incremental decoder for a TCP stream.
class Decoder {
public:
    // Append what arrived. Returns false if the stream is broken (frame too
    // big, bad JSON, unknown kind): close the connection.
    bool feed(const QByteArray &bytes);
    // Next complete frame, if any.
    std::optional<Frame> next();
    QString error() const { return m_error; }
    // Largest frame accepted (default kMaxFrame). The host keeps this small
    // until a guest has joined.
    void setMaxFrame(qint64 bytes) { m_max = bytes; }
private:
    bool fail(const QString &why);
    QByteArray m_buf;
    std::deque<Frame> m_frames;
    QString    m_error;
    bool       m_broken = false;
    qint64     m_max = kMaxFrame;
};

QJsonObject makeBeacon(const QString &computerName, const QString &showName, quint16 tcpPort);
// Parses a beacon datagram; nullopt if it isn't one of ours.
struct Beacon { QString name; QString show; quint16 port = 0; };
std::optional<Beacon> parseBeacon(const QByteArray &datagram);

} // namespace Protocol
} // namespace quewi::collab
