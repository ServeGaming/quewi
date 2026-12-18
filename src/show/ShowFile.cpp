#include "show/ShowFile.h"

#include "core/CartGrid.h"
#include "core/CueList.h"
#include "core/OutputRoles.h"
#include "core/CollabShare.h"
#include "core/PatchManager.h"
#include "core/ScriptModel.h"
#include "core/Workspace.h"
#include "audio/AudioCue.h"
#include "cues/Cue.h"
#include "cues/FadeCue.h"
#include "cues/GroupCue.h"
#include "cues/MemoCue.h"
#include "cues/TargetingCue.h"
#include "cues/WaitCue.h"
#include "lighting/LightCue.h"
#include "midi/MidiCue.h"
#include "mix/MixCue.h"
#include "mix/MixShow.h"
#include "osc/OscCue.h"
#include "video/VideoCue.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QVariant>

namespace quewi::show {

namespace {

QString g_lastError;
QString g_lastWarning;

constexpr int kSchemaVersion = 1;

constexpr const char *kDdl =
    "CREATE TABLE IF NOT EXISTS meta ("
    "  key TEXT PRIMARY KEY, value TEXT);"

    "CREATE TABLE IF NOT EXISTS cue_lists ("
    "  id   TEXT PRIMARY KEY,"
    "  name TEXT NOT NULL,"
    "  ord  INTEGER NOT NULL);"

