#include "WaveformView.h"
#include "WaveTheme.h"

#include "WaveAnalysis.h"
#include "WaveCompareHub.h"
#include "WaveformGLCanvas.h"
#include "WaveformTextLayer.h"
#include "WaveformMiniMap.h"

#include <wx/bitmap.h>
#include <wx/weakref.h>
#include <wx/brush.h>
#include <wx/dcbuffer.h>
#include <wx/dcclient.h>
#include <wx/pen.h>
#include <wx/menu.h>

#include <algorithm>
#include <cstdlib>
#include <cstdio>

namespace sigflow {
namespace wave {

namespace {

constexpr std::size_t kMaxAutoSignals = 128;

} // namespace

WaveformView::WaveformView(wxWindow* parent, bool forceSoftware)
    : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
               wxWANTS_CHARS),
      m_forceSoftware(forceSoftware)
{
    WaveCompareHub::Register(this);
    SetBackgroundColour(ColorsForThemed(m_state.theme).background);
    Bind(wxEVT_PAINT, &WaveformView::OnPaint, this);
    Bind(wxEVT_SIZE, &WaveformView::OnSize, this);
    Bind(wxEVT_MOUSEWHEEL, &WaveformView::OnMouseWheel, this);
    Bind(wxEVT_LEFT_DOWN, &WaveformView::OnMouseDown, this);
    Bind(wxEVT_MOTION, &WaveformView::OnMouseMove, this);
    Bind(wxEVT_LEFT_UP, &WaveformView::OnMouseUp, this);
    Bind(wxEVT_RIGHT_DOWN, &WaveformView::OnRightDown, this);
    Bind(wxEVT_RIGHT_UP, &WaveformView::OnRightUp, this);
    Bind(wxEVT_KEY_DOWN, &WaveformView::OnKeyDown, this);

    if (!m_forceSoftware) {
        RebuildGlCanvas();
    }
    m_miniMap = new WaveformMiniMap(this, m_state, m_source,
                                    [this]() {
                                        if (m_glCanvas) m_glCanvas->Refresh();
                                        Refresh();
                                        NotifyViewChanged();
                                    });

    // T-140 / THE-030：构造末尾建立订阅 + 立即重施一次（首帧正确）。
    // 回调只做"重取 ColorsForThemed + Refresh(false)"：不重布局、不改波形语义、
    // 不重建 GL 画布、不触达解析/查询路径。
    m_themeSubscription = UiTheme::Subscribe([this] {
        ReapplyTheme();
        Refresh(false);
    });
    ReapplyTheme();
}

// T-140 / THE-030：重取本视图（按 m_state.theme 选择的波形观察档）的 token 底色。
// WaveformView::SetTheme() 仍是**改变观察档**的唯一业务入口；本函数只做重施，
// 因此可安全地被主题订阅重复调用（幂等）。
void WaveformView::ReapplyTheme()
{
    const WaveThemeColors colors = ColorsForThemed(m_state.theme);
    SetBackgroundColour(colors.background);
    if (m_miniMap) {
        // 缩略图内嵌在本窗口底部，保持与其 OnPaint 取色（miniMapBackground）一致。
        m_miniMap->SetBackgroundColour(colors.miniMapBackground);
        m_miniMap->Refresh(false);
    }
    if (m_glCanvas) {
        // 仅标记 GL 画布重绘：GL 在 paint 时按 ColorsForThemed 取色，无需重建上下文。
        m_glCanvas->Refresh(false);
    }
}

WaveformView::~WaveformView()
{
    WaveCompareHub::Unregister(this);
}

void WaveformView::RebuildGlCanvas()
{
    if (m_glCanvas) return;
    // 延迟回调必须持**弱引用**：GL 初始化失败后要经 wxTheApp->CallAfter 回到 UI 线程，
    // 而视图可能在这次派发之前就被销毁（关标签页、重载 trace），
    // 捕获裸 this 就是 use-after-free。同仓 MainFrame 已用同样写法。
    wxWeakRef<WaveformView> weakSelf(this);
    try {
        m_glCanvas = new WaveformGLCanvas(
            this, m_state, m_source,
            [weakSelf]() {
                if (!wxTheApp) return;
                wxTheApp->CallAfter([weakSelf]() {
                    if (WaveformView* self = weakSelf.get()) {
                        self->OnGlFailed();
                    }
                });
            },
            [this]() { NotifyViewChanged(); },
            [this](const wxPoint& point, sigflow::trace::TimeValue a,
                   sigflow::trace::TimeValue b) {
                ShowContextMenu(m_glCanvas->GetPosition() + point, a, b);
            });
    } catch (...) {
        m_glCanvas = nullptr;
    }
}

void WaveformView::OnGlFailed()
{
    if (!m_glCanvas) return;
    WaveformGLCanvas* canvas = m_glCanvas;
    m_glCanvas = nullptr;
    canvas->Destroy();
    Refresh();
}

bool WaveformView::UsingOpenGL() const
{
    return m_glCanvas != nullptr;
}

void WaveformView::SetTraceSource(std::shared_ptr<sigflow::trace::TraceSource> source)
{
    m_source = std::move(source);
    m_state = WaveViewState();
    m_state.visibleSignalIds.clear();
    if (m_source) {
        const sigflow::trace::TraceTimeRange range = m_source->TimeRange();
        m_state.maxTime = range.valid ? range.end : 0;
        WaveViewInteraction::Reset(m_state);
    }
    RefreshMiniMap();
    if (m_glCanvas) {
        // GL 画布引用 m_state / m_source，无需重建；仅需刷新
        m_glCanvas->Refresh();
    }
    Refresh();
}

void WaveformView::SetEvents(const std::vector<WaveEvent>& events)
{
    m_state.events = events;
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
}
void WaveformView::RefreshLiveExtent(){
    if(!m_source)return;auto range=m_source->TimeRange();if(!range.valid)return;
    bool full=m_state.timeOffset==0 && m_state.timeSpan>m_state.maxTime;m_state.maxTime=range.end;m_state.valid=true;
    if(full)WaveViewInteraction::Reset(m_state);else m_state.Clamp();RefreshMiniMap();if(m_glCanvas)m_glCanvas->Refresh();Refresh();
}

void WaveformView::SetTheme(WaveTheme theme)
{
    m_state.theme = theme;
    const WaveThemeColors colors = ColorsForThemed(theme);
    SetBackgroundColour(colors.background);
    if (m_miniMap) m_miniMap->SetBackgroundColour(colors.miniMapBackground);
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
    RefreshMiniMap();
    NotifyViewChanged();
}

void WaveformView::RefreshMiniMap()
{
    if (m_miniMap) m_miniMap->RefreshOverview();
}

int WaveformView::ContentHeight() const
{
    constexpr int kMiniMapHeight = 34;
    return std::max(1, GetClientSize().GetHeight() - kMiniMapHeight);
}

void WaveformView::ShowContextMenu(const wxPoint& point,
                                   sigflow::trace::TimeValue a,
                                   sigflow::trace::TimeValue b)
{
    if (a > b) std::swap(a, b);
    wxMenu menu;
    const int setRange = wxID_HIGHEST + 201;
    const int zoomRange = wxID_HIGHEST + 202;
    const int marker = wxID_HIGHEST + 203;
    const int playhead = wxID_HIGHEST + 204;
    const int clearRange = wxID_HIGHEST + 205;
    menu.Append(setRange, "Set A-B to selected range");
    menu.Append(zoomRange, "Zoom to selected range");
    menu.AppendSeparator();
    menu.Append(marker, "Add marker at start");
    menu.Append(playhead, "Set playhead at start");
    menu.AppendSeparator();
    menu.Append(clearRange, "Clear A-B");
    menu.Bind(wxEVT_MENU, [this, a, b](wxCommandEvent&) {
        m_state.SetRange(a, b);
        Refresh();
        RefreshMiniMap();
        NotifyViewChanged();
    }, setRange);
    menu.Bind(wxEVT_MENU, [this, a, b](wxCommandEvent&) {
        m_state.timeOffset = a;
        m_state.timeSpan = b > a ? b - a : 1;
        m_state.Clamp();
        Refresh();
        RefreshMiniMap();
        NotifyViewChanged();
    }, zoomRange);
    menu.Bind(wxEVT_MENU, [this, a](wxCommandEvent&) { AddMarkerAt(a); }, marker);
    menu.Bind(wxEVT_MENU, [this, a](wxCommandEvent&) { SetPlayhead(a); }, playhead);
    menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { ClearAB(); }, clearRange);
    PopupMenu(&menu, point);
}

