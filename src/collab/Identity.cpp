#include "collab/Identity.h"

#include <QRandomGenerator>
#include <QSettings>
#include <QStringList>
#include <QtGlobal>

#include <memory>

namespace quewi::collab {

namespace {

QString g_storePath;

std::unique_ptr<QSettings> store()
{
    QString path = g_storePath;
    if (path.isEmpty()) path = qEnvironmentVariable("QUEWI_IDENTITY_FILE");
    if (!path.isEmpty())
        return std::make_unique<QSettings>(path, QSettings::IniFormat);
    return std::make_unique<QSettings>(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
}

QStringList words(std::initializer_list<const char *> l)
{
    QStringList out;
    for (const char *w : l) out << QString::fromLatin1(w);
    return out;
}

} // namespace

const QStringList &Identity::adjectives()
{
    static const QStringList a = words({
        "Brave", "Velvet", "Gentle", "Swift", "Merry", "Quiet", "Golden", "Silver",
        "Cheeky", "Clever", "Dapper", "Eager", "Fluffy", "Graceful", "Happy", "Jolly",
        "Kind", "Lively", "Mellow", "Noble", "Plucky", "Proud", "Radiant", "Sunny",
        "Snappy", "Spry", "Steady", "Sturdy", "Tidy", "Witty", "Zesty", "Bright",
        "Calm", "Cosy", "Daring", "Dreamy", "Elegant", "Fearless", "Friendly", "Glowing",
        "Honest", "Humble", "Jaunty", "Keen", "Lucky", "Mighty", "Nimble", "Peppy",
        "Polite", "Rosy", "Sleepy", "Smooth", "Spirited", "Stately", "Tender", "Trusty",
        "Upbeat", "Vivid", "Whimsical", "Wise" });
    return a;
}

const QStringList &Identity::animals()
{
    static const QStringList a = words({
        "Otter", "Heron", "Badger", "Fox", "Hedgehog", "Robin", "Falcon", "Panda",
        "Koala", "Lynx", "Owl", "Penguin", "Rabbit", "Squirrel", "Swan", "Turtle",
        "Walrus", "Wren", "Beaver", "Bison", "Crane", "Dolphin", "Eagle", "Ferret",
        "Gecko", "Giraffe", "Goose", "Hare", "Ibis", "Jay", "Kingfisher", "Lemur",
        "Llama", "Magpie", "Marmot", "Moose", "Newt", "Ocelot", "Osprey", "Parrot",
        "Pelican", "Puffin", "Quail", "Raven", "Seal", "Sparrow", "Stoat", "Tapir",
        "Toucan", "Vole", "Whale", "Yak", "Zebra", "Alpaca", "Finch", "Gibbon",
        "Hamster", "Kiwi", "Lark", "Mole" });
    return a;
}

QString Identity::generateName(quint32 seed)
{
    QRandomGenerator g(seed);
    const auto &adj = adjectives();
    const auto &ani = animals();
    const int a = int(g.bounded(quint32(adj.size())));
    const int n = int(g.bounded(quint32(ani.size())));
    return adj.at(a) + QLatin1Char(' ') + ani.at(n);
}

void Identity::setStorePath(const QString &iniPath) { g_storePath = iniPath; }

QUuid Identity::machineId()
{
    auto s = store();
    const QUuid have(s->value(QStringLiteral("collab/machineId")).toString());
    if (!have.isNull()) return have;
    const QUuid made = QUuid::createUuid();
    s->setValue(QStringLiteral("collab/machineId"), made.toString());
    s->sync();
    return made;
}

QString Identity::myName()
{
    auto s = store();
    const QString have = s->value(QStringLiteral("collab/myName")).toString().trimmed();
    if (!have.isEmpty()) return have;
    const QString made = generateName(QRandomGenerator::system()->generate());
    s->setValue(QStringLiteral("collab/myName"), made);
    s->sync();
    return made;
}

void Identity::setMyName(const QString &name)
{
    const QString n = name.trimmed();
    if (n.isEmpty()) return;
    auto s = store();
    s->setValue(QStringLiteral("collab/myName"), n.left(40));
    s->sync();
}

} // namespace quewi::collab
