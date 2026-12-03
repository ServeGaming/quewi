// Implemented separately. Constructor/destructor stubs only, so quewi_collab
// links (moc references them) until the real implementation replaces this file.
#include "collab/CollabGuest.h"

#include "core/Workspace.h"

namespace quewi::collab {
CollabDiscovery::CollabDiscovery(QObject *parent) : QObject(parent) {}
CollabDiscovery::~CollabDiscovery() = default;
CollabGuest::CollabGuest(QObject *parent) : QObject(parent) {}
CollabGuest::~CollabGuest() = default;
} // namespace quewi::collab
