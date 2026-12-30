#include "WaveformRenderData.h"
#include "WaveValueFormat.h"

#include <cmath>
#include "../trace/LiveTraceSource.h"
#include <map>

namespace sigflow {
namespace wave {

namespace {

float RowCenter(const WaveViewState& state, int row)
{
    return static_cast<float>(state.headerHeight + row * state.rowHeight +
                              state.rowHeight / 2);
}

float ScalarY(const WaveViewState& state, int row, const std::string& value)
{
    const float center = RowCenter(state, row);
    if (value == "1") return center - 6.0f;
    if (value == "0") return center + 6.0f;
    return center; // x / z / 未知
}

} // namespace

// 遗留：按行索引轮转的 8 色调色板。
// T-325 起波形着色改走 WaveTheme.h 的 SignalColour()（CMP-064 四类语义色：
// clk=brand / rst=accent / 总线=warn / 其它=text1 82%），本表已不再参与渲染，
// 保留仅为兼容既有调用方（当前无调用点）；删除需同步改 WaveformRenderData.h。
const WaveColor& WavePalette(int index)
{
    static const WaveColor palette[] = {
        { 59.0f / 255.0f, 130.0f / 255.0f, 246.0f / 255.0f },  // 蓝
        { 34.0f / 255.0f, 197.0f / 255.0f, 94.0f / 255.0f },   // 绿
        { 234.0f / 255.0f, 179.0f / 255.0f, 8.0f / 255.0f },   // 黄
        { 239.0f / 255.0f, 68.0f / 255.0f, 68.0f / 255.0f },   // 红
        { 168.0f / 255.0f, 85.0f / 255.0f, 247.0f / 255.0f },  // 紫
        { 251.0f / 255.0f, 146.0f / 255.0f, 60.0f / 255.0f },  // 橙
        { 45.0f / 255.0f, 212.0f / 255.0f, 191.0f / 255.0f },  // 青
        { 244.0f / 255.0f, 114.0f / 255.0f, 182.0f / 255.0f }, // 粉
    };
    return palette[index % (sizeof(palette) / sizeof(palette[0]))];
}

std::vector<WaveformSignalData::MultiDelta> QueryMultiDelta(sigflow::trace::TraceSource& source,int signal,uint64_t begin,uint64_t end){
    std::vector<WaveformSignalData::MultiDelta> result;auto pinned=source.PinReadSource();auto* live=dynamic_cast<sigflow::trace::LiveTraceSource*>(pinned?pinned.get():&source);if(!live)return result;
    std::map<uint64_t,std::vector<eda::virtual_board::LiveTransition>> groups;std::optional<eda::virtual_board::TraceCursor> cursor;
    do{auto page=live->QueryExtended(signal,begin,end,cursor);for(auto& event:page.records)groups[event.position.tick].push_back(std::move(event));cursor=page.next;}while(cursor);
    for(auto& [tick,events]:groups)if(events.size()>1)result.push_back({tick,std::move(events)});return result;
}
float WaveformTimeToX(const WaveViewState& state, int width,
                      sigflow::trace::TimeValue t)
{
    if (state.timeSpan == 0) return static_cast<float>(state.leftMargin);
    const double ratio = static_cast<double>(t - state.timeOffset) /
                         static_cast<double>(state.timeSpan);
    return static_cast<float>(state.leftMargin +
        ratio * (width - state.leftMargin - state.rightMargin));
}

bool BuildWaveformFrame(sigflow::trace::TraceSource& source,
                        const WaveViewState& state,
                        int width, int height,
                        WaveformFrame& out)
{
    out.signals.clear();
    out.ticks.clear();
    out.error.clear();
    out.timeUnitLabel = source.TimeDomain() == sigflow::trace::TraceTimeDomain::Physical
        ? "tick=" + source.Timescale() : "sample-index/unknown";
    if (!state.valid || state.timeSpan == 0 ||
        width <= state.leftMargin + state.rightMargin) {
        out.error = "invalid view state or window too small";
        return false;
    }

    const sigflow::trace::TimeValue t0 = state.timeOffset;
    const sigflow::trace::TimeValue t1 = state.EndTime();

    // 时间轴刻度：{1,2,5}×10^k，目标像素间距 >= 90
    {
        const int plotWidth = width - state.leftMargin - state.rightMargin;
        const double pixelsPerTime = static_cast<double>(plotWidth) /
                                     static_cast<double>(state.timeSpan);
        const double target = 90.0 / pixelsPerTime;
        double step = 1.0;
        while (step < target) step *= 10.0;
        for (double candidate : { step / 2.0, step / 5.0, step }) {
            if (candidate >= target) { step = candidate; break; }
        }
        // VCD timestamps are integral.  A sub-unit tick step would truncate to zero
        // and make the alignment calculation below divide/modulo by zero.
        sigflow::trace::TimeValue stepT =
            static_cast<sigflow::trace::TimeValue>(std::ceil(step));
        if (stepT == 0) stepT = 1;
        sigflow::trace::TimeValue tick =
            (t0 / stepT) * stepT + ((t0 % stepT == 0) ? 0 : stepT);
        for (; tick <= t1; tick += stepT) {
            WaveformTick entry;
            entry.time = tick;
            entry.label = std::to_string(tick);
            out.ticks.push_back(std::move(entry));
        }
    }

    out.signals.reserve(state.visibleSignalIds.size());
    int row = 0;
    for (int signalId : state.visibleSignalIds) {
        const sigflow::trace::SignalInfo* info = source.SignalById(signalId);
        if (!info) continue;

        WaveformSignalData data;
        data.id = info->id;
        data.name = info->name;
        data.multiDelta=QueryMultiDelta(source,signalId,t0,t1);
        data.vector = (info->kind == sigflow::trace::SignalKind::Vector ||
                       info->kind == sigflow::trace::SignalKind::Real ||
                       info->kind == sigflow::trace::SignalKind::String);
        WaveDisplayFormat displayFormat = WaveDisplayFormat::Binary;
        if (const auto format = state.displayFormats.find(info->id);
            format != state.displayFormats.end()) {
            displayFormat = format->second;
        }

        std::vector<sigflow::trace::Transition> transitions;
        std::string error;
        if (!source.Query(*info, t0, t1, transitions, error)) {
            out.error = error;
            return false;
        }

        std::string initial;
        if (!source.ValueAt(*info, t0, initial, error)) {
            out.error = error;
            return false;
        }
        if (initial.empty()) initial = "x";
        const auto display = [&](const std::string& value) {
            return FormatWaveValue(value, displayFormat, info->width);
        };
        const auto classifyKind = [&](const std::string& val) -> WaveformSegment::Kind {
            if (val.find('x') != std::string::npos || val.find('X') != std::string::npos) {
                return WaveformSegment::Kind::UnknownX;
            }
            if (val.find('z') != std::string::npos || val.find('Z') != std::string::npos) {
                return WaveformSegment::Kind::HighZ;
            }
            if (data.vector) return WaveformSegment::Kind::Bus;
            return (val == "1") ? WaveformSegment::Kind::Logic1 : WaveformSegment::Kind::Logic0;
        };

        const int plotWidth = std::max(1, width - state.leftMargin - state.rightMargin);
        std::vector<sigflow::trace::LodBucket> lodBuckets;
        if (transitions.size() > static_cast<std::size_t>(plotWidth * 2)) {
            source.QueryLod(*info, t0, t1, plotWidth, lodBuckets, error);
        }

        if (!lodBuckets.empty()) {
            const float startX = WaveformTimeToX(state, width, t0);
            const float endX = WaveformTimeToX(state, width, t1);
            float prevX = startX;
            std::string prevVal = initial;
            data.valueLabels.push_back({ t0, display(initial) });
            for (const auto& b : lodBuckets) {
                const float bx0 = WaveformTimeToX(state, width, b.tStart);
                const float bx1 = std::max(bx0 + 1.0f, WaveformTimeToX(state, width, b.tEnd));
                if (bx0 > prevX) {
                    data.segments.push_back({ prevX, bx0, classifyKind(prevVal) });
                }
                data.segments.push_back({
                    bx0, bx1,
                    b.isMultiToggle ? WaveformSegment::Kind::MultiToggle : classifyKind(b.lastValue)
                });
                prevX = bx1;
                prevVal = b.lastValue;
            }
            if (endX > prevX) {
                data.segments.push_back({ prevX, endX, classifyKind(prevVal) });
            }
        } else if (!data.vector) {
            const float startX = WaveformTimeToX(state, width, t0);
            const float endX = WaveformTimeToX(state, width, t1);
            data.polyline.push_back({ startX, ScalarY(state, row, initial) });
            std::string last = initial;
            float lastX = startX;
            sigflow::trace::TimeValue previousTime = 0;
            bool havePreviousTransition = false;
            for (const sigflow::trace::Transition& tr : transitions) {
                if (havePreviousTransition && tr.time > previousTime &&
                    tr.time - previousTime <= state.shortPulseThreshold) {
                    data.shortPulseTimes.push_back(previousTime);
                }
                const float x = WaveformTimeToX(state, width, tr.time);
                if (tr.value == last) {
                    if (x > lastX + 0.5f) {
                        data.polyline.push_back({ x, ScalarY(state, row, last) });
                        lastX = x;
                    }
                    previousTime = tr.time;
                    havePreviousTransition = true;
                    continue;
                }
                if (x > lastX) {
                    const auto k = classifyKind(last);
                    if (k == WaveformSegment::Kind::UnknownX || k == WaveformSegment::Kind::HighZ) {
                        data.segments.push_back({ lastX, x, k });
                    }
                }
                data.polyline.push_back({ x, ScalarY(state, row, last) });
                data.polyline.push_back({ x, ScalarY(state, row, tr.value) });
                data.valueLabels.push_back({ tr.time, display(tr.value) });
                last = tr.value;
                lastX = x;
                previousTime = tr.time;
                havePreviousTransition = true;
            }
            if (endX > lastX) {
                const auto k = classifyKind(last);
                if (k == WaveformSegment::Kind::UnknownX || k == WaveformSegment::Kind::HighZ) {
                    data.segments.push_back({ lastX, endX, k });
                }
            }
            data.polyline.push_back({ endX, ScalarY(state, row, last) });
        } else {
            const float startX = WaveformTimeToX(state, width, t0);
            const float endX = WaveformTimeToX(state, width, t1);
            float lastX = startX;
            std::string lastVal = initial;
            if (transitions.empty() || transitions.front().time > t0) {
                data.valueLabels.push_back({ t0, display(initial) });
            }
            for (const sigflow::trace::Transition& tr : transitions) {
                const float x = WaveformTimeToX(state, width, tr.time);
                if (x > lastX) {
                    data.segments.push_back({ lastX, x, classifyKind(lastVal) });
                }
                data.valueLabels.push_back({ tr.time, display(tr.value) });
                lastX = x;
                lastVal = tr.value;
            }
            if (endX > lastX) {
                data.segments.push_back({ lastX, endX, classifyKind(lastVal) });
            }
            const float center = RowCenter(state, row);
            data.polyline.push_back({ startX, center });
            data.polyline.push_back({ endX, center });
        }
        out.signals.push_back(std::move(data));
        ++row;
    }
    return true;
}

} // namespace wave
} // namespace sigflow
