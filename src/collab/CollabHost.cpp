// Implemented separately. Constructor/destructor stubs only, so quewi_collab
// links (moc references them) until the real implementation replaces this file.
#include "collab/CollabHost.h"

namespace quewi::collab {
CollabHost::CollabHost(QObject *parent) : QObject(parent) {}
CollabHost::~CollabHost() = default;
} // namespace quewi::collab