void WaveformView::AddMarkerAt(sigflow::trace::TimeValue t)
{
    WaveMarker marker;
    marker.time = t;
    marker.label = "M" + std::to_string(m_state.markers.size() + 1);
    m_state.markers.push_back(marker);
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
    NotifyViewChanged();
}

void WaveformView::ClearMarkers()
{
    m_state.markers.clear();
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
    NotifyViewChanged();
}

void WaveformView::SetAB(sigflow::trace::TimeValue a, sigflow::trace::TimeValue b)
{
    m_state.abA = a;
    m_state.abB = b;
    m_state.hasAB = true;
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
    NotifyViewChanged();
}

void WaveformView::ClearAB()
{
    m_state.hasAB = false;
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
    NotifyViewChanged();
}

void WaveformView::SetPlayhead(sigflow::trace::TimeValue t)
{
    m_state.playhead = t;
    m_state.hasPlayhead = true;
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
    NotifyViewChanged();
}

void WaveformView::ClearPlayhead()
{
    m_state.hasPlayhead = false;
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
    NotifyViewChanged();
}

std::string WaveformView::MeasurementText() const
{
    if (!m_state.hasAB || !m_source) return std::string();
    for (int signalId : m_state.visibleSignalIds) {
        const sigflow::trace::SignalInfo* signal = m_source->SignalById(signalId);
        if (!signal || signal->kind != sigflow::trace::SignalKind::Scalar) continue;
        WaveMeasurement measure;
        std::string error;
        if (!MeasureSignal(*m_source, *signal, m_state.abA, m_state.abB,
                           m_glitchThreshold, measure)) {
            return std::string();
        }
        char buffer[192];
        std::snprintf(buffer, sizeof(buffer),
                      "%s  ΔT=%llu ticks  edges=%llu  x/z=%llu  glitch=%llu  "
                      "period=%.1f ticks  duty=%.1f%%",
                      signal->name.c_str(),
                      static_cast<unsigned long long>(m_state.abB >= m_state.abA
                          ? m_state.abB - m_state.abA : m_state.abA - m_state.abB),
                      static_cast<unsigned long long>(measure.edgeCount),
                      static_cast<unsigned long long>(measure.xzCount),
                      static_cast<unsigned long long>(measure.glitchCount),
                      measure.avgPeriod, measure.dutyCycle * 100.0);
        return std::string(buffer) + (m_source->TimeDomain() == sigflow::trace::TraceTimeDomain::Physical
            ? " [tick=" + m_source->Timescale() + "]" : " [sample-index/unknown time]");
    }
    return std::string();
}

