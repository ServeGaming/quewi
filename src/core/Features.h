#pragma once
// Features parked for now. The code stays; flip a switch to bring one back.
namespace quewi::features {
// Object (spatial) audio: VBAP speaker patches, position, trajectories.
// Parked 2026-12-03 (Matthew: "until we decide that we want to use it again").
// Off: its controls are hidden and cues play as normal stereo cues (their
// object-audio settings stay saved in the show, untouched).
inline constexpr bool kObjectAudio = false;
}
