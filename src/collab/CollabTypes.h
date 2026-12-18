#pragma once

#include <QHostAddress>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QUuid>

// Plain data shared by the collaboration code and its UI (the UI includes
// only this header).
namespace quewi::collab {

// One person in the session (host included), as shown in the panel.
struct Person {
    QUuid   id;          // host: a fixed id made at start()
    QString name;
    QUuid   cue;         // the cue they have selected, null = none
    bool    host = false;
    QUuid   machineId;   // that computer's persistent Identity id (null = unknown)
};

// What the guests see of the host's show, besides the workspace itself.
struct HostState {
    QUuid        standby;           // the cue GO would fire
    QList<QUuid> playing;           // cues with something playing
    bool         locked = false;    // Show Mode locked on the host → guests read-only
    bool         allowEdit = true;  // host's "Guests can edit"
    bool         allowGo = false;   // host's "Guests can GO"
    // Part 3: a guest's GO fires the guest's OWN next cue (true, the default)
    // or the host's (the 1.3.5 behaviour). Sent as "guestGo": "own" | "host";
    // a host that doesn't send it (1.3.5) reads as false.
    bool         guestGoOwn = true;
    bool         dirty = false;
    QString      path;              // the host's file path ("" = never saved)
    QJsonObject toJson() const;
    static HostState fromJson(const QJsonObject &);
    bool operator==(const HostState &) const = default;
};

// A host found on the network (CollabDiscovery).
struct DiscoveredHost {
    QString name, show;
    QHostAddress address;
    quint16 port = 0;
    qint64 lastSeenMs = 0;
};

} // namespace quewi::collab
