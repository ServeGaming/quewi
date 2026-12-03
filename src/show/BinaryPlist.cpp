#include "show/BinaryPlist.h"

#include <QDate>
#include <QDateTime>
#include <QList>
#include <QTime>
#include <QTimeZone>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>

namespace quewi::show::bplist {

namespace {

constexpr int kMaxDepth = 256;

class Parser {
public:
    Parser(const QByteArray &d, QString *err) : m_d(d), m_err(err) {}

    QVariant run()
    {
        const qint64 size = m_d.size();
        if (size < 8 + 32 || !m_d.startsWith("bplist"))
            return fail(QStringLiteral("Not a binary property list."));
        if (m_d.mid(6, 2) != "00")
            return fail(QStringLiteral("Unsupported property list version."));

        const auto *t = reinterpret_cast<const uchar *>(m_d.constData()) + size - 32;
        m_offSize = t[6];
        m_refSize = t[7];
        m_numObjects = be(t + 8, 8);
        const quint64 top = be(t + 16, 8);
        m_tableOffset = be(t + 24, 8);

        if (m_offSize < 1 || m_offSize > 8 || m_refSize < 1 || m_refSize > 8)
            return fail(QStringLiteral("Corrupt property list trailer."));
        if (m_numObjects == 0 || m_numObjects > static_cast<quint64>(size))
            return fail(QStringLiteral("Corrupt property list (object count)."));
        if (top >= m_numObjects)
            return fail(QStringLiteral("Corrupt property list (top object)."));
        if (m_tableOffset < 8 || m_tableOffset > static_cast<quint64>(size) - 32)
            return fail(QStringLiteral("Corrupt property list (offset table)."));
        // The table must fit between its start and the trailer.
        if (m_numObjects > (static_cast<quint64>(size) - 32 - m_tableOffset) / static_cast<quint64>(m_offSize))
            return fail(QStringLiteral("Corrupt property list (offset table size)."));
        if (m_refSize < 8 && m_numObjects > (quint64(1) << (8 * m_refSize)))
            return fail(QStringLiteral("Corrupt property list (reference size)."));

        m_state.assign(static_cast<size_t>(m_numObjects), 0);
        m_memo.resize(static_cast<qsizetype>(m_numObjects));
        QVariant v = object(top, 0);
        if (m_failed) return {};
        return v;
    }

private:
    QVariant fail(const QString &msg)
    {
        if (!m_failed && m_err) *m_err = msg;
        m_failed = true;
        return {};
    }

    static quint64 be(const uchar *p, int n)
    {
        quint64 v = 0;
        for (int i = 0; i < n; ++i) v = (v << 8) | p[i];
        return v;
    }

    // [pos, pos+len) lies inside the object area (before the trailer).
    bool inRange(quint64 pos, quint64 len) const
    {
        const quint64 limit = static_cast<quint64>(m_d.size()) - 32;
        return pos <= limit && len <= limit - pos;
    }

    const uchar *at(quint64 pos) const { return reinterpret_cast<const uchar *>(m_d.constData()) + pos; }

    // Reads the length of a variable-size object: the low nibble, or (when it
    // is 0xF) an integer object that follows. Advances `pos` past that integer.
    bool readLength(quint8 nib, quint64 &pos, quint64 &len)
    {
        if (nib != 0xF) { len = nib; return true; }
        if (!inRange(pos, 1)) { fail(QStringLiteral("Corrupt property list (length).")); return false; }
        const uchar m = *at(pos);
        if ((m & 0xF0) != 0x10 || (m & 0x0F) > 3) { fail(QStringLiteral("Corrupt property list (length marker).")); return false; }
        const int n = 1 << (m & 0x0F);
        if (!inRange(pos + 1, static_cast<quint64>(n))) { fail(QStringLiteral("Corrupt property list (length size).")); return false; }
        len = be(at(pos + 1), n);
        pos += 1 + static_cast<quint64>(n);
        if (len > static_cast<quint64>(m_d.size())) { fail(QStringLiteral("Corrupt property list (length).")); return false; }
        return true;
    }

