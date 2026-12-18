#include "mix/ConsoleLink.h"

#include <QTimer>

#include <algorithm>

namespace quewi::mix {

ConsoleLink::ConsoleLink(QObject *parent) : QObject(parent)
{
    m_nameTimer = new QTimer(this);
    m_nameTimer->setSingleShot(true);
    m_nameTimer->setInterval(kNameQueryTimeoutMs);
    connect(m_nameTimer, &QTimer::timeout, this, &ConsoleLink::onNameQueryTimeout);
}
ConsoleLink::~ConsoleLink() = default;

void ConsoleLink::setState(State s)
{
    if (m_state == s) return;
    m_state = s;
    // Queued name queries belong to the connection that asked for them.
    if (s != State::Connected) cancelChannelNames();
    emit stateChanged(s);
}

// ── Channel names ────────────────────────────────────────────────────

void ConsoleLink::requestChannelNames(int first, int last)
{
    if (m_state != State::Connected || !m_caps.channelNames) return;
    first = std::max(first, 1);
    last  = std::min(last, m_caps.channelCount);
    if (first > last) return;
    if (!channelNamesPending()) {           // a fresh run
        m_nameRetried.clear();
        m_nameSilentWindows = 0;
        m_nameHeardAny = false;
    }
    for (int ch = first; ch <= last; ++ch)
        if (!m_nameInFlight.contains(ch) && !m_nameQueue.contains(ch))
            m_nameQueue.push_back(ch);
    pumpNameQueries();
}

void ConsoleLink::pumpNameQueries()
{
    while (m_nameInFlight.size() < kNameQueriesInFlight && !m_nameQueue.isEmpty()) {
        const int ch = m_nameQueue.takeFirst();
        m_nameInFlight.insert(ch);
        queryChannelName(ch);
    }
    if (m_nameInFlight.isEmpty()) {
        m_nameTimer->stop();
        return;
    }
    if (!m_nameTimer->isActive()) m_nameTimer->start();
}

void ConsoleLink::noteChannelName(int channel, const QString &name)
{
    if (!isChannelValid(channel)) return;
    const bool wasPending = m_nameInFlight.remove(channel) || m_nameQueue.removeOne(channel);
    if (wasPending) {
        // Progress: the silence window starts again from this answer.
        m_nameHeardAny = true;
        m_nameSilentWindows = 0;
        if (!m_nameInFlight.isEmpty()) m_nameTimer->start();
    }
    emit channelNameReceived(channel, name);
    if (wasPending) {
        pumpNameQueries();
        if (!channelNamesPending()) emit channelNamesFinished();
    }
}

void ConsoleLink::onNameQueryTimeout()
{
    if (m_nameInFlight.isEmpty()) return;
    ++m_nameSilentWindows;

    // Two silent windows and never a single answer: this desk doesn't do
    // names (or isn't listening). Stop asking, quietly.
    if (m_nameSilentWindows >= 2 && !m_nameHeardAny) {
        cancelChannelNames();
        emit channelNamesFinished();
        return;
    }

    // Re-send what's outstanding once (UDP loses things); drop anything that
    // has already had its second chance and move on to the rest.
    const QList<int> stuck(m_nameInFlight.begin(), m_nameInFlight.end());
    for (int ch : stuck) {
        if (m_nameRetried.contains(ch)) {
            m_nameInFlight.remove(ch);
        } else {
            m_nameRetried.insert(ch);
            queryChannelName(ch);
        }
    }
    pumpNameQueries();
    if (!channelNamesPending()) emit channelNamesFinished();
}

void ConsoleLink::cancelChannelNames()
{
    m_nameQueue.clear();
    m_nameInFlight.clear();
    m_nameRetried.clear();
    m_nameSilentWindows = 0;
    if (m_nameTimer) m_nameTimer->stop();
}

void ConsoleLink::setCapabilities(const Capabilities &caps)
{
    m_caps = caps;
    emit capabilitiesChanged();
}

void ConsoleLink::setError(const QString &message)
{
    m_lastError = message;
    emit errorOccurred(message);
}

bool ConsoleLink::isChannelValid(int channel) const
{
    return channel >= 1 && channel <= m_caps.channelCount;
}

bool ConsoleLink::isDcaValid(int dca) const
{
    return dca >= 1 && dca <= m_caps.dcaCount;
}

DcaSet ConsoleLink::sanitize(const DcaSet &dcas) const
{
    DcaSet out;
    for (int dca : dcas)
        if (isDcaValid(dca)) out.insert(dca);
    return out;
}

DcaSet ConsoleLink::dcaAssignment(int channel) const
{
    return m_dcaCache.value(channel);
}

void ConsoleLink::setDcaAssignment(int channel, const DcaSet &dcas)
{
    if (!isChannelValid(channel)) return;

    // Sanitise before the cache, not after: a rejected DCA must never be
    // remembered as assigned, or a later diff would try to "remove" it.
    const DcaSet next     = sanitize(dcas);
    const DcaSet previous = m_dcaCache.value(channel);
    const bool   known    = m_dcaKnown.contains(channel);
    // A no-op is only a no-op if we actually KNOW the desk's state. An empty
    // cache used to count as "the desk has nothing" — so after connect or a
    // scene recall, a mic the desk had on DCA 3 was never taken off it.
    if (known && previous == next) return;

    m_dcaCache.insert(channel, next);
    m_dcaKnown.insert(channel);
    writeDcaAssignment(channel, previous, next, known);
}

void ConsoleLink::noteSurfaceDcaAssignment(int channel, const DcaSet &dcas, bool complete)
{
    if (!isChannelValid(channel)) return;

    const DcaSet next = sanitize(dcas);
    if (complete) m_dcaKnown.insert(channel);
    if (m_dcaCache.value(channel) == next) return;

    m_dcaCache.insert(channel, next);
    emit surfaceDcaAssignmentChanged(channel, next);
}

void ConsoleLink::forgetDcaState()
{
    m_dcaCache.clear();
    m_dcaKnown.clear();
}

void ConsoleLink::applyCue(const QHash<int, DcaSet> &assignments,
                           const QSet<int> &controlled)
{
    // Every controlled channel not named by the cue is unassigned and muted.
    // That rule is the whole safety property of DCA cueing: a mic that isn't
    // in this scene is off, and there's no way to forget one. Channels quewi
    // doesn't control are left exactly as the operator has them.
    QSet<int> channels = controlled;
    for (auto it = assignments.constBegin(); it != assignments.constEnd(); ++it)
        channels.insert(it.key());
    QList<int> ordered(channels.begin(), channels.end());
    std::sort(ordered.begin(), ordered.end());   // deterministic wire order

    for (int channel : ordered) {
        if (!isChannelValid(channel)) continue;
        const auto it = assignments.constFind(channel);
        const DcaSet want = (it != assignments.constEnd()) ? sanitize(*it) : DcaSet{};

        setDcaAssignment(channel, want);
        setChannelMuted(channel, want.isEmpty());
    }
}

} // namespace quewi::mix