void WaveformView::SetOnViewChanged(std::function<void()> callback)
{
    m_onViewChanged = std::move(callback);
}

void WaveformView::NotifyViewChanged()
{
    if (m_suppressNotify) return;
    WaveCompareHub::OnViewChanged(this);
    if (m_onViewChanged) m_onViewChanged();
}

void WaveformView::ApplyLinkedWindow(const WaveformView* source)
{
    if (!source) return;
    if (!m_source || !source->m_source || m_source->Timescale() != source->m_source->Timescale() ||
        m_source->TimeDomain() != source->m_source->TimeDomain() ||
        m_source->TimeDomain() == sigflow::trace::TraceTimeDomain::Unknown) return;
    m_suppressNotify = true;
    m_state.timeOffset = source->m_state.timeOffset;
    m_state.timeSpan = source->m_state.timeSpan;
    m_suppressNotify = false;
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
}

void WaveformView::ApplyLinkedPlayhead(const WaveformView* source)
{
    if (!source) return;
    if (!m_source || !source->m_source || m_source->Timescale() != source->m_source->Timescale() ||
        m_source->TimeDomain() != source->m_source->TimeDomain() ||
        m_source->TimeDomain() == sigflow::trace::TraceTimeDomain::Unknown) return;
    m_suppressNotify = true;
    m_state.playhead = source->m_state.playhead;
    m_state.hasPlayhead = source->m_state.hasPlayhead;
    m_suppressNotify = false;
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
}