    QVariant object(quint64 index, int depth)
    {
        if (m_failed) return {};
        if (index >= m_numObjects) return fail(QStringLiteral("Corrupt property list (bad object reference)."));
        const auto idx = static_cast<size_t>(index);
        if (m_state[idx] == 2) return m_memo[static_cast<qsizetype>(index)];
        if (m_state[idx] == 1) return fail(QStringLiteral("Corrupt property list (an object contains itself)."));
        if (depth > kMaxDepth) return fail(QStringLiteral("Property list is nested too deeply."));
        m_state[idx] = 1;
        QVariant v = decode(index, depth);
        m_state[idx] = 2;
        if (!m_failed) m_memo[static_cast<qsizetype>(index)] = v;
        return v;
    }

    QVariant decode(quint64 index, int depth)
    {
        const quint64 offPos = m_tableOffset + index * static_cast<quint64>(m_offSize);
        const quint64 off = be(at(offPos), m_offSize);
        if (off < 8 || !inRange(off, 1)) return fail(QStringLiteral("Corrupt property list (object offset)."));
        quint64 pos = off;
        const uchar marker = *at(pos++);
        const quint8 hi = marker >> 4, lo = marker & 0x0F;

        switch (hi) {
        case 0x0:
            if (lo == 0x0 || lo == 0xF) return {};
            if (lo == 0x8) return false;
            if (lo == 0x9) return true;
            return fail(QStringLiteral("Corrupt property list (unknown simple value)."));
        case 0x1: {
            if (lo > 4) return fail(QStringLiteral("Corrupt property list (integer)."));
            const int n = 1 << lo;
            if (!inRange(pos, static_cast<quint64>(n))) return fail(QStringLiteral("Corrupt property list (integer)."));
            if (n == 16) return static_cast<qlonglong>(be(at(pos + 8), 8));   // low 64 bits
            return static_cast<qlonglong>(be(at(pos), n));
        }
        case 0x2: {
            if (lo != 2 && lo != 3) return fail(QStringLiteral("Corrupt property list (real)."));
            const int n = 1 << lo;
            if (!inRange(pos, static_cast<quint64>(n))) return fail(QStringLiteral("Corrupt property list (real)."));
            if (n == 4) {
                const quint32 u = static_cast<quint32>(be(at(pos), 4));
                float f;
                std::memcpy(&f, &u, 4);
                return static_cast<double>(f);
            }
            const quint64 u = be(at(pos), 8);
            double dv;
            std::memcpy(&dv, &u, 8);
            return dv;
        }
        case 0x3: {
            if (lo != 3 || !inRange(pos, 8)) return fail(QStringLiteral("Corrupt property list (date)."));
            const quint64 u = be(at(pos), 8);
            double secs;
            std::memcpy(&secs, &u, 8);
            // Seconds since 2001-01-01 UTC; clamp nonsense rather than overflow.
            if (!(secs > -3.0e11 && secs < 3.0e11)) secs = 0;
            return QDateTime(QDate(2001, 1, 1), QTime(0, 0), QTimeZone::UTC)
                .addMSecs(static_cast<qint64>(secs * 1000.0));
        }
        case 0x4: {
            quint64 len;
            if (!readLength(lo, pos, len)) return {};
            if (!inRange(pos, len)) return fail(QStringLiteral("Corrupt property list (data runs past the end)."));
            return QByteArray(m_d.constData() + pos, static_cast<qsizetype>(len));
        }
        case 0x5:
        case 0x7: {
            quint64 len;
            if (!readLength(lo, pos, len)) return {};
            if (!inRange(pos, len)) return fail(QStringLiteral("Corrupt property list (string runs past the end)."));
            const QByteArray raw(m_d.constData() + pos, static_cast<qsizetype>(len));
            return hi == 0x5 ? QString::fromLatin1(raw) : QString::fromUtf8(raw);
        }
        case 0x6: {
            quint64 len;
            if (!readLength(lo, pos, len)) return {};
            if (len > static_cast<quint64>(m_d.size()) / 2 || !inRange(pos, len * 2))
                return fail(QStringLiteral("Corrupt property list (string runs past the end)."));
            QList<char16_t> units;
            units.reserve(static_cast<qsizetype>(len));
            for (quint64 i = 0; i < len; ++i) units.append(static_cast<char16_t>(be(at(pos + i * 2), 2)));
            return QString::fromUtf16(units.constData(), units.size());
        }
        case 0x8: {
            const int n = lo + 1;
            if (n > 8 || !inRange(pos, static_cast<quint64>(n))) return fail(QStringLiteral("Corrupt property list (UID)."));
            Uid u;
            u.value = be(at(pos), n);
            return QVariant::fromValue(u);
        }
        case 0xA:
        case 0xC: {
            quint64 len;
            if (!readLength(lo, pos, len)) return {};
            if (len > static_cast<quint64>(m_d.size()) || !inRange(pos, len * static_cast<quint64>(m_refSize)))
                return fail(QStringLiteral("Corrupt property list (array runs past the end)."));
            QVariantList out;
            out.reserve(static_cast<qsizetype>(len));
            for (quint64 i = 0; i < len; ++i) {
                out.append(object(be(at(pos + i * static_cast<quint64>(m_refSize)), m_refSize), depth + 1));
                if (m_failed) return {};
            }
            return out;
        }
        case 0xD: {
            quint64 len;
            if (!readLength(lo, pos, len)) return {};
            if (len > static_cast<quint64>(m_d.size()) || !inRange(pos, len * 2 * static_cast<quint64>(m_refSize)))
                return fail(QStringLiteral("Corrupt property list (dictionary runs past the end)."));
            QVariantMap out;
            const auto rs = static_cast<quint64>(m_refSize);
            for (quint64 i = 0; i < len; ++i) {
                const QVariant k = object(be(at(pos + i * rs), m_refSize), depth + 1);
                const QVariant v = object(be(at(pos + (len + i) * rs), m_refSize), depth + 1);
                if (m_failed) return {};
                out.insert(k.toString(), v);
            }
            return out;
        }
        default:
            return fail(QStringLiteral("Corrupt property list (unknown object type)."));
        }
    }

