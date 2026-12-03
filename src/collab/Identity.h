#pragma once

#include <QString>
#include <QStringList>
#include <QUuid>

namespace quewi::collab {

// Who this computer is in a shared show: a persistent machine id and a funny
// generated name ("Brave Otter"), both made once and stored in QSettings
// ("ServeGaming", "quewi") under collab/machineId and collab/myName. The name
// can be changed (the Join dialog's name field writes it).
//
// Tests must not touch the user's real settings: Identity::setStorePath()
// points everything at an ini file instead (so does the environment variable
// QUEWI_IDENTITY_FILE, which the end-to-end test sets per copy so each quewi
// is a different machine).
class Identity {
public:
    // Made on first call (QRandomGenerator::system()), then fixed.
    static QUuid   machineId();
    // The stored name, or one generated now and stored.
    static QString myName();
    // Empty / whitespace-only names are ignored.
    static void    setMyName(const QString &name);
    // adjective + animal from the built-in lists; same seed, same name.
    static QString generateName(quint32 seed);

    // Number of words in each list (tests check theatre-safe + distinct).
    static const QStringList &adjectives();
    static const QStringList &animals();

    // Redirect storage to an ini file ("" = back to the real QSettings, unless
    // QUEWI_IDENTITY_FILE is set).
    static void setStorePath(const QString &iniPath);
};

} // namespace quewi::collab