WaveSessionData WaveformView::CaptureSession() const
{
    WaveSessionData session;
    session.sourcePath = m_source ? m_source->Path() : std::string();
    session.visibleSignalIds = m_state.visibleSignalIds;
    session.signalDisplayFormats = m_state.displayFormats;
    session.signalGroups = m_state.signalGroups;
    for (const int id : m_state.pinnedSignalIds) session.signalPinned[id] = true;
    session.timeOffset = m_state.timeOffset;
    session.timeSpan = m_state.timeSpan;
    session.markers = m_state.markers;
    session.events = m_state.events;
    session.playhead = m_state.playhead;
    session.hasPlayhead = m_state.hasPlayhead;
    session.abA = m_state.abA;
    session.abB = m_state.abB;
    session.hasAB = m_state.hasAB;
    session.theme = m_state.theme;
    return session;
}

void WaveformView::ApplySession(const WaveSessionData& session)
{
    m_state.timeOffset = session.timeOffset;
    m_state.timeSpan = session.timeSpan;
    m_state.markers = session.markers;
    m_state.events = session.events;
    m_state.playhead = session.playhead;
    m_state.hasPlayhead = session.hasPlayhead;
    m_state.abA = session.abA;
    m_state.abB = session.abB;
    m_state.hasAB = session.hasAB;
    m_state.theme = session.theme;
    SetBackgroundColour(ColorsForThemed(m_state.theme).background);
    if (m_miniMap) m_miniMap->SetBackgroundColour(ColorsForThemed(m_state.theme).miniMapBackground);
    m_state.visibleSignalIds = session.visibleSignalIds;
    m_state.displayFormats.clear();
    m_state.signalGroups.clear();
    m_state.pinnedSignalIds.clear();
    if (m_source) {
        for (const auto& binding : session.signalBindings) {
            for (const auto& signal : m_source->Signals()) {
                if (signal.fullName == binding.signalKey) {
                    m_state.displayFormats[signal.id] = binding.displayFormat;
                    if (!binding.group.empty()) m_state.signalGroups[signal.id] = binding.group;
                    if (binding.pinned) m_state.pinnedSignalIds.insert(signal.id);
                    break;
                }
            }
        }
        for (const auto& [id, format] : session.signalDisplayFormats) {
            m_state.displayFormats[id] = format;
        }
        for (const auto& [id, group] : session.signalGroups) m_state.signalGroups[id] = group;
        for (const auto& [id, pinned] : session.signalPinned) {
            if (pinned) m_state.pinnedSignalIds.insert(id);
        }
    }
    m_state.Clamp();
    RefreshMiniMap();
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
}

void WaveformView::SetVisibleSignals(const std::vector<int>& signalIds)
{
    m_state.visibleSignalIds = signalIds;
    m_state.Clamp();
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
}

void WaveformView::SetDisplayFormat(int signalId, WaveDisplayFormat format)
{
    if (!m_source || !m_source->SignalById(signalId)) return;
    m_state.displayFormats[signalId] = format;
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
    NotifyViewChanged();
}

WaveDisplayFormat WaveformView::DisplayFormat(int signalId) const
{
    const auto it = m_state.displayFormats.find(signalId);
    return it == m_state.displayFormats.end() ? WaveDisplayFormat::Binary : it->second;
}

void WaveformView::SetSignalGroup(int signalId, const std::string& group)
{
    if (!m_source || !m_source->SignalById(signalId)) return;
    if (group.empty()) m_state.signalGroups.erase(signalId);
    else m_state.signalGroups[signalId] = group;
    Refresh();
    NotifyViewChanged();
}

std::string WaveformView::SignalGroup(int signalId) const
{
    const auto it = m_state.signalGroups.find(signalId);
    return it == m_state.signalGroups.end() ? std::string() : it->second;
}

