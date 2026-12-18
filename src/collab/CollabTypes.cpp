#include "collab/CollabTypes.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QUuid>

namespace quewi::collab {

QJsonObject HostState::toJson() const
{
    QJsonArray play;
    for (const auto &id : playing) play.append(id.toString());
    return {
        { QStringLiteral("standby"),   standby.isNull() ? QString() : standby.toString() },
        { QStringLiteral("playing"),   play },
        { QStringLiteral("locked"),    locked },
        { QStringLiteral("allowEdit"), allowEdit },
        { QStringLiteral("allowGo"),   allowGo },
        { QStringLiteral("guestGo"),   guestGoOwn ? QStringLiteral("own") : QStringLiteral("host") },
        { QStringLiteral("dirty"),     dirty },
        { QStringLiteral("path"),      path },
    };
}

HostState HostState::fromJson(const QJsonObject &o)
{
    HostState s;
    s.standby = QUuid(o.value(QStringLiteral("standby")).toString());
    for (const auto &v : o.value(QStringLiteral("playing")).toArray()) {
        const QUuid id(v.toString());
        if (!id.isNull()) s.playing.append(id);
    }
    s.locked    = o.value(QStringLiteral("locked")).toBool(false);
    s.allowEdit = o.value(QStringLiteral("allowEdit")).toBool(true);
    s.allowGo   = o.value(QStringLiteral("allowGo")).toBool(false);
    s.guestGoOwn = o.value(QStringLiteral("guestGo")).toString() == QLatin1String("own");
    s.dirty     = o.value(QStringLiteral("dirty")).toBool(false);
    s.path      = o.value(QStringLiteral("path")).toString();
    return s;
}

} // namespace quewi::collab