    const QByteArray &m_d;
    QString *m_err;
    bool m_failed = false;
    int m_offSize = 0, m_refSize = 0;
    quint64 m_numObjects = 0, m_tableOffset = 0;
    std::vector<quint8> m_state;   // 0 = not seen, 1 = being read, 2 = done
    QList<QVariant> m_memo;
};

} // namespace

QVariant parse(const QByteArray &data, QString *error)
{
    if (error) error->clear();
    QString localErr;
    Parser p(data, &localErr);
    QVariant v = p.run();
    if (!localErr.isEmpty()) {
        if (error) *error = localErr;
        return {};
    }
    return v;
}

} // namespace quewi::show::bplist

// ---------------------------------------------------------------------------

namespace quewi::show::keyedarchive {

namespace {

constexpr int kMaxDepth = 200;

class Decoder {
public:
    Decoder(const QVariantList &objects, QString *err) : m_objects(objects), m_err(err)
    {
        m_state.assign(static_cast<size_t>(objects.size()), 0);
        m_memo.resize(objects.size());
    }

    QVariant node(quint64 index, int depth)
    {
        if (m_failed) return {};
        if (index >= static_cast<quint64>(m_objects.size()))
            return fail(QStringLiteral("Corrupt archive (bad object reference)."));
        const auto idx = static_cast<size_t>(index);
        if (m_state[idx] == 2) return m_memo[static_cast<qsizetype>(index)];
        if (m_state[idx] == 1) return {};   // a cycle: the back reference reads as null
        if (depth > kMaxDepth) return fail(QStringLiteral("Archive is nested too deeply."));
        m_state[idx] = 1;
        QVariant v = build(m_objects.at(static_cast<qsizetype>(index)), depth);
        m_state[idx] = 2;
        m_memo[static_cast<qsizetype>(index)] = v;
        return v;
    }

    bool failed() const { return m_failed; }

private:
    QVariant fail(const QString &msg)
    {
        if (!m_failed && m_err) *m_err = msg;
        m_failed = true;
        return {};
    }

    static bool isUid(const QVariant &v) { return v.metaType() == QMetaType::fromType<bplist::Uid>(); }

    // Decodes a value found inside an object: UIDs are followed, containers are
    // walked, everything else is returned as is.
    QVariant value(const QVariant &v, int depth)
    {
        if (m_failed) return {};
        if (isUid(v)) return node(v.value<bplist::Uid>().value, depth + 1);
        if (v.metaType() == QMetaType::fromType<QVariantList>()) {
            QVariantList out;
            const auto in = v.toList();
            out.reserve(in.size());
            for (const auto &x : in) out.append(value(x, depth + 1));
            return out;
        }
        if (v.metaType() == QMetaType::fromType<QVariantMap>()) {
            QVariantMap out;
            const auto in = v.toMap();
            for (auto it = in.begin(); it != in.end(); ++it) out.insert(it.key(), value(it.value(), depth + 1));
            return out;
        }
        return v;
    }