void WaveformView::SetSignalPinned(int signalId, bool pinned)
{
    if (!m_source || !m_source->SignalById(signalId)) return;
    if (pinned) {
        m_state.pinnedSignalIds.insert(signalId);
        auto it = std::find(m_state.visibleSignalIds.begin(), m_state.visibleSignalIds.end(), signalId);
        if (it != m_state.visibleSignalIds.end()) {
            m_state.visibleSignalIds.erase(it);
            m_state.visibleSignalIds.insert(m_state.visibleSignalIds.begin(), signalId);
        }
    } else {
        m_state.pinnedSignalIds.erase(signalId);
    }
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
    NotifyViewChanged();
}

bool WaveformView::SignalPinned(int signalId) const
{
    return m_state.pinnedSignalIds.count(signalId) != 0;
}

void WaveformView::AutoSelectSignals()
{
    if (!m_source) return;
    const auto& signals = m_source->Signals();
    const std::size_t count = std::min(signals.size(), kMaxAutoSignals);
    m_state.visibleSignalIds.clear();
    m_state.visibleSignalIds.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        m_state.visibleSignalIds.push_back(signals[i].id);
    }
    m_state.Clamp();
}

void WaveformView::ZoomIn()
{
    WaveViewInteraction::ZoomStep(m_state, true);
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
    RefreshMiniMap();
    NotifyViewChanged();
}

void WaveformView::ZoomOut()
{
    WaveViewInteraction::ZoomStep(m_state, false);
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
    RefreshMiniMap();
    NotifyViewChanged();
}

void WaveformView::ZoomReset()
{
    WaveViewInteraction::Reset(m_state);
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
    RefreshMiniMap();
    NotifyViewChanged();
}

void WaveformView::PanTime(double viewportFrac)
{
    WaveViewInteraction::PanBy(m_state, viewportFrac);
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
    RefreshMiniMap();
}

void WaveformView::JumpToEdge(bool forward)
{
    if (!m_source || m_state.visibleSignalIds.empty()) return;
    const sigflow::trace::SignalInfo* signal =
        m_source->SignalById(m_state.visibleSignalIds.front());
    if (!signal) return;

    std::vector<sigflow::trace::Transition> transitions;
    std::string error;
    if (forward) {
        const sigflow::trace::TimeValue from = m_state.EndTime();
        if (m_source->Query(*signal, from, from + m_state.timeSpan, transitions, error) &&
            !transitions.empty()) {
            WaveViewInteraction::JumpToTime(m_state, transitions.front().time);
        }
    } else {
        const sigflow::trace::TimeValue to = m_state.timeOffset;
        if (m_source->Query(*signal, 0, to, transitions, error) && !transitions.empty()) {
            WaveViewInteraction::JumpToTime(m_state, transitions.back().time);
        }
    }
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
}

void WaveformView::JumpToTime(sigflow::trace::TimeValue t)
{
    WaveViewInteraction::JumpToTime(m_state, t);
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
    RefreshMiniMap();
    NotifyViewChanged();
}

void WaveformView::OnSize(wxSizeEvent& event)
{
    constexpr int kMiniMapHeight = 34;
    if (m_miniMap) {
        m_miniMap->SetSize(0, std::max(0, GetClientSize().GetHeight() - kMiniMapHeight),
                           GetClientSize().GetWidth(), kMiniMapHeight);
    }
    if (m_glCanvas) {
        m_glCanvas->SetSize(0, 0, GetClientSize().GetWidth(), ContentHeight());
    }
    event.Skip();
}

void WaveformView::OnPaint(wxPaintEvent&)
{
    if (m_glCanvas) return; // GL 子窗口负责绘制
    wxPaintDC dc(this);
    RenderSoftware(dc);
}

