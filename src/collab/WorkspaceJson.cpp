#include "collab/WorkspaceJson.h"

#include "core/CartGrid.h"
#include "core/CueList.h"
#include "core/OutputRoles.h"
#include "core/PatchManager.h"
#include "core/ScriptModel.h"
#include "core/Workspace.h"
#include "cues/Cue.h"
#include "mix/MixShow.h"
#include "show/ShowFile.h"

#include <QJsonArray>
#include <QStringList>
#include <QUuid>
#include <QJsonObject>

namespace quewi::collab::WorkspaceJson {

QString kindName(int kind)
{
    switch (static_cast<core::CueList::Kind>(kind)) {
    case core::CueList::Kind::Soundboard: return QStringLiteral("soundboard");
    case core::CueList::Kind::Mix:        return QStringLiteral("mix");
    case core::CueList::Kind::Matrix:     return QStringLiteral("matrix");
    case core::CueList::Kind::Normal:     break;
    }
    return QStringLiteral("normal");
}

int kindFromName(const QString &name)
{
    if (name == QLatin1String("soundboard")) return int(core::CueList::Kind::Soundboard);
    if (name == QLatin1String("mix"))        return int(core::CueList::Kind::Mix);
    if (name == QLatin1String("matrix"))     return int(core::CueList::Kind::Matrix);
    return int(core::CueList::Kind::Normal);
}

QJsonObject listMeta(const core::CueList &list)
{
    QJsonObject o {
        { QStringLiteral("id"),   list.id().toString() },
        { QStringLiteral("name"), list.name() },
        { QStringLiteral("kind"), kindName(int(list.kind())) },
    };
    if (list.kind() == core::CueList::Kind::Matrix)
        o.insert(QStringLiteral("matrix"), list.matrixConfig().toJson());
    return o;
}

const QStringList &sectionNames()
{
    static const QStringList names {
        QStringLiteral("name"),  QStringLiteral("patches"), QStringLiteral("script"),
        QStringLiteral("cart"),  QStringLiteral("mix"),     QStringLiteral("outputs") };
    return names;
}

QJsonObject section(const core::Workspace &ws, const QString &name)
{
    if (name == QLatin1String("name"))
        return { { QStringLiteral("name"), ws.name() } };
    if (name == QLatin1String("patches"))
        return ws.patches() ? ws.patches()->toJson() : QJsonObject();
    if (name == QLatin1String("script"))
        return ws.scriptModel() ? ws.scriptModel()->toJson() : QJsonObject();
    if (name == QLatin1String("cart"))
        return ws.cart() ? ws.cart()->toJson() : QJsonObject();
    if (name == QLatin1String("outputs"))
        return ws.outputRoles() ? ws.outputRoles()->toJson() : QJsonObject();
    if (name == QLatin1String("mix")) {
        // Same rule as ShowFile: an untouched mix model saves nothing.
        auto *m = ws.mixShow();
        return (m && !m->isEmpty()) ? m->toJson() : QJsonObject();
    }
    return {};
}

bool applySection(core::Workspace &ws, const QString &name, const QJsonObject &data)
{
    if (name == QLatin1String("name")) {
        ws.setName(data.value(QStringLiteral("name")).toString());
        return true;
    }
    if (name == QLatin1String("patches") && ws.patches()) {
        ws.patches()->fromJson(data);
        return true;
    }
    if (name == QLatin1String("script") && ws.scriptModel()) {
        ws.scriptModel()->fromJson(data);
        return true;
    }
    if (name == QLatin1String("cart") && ws.cart()) {
        ws.cart()->fromJson(data);
        return true;
    }
    if (name == QLatin1String("outputs") && ws.outputRoles()) {
        ws.outputRoles()->fromJson(data);
        return true;
    }
    if (name == QLatin1String("mix") && ws.mixShow()) {
        if (data.isEmpty()) ws.mixShow()->clear();
        else ws.mixShow()->fromJson(data);
        return true;
    }
    return false;
}

QJsonObject toJson(const core::Workspace &ws)
{
    QJsonArray lists;
    for (const auto &list : ws.cueLists()) {
        auto o = listMeta(*list);
        QJsonArray cues;
        for (int row = 0; row < list->cueCount(); ++row) {
            auto *cue = list->cueAt(row);
            cues.append(QJsonObject {
                { QStringLiteral("id"),      cue->id().toString() },
                { QStringLiteral("type"),    cue->typeKey() },
                { QStringLiteral("payload"), cue->toPayload() },
            });
        }
        o.insert(QStringLiteral("cues"), cues);
        lists.append(o);
    }
    QJsonObject sections;
    for (const auto &n : sectionNames())
        if (n != QLatin1String("name")) sections.insert(n, section(ws, n));
    return {
        { QStringLiteral("name"),     ws.name() },
        { QStringLiteral("lists"),    lists },
        { QStringLiteral("sections"), sections },
    };
}

bool fromJson(const QJsonObject &json, core::Workspace &ws)
{
    if (!json.value(QStringLiteral("lists")).isArray()) return false;

    ws.setName(json.value(QStringLiteral("name")).toString());

    for (const auto &lv : json.value(QStringLiteral("lists")).toArray()) {
        const auto lo = lv.toObject();
        auto list = std::make_unique<core::CueList>(lo.value(QStringLiteral("name")).toString());
        const QUuid lid(lo.value(QStringLiteral("id")).toString());
        if (!lid.isNull()) list->setId(lid);
        list->setKind(static_cast<core::CueList::Kind>(
            kindFromName(lo.value(QStringLiteral("kind")).toString())));
        if (list->kind() == core::CueList::Kind::Matrix)
            list->setMatrixConfig(core::matrix::Config::fromJson(
                lo.value(QStringLiteral("matrix")).toObject()));

        int row = 0;
        for (const auto &cv : lo.value(QStringLiteral("cues")).toArray()) {
            const auto co = cv.toObject();
            auto cue = show::ShowFile::cueFromTypeAndPayload(
                co.value(QStringLiteral("type")).toString(),
                co.value(QStringLiteral("payload")).toObject());
            if (!cue) continue;
            const QUuid cid(co.value(QStringLiteral("id")).toString());
            if (!cid.isNull()) cue->setId(cid);
            list->insertCue(row++, std::move(cue));
        }
        ws.addCueList(std::move(list));
    }

    const auto sections = json.value(QStringLiteral("sections")).toObject();
    for (const auto &n : sectionNames())
        if (n != QLatin1String("name") && sections.contains(n))
            applySection(ws, n, sections.value(n).toObject());

    ws.undoStack()->clear();
    ws.markClean();
    return true;
}

} // namespace quewi::collab::WorkspaceJson
