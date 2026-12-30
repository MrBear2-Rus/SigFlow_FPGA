#include "WaveformMiniMap.h"
#include "WaveTheme.h"

#include "WaveformRenderData.h"

#include <wx/dcbuffer.h>
#include <wx/dcclient.h>
#include <wx/pen.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace sigflow {
namespace wave {
namespace {

sigflow::trace::TimeValue FullSpan(const WaveViewState& state)
{
    return state.maxTime == std::numeric_limits<sigflow::trace::TimeValue>::max()
        ? state.maxTime : state.maxTime + 1;
}

int ClampX(int x, int width)
{
    return std::max(0, std::min(width, x));
}

} // namespace

WaveformMiniMap::WaveformMiniMap(
    wxWindow* parent, WaveViewState& state,
    std::shared_ptr<sigflow::trace::TraceSource>& source,
    std::function<void()> onChanged)
    : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE),
      m_state(state), m_source(source), m_onChanged(std::move(onChanged))
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &WaveformMiniMap::OnPaint, this);
    Bind(wxEVT_LEFT_DOWN, &WaveformMiniMap::OnMouseDown, this);
    Bind(wxEVT_MOTION, &WaveformMiniMap::OnMouseMove, this);
    Bind(wxEVT_LEFT_UP, &WaveformMiniMap::OnMouseUp, this);

    // T-140 / THE-030：构造末尾建立订阅 + 立即重施一次（首帧正确）。
    m_themeSubscription = UiTheme::Subscribe([this] {
        ReapplyTheme();
        Refresh(false);
    });
    ReapplyTheme();
}

// T-140 / THE-030：重取缩略图底（ColorsForThemed → bgDeep token）并标记重绘。
// OnPaint 本来就在绘制期取色，这里只需保证窗口底色与之一致；不改任何波形状态。
void WaveformMiniMap::ReapplyTheme()
{
    SetBackgroundColour(ColorsForThemed(m_state.theme).miniMapBackground);
}

void WaveformMiniMap::RefreshOverview()
{
    m_cachedWidth = 0; // Invalidate LOD summary cache on explicit refresh
    Refresh(false);
}

sigflow::trace::TimeValue WaveformMiniMap::TimeAtX(int x) const
{
    const int width = std::max(1, GetClientSize().GetWidth());
    const auto fullSpan = FullSpan(m_state);
    return static_cast<sigflow::trace::TimeValue>(
        static_cast<double>(ClampX(x, width)) / width * fullSpan);
}

void WaveformMiniMap::MoveViewport(int x)
{
    const auto fullSpan = FullSpan(m_state);
    const auto center = TimeAtX(x);
    const auto half = m_state.timeSpan / 2;
    m_state.timeOffset = center > half ? center - half : 0;
    m_state.Clamp();
    RefreshOverview();
    if (m_onChanged) m_onChanged();
}

void WaveformMiniMap::OnPaint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(this);
    const wxSize size = GetClientSize();
    const WaveThemeColors colors = ColorsForThemed(m_state.theme);
    const UiTheme::Colours& ui = UiTheme::PaletteFor(UiModeFor(m_state.theme));
    dc.SetBackground(wxBrush(colors.miniMapBackground));
    dc.Clear();
    if (size.x <= 0 || size.y <= 0) return;

    const auto fullSpan = FullSpan(m_state);
    if (fullSpan == 0) return;
    if (m_source) {
        const std::string curId = m_source->CacheIdentity() + "|" + m_source->Path();
        const int targetPx = std::max(64, size.x);
        if (m_cachedIdentity != curId || m_cachedMaxTime != m_state.maxTime ||
            m_cachedWidth != targetPx || m_cachedSignals != m_state.visibleSignalIds) {
            m_cachedBuckets.clear();
            for (const int id : m_state.visibleSignalIds) {
                const auto* signal = m_source->SignalById(id);
                if (!signal) continue;
                CachedSignalBuckets entry;
                entry.signalId = id;
                std::string err;
                m_source->ValueAt(*signal, 0, entry.initialValue, err);
                m_source->QueryLod(*signal, 0, m_state.maxTime, targetPx, entry.buckets, err);
                m_cachedBuckets.push_back(std::move(entry));
            }
            m_cachedIdentity = curId;
            m_cachedMaxTime = m_state.maxTime;
            m_cachedWidth = targetPx;
            m_cachedSignals = m_state.visibleSignalIds;
        }

        int row = 0;
        for (const auto& entry : m_cachedBuckets) {
            const auto* signal = m_source->SignalById(entry.signalId);
            if (!signal) continue;
            const int y = 8 + (row % std::max(1, size.y - 16)) * 2;
            dc.SetPen(wxPen(SignalColour(signal->name,
                                         signal->kind == sigflow::trace::SignalKind::Vector,
                                         ui)));
            int previousX = 0;
            int previousY = (entry.initialValue == "1") ? y - 2 : y + 2;
            for (const auto& b : entry.buckets) {
                const int x = static_cast<int>(
                    static_cast<double>(b.tStart) / fullSpan * size.x);
                const int nextY = (b.lastValue == "1") ? y - 2 : y + 2;
                dc.DrawLine(previousX, previousY, x, previousY);
                if (b.isMultiToggle) {
                    dc.DrawLine(x, y - 2, x, y + 2);
                } else {
                    dc.DrawLine(x, previousY, x, nextY);
                }
                previousX = x;
                previousY = nextY;
            }
            dc.DrawLine(previousX, previousY, size.x, previousY);
            ++row;
        }
    }

    const int left = static_cast<int>(
        static_cast<double>(m_state.timeOffset) / fullSpan * size.x);
    const auto end = std::min(fullSpan, m_state.timeOffset + m_state.timeSpan);
    const int right = static_cast<int>(static_cast<double>(end) / fullSpan * size.x);
    dc.SetBrush(wxBrush(colors.viewport));
    dc.SetPen(wxPen(ui.accent, 2));
    dc.DrawRectangle(left, 1, std::max(3, right - left), std::max(1, size.y - 2));
    dc.SetPen(wxPen(ui.gridStrong));
    dc.DrawLine(0, size.y - 1, size.x, size.y - 1);
}

void WaveformMiniMap::OnMouseDown(wxMouseEvent& event)
{
    m_dragging = true;
    m_lastX = event.GetX();
    CaptureMouse();
    MoveViewport(m_lastX);
}

void WaveformMiniMap::OnMouseMove(wxMouseEvent& event)
{
    if (!m_dragging || !event.LeftIsDown()) return;
    if (event.GetX() != m_lastX) {
        MoveViewport(event.GetX());
        m_lastX = event.GetX();
    }
}

void WaveformMiniMap::OnMouseUp(wxMouseEvent&)
{
    m_dragging = false;
    if (HasCapture()) ReleaseMouse();
}

} // namespace wave
} // namespace sigflow