void WaveformView::RenderSoftware(wxDC& dc)
{
    wxSize size = GetClientSize();
    size.SetHeight(ContentHeight());
    const WaveThemeColors colors = ColorsForThemed(m_state.theme);
    const UiTheme::Colours& ui = UiTheme::PaletteFor(UiModeFor(m_state.theme));
    dc.SetBackground(wxBrush(colors.background));
    dc.Clear();
    if (!m_source) {
        dc.SetTextForeground(colors.text);
        dc.DrawText("Open a trace file to view waveforms.", 12, 12);
        return;
    }
    if (size.GetWidth() <= 0 || size.GetHeight() <= 0) return;

    m_state.Clamp();
    WaveformFrame frame;
    std::string error;
    if (!BuildWaveformFrame(*m_source, m_state, size.GetWidth(), size.GetHeight(), frame)) {
        dc.SetTextForeground(ui.danger);
        dc.DrawText(frame.error.empty() ? "Unable to build waveform data." : frame.error, 12, 12);
        return;
    }

    // 网格
    dc.SetPen(wxPen(colors.grid));
    for (const WaveformTick& tick : frame.ticks) {
        const int x = static_cast<int>(
            WaveformTimeToX(m_state, size.GetWidth(), tick.time));
        dc.DrawLine(x, m_state.headerHeight, x, size.GetHeight());
    }

    // 波形（CMP-064：clk=brand / rst=accent / 总线=warn / 其它=text1 82%）
    for (const WaveformSignalData& signal : frame.signals) {
        const int row = static_cast<int>(&signal - frame.signals.data());
        const int rowTop = m_state.headerHeight + row * m_state.rowHeight;
        const int yTop = rowTop + 6;
        const int yMid = rowTop + m_state.rowHeight / 2;
        const int yBot = rowTop + m_state.rowHeight - 6;
        const wxColour sigCol = SignalColour(signal.name, signal.vector, ui);

        if (signal.segments.empty()) {
            dc.SetPen(wxPen(sigCol, 1));
            std::vector<wxPoint> points;
            points.reserve(signal.polyline.size());
            for (const WaveformPoint& point : signal.polyline) {
                points.push_back(wxPoint(static_cast<int>(point.x),
                                         static_cast<int>(point.y)));
            }
            if (points.size() >= 2) dc.DrawLines(points.size(), points.data());
        } else {
            // Draw scalar polyline if present, then overlay 4-state X/Z, Hex Bus, and MultiToggle LOD
            if (!signal.vector && signal.polyline.size() >= 2) {
                dc.SetPen(wxPen(sigCol, 1));
                std::vector<wxPoint> points;
                points.reserve(signal.polyline.size());
                for (const WaveformPoint& point : signal.polyline) {
                    points.push_back(wxPoint(static_cast<int>(point.x),
                                             static_cast<int>(point.y)));
                }
                dc.DrawLines(points.size(), points.data());
            }
            for (const WaveformSegment& seg : signal.segments) {
                const int x0 = static_cast<int>(seg.x0);
                const int x1 = static_cast<int>(seg.x1);
                if (x1 <= x0) continue;
                if (seg.kind == WaveformSegment::Kind::UnknownX) {
                    dc.SetPen(wxPen(ui.danger, 1));
                    dc.DrawLine(x0, yTop, x1, yTop);
                    dc.DrawLine(x0, yBot, x1, yBot);
                    for (int hx = x0; hx < x1; hx += 6) {
                        dc.DrawLine(hx, yTop, std::min(x1, hx + 4), yBot);
                    }
                } else if (seg.kind == WaveformSegment::Kind::HighZ) {
                    dc.SetPen(wxPen(ui.warn, 1, wxPENSTYLE_SHORT_DASH));
                    dc.DrawLine(x0, yMid, x1, yMid);
                } else if (seg.kind == WaveformSegment::Kind::MultiToggle) {
                    dc.SetPen(wxPen(ui.accent, 1));
                    dc.SetBrush(wxBrush(ui.accent));
                    dc.DrawRectangle(x0, yTop, std::max(2, x1 - x0), std::max(2, yBot - yTop));
                } else if (seg.kind == WaveformSegment::Kind::Bus) {
                    dc.SetPen(wxPen(sigCol, 1));
                    const int pinch = std::min(3, (x1 - x0) / 2);
                    const wxPoint hex[6] = {
                        {x0, yMid}, {x0 + pinch, yTop}, {x1 - pinch, yTop},
                        {x1, yMid}, {x1 - pinch, yBot}, {x0 + pinch, yBot}
                    };
                    dc.DrawLines(6, hex);
                    dc.DrawLine(hex[5].x, hex[5].y, hex[0].x, hex[0].y);
                }
            }
        }
        if (!signal.shortPulseTimes.empty()) {
            dc.SetPen(wxPen(ui.warn, 1));
            for (const auto time : signal.shortPulseTimes) {
                const int x = static_cast<int>(
                    WaveformTimeToX(m_state, size.GetWidth(), time));
                if (x >= m_state.leftMargin &&
                    x <= size.GetWidth() - m_state.rightMargin) {
                    dc.DrawLine(x, rowTop + 3, x, rowTop + m_state.rowHeight - 3);
                }
            }
        }
    }

    // ── W3 覆盖层：A-B / 播放头 / Marker / 事件 ──
    const int plotRight = size.GetWidth() - m_state.rightMargin;
    if (m_state.hasAB) {
        const int xa = static_cast<int>(
            WaveformTimeToX(m_state, size.GetWidth(), m_state.abA));
        const int xb = static_cast<int>(
            WaveformTimeToX(m_state, size.GetWidth(), m_state.abB));
        dc.SetPen(wxPen(ui.warn, 1));
        dc.DrawLine(xa, m_state.headerHeight, xa, size.GetHeight());
        dc.DrawLine(xb, m_state.headerHeight, xb, size.GetHeight());
    }
    if (m_state.hasPlayhead) {
        const int xp = static_cast<int>(
            WaveformTimeToX(m_state, size.GetWidth(), m_state.playhead));
        dc.SetPen(wxPen(ui.text1, 1));
        dc.DrawLine(xp, m_state.headerHeight, xp, size.GetHeight());
    }
    for (const WaveMarker& marker : m_state.markers) {
        const int x = static_cast<int>(
            WaveformTimeToX(m_state, size.GetWidth(), marker.time));
        const wxColour color((marker.color >> 16) & 0xFF, (marker.color >> 8) & 0xFF,
                             marker.color & 0xFF);
        dc.SetPen(wxPen(color, 1));
        dc.DrawLine(x, m_state.headerHeight, x, size.GetHeight());
    }
    for (const WaveEvent& event : m_state.events) {
        const int x = static_cast<int>(
            WaveformTimeToX(m_state, size.GetWidth(), event.time));
        const wxColour color((event.color >> 16) & 0xFF, (event.color >> 8) & 0xFF,
                             event.color & 0xFF);
        dc.SetPen(wxPen(color, 1));
        dc.DrawLine(x, m_state.headerHeight, x, size.GetHeight());
    }

    DrawTextLayer(dc, frame, m_state, size.GetWidth(), size.GetHeight());
}

