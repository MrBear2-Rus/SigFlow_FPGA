#include "TraceCache.h"

#include <chrono>
#include <utility>

namespace sigflow {
namespace trace {

CachingTraceSource::CachingTraceSource(std::unique_ptr<TraceSource> inner,
                                       std::size_t maxBytes)
    : m_inner(std::move(inner)),
      m_budget(maxBytes)
{
}

bool CachingTraceSource::Open(const std::string& path, std::string& error)
{
    std::lock_guard<std::mutex> ioLock(m_ioMutex);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_cache.clear();
        m_budget.Clear();
        m_stats = TraceCacheStats();
    }
    return m_inner->Open(path, error);
}

const std::vector<SignalInfo>& CachingTraceSource::Signals() const
{
    return m_inner->Signals();
}

const SignalInfo* CachingTraceSource::SignalById(int id) const
{
    return m_inner->SignalById(id);
}

TraceTimeRange CachingTraceSource::TimeRange() const
{
    return m_inner->TimeRange();
}

std::string CachingTraceSource::Timescale() const
{
    return m_inner->Timescale();
}
TraceTimeDomain CachingTraceSource::TimeDomain() const { return m_inner->TimeDomain(); }
std::string CachingTraceSource::CacheIdentity() const {
    std::lock_guard<std::mutex> lock(m_ioMutex);return m_inner->CacheIdentity();
}
std::shared_ptr<TraceSource> CachingTraceSource::PinReadSource() {
    std::lock_guard<std::mutex> lock(m_ioMutex);return m_inner->PinReadSource();
}

TraceCoverageInfo CachingTraceSource::Coverage() const
{
    return m_inner->Coverage();
}

const std::string& CachingTraceSource::Path() const
{
    return m_inner->Path();
}

bool CachingTraceSource::HasSidecar() const
{
    return m_inner->HasSidecar();
}

std::string CachingTraceSource::QueryKey(int signalId, TimeValue t0, TimeValue t1)
{
    return std::to_string(signalId) + ":" + std::to_string(t0) + ":" + std::to_string(t1);
}

std::string CachingTraceSource::ValueKey(int signalId, TimeValue t)
{
    return std::to_string(signalId) + "@" + std::to_string(t);
}

std::size_t CachingTraceSource::EstimateQueryBytes(const std::vector<Transition>& transitions)
{
    std::size_t total = 40 * transitions.size();
    for (const Transition& transition : transitions) {
        total += transition.value.size();
    }
    return total;
}

bool CachingTraceSource::Query(const SignalInfo& signal, TimeValue t0, TimeValue t1,
                               std::vector<Transition>& out, std::string& error)
{
    out.clear();
    if (t1 < t0) return true;
    std::lock_guard<std::mutex> ioLock(m_ioMutex);
    auto pinned = m_inner->PinReadSource();
    auto* source = pinned ? pinned.get() : m_inner.get();
    const std::string cid = source->CacheIdentity();

    // Fixed Time-Tile caching (4096 ticks/tile) so panning & zooming hit cached tiles.
    constexpr TimeValue kTileSize = 4096;
    const TimeValue firstTile = t0 / kTileSize;
    const TimeValue lastTile = t1 / kTileSize;
    if (lastTile - firstTile <= 32) {
        for (TimeValue tile = firstTile; tile <= lastTile; ++tile) {
            const TimeValue tileBegin = tile * kTileSize;
            const TimeValue tileEnd = tileBegin + kTileSize - 1;
            const std::string tileKey = cid + "|tile|" + QueryKey(signal.id, tileBegin, tileEnd);
            std::vector<Transition> tileTransitions;
            bool hitTile = false;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                const auto hit = m_cache.find(tileKey);
                if (hit != m_cache.end() && hit->second.isQuery) {
                    m_budget.Touch(tileKey);
                    ++m_stats.queryHits;
                    tileTransitions = hit->second.transitions;
                    hitTile = true;
                } else {
                    ++m_stats.queryMisses;
                }
            }
            if (!hitTile) {
                const auto fetchStart = std::chrono::steady_clock::now();
                if (!source->Query(signal, tileBegin, tileEnd, tileTransitions, error)) return false;
                const auto fetchUs = static_cast<std::uint64_t>(std::chrono::duration_cast<
                    std::chrono::microseconds>(std::chrono::steady_clock::now() - fetchStart).count());
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_cache.find(tileKey) == m_cache.end()) {
                    CacheEntry entry;
                    entry.isQuery = true;
                    entry.transitions = tileTransitions;
                    const std::vector<std::string> evicted =
                        m_budget.Insert(tileKey, EstimateQueryBytes(tileTransitions));
                    for (const std::string& victim : evicted) m_cache.erase(victim);
                    if (m_budget.Contains(tileKey)) m_cache[tileKey] = std::move(entry);
                }
                m_stats.queryFetchTimeUs += fetchUs;
                m_stats.fetchedTransitions += tileTransitions.size();
            }
            for (const auto& tr : tileTransitions) {
                if (tr.time >= t0 && tr.time <= t1) out.push_back(tr);
            }
        }
        return true;
    }

    const std::string key = cid + "|query|" + QueryKey(signal.id, t0, t1);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto hit = m_cache.find(key);
        if (hit != m_cache.end() && hit->second.isQuery) {
            m_budget.Touch(key);
            ++m_stats.queryHits;
            out = hit->second.transitions;
            return true;
        }
        ++m_stats.queryMisses;
    }

    std::vector<Transition> fetched;
    const auto fetchStart = std::chrono::steady_clock::now();
    {
        if (!source->Query(signal, t0, t1, fetched, error)) return false;
    }
    const auto fetchUs = static_cast<std::uint64_t>(std::chrono::duration_cast<
        std::chrono::microseconds>(std::chrono::steady_clock::now() - fetchStart).count());

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto hit = m_cache.find(key);
        if (hit == m_cache.end()) {
            CacheEntry entry;
            entry.isQuery = true;
            entry.transitions = fetched;
            const std::vector<std::string> evicted =
                m_budget.Insert(key, EstimateQueryBytes(fetched));
            for (const std::string& victim : evicted) m_cache.erase(victim);
            if (m_budget.Contains(key)) m_cache[key] = std::move(entry);
        }
        m_stats.queryFetchTimeUs += fetchUs;
        m_stats.fetchedTransitions += fetched.size();
    }
    out = std::move(fetched);
    return true;
}

