#pragma once

#include <QList>
#include <QString>
#include <QUuid>

#include <functional>
#include <optional>

namespace quewi::core { class Workspace; }
namespace quewi::cues { class Cue; }

// Shared outputs: which computer plays which cue (docs/dev/collaboration.md,
// Part 2). Pure logic, no network: CollabHost feeds it the show's role
// assignments and which machines are connected.
namespace quewi::collab {

// Which half of a cue a machine runs. A video cue is a picture and a
// soundtrack; with "video" and "sound" on different computers each runs its
// own half. Everything else is All.
enum class RunPart { All, Picture, Sound };

QString partName(RunPart p);                 // "all" / "picture" / "sound"
RunPart partFromName(const QString &name);   // unknown -> All

// One place a cue's action runs. machine null = this computer (the host).
struct RouteDest {
    QUuid   machine;
    RunPart part = RunPart::All;
    bool operator==(const RouteDest &) const = default;
};

// "sound" (audio cues), "video" (video / image / text: the picture),
// "control" (OSC, MIDI, MSC, light, light-fade, mix) or "" (logic that always
// runs on the host: group, wait, memo, goto, start, stop, pause, load, reset,
// devamp, fade). A video cue's soundtrack is "sound" too: see routeCue().
QString roleForCue(const cues::Cue *cue);

// Where to run `cue`'s action, given who plays each role (null = the host).
//  - Empty result: run it here, the normal way.
//  - A targeting cue (fade / stop / pause / start / load / reset / devamp) runs
//    where its TARGET plays; a fade on a video's opacity goes to the picture
//    machine, on its level to the sound machine; others reach both halves.
//  - A video cue: picture -> the "video" machine, soundtrack -> the "sound"
//    machine (one entry with part All when they're the same).
//  - Group cues, and groups as targets, stay on the host; their children
//    route one by one when they fire. Mix cues' console action isn't routed
//    (MainWindow runs it), so they stay here as well.
// A null machine in the result means this computer runs that part itself.
//
// Part 3 — per-cue "plays on": `override` (optional) is asked about the cue
// whose output it is (the cue itself, or a targeting cue's TARGET). nullopt =
// no choice of its own, use the roles; a null QUuid = the host; else that
// machine (all of the cue, picture and sound). It is asked only for cue types
// the roles would route.
using PlaysOnOverride = std::function<std::optional<QUuid>(const cues::Cue *)>;
QList<RouteDest> routeCue(const core::Workspace *ws, const cues::Cue *cue,
                          const std::function<QUuid(const QString &role)> &machineFor,
                          const PlaysOnOverride &override = {});

// A cue's "playsOn" field: "" (or anything unreadable) = nullopt (by role),
// "host" = a null QUuid (the host), "{uuid}" = that machine.
std::optional<QUuid> parsePlaysOn(const QString &value);
inline constexpr char kPlaysOnHost[] = "host";

} // namespace quewi::collab