void WaveformView::OnMouseWheel(wxMouseEvent& event)
{
    if (event.ShiftDown()) {
        const int maxScroll = std::max(0, ContentHeight() - GetClientSize().GetHeight());
        const int step = (event.GetWheelRotation() > 0) ? -m_state.rowHeight : m_state.rowHeight;
        m_state.verticalScrollOffset = std::clamp(m_state.verticalScrollOffset + step, 0, maxScroll);
        Refresh();
        return;
    }
    const wxSize size = GetClientSize();
    const int plotWidth = size.GetWidth() - m_state.leftMargin - m_state.rightMargin;
    const double frac = plotWidth > 0
        ? static_cast<double>(event.GetX() - m_state.leftMargin) / plotWidth
        : 0.5;
    WaveViewInteraction::ZoomAt(m_state, frac, event.GetWheelRotation() > 0 ? 0.7 : 1.45);
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
    RefreshMiniMap();
}

void WaveformView::OnMouseDown(wxMouseEvent& event)
{
    if(InspectMultiDeltaAt(event.GetPosition(),GetClientSize().x))return;
    m_dragging = true;
    m_lastMouseX = event.GetX();
    m_dragStartX = event.GetX();
    m_ctrlDrag = event.ControlDown();
    SetFocus();
}
bool WaveformView::InspectMultiDeltaAt(const wxPoint& point,int width){
    if(!m_source || !m_multiDeltaHandler || point.y<m_state.headerHeight)return false;
    auto row=(point.y-m_state.headerHeight)/m_state.rowHeight;if(row<0 || size_t(row)>=m_state.visibleSignalIds.size())return false;
    auto signal=m_state.visibleSignalIds[row];auto groups=QueryMultiDelta(*m_source,signal,m_state.timeOffset,m_state.EndTime());
    for(const auto& group:groups)if(std::abs(WaveformTimeToX(m_state,width,group.tick)-point.x)<=FromDIP(9)){m_multiDeltaHandler(signal,group.tick);return true;}return false;
}