bool CachingTraceSource::ValueAt(const SignalInfo& signal, TimeValue t,
                                 std::string& value, std::string& error)
{
    std::lock_guard<std::mutex> ioLock(m_ioMutex);
    auto pinned=m_inner->PinReadSource();auto* source=pinned?pinned.get():m_inner.get();
    const std::string key = source->CacheIdentity()+"|value-at-tick|"+ValueKey(signal.id, t);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto hit = m_cache.find(key);
        if (hit != m_cache.end() && !hit->second.isQuery) {
            m_budget.Touch(key);
            ++m_stats.valueHits;
            value = hit->second.value;
            return true;
        }
        ++m_stats.valueMisses;
    }

    std::string fetched;
    const auto fetchStart = std::chrono::steady_clock::now();
    {
        if (!source->ValueAt(signal, t, fetched, error)) return false;
    }
    const auto fetchUs = static_cast<std::uint64_t>(std::chrono::duration_cast<
        std::chrono::microseconds>(std::chrono::steady_clock::now() - fetchStart).count());

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_cache.find(key) == m_cache.end()) {
            CacheEntry entry;
            entry.isQuery = false;
            entry.value = fetched;
            const std::vector<std::string> evicted = m_budget.Insert(key, fetched.size() + 32);
            for (const std::string& victim : evicted) m_cache.erase(victim);
            if (m_budget.Contains(key)) m_cache[key] = std::move(entry);
        }
        m_stats.valueFetchTimeUs += fetchUs;
    }
    value = std::move(fetched);
    return true;
}

std::size_t CachingTraceSource::CacheBytes() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_budget.UsedBytes();
}

std::size_t CachingTraceSource::CacheEntries() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_cache.size();
}

TraceCacheStats CachingTraceSource::Stats() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_stats;
}

void CachingTraceSource::ResetStats()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stats = TraceCacheStats();
}

} // namespace trace
} // namespace sigflow
