#pragma once

#include "TraceTypes.h"
#include "TraceTimebase.h"

#include <memory>
#include <string>
#include <vector>

namespace sigflow {
namespace trace {

struct LodBucket {
    TimeValue tStart = 0;
    TimeValue tEnd = 0;
    std::string firstValue;
    std::string lastValue;
    std::uint32_t transitionCount = 0;
    bool isMultiToggle = false;
};

// 统一 trace 加载接口（W1-01）。数据层不依赖任何 UI / wx 类型。
class TraceSource {
public:
    virtual ~TraceSource() = default;

    virtual bool Open(const std::string& path, std::string& error) = 0;

    virtual const std::vector<SignalInfo>& Signals() const = 0;
    virtual const SignalInfo* SignalById(int id) const = 0;
    virtual TraceTimeRange TimeRange() const = 0;
    virtual std::string Timescale() const = 0;
    virtual TraceTimeDomain TimeDomain() const { return TraceTimeDomain::Unknown; }
    virtual TraceCoverageInfo Coverage() const { return TraceCoverageInfo{}; }
    virtual const std::string& Path() const = 0;

    // 返回时间在 [t0, t1] 闭区间内的全部跳变（不含 t0 之前的初始值）。
    virtual bool Query(const SignalInfo& signal, TimeValue t0, TimeValue t1,
                       std::vector<Transition>& out, std::string& error) = 0;

    // 像素级 LOD 抽稀查询：将 [t0, t1] 映射至 pixelWidth 桶，单桶 >2 次跳变合并为多跳变包络。
    virtual bool QueryLod(const SignalInfo& signal, TimeValue t0, TimeValue t1,
                          int pixelWidth, std::vector<LodBucket>& out, std::string& error)
    {
        out.clear();
        if (t1 < t0 || pixelWidth <= 0) return true;
        std::vector<Transition> raw;
        if (!Query(signal, t0, t1, raw, error)) return false;
        if (raw.empty()) return true;
        const TimeValue span = std::max<TimeValue>(1, t1 - t0 + 1);
        const int buckets = std::max(1, pixelWidth);
        out.reserve(std::min<std::size_t>(raw.size(), static_cast<std::size_t>(buckets)));
        int lastBucketIdx = -1;
        for (const auto& tr : raw) {
            const TimeValue rel = (tr.time > t0) ? (tr.time - t0) : 0;
            const int bIdx = static_cast<int>(std::min<TimeValue>(
                static_cast<TimeValue>(buckets - 1),
                (rel * static_cast<TimeValue>(buckets)) / span));
            if (bIdx != lastBucketIdx) {
                LodBucket b;
                b.tStart = tr.time;
                b.tEnd = tr.time;
                b.firstValue = tr.value;
                b.lastValue = tr.value;
                b.transitionCount = 1;
                b.isMultiToggle = false;
                out.push_back(std::move(b));
                lastBucketIdx = bIdx;
            } else {
                auto& b = out.back();
                b.tEnd = tr.time;
                b.lastValue = tr.value;
                ++b.transitionCount;
                if (b.transitionCount > 2) b.isMultiToggle = true;
            }
        }
        return true;
    }

    // 返回 t 时刻的信号值（最后一个不晚于 t 的跳变；无跳变时为 "x"）。
    virtual bool ValueAt(const SignalInfo& signal, TimeValue t,
                         std::string& value, std::string& error) = 0;

    virtual bool HasSidecar() const = 0;
    // Offline sources keep the empty identity. Live projections pin a read view
    // so the cache key and fetched values always refer to the same revision.
    virtual std::string CacheIdentity() const { return {}; }
    virtual std::shared_ptr<TraceSource> PinReadSource() { return {}; }
};

} // namespace trace
} // namespace sigflow