    QVariantList refs(const QVariant &v, int depth)
    {
        QVariantList out;
        for (const auto &x : v.toList()) out.append(value(x, depth));
        return out;
    }

    QString className(const QVariant &classRef) const
    {
        if (!isUid(classRef)) return {};
        const quint64 i = classRef.value<bplist::Uid>().value;
        if (i >= static_cast<quint64>(m_objects.size())) return {};
        return m_objects.at(static_cast<qsizetype>(i)).toMap().value(QStringLiteral("$classname")).toString();
    }

    QVariant build(const QVariant &raw, int depth)
    {
        if (raw.metaType() == QMetaType::fromType<QString>() && raw.toString() == QLatin1String("$null")) return {};
        if (raw.metaType() != QMetaType::fromType<QVariantMap>()) return value(raw, depth);

        const QVariantMap o = raw.toMap();
        if (!o.contains(QStringLiteral("$class"))) return value(raw, depth);
        const QString cn = className(o.value(QStringLiteral("$class")));

        if (cn == QLatin1String("NSDictionary") || cn == QLatin1String("NSMutableDictionary")) {
            const QVariantList keys = o.value(QStringLiteral("NS.keys")).toList();
            const QVariantList vals = o.value(QStringLiteral("NS.objects")).toList();
            QVariantMap out;
            const qsizetype n = std::min(keys.size(), vals.size());
            for (qsizetype i = 0; i < n; ++i) {
                const QVariant k = value(keys.at(i), depth);
                out.insert(k.toString(), value(vals.at(i), depth));
                if (m_failed) return {};
            }
            return out;
        }
        if (cn == QLatin1String("NSArray") || cn == QLatin1String("NSMutableArray")
            || cn == QLatin1String("NSSet") || cn == QLatin1String("NSMutableSet")
            || cn == QLatin1String("NSOrderedSet") || cn == QLatin1String("NSMutableOrderedSet"))
            return refs(o.value(QStringLiteral("NS.objects")), depth);
        if (cn == QLatin1String("NSString") || cn == QLatin1String("NSMutableString"))
            return value(o.value(QStringLiteral("NS.string")), depth).toString();
        if (cn == QLatin1String("NSData") || cn == QLatin1String("NSMutableData"))
            return o.value(QStringLiteral("NS.data")).toByteArray();
        if (cn == QLatin1String("NSAttributedString") || cn == QLatin1String("NSMutableAttributedString"))
            return value(o.value(QStringLiteral("NSString")), depth).toString();

        QVariantMap out;
        out.insert(QStringLiteral("$class"), cn);
        for (auto it = o.begin(); it != o.end(); ++it) {
            if (it.key() == QLatin1String("$class")) continue;
            out.insert(it.key(), value(it.value(), depth));
            if (m_failed) return {};
        }
        return out;
    }

    const QVariantList &m_objects;
    QString *m_err;
    bool m_failed = false;
    std::vector<quint8> m_state;
    QList<QVariant> m_memo;
};

} // namespace

QVariant unarchive(const QByteArray &bytes, QString *error)
{
    if (error) error->clear();
    auto bad = [&](const QString &m) {
        if (error) *error = m;
        return QVariant();
    };

    QString err;
    const QVariant top = bplist::parse(bytes, &err);
    if (!err.isEmpty()) return bad(err);
    if (top.metaType() != QMetaType::fromType<QVariantMap>()) return bad(QStringLiteral("Not an archive."));
    const QVariantMap m = top.toMap();
    if (m.value(QStringLiteral("$archiver")).toString() != QLatin1String("NSKeyedArchiver")
        || !m.contains(QStringLiteral("$objects")) || !m.contains(QStringLiteral("$top")))
        return bad(QStringLiteral("Not an NSKeyedArchiver archive."));

    const QVariantList objects = m.value(QStringLiteral("$objects")).toList();
    const QVariantMap topMap = m.value(QStringLiteral("$top")).toMap();
    const QVariant rootRef = topMap.value(QStringLiteral("root"));
    if (!(rootRef.metaType() == QMetaType::fromType<bplist::Uid>()))
        return bad(QStringLiteral("The archive has no root object."));

    Decoder d(objects, &err);
    const QVariant v = d.node(rootRef.value<bplist::Uid>().value, 0);
    if (d.failed()) return bad(err.isEmpty() ? QStringLiteral("Corrupt archive.") : err);
    return v;
}

} // namespace quewi::show::keyedarchive