void WaveformView::OnMouseMove(wxMouseEvent& event)
{
    if (m_rightDragging && event.RightIsDown()) return;
    const wxSize size = GetClientSize();
    const int plotWidth = size.GetWidth() - m_state.leftMargin - m_state.rightMargin;
    if (plotWidth <= 0) return;
    if (!m_dragging) return;
    if (m_ctrlDrag) {
        const sigflow::trace::TimeValue b =
            WaveViewInteraction::TimeAtX(m_state, size.GetWidth(), event.GetX());
        if (!m_state.hasAB) {
            m_state.abA = WaveViewInteraction::TimeAtX(
                m_state, size.GetWidth(), m_dragStartX);
            m_state.hasAB = true;
        }
        m_state.abB = b;
        if (m_glCanvas) m_glCanvas->Refresh();
        Refresh();
        return;
    }
    const double frac = static_cast<double>(event.GetX() - m_lastMouseX) / plotWidth;
    WaveViewInteraction::PanBy(m_state, -frac);
    m_lastMouseX = event.GetX();
    if (m_glCanvas) m_glCanvas->Refresh();
    Refresh();
}

void WaveformView::OnMouseUp(wxMouseEvent&)
{
    const bool wasCtrl = m_ctrlDrag;
    const bool wasDrag = m_dragging;
    const bool moved = std::abs(m_lastMouseX - m_dragStartX) >= 3;
    m_dragging = false;
    m_ctrlDrag = false;
    if (!wasDrag) return;
    const wxSize size = GetClientSize();
    if (wasCtrl) {
        if (!moved) {
            ClearAB();
        } else {
            NotifyViewChanged();
        }
        return;
    }
    if (moved) {
        RefreshMiniMap();
        NotifyViewChanged();
        return;
    }
    // 单击：Shift 放置 Marker，否则放置播放头
    const sigflow::trace::TimeValue t =
        WaveViewInteraction::TimeAtX(m_state, size.GetWidth(), m_dragStartX);
    if (wxGetKeyState(WXK_SHIFT)) {
        AddMarkerAt(t);
    } else {
        SetPlayhead(t);
    }
}

void WaveformView::OnRightDown(wxMouseEvent& event)
{
    m_rightDragging = true;
    m_rightStartX = event.GetX();
    CaptureMouse();
}

void WaveformView::OnRightUp(wxMouseEvent& event)
{
    if (!m_rightDragging) return;
    m_rightDragging = false;
    if (HasCapture()) ReleaseMouse();
    const auto a = WaveViewInteraction::TimeAtX(m_state, GetClientSize().GetWidth(),
                                                 m_rightStartX);
    const auto b = WaveViewInteraction::TimeAtX(m_state, GetClientSize().GetWidth(),
                                                 event.GetX());
    ShowContextMenu(event.GetPosition(), a, b);
}

void WaveformView::OnKeyDown(wxKeyEvent& event)
{
    const int key = event.GetKeyCode();
    if (key == '+' || key == WXK_ADD || key == '=') {
        ZoomIn();
    } else if (key == '-' || key == WXK_SUBTRACT) {
        ZoomOut();
    } else if (key == '0') {
        ZoomReset();
    } else if (key == WXK_LEFT) {
        PanTime(-0.1);
    } else if (key == WXK_RIGHT) {
        PanTime(0.1);
    } else if (key == WXK_HOME) {
        WaveViewInteraction::JumpToTime(m_state, 0);
        if (m_glCanvas) m_glCanvas->Refresh();
        Refresh();
    } else if (key == WXK_END) {
        WaveViewInteraction::JumpToTime(m_state, m_state.maxTime);
        if (m_glCanvas) m_glCanvas->Refresh();
        Refresh();
    } else if (key == ',' ) {
        JumpToEdge(false);
    } else if (key == '.') {
        JumpToEdge(true);
    } else if (key == WXK_ESCAPE) {
        ClearAB();
        ClearPlayhead();
    } else {
        event.Skip();
        return;
    }
    NotifyViewChanged();
}

} // namespace wave
} // namespace sigflow
