#include <QTest>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QUndoStack>
#include <QVariantList>
#include <QVariantMap>
#include <QtGlobal>

#include "audio/AudioCue.h"
#include "core/CueList.h"
#include "core/Workspace.h"
#include "cues/Cue.h"
#include "cues/FadeCue.h"
#include "cues/GroupCue.h"
#include "cues/MemoCue.h"
#include "cues/TargetingCue.h"
#include "cues/WaitCue.h"
#include "midi/MidiCue.h"
#include "osc/OscCue.h"
#include "show/BinaryPlist.h"
#include "show/QLabImport.h"
#include "show/ShowFile.h"
#include "video/VideoCue.h"

using namespace quewi;
using show::bplist::Uid;

namespace {

// ---- a tiny bplist00 writer for hand-built test inputs ------------------

struct Builder {
    QList<QByteArray> objs;

    int add(const QByteArray &b) { objs.append(b); return static_cast<int>(objs.size()) - 1; }
    int reserve() { return add(QByteArray()); }
    void set(int idx, const QByteArray &b) { objs[idx] = b; }

    static QByteArray be(quint64 v, int n)
    {
        QByteArray out;
        for (int i = n - 1; i >= 0; --i) out.append(char((v >> (8 * i)) & 0xFF));
        return out;
    }
    static QByteArray lenHead(char type, quint64 len)
    {
        if (len < 15) return QByteArray(1, char(type | char(len)));
        return QByteArray(1, char(type | 0xF)) + QByteArray(1, char(0x12)) + be(len, 4);
    }

    int null_()  { return add(QByteArray(1, '\x00')); }
    int fill()   { return add(QByteArray(1, '\x0F')); }
    int bool_(bool b) { return add(QByteArray(1, b ? '\x09' : '\x08')); }
    int int_(qint64 v, int bytes)   // bytes: 1, 2, 4, 8
    {
        int lg = bytes == 1 ? 0 : bytes == 2 ? 1 : bytes == 4 ? 2 : 3;
        return add(QByteArray(1, char(0x10 | lg)) + be(quint64(v), bytes));
    }
    int int128(quint64 hi, quint64 lo) { return add(QByteArray(1, char(0x14)) + be(hi, 8) + be(lo, 8)); }
    int real32(float f) { quint32 u; memcpy(&u, &f, 4); return add(QByteArray(1, char(0x22)) + be(u, 4)); }
    int real64(double d) { quint64 u; memcpy(&u, &d, 8); return add(QByteArray(1, char(0x23)) + be(u, 8)); }
    int date(double secs) { quint64 u; memcpy(&u, &secs, 8); return add(QByteArray(1, char(0x33)) + be(u, 8)); }
    int data(const QByteArray &d) { return add(lenHead(0x40, d.size()) + d); }
    int ascii(const QByteArray &s) { return add(lenHead(0x50, s.size()) + s); }
    int utf16(const QString &s)
    {
        QByteArray b;
        for (QChar c : s) b += be(c.unicode(), 2);
        return add(lenHead(0x60, s.size()) + b);
    }
    int uid(quint64 v, int bytes = 1) { return add(QByteArray(1, char(0x80 | (bytes - 1))) + be(v, bytes)); }
    int array(const QList<int> &refs, char type = '\xA0')
    {
        QByteArray b = lenHead(type, refs.size());
        for (int r : refs) b += be(quint64(r), 1);
        return add(b);
    }
    int set_(const QList<int> &refs) { return array(refs, '\xC0'); }
    int dict(const QList<int> &keys, const QList<int> &vals)
    {
        QByteArray b = lenHead(0xD0, keys.size());
        for (int r : keys) b += be(quint64(r), 1);
        for (int r : vals) b += be(quint64(r), 1);
        return add(b);
    }