    "CREATE TABLE IF NOT EXISTS cues ("
    "  id        TEXT PRIMARY KEY,"
    "  list_id   TEXT NOT NULL REFERENCES cue_lists(id) ON DELETE CASCADE,"
    "  parent_id TEXT,"
    "  ord       INTEGER NOT NULL,"
    "  type      TEXT NOT NULL,"
    "  payload   TEXT NOT NULL);";

QString uniqueConnName()
{
    return QStringLiteral("quewi-show-%1").arg(QUuid::createUuid().toString());
}

void setError(const QString &what)
{
    g_lastError = what;
}

void setError(const QString &what, const QSqlError &e)
{
    g_lastError = QStringLiteral("%1: %2").arg(what, e.text());
}

std::unique_ptr<cues::Cue> makeCue(const QString &type)
{
    if (type == QLatin1String("memo"))       return std::make_unique<cues::MemoCue>();
    if (type == QLatin1String("osc"))        return std::make_unique<osc::OscCue>();
    if (type == QLatin1String("audio"))      return std::make_unique<audio::AudioCue>();
    if (type == QLatin1String("fade"))       return std::make_unique<cues::FadeCue>();
    if (type == QLatin1String("light"))      return std::make_unique<lighting::LightCue>();
    if (type == QLatin1String("light-fade")) return std::make_unique<lighting::LightFadeCue>();
    if (type == QLatin1String("video"))      return std::make_unique<video::VideoCue>();
    if (type == QLatin1String("image"))      return std::make_unique<video::ImageCue>();
    if (type == QLatin1String("text"))       return std::make_unique<video::TextCue>();
    if (type == QLatin1String("wait"))       return std::make_unique<cues::WaitCue>();
    if (type == QLatin1String("start"))      return std::make_unique<cues::StartCue>();
    if (type == QLatin1String("stop"))       return std::make_unique<cues::StopCue>();
    if (type == QLatin1String("goto"))       return std::make_unique<cues::GotoCue>();
    if (type == QLatin1String("pause"))      return std::make_unique<cues::PauseCue>();
    if (type == QLatin1String("load"))       return std::make_unique<cues::LoadCue>();
    if (type == QLatin1String("reset"))      return std::make_unique<cues::ResetCue>();
    if (type == QLatin1String("devamp"))     return std::make_unique<cues::DevampCue>();
    if (type == QLatin1String("group"))      return std::make_unique<cues::GroupCue>();
    if (type == QLatin1String("midi"))       return std::make_unique<midi::MidiCue>();
    if (type == QLatin1String("msc"))        return std::make_unique<midi::MscCue>();
    if (type == QLatin1String("mix"))        return std::make_unique<mix::MixCue>();
    // Unknown type: load as a Memo so the user doesn't lose data, with a
    // note. Future cue types register here in Phase 6.
    auto memo = std::make_unique<cues::MemoCue>();
    memo->setField(QStringLiteral("notes"),
                   QStringLiteral("(unknown cue type: %1)").arg(type));
    return memo;
}

} // namespace

QString ShowFile::lastError()   { return g_lastError; }
QString ShowFile::lastWarning() { return g_lastWarning; }

std::unique_ptr<cues::Cue> ShowFile::cueFromTypeAndPayload(
    const QString &type, const QJsonObject &payload)
{
    auto cue = makeCue(type);
    if (cue) cue->fromPayload(payload);
    return cue;
}

bool ShowFile::load(const QString &path, core::Workspace &workspace)
{
    g_lastError.clear();
    g_lastWarning.clear();
    if (!QFile::exists(path)) {
        setError(QStringLiteral("File not found: %1").arg(path));
        return false;
    }

    const QString conn = uniqueConnName();
    {
        auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
        db.setDatabaseName(path);
        if (!db.open()) {
            setError(QStringLiteral("Open failed"), db.lastError());
            QSqlDatabase::removeDatabase(conn);
            return false;
        }

        QSqlQuery q(db);

        // Schema version gate. If the meta table is missing the file's
        // either truncated or wasn't written by us at all — bail with a
        // friendly error rather than silently producing an empty show.
        // If the version is *newer* than we know how to read, refuse;
        // older versions could be migrated in future, but for now there
        // is only one (kSchemaVersion).
        QSqlQuery vq(db);
        if (!vq.exec(QStringLiteral(
                "SELECT value FROM meta WHERE key='schema_version'"))) {
            setError(QStringLiteral(
                "This file isn't a quewi show, or it's corrupt "
                "(no schema_version found)."));
            db.close();
            QSqlDatabase::removeDatabase(conn);
            return false;
        }
        int fileSchema = 0;
        if (vq.next()) fileSchema = vq.value(0).toInt();
        if (fileSchema <= 0) {
            setError(QStringLiteral(
                "This file isn't a quewi show, or it's corrupt "
                "(missing schema_version)."));
            db.close();
            QSqlDatabase::removeDatabase(conn);
            return false;
        }
        if (fileSchema > kSchemaVersion) {
            setError(QStringLiteral(
                "This show was saved by a newer quewi (file schema v%1, "
                "this build understands up to v%2). Update quewi and try "
                "again.").arg(fileSchema).arg(kSchemaVersion));
            db.close();
            QSqlDatabase::removeDatabase(conn);
            return false;
        }

        // Cue lists in document order.
        if (!q.exec(QStringLiteral("SELECT id, name FROM cue_lists ORDER BY ord ASC"))) {
            setError(QStringLiteral("Read cue_lists"), q.lastError());
            db.close();
            QSqlDatabase::removeDatabase(conn);
            return false;
        }
        struct ListRow { core::CueListId id; QString name; };
        std::vector<ListRow> lists;
        while (q.next()) {
            lists.push_back({
                QUuid(q.value(0).toString()),
                q.value(1).toString()
            });
        }

        for (const auto &row : lists) {
            auto list = std::make_unique<core::CueList>(row.name);
            list->setId(row.id);

            QSqlQuery cq(db);
            cq.prepare(QStringLiteral(
                "SELECT id, type, payload FROM cues "
                "WHERE list_id = ? ORDER BY ord ASC"));
            cq.addBindValue(row.id.toString());
            if (!cq.exec()) {
                setError(QStringLiteral("Read cues"), cq.lastError());
                db.close();
                QSqlDatabase::removeDatabase(conn);
                return false;
            }
            // Per-cue load is tolerant: a malformed payload gives a
            // default-state cue with the right type+id rather than
            // aborting the whole load. The number of recoveries is
            // counted and reported via the status message so the user
            // knows the file isn't pristine.
            int ord = 0;
            int recoveredCues = 0;
            while (cq.next()) {
                QUuid cueId(cq.value(0).toString());
                if (cueId.isNull()) {
                    cueId = QUuid::createUuid();
                    ++recoveredCues;
                }
                const auto type    = cq.value(1).toString();
                const auto payload = cq.value(2).toString();

                auto cue = makeCue(type);
                cue->setId(cueId);
                const auto doc = QJsonDocument::fromJson(payload.toUtf8());
                if (doc.isObject()) cue->fromPayload(doc.object());
                else if (!payload.isEmpty()) ++recoveredCues;
                list->insertCue(ord++, std::move(cue));
            }
            if (recoveredCues > 0) {
                g_lastWarning = QStringLiteral(
                    "Recovered %1 cue%2 with corrupt or missing payloads "
                    "(loaded with default values).")
                    .arg(recoveredCues).arg(recoveredCues == 1 ? "" : "s");
            }

            workspace.addCueList(std::move(list));
        }

        // Workspace name from meta.
        QSqlQuery mq(db);
        if (mq.exec(QStringLiteral("SELECT value FROM meta WHERE key='workspace_name'"))
            && mq.next()) {
            workspace.setName(mq.value(0).toString());
        }
        // Patches (named routing destinations) from meta.
        QSqlQuery pq(db);
        if (pq.exec(QStringLiteral("SELECT value FROM meta WHERE key='patches_json'"))
            && pq.next() && workspace.patches()) {
            const auto doc = QJsonDocument::fromJson(pq.value(0).toString().toUtf8());
            if (doc.isObject()) workspace.patches()->fromJson(doc.object());
        }

        // Script + annotations from meta.
        QSqlQuery sq(db);
        if (sq.exec(QStringLiteral("SELECT value FROM meta WHERE key='script_json'"))
            && sq.next() && workspace.scriptModel()) {
            const auto doc = QJsonDocument::fromJson(sq.value(0).toString().toUtf8());
            if (doc.isObject()) workspace.scriptModel()->fromJson(doc.object());
        }

        // Cart layout from meta.
        QSqlQuery cgq(db);
        if (cgq.exec(QStringLiteral("SELECT value FROM meta WHERE key='cart_json'"))
            && cgq.next() && workspace.cart()) {
            const auto doc = QJsonDocument::fromJson(cgq.value(0).toString().toUtf8());
            if (doc.isObject()) workspace.cart()->fromJson(doc.object());
        }

        // Who plays what when the show is shared (older files: none).
        QSqlQuery orq(db);
        if (orq.exec(QStringLiteral("SELECT value FROM meta WHERE key='outputs_json'"))
            && orq.next() && workspace.outputRoles()) {
            const auto doc = QJsonDocument::fromJson(orq.value(0).toString().toUtf8());
            if (doc.isObject()) workspace.outputRoles()->fromJson(doc.object());
        }
        // Which cue lists a host shares with guests (older files: all).
        QSqlQuery csq(db);
        if (csq.exec(QStringLiteral("SELECT value FROM meta WHERE key='collab_share_json'"))
            && csq.next() && workspace.collabShare()) {
            const auto doc = QJsonDocument::fromJson(csq.value(0).toString().toUtf8());
            if (doc.isObject()) workspace.collabShare()->fromJson(doc.object());
        }

        // Live-mixing model (channels, ensembles) from meta.
        QSqlQuery mxq(db);
        if (mxq.exec(QStringLiteral("SELECT value FROM meta WHERE key='mix_json'"))
            && mxq.next() && workspace.mixShow()) {
            const auto doc = QJsonDocument::fromJson(mxq.value(0).toString().toUtf8());
            if (doc.isObject()) workspace.mixShow()->fromJson(doc.object());
        }

        // Which cue lists are mix lists (meta key; a JSON array rather than a
        // single id, so a show can hold more than one without a file format
        // change — the soundboard's single-id key already taught us that).
        QSqlQuery mlq(db);
        if (mlq.exec(QStringLiteral("SELECT value FROM meta WHERE key='mix_list_ids'"))
            && mlq.next()) {
            QSet<QUuid> mixIds;
            for (const auto v : QJsonDocument::fromJson(mlq.value(0).toString().toUtf8()).array())
                mixIds.insert(QUuid(v.toString()));
            for (const auto &list : workspace.cueLists())
                if (mixIds.contains(list->id()))
                    list->setKind(core::CueList::Kind::Mix);
        }

        // Which cue list is the soundboard (meta key; absent in older shows,
        // in which case every list stays Normal).
        QSqlQuery sbq(db);
        if (sbq.exec(QStringLiteral("SELECT value FROM meta WHERE key='soundboard_list_id'"))
            && sbq.next()) {
            const QUuid sbId(sbq.value(0).toString());
            for (const auto &list : workspace.cueLists())
                if (list->id() == sbId) {
                    list->setKind(core::CueList::Kind::Soundboard);
                    break;
                }
        }

        // Matrix Lists (new in 1.2): { "<list id>": <MatrixModel Config> }.
        // Optional meta key — shows without it load exactly as before, and an
        // older quewi opening a show with one just sees an empty cue list.
        QSqlQuery mtq(db);
        if (mtq.exec(QStringLiteral("SELECT value FROM meta WHERE key='matrix_lists_json'"))
            && mtq.next()) {
            const auto obj = QJsonDocument::fromJson(mtq.value(0).toString().toUtf8()).object();
            for (const auto &list : workspace.cueLists()) {
                const auto v = obj.value(list->id().toString());
                if (!v.isObject()) continue;
                list->setKind(core::CueList::Kind::Matrix);
                list->setMatrixConfig(core::matrix::Config::fromJson(v.toObject()));
            }
        }

        db.close();
    }
    QSqlDatabase::removeDatabase(conn);
    workspace.markClean();
    return true;
}

bool ShowFile::save(const QString &path, const core::Workspace &workspace)
{
    g_lastError.clear();

    // Atomic write: open <path>.tmp, write, fsync via close, rename.
    const QString tmp = path + QStringLiteral(".tmp");
    QFile::remove(tmp);

    const QString conn = uniqueConnName();
    {
        auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
        db.setDatabaseName(tmp);
        if (!db.open()) {
            setError(QStringLiteral("Open failed"), db.lastError());
            QSqlDatabase::removeDatabase(conn);
            return false;
        }

        QSqlQuery pragma(db);
        pragma.exec(QStringLiteral("PRAGMA foreign_keys = ON"));
        // Default journal mode (DELETE) — NOT WAL. We're writing the
        // whole show into a fresh .tmp file then renaming; WAL leaves
        // a -wal sidecar that doesn't get carried along by QFile::rename
        // and, on some Qt builds, isn't checkpointed before close, so
        // the rename target ends up zero bytes. DELETE keeps everything
        // in the one file we're about to atomically swap into place.

        // Schema
        for (const auto &stmt : QString::fromUtf8(kDdl).split(';', Qt::SkipEmptyParts)) {
            const auto trimmed = stmt.trimmed();
            if (trimmed.isEmpty()) continue;
            QSqlQuery q(db);
            if (!q.exec(trimmed)) {
                setError(QStringLiteral("Schema"), q.lastError());
                db.close();
                QSqlDatabase::removeDatabase(conn);
                QFile::remove(tmp);
                return false;
            }
        }

        db.transaction();

        // Meta
        QSqlQuery mq(db);
        mq.prepare(QStringLiteral("INSERT OR REPLACE INTO meta(key, value) VALUES (?, ?)"));
        mq.addBindValue(QStringLiteral("schema_version"));
        mq.addBindValue(QString::number(kSchemaVersion));
        mq.exec();
        mq.bindValue(0, QStringLiteral("workspace_name"));
        mq.bindValue(1, workspace.name());
        mq.exec();
        if (auto *patches = workspace.patches()) {
            const auto json = QJsonDocument(patches->toJson()).toJson(QJsonDocument::Compact);
            mq.bindValue(0, QStringLiteral("patches_json"));
            mq.bindValue(1, QString::fromUtf8(json));
            mq.exec();
        }
        if (auto *script = workspace.scriptModel()) {
            const auto json = QJsonDocument(script->toJson()).toJson(QJsonDocument::Compact);
            mq.bindValue(0, QStringLiteral("script_json"));
            mq.bindValue(1, QString::fromUtf8(json));
            mq.exec();
        }
        if (auto *cart = workspace.cart()) {
            const auto json = QJsonDocument(cart->toJson()).toJson(QJsonDocument::Compact);
            mq.bindValue(0, QStringLiteral("cart_json"));
            mq.bindValue(1, QString::fromUtf8(json));
            mq.exec();
        }
        if (auto *roles = workspace.outputRoles(); roles && !roles->isEmpty()) {
            const auto json = QJsonDocument(roles->toJson()).toJson(QJsonDocument::Compact);
            mq.bindValue(0, QStringLiteral("outputs_json"));
            mq.bindValue(1, QString::fromUtf8(json));
            mq.exec();
        }
        if (auto *share = workspace.collabShare(); share && !share->isEmpty()) {
            const auto json = QJsonDocument(share->toJson()).toJson(QJsonDocument::Compact);
            mq.bindValue(0, QStringLiteral("collab_share_json"));
            mq.bindValue(1, QString::fromUtf8(json));
            mq.exec();
        }
        if (auto *mixShow = workspace.mixShow(); mixShow && !mixShow->isEmpty()) {
            const auto json = QJsonDocument(mixShow->toJson()).toJson(QJsonDocument::Compact);
            mq.bindValue(0, QStringLiteral("mix_json"));
            mq.bindValue(1, QString::fromUtf8(json));
            mq.exec();
        }
        // Which cue lists are mix lists. A JSON array, not a single id, so
        // more than one is expressible without a file format change.
        {
            QJsonArray mixIds;
            for (const auto &list : workspace.cueLists())
                if (list->kind() == core::CueList::Kind::Mix)
                    mixIds.append(list->id().toString());
            if (!mixIds.isEmpty()) {
                mq.bindValue(0, QStringLiteral("mix_list_ids"));
                mq.bindValue(1, QString::fromUtf8(QJsonDocument(mixIds).toJson(QJsonDocument::Compact)));
                mq.exec();
            }
        }

        // Which cue list is the soundboard. Stored as a meta key (not a
        // cue_lists column) so older builds still open the file.
        for (const auto &list : workspace.cueLists()) {
            if (list->kind() == core::CueList::Kind::Soundboard) {
                mq.bindValue(0, QStringLiteral("soundboard_list_id"));
                mq.bindValue(1, list->id().toString());
                mq.exec();
                break;
            }
        }

        // Matrix Lists: their settings and hand placements, by list id.
        {
            QJsonObject matrices;
            for (const auto &list : workspace.cueLists())
                if (list->kind() == core::CueList::Kind::Matrix)
                    matrices.insert(list->id().toString(), list->matrixConfig().toJson());
            if (!matrices.isEmpty()) {
                mq.bindValue(0, QStringLiteral("matrix_lists_json"));
                mq.bindValue(1, QString::fromUtf8(QJsonDocument(matrices).toJson(QJsonDocument::Compact)));
                mq.exec();
            }
        }

        // Cue lists & cues
        QSqlQuery lq(db);
        lq.prepare(QStringLiteral(
            "INSERT INTO cue_lists(id, name, ord) VALUES (?, ?, ?)"));
        QSqlQuery cq(db);
        cq.prepare(QStringLiteral(
            "INSERT INTO cues(id, list_id, parent_id, ord, type, payload) "
            "VALUES (?, ?, NULL, ?, ?, ?)"));

        int listOrd = 0;
        for (const auto &list : workspace.cueLists()) {
            lq.bindValue(0, list->id().toString());
            lq.bindValue(1, list->name());
            lq.bindValue(2, listOrd++);
            if (!lq.exec()) {
                setError(QStringLiteral("Write cue_list"), lq.lastError());
                db.rollback();
                db.close();
                QSqlDatabase::removeDatabase(conn);
                QFile::remove(tmp);
                return false;
            }

            for (int row = 0; row < list->cueCount(); ++row) {
                auto *cue = list->cueAt(row);
                cq.bindValue(0, cue->id().toString());
                cq.bindValue(1, list->id().toString());
                cq.bindValue(2, row);
                cq.bindValue(3, cue->typeKey());
                cq.bindValue(4, QString::fromUtf8(
                    QJsonDocument(cue->toPayload()).toJson(QJsonDocument::Compact)));
                if (!cq.exec()) {
                    setError(QStringLiteral("Write cue"), cq.lastError());
                    db.rollback();
                    db.close();
                    QSqlDatabase::removeDatabase(conn);
                    QFile::remove(tmp);
                    return false;
                }
            }
        }

        if (!db.commit()) {
            setError(QStringLiteral("Commit failed"), db.lastError());
            db.close();
            QSqlDatabase::removeDatabase(conn);
            QFile::remove(tmp);
            return false;
        }
        db.close();
    }
    QSqlDatabase::removeDatabase(conn);

    // Sanity check before swap: a zero-byte tmp file means SQLite
    // didn't actually write the database. Bail out instead of
    // overwriting a good show file with nothing.
    if (QFile(tmp).size() == 0) {
        setError(QStringLiteral("Database wrote zero bytes — refusing to overwrite show"));
        QFile::remove(tmp);
        return false;
    }

    // Atomic rename
    QFile::remove(path);
    if (!QFile::rename(tmp, path)) {
        setError(QStringLiteral("Rename failed"));
        QFile::remove(tmp);
        return false;
    }
    return true;
}

} // namespace quewi::show