    QByteArray build(int top) const
    {
        QByteArray out("bplist00");
        QList<quint64> offsets;
        for (const auto &o : objs) { offsets.append(quint64(out.size())); out += o; }
        const quint64 tableOffset = quint64(out.size());
        for (quint64 o : offsets) out += be(o, 2);
        out += QByteArray(6, '\0');
        out += char(2);                       // offset int size
        out += char(1);                       // ref size
        out += be(quint64(objs.size()), 8);
        out += be(quint64(top), 8);
        out += be(tableOffset, 8);
        return out;
    }
};

QByteArray readFile(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

QString fixture(const QString &name) { return QStringLiteral(QLAB_FIXTURE_DIR) + QLatin1Char('/') + name; }

QUuid uid(int n) { return QUuid(QStringLiteral("00000000-0000-4000-8000-%1").arg(n, 12, 10, QLatin1Char('0'))); }

cues::Cue *at(core::CueList *l, int row) { return l->cueAt(row); }

template <class T> T *as(cues::Cue *c) { return qobject_cast<T *>(c); }

} // namespace

class QLabImportTests : public QObject {
    Q_OBJECT

private slots:
    // ---------------- (a) the binary plist reader ------------------------

    void everyObjectType()
    {
        Builder b;
        QList<int> items;
        items << b.null_();                              // 0
        items << b.fill();                               // 1
        items << b.bool_(false);                         // 2
        items << b.bool_(true);                          // 3
        items << b.int_(5, 1);                           // 4
        items << b.int_(300, 2);                         // 5
        items << b.int_(70000, 4);                       // 6
        items << b.int_(-2, 8);                          // 7
        items << b.int128(0, 12345);                     // 8
        items << b.real32(1.5f);                         // 9
        items << b.real64(2.25);                         // 10
        items << b.date(0.0);                            // 11
        items << b.data(QByteArray("\x01\x02\x03", 3));  // 12
        items << b.ascii("hello");                       // 13
        items << b.utf16(QStringLiteral("héllo € \U0001D11E"));   // 14 (accent, euro, surrogate pair)
        items << b.uid(7);                               // 15
        items << b.ascii(QByteArray(40, 'x'));           // 16 (length needs the 0xF form)
        const int inner = b.array({ b.int_(1, 1), b.ascii("two") });
        items << inner;                                  // 17
        items << b.set_({ b.int_(9, 1) });               // 18
        items << b.dict({ b.ascii("k"), b.ascii("n") }, { b.ascii("v"), inner });   // 19
        const int top = b.array(items);

        QString err;
        const QVariant v = show::bplist::parse(b.build(top), &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        const QVariantList l = v.toList();
        QCOMPARE(l.size(), 20);
        QVERIFY(!l[0].isValid());
        QVERIFY(!l[1].isValid());
        QCOMPARE(l[2].toBool(), false);
        QCOMPARE(l[3].toBool(), true);
        QCOMPARE(l[4].toLongLong(), 5);
        QCOMPARE(l[5].toLongLong(), 300);
        QCOMPARE(l[6].toLongLong(), 70000);
        QCOMPARE(l[7].toLongLong(), -2);
        QCOMPARE(l[8].toLongLong(), 12345);
        QCOMPARE(l[9].toDouble(), 1.5);
        QCOMPARE(l[10].toDouble(), 2.25);
        QCOMPARE(l[11].toDateTime(), QDateTime(QDate(2001, 1, 1), QTime(0, 0), QTimeZone::UTC));
        QCOMPARE(l[12].toByteArray(), QByteArray("\x01\x02\x03", 3));
        QCOMPARE(l[13].toString(), QStringLiteral("hello"));
        QCOMPARE(l[14].toString(), QStringLiteral("héllo € \U0001D11E"));
        QCOMPARE(l[15].value<Uid>().value, quint64(7));
        QCOMPARE(l[16].toString(), QString(40, QLatin1Char('x')));
        QCOMPARE(l[17].toList().size(), 2);
        QCOMPARE(l[17].toList()[1].toString(), QStringLiteral("two"));
        QCOMPARE(l[18].toList().size(), 1);
        const QVariantMap m = l[19].toMap();
        QCOMPARE(m.value(QStringLiteral("k")).toString(), QStringLiteral("v"));
        QCOMPARE(m.value(QStringLiteral("n")).toList().size(), 2);
    }

    void nestedContainersShareObjects()
    {
        // The same inner array referenced from two places is read once and is fine.
        Builder b;
        const int leaf = b.array({ b.int_(1, 1) });
        const int mid = b.array({ leaf, leaf, leaf });
        const int top = b.array({ mid, mid, mid, mid });
        QString err;
        const QVariant v = show::bplist::parse(b.build(top), &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(v.toList().size(), 4);
        QCOMPARE(v.toList()[3].toList()[2].toList()[0].toLongLong(), 1);
    }

    void malformedInputsAreErrors()
    {
        auto bad = [](const QByteArray &d, const char *what) {
            QString err;
            const QVariant v = show::bplist::parse(d, &err);
            QVERIFY2(!err.isEmpty(), what);
            QVERIFY2(!v.isValid(), what);
        };
        bad(QByteArray(), "empty");
        bad(QByteArray("bplist00"), "header only");
        bad(QByteArray("<?xml version=\"1.0\"?><plist/>"), "xml plist");
        bad(QByteArray(100, 'x'), "garbage");

        Builder b;
        const int s = b.ascii("abc");
        const QByteArray good = b.build(s);
        QString err;
        QCOMPARE(show::bplist::parse(good, &err).toString(), QStringLiteral("abc"));

        // Every truncation either fails cleanly or (never) crashes.
        for (int n = 0; n < good.size(); ++n) {
            QString e;
            const QVariant v = show::bplist::parse(good.left(n), &e);
            QVERIFY2(!e.isEmpty() || !v.isValid(), "truncated file accepted");
        }

        QByteArray badTop = good;
        badTop[badTop.size() - 9] = char(9);   // top object index out of range
        bad(badTop, "top object out of range");

        QByteArray badOffset = good;
        // first offset table entry is 2 bytes just before the 32-byte trailer
        badOffset[badOffset.size() - 32 - 2] = char(0xFF);
        badOffset[badOffset.size() - 32 - 1] = char(0xFF);
        bad(badOffset, "object offset past the end");

        QByteArray badTable = good;
        badTable[badTable.size() - 1] = char(0x7F);   // offset table offset beyond the file
        bad(badTable, "offset table past the end");

        QByteArray badSizes = good;
        badSizes[badSizes.size() - 32 + 6] = char(0);   // offset int size 0
        bad(badSizes, "zero offset size");

        // A string whose length runs past the end of the file.
        Builder c;
        const int big = c.add(QByteArray(1, char(0x5F)) + QByteArray(1, char(0x13)) + Builder::be(0x7FFFFFFF, 8));
        bad(c.build(big), "huge string length");

        // A reference to an object that doesn't exist.
        Builder d;
        QByteArray arr = QByteArray(1, char(0xA1)) + char(42);
        const int a = d.add(arr);
        bad(d.build(a), "bad object reference");
    }

    void selfReferencesAreErrors()
    {
        {
            Builder b;
            const int a = b.reserve();
            b.set(a, QByteArray(1, char(0xA1)) + char(a));   // an array holding itself
            QString err;
            QVERIFY(!show::bplist::parse(b.build(a), &err).isValid());
            QVERIFY(!err.isEmpty());
        }
        {
            Builder b;
            const int x = b.reserve();
            const int y = b.reserve();
            b.set(x, QByteArray(1, char(0xA1)) + char(y));
            b.set(y, QByteArray(1, char(0xA1)) + char(x));   // x -> y -> x
            QString err;
            QVERIFY(!show::bplist::parse(b.build(x), &err).isValid());
            QVERIFY(!err.isEmpty());
        }
        {
            // A dict that is its own value.
            Builder b;
            const int k = b.ascii("k");
            const int d = b.reserve();
            b.set(d, QByteArray(1, char(0xD1)) + char(k) + char(d));
            QString err;
            QVERIFY(!show::bplist::parse(b.build(d), &err).isValid());
            QVERIFY(!err.isEmpty());
        }
        {
            // Nested far past the depth guard (a chain of 400 one-element arrays).
            // Offsets and refs are one byte each in the Builder, so a 400-object
            // chain is written by hand with 2-byte refs.
            QByteArray out("bplist00");
            QList<quint64> offs;
            for (int i = 0; i < 400; ++i) {
                offs << quint64(out.size());
                out += QByteArray(1, char(0xA1)) + Builder::be(quint64(i + 1), 2);   // -> next
            }
            offs << quint64(out.size());
            out += QByteArray(1, char(0x10)) + char(1);
            const quint64 table = quint64(out.size());
            for (quint64 o : offs) out += Builder::be(o, 2);
            out += QByteArray(6, '\0') + char(2) + char(2) + Builder::be(401, 8) + Builder::be(0, 8) + Builder::be(table, 8);
            QString err;
            QVERIFY(!show::bplist::parse(out, &err).isValid());
            QVERIFY(!err.isEmpty());
        }
    }

    void keyedArchiveCycleDecodesAsNull()
    {
        // root = NSMutableDictionary { "me": root }
        Builder b;
        const int nul = b.ascii("$null");
        const int root = b.reserve();
        const int cls = b.reserve();
        const int name = b.ascii("NSMutableDictionary");
        const int key = b.ascii("me");
        const int k1 = b.ascii("$classname");
        b.set(cls, QByteArray(1, char(0xD1)) + char(k1) + char(name));
        // UIDs index the archive's $objects array: [$null, root, class, "me"].
        const int u1 = b.uid(2), u2 = b.uid(3), u3 = b.uid(1);
        const int keys = b.array({ u2 }), vals = b.array({ u3 });
        const int kClass = b.ascii("$class"), kKeys = b.ascii("NS.keys"), kObj = b.ascii("NS.objects");
        b.set(root, QByteArray(1, char(0xD3)) + char(kClass) + char(kKeys) + char(kObj) + char(u1) + char(keys) + char(vals));
        const int objects = b.array({ nul, root, cls, key });
        const int rootUid = b.uid(1);
        const int topDict = b.dict({ b.ascii("root") }, { rootUid });
        const int top = b.dict({ b.ascii("$archiver"), b.ascii("$version"), b.ascii("$top"), b.ascii("$objects") },
                               { b.ascii("NSKeyedArchiver"), b.int_(100000, 4), topDict, objects });
        // The $objects array order above puts root at index 1.
        QString err;
        const QVariant v = show::keyedarchive::unarchive(b.build(top), &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QVERIFY(v.toMap().contains(QStringLiteral("me")));
        QVERIFY(!v.toMap().value(QStringLiteral("me")).isValid());
    }

    void keyedArchiveRejectsOtherPlists()
    {
        QString err;
        QVERIFY(!show::keyedarchive::unarchive(readFile(fixture(QStringLiteral("plain.plist"))), &err).isValid());
        QVERIFY(!err.isEmpty());
        QVERIFY(!show::keyedarchive::unarchive(QByteArray("nope"), &err).isValid());
    }

    void fuzzedFixtureNeverCrashes()
    {
        const QByteArray good = readFile(fixture(QStringLiteral("synthetic.qlab5")));
        QVERIFY(!good.isEmpty());
        int accepted = 0;
        for (int i = 0; i < good.size(); ++i) {
            QByteArray d = good;
            d[i] = char(d[i] ^ 0xFF);
            QString err;
            if (show::keyedarchive::unarchive(d, &err).isValid()) ++accepted;
        }
        for (int n = 0; n < good.size(); n += 7) {
            QString err;
            QVERIFY(!show::keyedarchive::unarchive(good.left(n), &err).isValid());
        }
        qInfo() << "fuzz: byte flips still decoding:" << accepted << "of" << good.size();
    }

    // ---------------- (b) the synthetic workspace -------------------------

    void syntheticImport()
    {
        show::QLabImport r;
        QString err;
        QVERIFY2(show::importQLab(fixture(QStringLiteral("synthetic.qlab5")), &r, &err), qPrintable(err));
        auto *ws = r.workspace.get();
        QVERIFY(ws);
        QCOMPARE(ws->name(), QStringLiteral("Synthetic Show"));
        QCOMPARE(r.qlabVersion, QStringLiteral("5.6.5"));
        QVERIFY(!ws->isDirty());
        QCOMPARE(ws->undoStack()->count(), 0);
        QCOMPARE(r.cues, 22);
        QCOMPARE(r.filesFound, 2);
        QCOMPARE(r.filesMissing, 1);
        QCOMPARE(r.unsupported.value(QStringLiteral("ScriptCue")), 1);
        QCOMPARE(r.unsupported.value(QStringLiteral("LightCue")), 1);
        QCOMPARE(r.unsupported.size(), 2);

        QCOMPARE(int(ws->cueLists().size()), 2);
        auto *main = ws->cueLists()[0].get();
        auto *backup = ws->cueLists()[1].get();
        QCOMPARE(main->name(), QStringLiteral("Main Cue List"));
        QCOMPARE(backup->name(), QStringLiteral("Backup"));
        QCOMPARE(main->cueCount(), 18);
        QCOMPARE(backup->cueCount(), 4);

        // 1: audio with everything
        auto *a1 = as<audio::AudioCue>(at(main, 0));
        QVERIFY(a1);
        QCOMPARE(a1->id(), uid(1));
        QCOMPARE(a1->number(), 1.0);
        QCOMPARE(a1->name(), QStringLiteral("silence"));
        QCOMPARE(a1->notes(), QStringLiteral("Opening sting"));
        QVERIFY(a1->color().isValid());
        QCOMPARE(int(a1->continueMode()), 1);
        QCOMPARE(a1->preWait(), 0.5);
        QCOMPARE(a1->postWait(), 2.5);
        QVERIFY(qAbs(a1->gainDb() - (-6.0)) < 0.01);
        QCOMPARE(a1->trimInSeconds(), 0.1);
        QCOMPARE(a1->trimOutSeconds(), 0.4);
        QVERIFY(a1->loop());
        QVERIFY(a1->filePath().endsWith(QStringLiteral("audio/silence.wav")));
        QVERIFY(QFileInfo::exists(a1->filePath()));
        QVERIFY(a1->isArmed());

        // 2: missing file, untrimmed end, plays 3 times, auto-follow
        auto *a2 = as<audio::AudioCue>(at(main, 1));
        QVERIFY(a2);
        QCOMPARE(a2->name(), QStringLiteral("Gone"));
        QVERIFY(a2->filePath().endsWith(QStringLiteral("audio/missing.wav")));
        QVERIFY(!QFileInfo::exists(a2->filePath()));
        QCOMPARE(int(a2->continueMode()), 2);
        QCOMPARE(a2->trimOutSeconds(), 0.0);
        QVERIFY(a2->notes().contains(QStringLiteral("plays 3 times")));
        QVERIFY(!a2->loop());
        QCOMPARE(a2->gainDb(), 0.0);

        // 3: fade targeting cue 1
        auto *fade = as<cues::FadeCue>(at(main, 2));
        QVERIFY(fade);
        QCOMPARE(fade->number(), 2.5);
        QCOMPARE(fade->targetId(), uid(1));
        QCOMPARE(fade->parameter(), QStringLiteral("gainDb"));
        QVERIFY(qAbs(fade->targetValue() - (-20.0)) < 0.01);
        QCOMPARE(fade->durationSeconds(), 4.0);
        QVERIFY(fade->notes().contains(QStringLiteral("stops the target")));

        // 4: wait
        auto *wait = as<cues::WaitCue>(at(main, 3));
        QVERIFY(wait);
        QCOMPARE(wait->durationSeconds(), 2.0);

        // 5: memo with a non-numeric number
        auto *memo = as<cues::MemoCue>(at(main, 4));
        QVERIFY(memo);
        QCOMPARE(memo->id(), uid(5));
        QCOMPARE(memo->number(), 0.0);
        QCOMPARE(memo->name(), QStringLiteral("Act One"));
        QVERIFY(memo->notes().startsWith(QStringLiteral("Hold for applause")));
        QVERIFY(memo->notes().contains(QStringLiteral("QLab number: A1")));
        QVERIFY(memo->color().isValid());

        // 6: group (start all) with its two children right after it
        auto *grp = as<cues::GroupCue>(at(main, 5));
        QVERIFY(grp);
        QCOMPARE(grp->mode(), cues::GroupCue::Mode::Parallel);
        QCOMPARE(grp->childIds(), QList<core::CueId>({ uid(7), uid(8) }));
        QCOMPARE(at(main, 6)->id(), uid(7));
        QCOMPARE(at(main, 7)->id(), uid(8));
        QCOMPARE(at(main, 6)->number(), 4.1);
        QVERIFY(as<audio::AudioCue>(at(main, 6)));
        QVERIFY(as<cues::MemoCue>(at(main, 7)));

        // 7-10: targeting cues
        auto target = [&](int row) { return as<cues::TargetingCue>(at(main, row)); };
        QVERIFY(target(8) && as<cues::StartCue>(at(main, 8)));
        QCOMPARE(target(8)->targetId(), uid(2));
        QVERIFY(as<cues::StopCue>(at(main, 9)));
        QCOMPARE(target(9)->targetId(), uid(1));
        QVERIFY(as<cues::GotoCue>(at(main, 10)));
        QCOMPARE(target(10)->targetId(), uid(5));
        QVERIFY(as<cues::DevampCue>(at(main, 11)));
        QCOMPARE(target(11)->targetId(), uid(1));

        // OSC
        auto *osc = as<osc::OscCue>(at(main, 12));
        QVERIFY(osc);
        QCOMPARE(osc->field(QStringLiteral("address")).toString(), QStringLiteral("/eos/cue/1/fire"));
        QCOMPARE(osc->field(QStringLiteral("rawArgs")).toString(), QStringLiteral("1, \"two words\""));
        QCOMPARE(osc->field(QStringLiteral("host")).toString(), QStringLiteral("192.168.1.10"));
        QCOMPARE(osc->field(QStringLiteral("port")).toInt(), 3032);
        const auto msg = osc->buildMessage();
        QCOMPARE(msg.address, QStringLiteral("/eos/cue/1/fire"));

        // MIDI note on, channel 3, note 60, velocity 100
        auto *mid = as<midi::MidiCue>(at(main, 13));
        QVERIFY(mid);
        QCOMPARE(mid->bytes().toHex(), QByteArray("923c64"));

        // Unsupported -> memos that say so
        auto *script = as<cues::MemoCue>(at(main, 14));
        QVERIFY(script);
        QCOMPARE(script->name(), QStringLiteral("Run script"));
        QVERIFY(script->notes().contains(QStringLiteral("Imported from QLab: Script cue")));
        QVERIFY(script->notes().contains(QStringLiteral("say \"hello\"")));
        auto *light = as<cues::MemoCue>(at(main, 15));
        QVERIFY(light);
        QCOMPARE(light->name(), QStringLiteral("Light cue"));
        QVERIFY(light->color().isValid());

        // 12: random-child group
        auto *rnd = as<cues::GroupCue>(at(main, 16));
        QVERIFY(rnd);
        QCOMPARE(rnd->mode(), cues::GroupCue::Mode::StartRandom);
        QCOMPARE(rnd->childIds().size(), 1);
        QCOMPARE(at(main, 17)->id(), rnd->childIds().first());

        // The second list
        auto *b1 = as<audio::AudioCue>(at(backup, 0));
        QVERIFY(b1);
        QVERIFY(b1->filePath().isEmpty());
        auto *text = as<video::TextCue>(at(backup, 1));
        QVERIFY(text);
        QCOMPARE(text->text(), QStringLiteral("Hello, audience"));
        auto *msc = as<midi::MscCue>(at(backup, 2));
        QVERIFY(msc);
        QCOMPARE(msc->deviceId(), 1);
        QCOMPARE(msc->qNumber(), QStringLiteral("5"));
        QCOMPARE(msc->qList(), QStringLiteral("1"));
        QCOMPARE(at(backup, 3)->name(), QStringLiteral("Loose"));

        // Summary notes mention the losses.
        const QString all = r.notes.join(QLatin1Char('\n'));
        QVERIFY2(all.contains(QStringLiteral("numbers quewi can't use")), qPrintable(all));
        QVERIFY2(all.contains(QStringLiteral("imported as memos")), qPrintable(all));
        QVERIFY2(all.contains(QStringLiteral("Relink")), qPrintable(all));
        QVERIFY2(all.contains(QStringLiteral("played more than once")), qPrintable(all));
    }

    void syntheticRoundTripsThroughShowFile()
    {
        show::QLabImport r;
        QString err;
        QVERIFY2(show::importQLab(fixture(QStringLiteral("synthetic.qlab5")), &r, &err), qPrintable(err));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("imported.quewi"));
        QVERIFY2(show::ShowFile::save(path, *r.workspace), qPrintable(show::ShowFile::lastError()));

        core::Workspace loaded;
        QVERIFY2(show::ShowFile::load(path, loaded), qPrintable(show::ShowFile::lastError()));
        QCOMPARE(loaded.name(), r.workspace->name());
        QCOMPARE(loaded.cueLists().size(), r.workspace->cueLists().size());
        for (size_t li = 0; li < loaded.cueLists().size(); ++li) {
            auto *a = r.workspace->cueLists()[li].get();
            auto *b = loaded.cueLists()[li].get();
            QCOMPARE(b->name(), a->name());
            QCOMPARE(b->cueCount(), a->cueCount());
            for (int i = 0; i < a->cueCount(); ++i) {
                QCOMPARE(b->cueAt(i)->typeKey(), a->cueAt(i)->typeKey());
                QCOMPARE(b->cueAt(i)->id(), a->cueAt(i)->id());
                QCOMPARE(b->cueAt(i)->toPayload(), a->cueAt(i)->toPayload());
            }
        }
    }

    void errorsAreFriendly()
    {
        show::QLabImport r;
        QString err;
        QVERIFY(!show::importQLab(fixture(QStringLiteral("plain.plist")), &r, &err));
        QCOMPARE(err, QStringLiteral("That isn't a QLab workspace file."));
        QVERIFY(!r.workspace);

        QVERIFY(!show::importQLab(fixture(QStringLiteral("audio/silence.wav")), &r, &err));
        QCOMPARE(err, QStringLiteral("That isn't a QLab workspace file."));

        QVERIFY(!show::importQLab(fixture(QStringLiteral("no_lists.qlab5")), &r, &err));
        QVERIFY2(err.contains(QStringLiteral("no cue lists")), qPrintable(err));

        QVERIFY(!show::importQLab(fixture(QStringLiteral("does-not-exist.qlab5")), &r, &err));
        QVERIFY(!err.isEmpty());
    }

    // ---------------- (c) a real workspace, when one is supplied ----------

    void realWorkspace()
    {
        const QString path = qEnvironmentVariable("QUEWI_QLAB_SAMPLE");
        if (path.isEmpty() || !QFileInfo::exists(path)) QSKIP("QUEWI_QLAB_SAMPLE not set");

        show::QLabImport r;
        QString err;
        QVERIFY2(show::importQLab(path, &r, &err), qPrintable(err));
        auto *ws = r.workspace.get();
        QCOMPARE(int(ws->cueLists().size()), 1);
        QCOMPARE(r.cues, 145);
        auto *list = ws->cueLists()[0].get();
        QCOMPARE(list->cueCount(), 145);

        double maxNumber = 0;
        int autoFollow = 0, audioCount = 0;
        for (int i = 0; i < list->cueCount(); ++i) {
            auto *c = list->cueAt(i);
            maxNumber = qMax(maxNumber, c->number());
            if (c->continueMode() == cues::ContinueMode::AutoFollow) {
                ++autoFollow;
                QCOMPARE(c->number(), 25.0);
            }
            if (qobject_cast<audio::AudioCue *>(c)) ++audioCount;
        }
        QCOMPARE(autoFollow, 1);
        QCOMPARE(audioCount, 145);
        QVERIFY(maxNumber >= 25.0);

        // Round trip it too.
        QTemporaryDir dir;
        const QString out = dir.filePath(QStringLiteral("real.quewi"));
        QVERIFY(show::ShowFile::save(out, *ws));
        core::Workspace loaded;
        QVERIFY(show::ShowFile::load(out, loaded));
        QCOMPARE(loaded.cueLists()[0]->cueCount(), 145);

        qInfo().noquote() << "QLab" << r.qlabVersion << "workspace" << ws->name() << ":" << r.cues << "cues in"
                          << ws->cueLists().size() << "list(s); files found" << r.filesFound
                          << "missing" << r.filesMissing << "; unsupported" << r.unsupported.size();
        for (const auto &n : r.notes) qInfo().noquote() << " note:" << n;
    }
};

QTEST_MAIN(QLabImportTests)
#include "test_qlab_import.moc"
