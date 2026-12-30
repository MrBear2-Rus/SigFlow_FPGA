#include "TraceViewPanel.h"
#include "virtual/VirtualCaptureArtifacts.h"
#include "eda-platform/Platform.h"

#include "WaveAnalysis.h"
#include "WaveCompareHub.h"
#include "WavePatternSearch.h"
#include "WaveSession.h"
#include "../trace/TraceCache.h"
#include "../trace/VcdLazyTraceSource.h"
#include "../trace/LiveTraceSource.h"

#include <wx/button.h>
#include <wx/panel.h>
#include <wx/choicdlg.h>
#include <wx/dir.h>
#include <wx/dialog.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/splitter.h>
#include <wx/textdlg.h>

#include <algorithm>
#include <sstream>
#include <filesystem>

namespace sigflow {
namespace wave {

namespace {
std::string Utf8FilePath(const std::filesystem::path& path)
{
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

bool PrepareWaveSource(const std::string& path, std::shared_ptr<sigflow::trace::TraceSource>& source,
                       WaveSourceIdentity& identity, std::string& error)
{
    if (!WaveSourceFingerprint(path, identity, error)) return false;
    auto candidate = std::make_shared<sigflow::trace::CachingTraceSource>(
        std::make_unique<sigflow::trace::VcdLazyTraceSource>(), 64 * 1024 * 1024);
    if (!candidate->Open(path, error)) return false;
    std::error_code ec;
    const auto modified = std::filesystem::last_write_time(std::filesystem::u8path(path), ec);
    if (ec || modified.time_since_epoch().count() != identity.modifiedTicks) {
        error = "wave source changed while opening; reopen it before restoring a session";
        return false;
    }
    const auto size = std::filesystem::file_size(std::filesystem::u8path(path), ec);
    if (ec || size != identity.byteSize) { error = "wave source changed while opening"; return false; }
    source = std::move(candidate);
    return true;
}
} // namespace

TraceViewPanel::TraceViewPanel(wxWindow* parent)
    : wxPanel(parent, wxID_ANY)
{
    BuildUi();

    // T-140 / THE-030：构造末尾建立订阅 + 立即重施一次（首帧正确）。
    // 回调只做取色 + Refresh(false)：不重建 UI、不重解析波形、不做重布局。
    m_themeSubscription = UiTheme::Subscribe([this] {
        ReapplyTheme();
        Refresh(false);
    });
    ReapplyTheme();
}

// T-140 / THE-030：本面板的"一次性写色"只有两处（测量读数前景 + UART 无效帧行色），
// 其余控件颜色由原生/内嵌 WaveformView 负责。这里只重取 token 并写回。
void TraceViewPanel::ReapplyTheme()
{
    if (m_measureLabel) {
        m_measureLabel->SetForegroundColour(UiTheme::Palette().text2);
    }
    // UART 无效帧行色：原为字面量 (220,38,38) → danger token（同一语义，SAFE-012）。
    // 只对**已存在**且无效的行重写；不改 frame 数据、不重填行内容。
    if (m_uartList) {
        for (long row = 0; row < m_uartList->GetItemCount(); ++row) {
            if (static_cast<std::size_t>(row) >= m_uartFrames.size()) {
                break;
            }
            if (!m_uartFrames[static_cast<std::size_t>(row)].valid) {
                m_uartList->SetItemTextColour(row, UiTheme::Palette().danger);
            }
        }
    }
    // 内嵌波形视图自带主题订阅；这里显式转发一次，保证两条路径一致（幂等）。
    if (m_view) {
        m_view->ReapplyTheme();
    }
}

void TraceViewPanel::InjectCompareEvents(const sigflow::debug::ComparisonResult& r,
                                          bool isHwPanel)
{
    if (!m_view) return;
    std::vector<WaveEvent> events;

    // 对齐锚点事件（绿色）
    if (r.aligned) {
        const sigflow::trace::TimeValue anchorTime =
            static_cast<sigflow::trace::TimeValue>(isHwPanel ? r.alignment.hwAnchorTime
                                                              : r.alignment.simAnchorTime);
        std::string anchorLabel = "Anchor: " + r.alignment.anchorSignal;
        switch (r.alignment.anchorKind) {
            case sigflow::debug::AnchorKind::ResetRelease:   anchorLabel += " (ResetRelease)"; break;
            case sigflow::debug::AnchorKind::TriggerHit:     anchorLabel += " (Trigger)"; break;
            case sigflow::debug::AnchorKind::InputTxn:       anchorLabel += " (InputTxn)"; break;
        }
        events.push_back(WaveEvent{anchorTime, anchorLabel, 0xFF10B981}); // 绿色
    }

    // 每个信号的首个差异（红色）
    for (const sigflow::debug::WaveformDiff& diff : r.firstDiffs) {
        const sigflow::trace::TimeValue t =
            static_cast<sigflow::trace::TimeValue>(isHwPanel ? diff.hwTime : diff.simTime);
        std::ostringstream oss;
        oss << "DIFF " << diff.signalName << ": exp=" << diff.expectedValue
            << " got=" << diff.actualValue
            << " (" << static_cast<int>(diff.confidence * 100) << "%)";
        WaveEvent event{t, oss.str(), 0xFFEF4444};
        event.signalName = diff.signalName;
        event.sourcePath = diff.location.sourcePath;
        event.sourceLine = diff.location.sourceLine;
        events.push_back(std::move(event)); // 红色
    }

    // 汇总差异（橙色，放在首差异时间）
    if (!r.firstDiffs.empty()) {
        const sigflow::debug::WaveformDiff& first = r.firstDiffs.front();
        const sigflow::trace::TimeValue t =
            static_cast<sigflow::trace::TimeValue>(isHwPanel ? first.hwTime : first.simTime);
        std::ostringstream oss;
        oss << "SUMMARY: " << r.totalDiffs << " diff(s) in " << r.totalSignalsCompared
            << " signal(s) — first: " << first.signalName;
        WaveEvent event{t, oss.str(), 0xFFF97316};
        event.signalName = first.signalName;
        events.push_back(std::move(event)); // 橙色
    }

    // 按时间排序
    std::sort(events.begin(), events.end(),
              [](const WaveEvent& a, const WaveEvent& b) { return a.time < b.time; });

    m_view->SetEvents(events);
    RefreshEvents();
}

void TraceViewPanel::InjectBehaviorEvents(
    const std::vector<sigflow::debug::DebugBehaviorEvent>& behaviorEvents,
    bool isHwPanel, std::int64_t timeOffset)
{
    if (!m_view) return;
    std::vector<WaveEvent> events = m_view->Events();
    for (const auto& behavior : behaviorEvents) {
        WaveEvent event;
        const std::int64_t translated = static_cast<std::int64_t>(behavior.time) +
                                        (isHwPanel ? 0 : timeOffset);
        event.time = static_cast<sigflow::trace::TimeValue>(translated < 0 ? 0 : translated);
        event.signalName = behavior.signalName;
        event.label = behavior.kind + (behavior.signalName.empty() ? "" : " " + behavior.signalName);
        if (!behavior.message.empty()) event.label += ": " + behavior.message;
        event.label += " [" + (isHwPanel ? std::string("HW") : std::string("Sim")) + "]";
        if (behavior.kind == "first_difference") event.color = 0xFFEF4444;
        else if (behavior.kind == "trigger_hit") event.color = 0xFFF97316;
        else if (behavior.kind == "reset_release") event.color = 0xFF10B981;
        else event.color = 0xFF60A5FA;
        events.push_back(std::move(event));
    }
    std::sort(events.begin(), events.end(),
              [](const WaveEvent& left, const WaveEvent& right) {
                  if (left.time != right.time) return left.time < right.time;
                  return left.label < right.label;
              });
    m_view->SetEvents(events);
    RefreshEvents();
}

void TraceViewPanel::InjectProtocolEvents(
    const std::vector<ProtocolTransaction>& transactions)
{
    if (!m_view || transactions.empty()) return;
    std::vector<WaveEvent> events = m_view->Events();
    events.reserve(events.size() + transactions.size());
    for (const ProtocolTransaction& transaction : transactions) {
        WaveEvent event;
        event.time = transaction.startTime;
        event.signalName = transaction.protocol;
        event.color = transaction.valid ? 0xFF60A5FA : 0xFFEF4444;
        std::ostringstream label;
        label << transaction.protocol << (transaction.valid ? "" : " INVALID")
              << " [" << transaction.startTime << ".." << transaction.endTime << "]";
        if (!transaction.detail.empty()) label << ": " << transaction.detail;
        if (transaction.waitCycles != 0) label << " (wait=" << transaction.waitCycles << ")";
        event.label = label.str();
        events.push_back(std::move(event));
    }
    std::sort(events.begin(), events.end(),
              [](const WaveEvent& left, const WaveEvent& right) {
                  if (left.time != right.time) return left.time < right.time;
                  return left.label < right.label;
              });
    m_view->SetEvents(events);
    RefreshEvents();
}

bool TraceViewPanel::InjectProtocolEventReport(const ProtocolEventReport& report,
                                               std::string& error)
{
    error.clear();
    if (!m_view || !m_source) {
        error = "protocol event report requires an opened trace";
        return false;
    }
    if (!report.sourcePath.empty() && report.sourcePath != m_source->Path()) {
        error = "protocol event report source does not match the opened trace";
        return false;
    }
    InjectProtocolEvents(report.transactions);
    m_lastProtocolReport = report;
    m_hasProtocolReport = true;
    std::size_t valid = 0;
    for (const auto& transaction : report.transactions) {
        if (transaction.valid) ++valid;
    }
    std::ostringstream status;
    status << "Protocol " << report.transactions.size() << " event(s), "
           << valid << " valid"
           << " | capture=" << report.captureId
           << " | time=" << report.timeDomain;
    if (!report.diagnostics.empty()) {
        status << " | diagnostics=" << report.diagnostics.size();
    }
    m_measureLabel->SetLabel(wxString::FromUTF8(status.str()));
    return true;
}

void TraceViewPanel::RegisterCompareHub()
{
    if (!m_view || m_compareRegistered) return;
    WaveCompareHub::Register(m_view);
    WaveCompareHub::SetLinkTimeView(true);
    WaveCompareHub::SetLinkPlayheads(true);
    m_compareRegistered = true;
}

void TraceViewPanel::UnregisterCompareHub()
{
    if (!m_view || !m_compareRegistered) return;
    WaveCompareHub::Unregister(m_view);
    m_compareRegistered = false;
}

void TraceViewPanel::BuildUi()
{
    wxBoxSizer* root = new wxBoxSizer(wxVERTICAL);

    // 工具栏
    wxBoxSizer* toolbar = new wxBoxSizer(wxHORIZONTAL);
    wxButton* open = new wxButton(this, wxID_ANY, "Open VCD");
    wxButton* autoLoad = new wxButton(this, wxID_ANY, "Auto Load");
    wxButton* save = new wxButton(this, wxID_ANY, "Save Session");
    wxButton* load = new wxButton(this, wxID_ANY, "Load Session");
    wxButton* zoomIn = new wxButton(this, wxID_ANY, "Zoom+");
    wxButton* zoomOut = new wxButton(this, wxID_ANY, "Zoom-");
    wxButton* zoomReset = new wxButton(this, wxID_ANY, "Fit");
    wxButton* clearMarkers = new wxButton(this, wxID_ANY, "Clear Markers");
    wxButton* clearAB = new wxButton(this, wxID_ANY, "Clear A-B");
    wxButton* uart = new wxButton(this, wxID_ANY, "Load UART lane");
    wxButton* loadProtocol = new wxButton(this, wxID_ANY, "Load protocol report");
    wxButton* saveProtocol = new wxButton(this, wxID_ANY, "Save protocol report");
    m_themeButton = new wxButton(this, wxID_ANY, "Theme: Dark");
    for (wxButton* button : { open, autoLoad, save, load, zoomIn, zoomOut, zoomReset,
                              clearMarkers, clearAB, uart, loadProtocol, saveProtocol,
                              m_themeButton }) {
        toolbar->Add(button, 0, wxALL, 2);
    }
    toolbar->AddStretchSpacer();
    m_measureLabel = new wxStaticText(this, wxID_ANY, wxEmptyString);
    m_measureLabel->SetForegroundColour(UiTheme::Palette().text2);   // T-140：补 T-325 缺口
    toolbar->Add(m_measureLabel, 0, wxALIGN_CENTER_VERTICAL | wxALL, 4);
    root->Add(toolbar, 0, wxEXPAND);

    // 主区：左侧信号树 / 右侧波形
    wxSplitterWindow* splitter = new wxSplitterWindow(this, wxID_ANY,
        wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE | wxBORDER_NONE);
    wxPanel* left = new wxPanel(splitter);
    wxBoxSizer* leftLayout = new wxBoxSizer(wxVERTICAL);
    m_searchBox = new wxTextCtrl(left, wxID_ANY, wxEmptyString, wxDefaultPosition,
                                 wxDefaultSize, wxTE_PROCESS_ENTER);
    leftLayout->Add(m_searchBox, 0, wxEXPAND | wxALL, 2);
    m_unresolvedButton = new wxButton(left, wxID_ANY, "Unresolved (0)");
    m_unresolvedButton->Disable();
    leftLayout->Add(m_unresolvedButton, 0, wxEXPAND | wxALL, 2);
    m_unresolvedButton->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        wxDialog dialog(this, wxID_ANY, "Unresolved session signals", wxDefaultPosition,
                        FromDIP(wxSize(700, 420)), wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
        auto* layout = new wxBoxSizer(wxVERTICAL);
        wxString details = "Missing, ambiguous, or width/kind changed. These rows remain in the saved layout.\n\n";
        for (const auto& binding : m_unresolvedBindings) {
            details += wxString::FromUTF8(binding.signalKey) +
                wxString::Format(" [%u bits]", binding.width) +
                (binding.alias.empty() ? wxString() : " - " + wxString::FromUTF8(binding.alias)) + "\n";
        }
        layout->Add(new wxTextCtrl(&dialog, wxID_ANY, details, wxDefaultPosition, wxDefaultSize,
                                  wxTE_MULTILINE | wxTE_READONLY), 1, wxALL | wxEXPAND, FromDIP(10));
        layout->Add(dialog.CreateButtonSizer(wxOK), 0, wxALL | wxALIGN_RIGHT, FromDIP(10));
        dialog.SetSizer(layout);
        dialog.CentreOnParent();
        dialog.ShowModal();
    });
    m_tree = new wxTreeListCtrl(left, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                            wxTL_CHECKBOX | wxTL_NO_HEADER);
    m_tree->AppendColumn("Signal");
    leftLayout->Add(m_tree, 1, wxEXPAND | wxALL, 2);
    left->SetSizer(leftLayout);
    left->SetMinSize(wxSize(220, -1));

    m_view = new WaveformView(splitter, true);
    splitter->SplitVertically(left, m_view, 220);
    splitter->SetMinimumPaneSize(160);
    root->Add(splitter, 1, wxEXPAND);

    // 底部：事件列表 + 模式搜索
    wxBoxSizer* bottom = new wxBoxSizer(wxHORIZONTAL);
    m_eventList = new wxListCtrl(this, wxID_ANY, wxDefaultPosition, wxSize(360, 110),
                                 wxLC_REPORT | wxLC_SINGLE_SEL | wxBORDER_SIMPLE);
    m_eventList->AppendColumn("Time", wxLIST_FORMAT_LEFT, 90);
    m_eventList->AppendColumn("Event", wxLIST_FORMAT_LEFT, 240);
    bottom->Add(m_eventList, 1, wxEXPAND | wxALL, 2);

    m_uartList = new wxListCtrl(this, wxID_ANY, wxDefaultPosition, wxSize(360, 110),
                                wxLC_REPORT | wxLC_SINGLE_SEL | wxBORDER_SIMPLE);
    m_uartList->AppendColumn("Offset", wxLIST_FORMAT_LEFT, 70);
    m_uartList->AppendColumn("Frame", wxLIST_FORMAT_LEFT, 90);
    m_uartList->AppendColumn("Details", wxLIST_FORMAT_LEFT, 220);
    bottom->Add(m_uartList, 1, wxEXPAND | wxALL, 2);

    wxBoxSizer* searchCol = new wxBoxSizer(wxVERTICAL);
    searchCol->Add(new wxStaticText(this, wxID_ANY,
                                    "Event filter (protocol/category/detail)"),
                   0, wxLEFT | wxTOP, 2);
    m_eventFilterBox = new wxTextCtrl(this, wxID_ANY, wxEmptyString,
                                      wxDefaultPosition, wxDefaultSize,
                                      wxTE_PROCESS_ENTER);
    searchCol->Add(m_eventFilterBox, 0, wxEXPAND | wxALL, 2);
    searchCol->Add(new wxStaticText(this, wxID_ANY, "Pattern (name:kind[:value], e.g. clk:rise,cnt:0010)"),
                   0, wxLEFT | wxTOP, 2);
    wxBoxSizer* searchRow = new wxBoxSizer(wxHORIZONTAL);
    m_patternBox = new wxTextCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition,
                                  wxDefaultSize, wxTE_PROCESS_ENTER);
    wxButton* prev = new wxButton(this, wxID_ANY, "Prev");
    wxButton* next = new wxButton(this, wxID_ANY, "Next");
    searchRow->Add(m_patternBox, 1, wxEXPAND);
    searchRow->Add(prev, 0, wxLEFT, 2);
    searchRow->Add(next, 0, wxLEFT, 2);
    searchCol->Add(searchRow, 1, wxEXPAND | wxALL, 2);
    bottom->Add(searchCol, 1, wxEXPAND);
    root->Add(bottom, 0, wxEXPAND);

    m_deltaList=new wxListCtrl(this,wxID_ANY,wxDefaultPosition,FromDIP(wxSize(-1,100)),wxLC_REPORT|wxLC_SINGLE_SEL);
    for(const auto& title:{"tick (ps)","delta","event_seq","value","STATE","valid","contention"})m_deltaList->AppendColumn(title,wxLIST_FORMAT_LEFT,FromDIP(100));
    m_deltaList->Hide();root->Add(m_deltaList,0,wxEXPAND|wxALL,FromDIP(3));
    m_view->SetMultiDeltaHandler([this](int signal,uint64_t tick){InspectTick(signal,tick);});
    SetSizer(root);

    open->Bind(wxEVT_BUTTON, &TraceViewPanel::OnOpenTrace, this);
    autoLoad->Bind(wxEVT_BUTTON, &TraceViewPanel::OnAutoLoadTrace, this);
    save->Bind(wxEVT_BUTTON, &TraceViewPanel::OnSaveSession, this);
    load->Bind(wxEVT_BUTTON, &TraceViewPanel::OnLoadSession, this);
    zoomIn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { m_view->ZoomIn(); });
    zoomOut->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { m_view->ZoomOut(); });
    zoomReset->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { m_view->ZoomReset(); });
    clearMarkers->Bind(wxEVT_BUTTON,
                       [this](wxCommandEvent&) { m_view->ClearMarkers(); });
    clearAB->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { m_view->ClearAB(); });
    uart->Bind(wxEVT_BUTTON, &TraceViewPanel::OnLoadUart, this);
    loadProtocol->Bind(wxEVT_BUTTON, &TraceViewPanel::OnLoadProtocolReport, this);
    saveProtocol->Bind(wxEVT_BUTTON, &TraceViewPanel::OnSaveProtocolReport, this);
    m_themeButton->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        m_view->SetTheme(m_view->Theme() == WaveTheme::Dark ? WaveTheme::Light : WaveTheme::Dark);
        m_themeButton->SetLabel(m_view->Theme() == WaveTheme::Dark ? "Theme: Dark" : "Theme: Light");
    });
    m_tree->Bind(wxEVT_TREELIST_ITEM_CHECKED, &TraceViewPanel::OnTreeItemChecked, this);
    m_tree->Bind(wxEVT_TREELIST_ITEM_EXPANDING, &TraceViewPanel::OnTreeItemExpanding, this);
    m_tree->Bind(wxEVT_TREELIST_ITEM_ACTIVATED, &TraceViewPanel::OnTreeItemActivated, this);
    m_tree->Bind(wxEVT_TREELIST_ITEM_CONTEXT_MENU,
                 &TraceViewPanel::OnTreeContextMenu, this);
    m_searchBox->Bind(wxEVT_TEXT, &TraceViewPanel::OnSearchChanged, this);
    m_eventFilterBox->Bind(wxEVT_TEXT, &TraceViewPanel::OnEventFilterChanged, this);
    m_eventList->Bind(wxEVT_LIST_ITEM_ACTIVATED, &TraceViewPanel::OnEventActivated, this);
    m_uartList->Bind(wxEVT_LIST_ITEM_ACTIVATED, &TraceViewPanel::OnUartActivated, this);
    prev->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { RunPatternSearch(false); });
    next->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { RunPatternSearch(true); });
    m_patternBox->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { RunPatternSearch(true); });

    m_view->SetOnViewChanged([this]() {
        RefreshMeasurement();
        HighlightNearestEvent();
        ScheduleVisiblePrefetch();
    });
}

bool TraceViewPanel::JumpToTime(sigflow::trace::TimeValue time) {
    if (!m_view || !m_source) return false;
    m_view->JumpToTime(time);
    m_view->SetPlayhead(time);
    Refresh();
    return true;
}

bool TraceViewPanel::OpenTrace(const std::string& path)
{
    std::shared_ptr<sigflow::trace::TraceSource> source;
    WaveSourceIdentity identity;
    std::string error;
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(std::filesystem::u8path(path), ec);
    if (ec || !PrepareWaveSource(Utf8FilePath(absolute), source, identity, error)) {
        if (error.empty()) error = "invalid wave source path";
        wxMessageBox(error, "Open Trace", wxOK | wxICON_ERROR, this);
        return false;
    }
    InstallTrace(std::move(source), identity);
    return true;
}
eda::Json TraceViewPanel::InspectTick(int signal,uint64_t tick){
    m_tickDetails=eda::Json::array();m_deltaList->DeleteAllItems();
    auto pinned=m_source?m_source->PinReadSource():nullptr;auto* live=dynamic_cast<trace::LiveTraceSource*>(pinned.get());
    if(live){std::optional<eda::virtual_board::TraceCursor> cursor;do{auto page=live->QueryExtended(signal,tick,tick,cursor);for(const auto& event:page.records){
        m_tickDetails.push_back({{"tick",std::to_string(event.position.tick)},{"delta",event.position.delta},{"event_seq",std::to_string(event.position.event_seq)},{"value",event.value},{"state_code",event.state_code?eda::Json(*event.state_code):eda::Json(nullptr)},{"valid",event.valid},{"contention",event.contention}});
        auto row=m_deltaList->InsertItem(m_deltaList->GetItemCount(),std::to_string(event.position.tick));int column=1;for(auto value:{std::to_string(event.position.delta),std::to_string(event.position.event_seq),event.value,event.state_code?std::to_string(*event.state_code):"n/a",event.valid?std::string("true"):"false",event.contention?std::string("true"):"false"})m_deltaList->SetItem(row,column++,value);
    }cursor=page.next;}while(cursor);}
    m_deltaList->Show(!m_tickDetails.empty());Layout();return m_tickDetails;
}

void TraceViewPanel::UseLiveTrace(std::shared_ptr<sigflow::trace::TraceSource> source)
{
    if(!source)return;
    m_hasFollowedLive=true;m_lastLive=source;
    if(source!=m_source){InstallTrace(std::move(source),{});AddSignalByName("pad.10");AddSignalByName("led0.K");AddSignalByName("wire.led0");}
    m_measureLabel->SetLabel(wxString::FromUTF8("Live / "+m_source->CacheIdentity()));
    m_view->RefreshLiveExtent();m_view->Refresh(false);ScheduleVisiblePrefetch();
}
void TraceViewPanel::FollowLiveTrace(std::shared_ptr<sigflow::trace::TraceSource> source){
    if(!source)return;if(!m_hasFollowedLive || m_source==m_lastLive.lock() || m_source==source)UseLiveTrace(source);
    m_hasFollowedLive=true;m_lastLive=std::move(source);
}

void TraceViewPanel::InstallTrace(std::shared_ptr<sigflow::trace::TraceSource> source,
                                  const WaveSourceIdentity& identity)
{
    m_queryService.CancelAll();
    m_tickDetails=eda::Json::array();if(m_deltaList){m_deltaList->DeleteAllItems();m_deltaList->Hide();}
    m_source = std::move(source);
    m_sourceIdentity = identity;
    m_signalAliases.clear();
    m_signalComments.clear();
    m_sessionBindings.clear();
    m_unresolvedBindings.clear();
    m_unresolvedButton->SetLabel("Unresolved (0)");
    m_unresolvedButton->Disable();
    m_uartFrames.clear();
    m_uartCapturePath.clear();
    m_lastProtocolReport = ProtocolEventReport();
    m_hasProtocolReport = false;
    m_queryService.Cancel(m_prefetchJobId);
    m_prefetchJobId = 0;
    m_view->SetTraceSource(m_source);
    m_themeButton->SetLabel("Theme: Dark");
    m_view->SetVisibleSignals({});
    PopulateTree();
    RefreshEvents();
    RefreshUartLane();
    m_measureLabel->SetLabel(
        "Loaded " + std::to_string(m_source->Signals().size()) +
        " signal(s), range 0.." + std::to_string(m_source->TimeRange().end));
    ScheduleVisiblePrefetch();
}

bool TraceViewPanel::LoadUartCapture(const std::string& path)
{
    std::string error;
    m_uartFrames = WaveUartLane::DecodeFile(path, error);
    if (!error.empty()) {
        wxMessageBox(error, "UART Lane", wxOK | wxICON_ERROR, this);
        return false;
    }
    m_uartCapturePath = path;
    RefreshUartLane();
    return true;
}

void TraceViewPanel::RefreshUartLane()
{
    if (!m_uartList) return;
    m_uartList->DeleteAllItems();
    for (const WaveUartFrame& frame : m_uartFrames) {
        const long row = m_uartList->InsertItem(m_uartList->GetItemCount(),
                                                std::to_string(frame.offset));
        m_uartList->SetItem(row, 1, frame.label);
        m_uartList->SetItem(row, 2, frame.detail);
        if (!frame.valid) m_uartList->SetItemTextColour(row, UiTheme::Palette().danger);
    }
}

void TraceViewPanel::OnLoadUart(wxCommandEvent&)
{
    wxFileDialog dialog(this, "Load UART Capture", m_sessionDir, wxEmptyString,
                        "Binary captures (*.raw;*.bin)|*.raw;*.bin|All files (*.*)|*.*",
                        wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dialog.ShowModal() == wxID_OK) LoadUartCapture(dialog.GetPath().ToStdString());
}

void TraceViewPanel::OnLoadProtocolReport(wxCommandEvent&)
{
    wxFileDialog dialog(this, "Load Protocol Event Report", m_sessionDir, wxEmptyString,
                        "Protocol reports (*.json)|*.json|All files (*.*)|*.*",
                        wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dialog.ShowModal() != wxID_OK) return;
    ProtocolEventReport report;
    std::string error;
    if (!LoadProtocolEventReport(dialog.GetPath().ToStdString(), report, error) ||
        !InjectProtocolEventReport(report, error)) {
        wxMessageBox(error, "Load Protocol Report", wxOK | wxICON_ERROR, this);
    }
}

void TraceViewPanel::OnSaveProtocolReport(wxCommandEvent&)
{
    if (!m_hasProtocolReport) {
        wxMessageBox("No protocol event report is loaded", "Save Protocol Report",
                     wxOK | wxICON_INFORMATION, this);
        return;
    }
    wxFileDialog dialog(this, "Save Protocol Event Report", m_sessionDir, "protocol-events.json",
                        "Protocol reports (*.json)|*.json|CSV reports (*.csv)|*.csv",
                        wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (dialog.ShowModal() != wxID_OK) return;
    const std::string path = dialog.GetPath().ToStdString();
    const std::string extension = wxFileName(path).GetExt().Lower().ToStdString();
    std::string error;
    const bool saved = extension == "csv"
        ? SaveProtocolEventReportCsv(m_lastProtocolReport, path, error)
        : SaveProtocolEventReport(m_lastProtocolReport, path, error);
    if (!saved) wxMessageBox(error, "Save Protocol Report", wxOK | wxICON_ERROR, this);
}

void TraceViewPanel::OnUartActivated(wxListEvent& event)
{
    const long index = event.GetIndex();
    if (index < 0 || static_cast<std::size_t>(index) >= m_uartFrames.size()) return;
    const auto& frame = m_uartFrames[static_cast<std::size_t>(index)];
    if (!m_source || !frame.valid) return;
    const auto time = static_cast<sigflow::trace::TimeValue>(frame.offset);
    m_view->JumpToTime(time);
    m_view->SetPlayhead(time);
}

void TraceViewPanel::PopulateTree()
{
    m_tree->DeleteAllItems();
    if (!m_source) return;

    const std::string filter = m_searchBox->GetValue().Lower().ToStdString();

    if (filter.empty()) {
        const wxTreeListItem root = m_tree->GetRootItem();
        std::vector<std::string> topScopes;
        for (const sigflow::trace::SignalInfo& signal : m_source->Signals()) {
            if (signal.scope.empty()) continue;
            const std::size_t slash = signal.scope.find('/');
            const std::string top = signal.scope.substr(0, slash);
            if (std::find(topScopes.begin(), topScopes.end(), top) == topScopes.end()) {
                topScopes.push_back(top);
            }
        }
        for (const std::string& scope : topScopes) {
            const wxTreeListItem module = m_tree->AppendItem(
                root, wxString::FromUTF8(ModuleLabel(scope)), wxTreeListCtrl::NO_IMAGE,
                wxTreeListCtrl::NO_IMAGE, new ModuleTreeData(scope));
            AddTreePlaceholder(module);
        }
        for (const sigflow::trace::SignalInfo& signal : m_source->Signals()) {
            if (!signal.scope.empty()) continue;
            std::string displayName = signal.name;
            const auto alias = m_signalAliases.find(signal.id);
            if (alias != m_signalAliases.end() && !alias->second.empty()) {
                displayName += " [" + alias->second + "]";
            }
            const wxTreeListItem leaf = m_tree->AppendItem(
                root, wxString::FromUTF8(displayName), wxTreeListCtrl::NO_IMAGE,
                wxTreeListCtrl::NO_IMAGE, new SignalTreeData(signal.id));
            const WaveViewState& state = m_view->State();
            if (std::find(state.visibleSignalIds.begin(), state.visibleSignalIds.end(), signal.id) !=
                state.visibleSignalIds.end()) {
                m_tree->CheckItem(leaf);
            }
        }
        return;
    }

    const wxTreeListItem root = m_tree->GetRootItem();
    for (const sigflow::trace::SignalInfo& signal : m_source->Signals()) {
        if (!filter.empty() &&
            signal.name.find(filter) == std::string::npos &&
            signal.fullName.find(filter) == std::string::npos) {
            continue;
        }
        // 按 scope 分段建模块节点
        wxTreeListItem parent = root;
        std::string scope = signal.scope;
        while (!scope.empty()) {
            const std::size_t slash = scope.find('/');
            const std::string part = scope.substr(0, slash);
            wxTreeListItem child = m_tree->GetFirstChild(parent);
            wxTreeListItem match;
            while (child.IsOk()) {
                if (m_tree->GetItemText(child) == wxString::FromUTF8(part)) {
                    match = child;
                    break;
                }
                child = m_tree->GetNextSibling(child);
            }
            if (!match.IsOk()) {
                std::string parentScope;
                const auto* parentData = dynamic_cast<ModuleTreeData*>(m_tree->GetItemData(parent));
                if (parentData) parentScope = parentData->scope + "/";
                parentScope += part;
                auto* moduleData = new ModuleTreeData(parentScope);
                moduleData->populated = true;
                match = m_tree->AppendItem(parent, wxString::FromUTF8(part),
                                            wxTreeListCtrl::NO_IMAGE, wxTreeListCtrl::NO_IMAGE,
                                            moduleData);
            }
            parent = match;
            scope = (slash == std::string::npos) ? std::string() : scope.substr(slash + 1);
        }
        std::string displayName = signal.name;
        const auto alias = m_signalAliases.find(signal.id);
        if (alias != m_signalAliases.end() && !alias->second.empty()) {
            displayName += " [" + alias->second + "]";
        }
        wxTreeListItem leaf = m_tree->AppendItem(parent, wxString::FromUTF8(displayName));
        m_tree->SetItemData(leaf, new SignalTreeData(signal.id));
        const WaveViewState& state = m_view->State();
        if (std::find(state.visibleSignalIds.begin(), state.visibleSignalIds.end(), signal.id) !=
            state.visibleSignalIds.end()) {
            m_tree->CheckItem(leaf);
        }
    }
    for (wxTreeListItem item = m_tree->GetFirstItem(); item.IsOk();
         item = m_tree->GetNextItem(item)) {
        if (dynamic_cast<ModuleTreeData*>(m_tree->GetItemData(item))) m_tree->Expand(item);
    }
}

std::string TraceViewPanel::ModuleLabel(const std::string& scope)
{
    const std::size_t slash = scope.find_last_of('/');
    return slash == std::string::npos ? scope : scope.substr(slash + 1);
}

void TraceViewPanel::AddTreePlaceholder(const wxTreeListItem& item)
{
    m_tree->AppendItem(item, wxString(), wxTreeListCtrl::NO_IMAGE,
                       wxTreeListCtrl::NO_IMAGE, new TreePlaceholderData());
}

void TraceViewPanel::PopulateModule(const wxTreeListItem& item)
{
    auto* module = dynamic_cast<ModuleTreeData*>(m_tree->GetItemData(item));
    if (!module || module->populated || !m_source) return;
    module->populated = true;
    for (wxTreeListItem child = m_tree->GetFirstChild(item); child.IsOk();) {
        const wxTreeListItem next = m_tree->GetNextSibling(child);
        m_tree->DeleteItem(child);
        child = next;
    }

    const std::string prefix = module->scope + "/";
    std::vector<std::string> childScopes;
    for (const auto& signal : m_source->Signals()) {
        if (signal.scope.rfind(prefix, 0) != 0) continue;
        const std::string rest = signal.scope.substr(prefix.size());
        const std::size_t slash = rest.find('/');
        const std::string childScope = prefix +
            (slash == std::string::npos ? rest : rest.substr(0, slash));
        if (std::find(childScopes.begin(), childScopes.end(), childScope) == childScopes.end()) {
            childScopes.push_back(childScope);
        }
    }
    for (const std::string& scope : childScopes) {
        const wxTreeListItem child = m_tree->AppendItem(
            item, wxString::FromUTF8(ModuleLabel(scope)), wxTreeListCtrl::NO_IMAGE,
            wxTreeListCtrl::NO_IMAGE, new ModuleTreeData(scope));
        AddTreePlaceholder(child);
    }
    for (const auto& signal : m_source->Signals()) {
        if (signal.scope != module->scope) continue;
        std::string displayName = signal.name;
        const auto alias = m_signalAliases.find(signal.id);
        if (alias != m_signalAliases.end() && !alias->second.empty()) {
            displayName += " [" + alias->second + "]";
        }
        const wxTreeListItem leaf = m_tree->AppendItem(
            item, wxString::FromUTF8(displayName), wxTreeListCtrl::NO_IMAGE,
            wxTreeListCtrl::NO_IMAGE, new SignalTreeData(signal.id));
        const auto& visible = m_view->State().visibleSignalIds;
        if (std::find(visible.begin(), visible.end(), signal.id) != visible.end()) {
            m_tree->CheckItem(leaf);
        }
    }
}

void TraceViewPanel::OnTreeItemExpanding(wxTreeListEvent& event)
{
    PopulateModule(event.GetItem());
    event.Skip();
}

void TraceViewPanel::ScheduleVisiblePrefetch()
{
    if (!m_source || !m_view) return;
    m_queryService.Cancel(m_prefetchJobId);
    m_prefetchJobId = 0;
    const auto& visible = m_view->State().visibleSignalIds;
    if (visible.empty()) return;
    sigflow::trace::TraceQueryRequest request;
    request.source = m_source;
    request.signalIds = visible;
    request.begin = m_view->State().timeOffset;
    request.end = m_view->State().EndTime();
    request.margin = m_view->State().timeSpan / 4;
    request.completed = [](const sigflow::trace::TraceQueryResult&) {};
    m_prefetchJobId = m_queryService.Submit(std::move(request));
}

void TraceViewPanel::SetSignalChecked(int signalId, bool checked)
{
    if (!m_view) return;
    WaveViewState state = m_view->State();
    const auto it = std::find(state.visibleSignalIds.begin(),
                              state.visibleSignalIds.end(), signalId);
    if (checked && it == state.visibleSignalIds.end()) {
        state.visibleSignalIds.push_back(signalId);
    } else if (!checked && it != state.visibleSignalIds.end()) {
        state.visibleSignalIds.erase(it);
    }
    m_view->SetVisibleSignals(state.visibleSignalIds);
    ScheduleVisiblePrefetch();
}

void TraceViewPanel::RefreshEvents()
{
    m_eventList->DeleteAllItems();
    m_eventRows.clear();
    const std::string filter = m_eventFilterBox
        ? m_eventFilterBox->GetValue().Lower().ToStdString() : std::string();
    const auto matches = [&filter](const WaveEvent& event) {
        if (filter.empty()) return true;
        const wxString text = wxString::FromUTF8(event.signalName + " " + event.label).Lower();
        return text.ToStdString().find(filter) != std::string::npos;
    };
    const auto& events = m_view->Events();
    for (std::size_t index = 0; index < events.size(); ++index) {
        const WaveEvent& event = events[index];
        if (!matches(event)) continue;
        const long item = m_eventList->InsertItem(m_eventList->GetItemCount(),
                                                  std::to_string(event.time));
        m_eventList->SetItem(item, 1, event.label);
        m_eventRows.push_back(index);
    }
}

void TraceViewPanel::RefreshMeasurement()
{
    const std::string text = m_view->MeasurementText();
    if (!text.empty()) {
        m_measureLabel->SetLabel(text);
        return;
    }
    if (!m_source) {
        m_measureLabel->SetLabel(wxEmptyString);
        return;
    }
    const WaveViewState& state = m_view->State();
    m_measureLabel->SetLabel(
        "Loaded " + std::to_string(m_source->Signals().size()) +
        " signal(s), view " + std::to_string(state.timeOffset) +
        ".." + std::to_string(state.EndTime()));
}

void TraceViewPanel::HighlightNearestEvent()
{
    if (!m_view->HasPlayhead() || m_view->Events().empty()) return;
    const sigflow::trace::TimeValue playhead = m_view->Playhead();
    const auto& events = m_view->Events();
    std::size_t best = 0;
    sigflow::trace::TimeValue bestDelta = 0;
    bool haveBest = false;
    for (std::size_t i = 0; i < events.size(); ++i) {
        const sigflow::trace::TimeValue delta =
            (events[i].time > playhead) ? (events[i].time - playhead)
                                        : (playhead - events[i].time);
        if (!haveBest || delta < bestDelta) {
            best = i;
            bestDelta = delta;
            haveBest = true;
        }
    }
    const auto row = std::find(m_eventRows.begin(), m_eventRows.end(), best);
    if (haveBest && row != m_eventRows.end()) {
        m_eventList->SetItemState(static_cast<long>(std::distance(m_eventRows.begin(), row)),
                                  wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                                  wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
    }
}

bool TraceViewPanel::ParsePattern(const std::string& text, WavePatternSpec& spec) const
{
    spec.criteria.clear();
    if (!m_source) return false;
    std::istringstream stream(text);
    std::string token;
    while (std::getline(stream, token, ',')) {
        std::istringstream parts(token);
        std::string name, kind, value;
        std::getline(parts, name, ':');
        std::getline(parts, kind, ':');
        std::getline(parts, value, ':');
        if (name.empty()) return false;
        int signalId = -1;
        if (name == "*") {
            if (!m_view->State().visibleSignalIds.empty()) {
                signalId = m_view->State().visibleSignalIds.front();
            }
        } else {
            for (const sigflow::trace::SignalInfo& signal : m_source->Signals()) {
                if (signal.name == name) {
                    signalId = signal.id;
                    break;
                }
            }
        }
        if (signalId < 0) return false;
        WavePatternCriterion criterion;
        criterion.signalId = signalId;
        criterion.value = value;
        if (kind == "rise") criterion.kind = WavePatternKind::RisingEdge;
        else if (kind == "fall") criterion.kind = WavePatternKind::FallingEdge;
        else if (kind == "any") criterion.kind = WavePatternKind::AnyEdge;
        else if (kind == "high" || kind == "1") criterion.kind = WavePatternKind::High;
        else if (kind == "low" || kind == "0") criterion.kind = WavePatternKind::Low;
        else criterion.kind = WavePatternKind::Value;
        spec.criteria.push_back(criterion);
    }
    return !spec.criteria.empty();
}

void TraceViewPanel::RunPatternSearch(bool forward)
{
    if (!m_source || !m_view) return;
    WavePatternSpec spec;
    if (!ParsePattern(m_patternBox->GetValue().ToStdString(), spec)) {
        wxMessageBox("Pattern format: name:kind[:value], separated by comma.\n"
                     "kind: rise / fall / any / high / low / value",
                     "Pattern Search", wxOK | wxICON_INFORMATION, this);
        return;
    }
    const WaveViewState state = m_view->State();
    sigflow::trace::TimeValue from = 0;
    sigflow::trace::TimeValue to = state.maxTime;
    if (forward) {
        from = state.timeOffset;
        to = state.EndTime() + state.timeSpan;
    } else {
        from = 0;
        to = state.timeOffset;
    }
    sigflow::trace::TimeValue found = 0;
    std::string error;
    WavePatternSearchOptions options;
    // Collecting only one match is safe for forward search. Reverse search
    // still needs the full bounded result set so the latest match wins.
    options.maxMatches = forward ? 1 : 0;
    if (WavePatternFind(*m_source, spec, from, to, forward, 1, options,
                        found, error)) {
        m_view->JumpToTime(found);
        m_view->SetPlayhead(found);
    } else {
        const std::string message = error.empty()
            ? "No match in search range."
            : "Pattern search stopped: " + error;
        wxMessageBox(message, "Pattern Search",
                     wxOK | wxICON_INFORMATION, this);
    }
}

void TraceViewPanel::OnOpenTrace(wxCommandEvent&)
{
    wxFileDialog dialog(this, "Open Trace", m_sessionDir, wxEmptyString,
                        "Trace files (*.vcd;*.fst)|*.vcd;*.fst|All files (*.*)|*.*",
                        wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dialog.ShowModal() != wxID_OK) return;
    OpenTrace(std::string(dialog.GetPath().ToUTF8().data()));
}

void TraceViewPanel::OnAutoLoadTrace(wxCommandEvent&)
{
    AutoLoadTrace();
}

void TraceViewPanel::AutoLoadTrace()
{
    if (m_projectPath.empty()) {
        wxMessageBox("No project loaded.", "Auto Load", wxOK | wxICON_WARNING, this);
        return;
    }

    const wxString simRoot = wxString::FromUTF8(m_projectPath) +
                             wxFileName::GetPathSeparator() + ".sigflow" +
                             wxFileName::GetPathSeparator() + "sim";
    if (!wxDirExists(simRoot)) {
        wxMessageBox("No .sigflow/sim directory was found. Run simulation first.",
                     "Auto Load", wxOK | wxICON_INFORMATION, this);
        return;
    }

    std::vector<std::pair<wxString, wxString>> candidates;
    wxDir simDir(simRoot);
    wxString module;
    bool hasModule = simDir.GetFirst(&module, wxEmptyString, wxDIR_DIRS);
    while (hasModule) {
        wxFileName vcd(simRoot, wxEmptyString);
        vcd.AppendDir(module);
        vcd.AppendDir("waveform");
        vcd.SetFullName("wave.vcd");
        if (vcd.FileExists()) {
            candidates.emplace_back(module, vcd.GetFullPath());
        }
        hasModule = simDir.GetNext(&module);
    }

    if (candidates.empty()) {
        wxMessageBox("No .sigflow/sim/<module>/waveform/wave.vcd was found.",
                     "Auto Load", wxOK | wxICON_INFORMATION, this);
        return;
    }

    wxString selectedPath;
    if (candidates.size() == 1) {
        selectedPath = candidates.front().second;
    } else {
        wxArrayString choices;
        for (const auto& candidate : candidates) choices.Add(candidate.first);
        const int selected = wxGetSingleChoiceIndex(
            "Select a simulation waveform to load.", "Auto Load", choices, this);
        if (selected < 0) return;
        selectedPath = candidates[static_cast<std::size_t>(selected)].second;
    }
    OpenTrace(std::string(selectedPath.ToUTF8().data()));
}

void TraceViewPanel::OnSaveSession(wxCommandEvent&)
{
    wxFileDialog dialog(this, "Save Session", m_sessionDir, "wave.bws",
                        "Wave session (*.bws)|*.bws", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (dialog.ShowModal() != wxID_OK) return;
    SaveSession(std::string(dialog.GetPath().ToUTF8().data()));
}

void TraceViewPanel::OnLoadSession(wxCommandEvent&)
{
    wxFileDialog dialog(this, "Load Session", m_sessionDir, wxEmptyString,
                        "Wave session (*.bws)|*.bws", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dialog.ShowModal() != wxID_OK) return;
    LoadSession(std::string(dialog.GetPath().ToUTF8().data()));
}

void TraceViewPanel::OnTreeItemChecked(wxTreeListEvent& event)
{
    const auto* data = dynamic_cast<SignalTreeData*>(m_tree->GetItemData(event.GetItem()));
    if (data) {
        const bool checked = m_tree->GetCheckedState(event.GetItem()) == wxCHK_CHECKED;
        SetSignalChecked(data->signalId, checked);
    }
}

void TraceViewPanel::OnTreeItemActivated(wxTreeListEvent& event)
{
    const auto* data = dynamic_cast<SignalTreeData*>(m_tree->GetItemData(event.GetItem()));
    if (data) SetSignalChecked(data->signalId, true);
}

bool TraceViewPanel::AddSignalByName(const std::string& name)
{
    if (!m_source || name.empty()) return false;
    const std::size_t separator = name.find_last_of("./");
    const std::string leaf = separator == std::string::npos ? name : name.substr(separator + 1);
    for (const auto& signal : m_source->Signals()) {
        if (signal.name == name || signal.fullName == name || signal.name == leaf ||
            signal.fullName == leaf) {
            SetSignalChecked(signal.id, true);
            PopulateTree();
            return true;
        }
    }
    return false;
}

void TraceViewPanel::OnTreeContextMenu(wxTreeListEvent& event)
{
    const auto* data = dynamic_cast<SignalTreeData*>(m_tree->GetItemData(event.GetItem()));
    if (!data || !m_source) return;
    const int signalId = data->signalId;
    const auto* signal = m_source->SignalById(signalId);
    if (!signal) return;

    wxMenu menu;
    const int add = wxID_HIGHEST + 301;
    const int remove = wxID_HIGHEST + 302;
    const int alias = wxID_HIGHEST + 303;
    const int comment = wxID_HIGHEST + 304;
    const int binary = wxID_HIGHEST + 305;
    const int hex = wxID_HIGHEST + 306;
    const int unsignedFormat = wxID_HIGHEST + 307;
    const int signedFormat = wxID_HIGHEST + 308;
    const int group = wxID_HIGHEST + 309;
    const int pinned = wxID_HIGHEST + 310;
    menu.Append(add, "Add to waveform");
    menu.Append(remove, "Remove from waveform");
    menu.AppendSeparator();
    menu.Append(alias, "Set signal alias...");
    menu.Append(comment, "Set signal comment...");
    wxMenu* formatMenu = new wxMenu();
    formatMenu->AppendRadioItem(binary, "Binary");
    formatMenu->AppendRadioItem(hex, "Hexadecimal");
    formatMenu->AppendRadioItem(unsignedFormat, "Unsigned decimal");
    formatMenu->AppendRadioItem(signedFormat, "Signed decimal");
    menu.AppendSubMenu(formatMenu, "Display format");
    menu.AppendSeparator();
    menu.Append(group, "Set display group...");
    menu.AppendCheckItem(pinned, "Pin to top");
    menu.Check(pinned, m_view->SignalPinned(signalId));
    const WaveDisplayFormat currentFormat = m_view->DisplayFormat(signalId);
    formatMenu->Check(currentFormat == WaveDisplayFormat::Binary ? binary :
                      currentFormat == WaveDisplayFormat::Hex ? hex :
                      currentFormat == WaveDisplayFormat::Unsigned ? unsignedFormat : signedFormat,
                      true);
    menu.Bind(wxEVT_MENU, [this, signalId](wxCommandEvent&) {
        SetSignalChecked(signalId, true);
    }, add);
    menu.Bind(wxEVT_MENU, [this, signalId](wxCommandEvent&) {
        SetSignalChecked(signalId, false);
    }, remove);
    menu.Bind(wxEVT_MENU, [this, signalId, signal](wxCommandEvent&) {
        const auto it = m_signalAliases.find(signalId);
        const wxString current = it == m_signalAliases.end()
            ? wxString() : wxString::FromUTF8(it->second);
        wxTextEntryDialog dialog(this, "Alias (empty clears it):", "Signal Alias", current);
        if (dialog.ShowModal() != wxID_OK) return;
        const std::string value(dialog.GetValue().ToUTF8().data());
        if (value.empty()) m_signalAliases.erase(signalId);
        else m_signalAliases[signalId] = value;
        PopulateTree();
    }, alias);
    menu.Bind(wxEVT_MENU, [this, signalId, signal](wxCommandEvent&) {
        const auto it = m_signalComments.find(signalId);
        const wxString current = it == m_signalComments.end()
            ? wxString() : wxString::FromUTF8(it->second);
        wxTextEntryDialog dialog(this, "Comment (empty clears it):", "Signal Comment", current);
        if (dialog.ShowModal() != wxID_OK) return;
        const std::string value(dialog.GetValue().ToUTF8().data());
        if (value.empty()) m_signalComments.erase(signalId);
        else m_signalComments[signalId] = value;
        wxMessageBox(value.empty() ? "Comment cleared." : value,
                     signal->fullName, wxOK | wxICON_INFORMATION, this);
    }, comment);
    menu.Bind(wxEVT_MENU, [this, signalId](wxCommandEvent&) {
        m_view->SetDisplayFormat(signalId, WaveDisplayFormat::Binary);
    }, binary);
    menu.Bind(wxEVT_MENU, [this, signalId](wxCommandEvent&) {
        m_view->SetDisplayFormat(signalId, WaveDisplayFormat::Hex);
    }, hex);
    menu.Bind(wxEVT_MENU, [this, signalId](wxCommandEvent&) {
        m_view->SetDisplayFormat(signalId, WaveDisplayFormat::Unsigned);
    }, unsignedFormat);
    menu.Bind(wxEVT_MENU, [this, signalId](wxCommandEvent&) {
        m_view->SetDisplayFormat(signalId, WaveDisplayFormat::Signed);
    }, signedFormat);
    menu.Bind(wxEVT_MENU, [this, signalId](wxCommandEvent&) {
        wxTextEntryDialog dialog(this, "Group (empty clears it):", "Signal Group",
                                 wxString::FromUTF8(m_view->SignalGroup(signalId)));
        if (dialog.ShowModal() != wxID_OK) return;
        m_view->SetSignalGroup(signalId, std::string(dialog.GetValue().ToUTF8().data()));
    }, group);
    menu.Bind(wxEVT_MENU, [this, signalId](wxCommandEvent& event) {
        m_view->SetSignalPinned(signalId, event.IsChecked());
    }, pinned);
    m_tree->PopupMenu(&menu);
}

void TraceViewPanel::OnSearchChanged(wxCommandEvent&)
{
    PopulateTree();
}

void TraceViewPanel::OnEventFilterChanged(wxCommandEvent&)
{
    RefreshEvents();
    HighlightNearestEvent();
}

void TraceViewPanel::OnEventActivated(wxListEvent& event)
{
    const long index = event.GetIndex();
    const auto& events = m_view->Events();
    if (index >= 0 && static_cast<std::size_t>(index) < m_eventRows.size()) {
        const std::size_t eventIndex = m_eventRows[static_cast<std::size_t>(index)];
        if (eventIndex >= events.size()) return;
        m_view->JumpToTime(events[eventIndex].time);
        m_view->SetPlayhead(events[eventIndex].time);
        const WaveEvent& selected = events[eventIndex];
        if (m_navigationCallback && !selected.signalName.empty()) {
            m_navigationCallback(selected.signalName, selected.sourcePath,
                                 selected.sourceLine, selected.time);
        }
    }
}

void TraceViewPanel::SaveSession(const std::string& path)
{
    if (!m_source) { wxMessageBox("Open a trace before saving its session.", "Save Session", wxOK | wxICON_INFORMATION, this); return; }
    WaveSessionData session = m_view->CaptureSession();
    session.uartCapturePath = m_uartCapturePath;
    session.signalAliases = m_signalAliases;
    session.signalComments = m_signalComments;
    session.signalBindings = m_sessionBindings;
    std::string error;
    if (!WaveSourceFingerprint(m_source->Path(), session.sourceIdentity, error) ||
        !WaveSourceIdentityMatches(m_sourceIdentity, session.sourceIdentity)) {
        if (error.empty()) error = "wave source changed since opening; reopen it before saving a session";
        wxMessageBox(error, "Save Session", wxOK | wxICON_ERROR, this);
        return;
    }
    if (!WaveSessionBindSignals(*m_source, session, error) || !WaveSessionSave(session, path, error)) {
        wxMessageBox(error, "Save Session", wxOK | wxICON_ERROR, this);
    } else {
        m_sessionBindings = std::move(session.signalBindings);
    }
}

bool TraceViewPanel::LoadSession(const std::string& path)
{
    WaveSessionData session;
    std::string error;
    if (!WaveSessionLoad(path, session, error)) {
        wxMessageBox(error, "Load Session", wxOK | wxICON_ERROR, this);
        return false;
    }
    auto sourcePath = std::filesystem::u8path(session.sourcePath);
    const auto sessionDirectory = std::filesystem::u8path(path).parent_path();
    if (sourcePath.is_relative()) sourcePath = sessionDirectory / sourcePath;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(sourcePath, ec)) {
        wxFileDialog relocate(this, "Locate session waveform", m_sessionDir, wxEmptyString,
                              "VCD files (*.vcd)|*.vcd", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (relocate.ShowModal() != wxID_OK) return false;
        sourcePath = std::filesystem::u8path(std::string(relocate.GetPath().ToUTF8().data()));
    }
    sourcePath = std::filesystem::absolute(sourcePath, ec);
    std::shared_ptr<sigflow::trace::TraceSource> source;
    WaveSourceIdentity identity;
    if (ec || !PrepareWaveSource(Utf8FilePath(sourcePath), source, identity, error)) {
        if (error.empty()) error = "invalid relocated source path";
        wxMessageBox(error, "Load Session", wxOK | wxICON_ERROR, this);
        return false;
    }
    bool layoutOnly = false;
    if (session.schemaVersion == "2.0" && !WaveSourceIdentityMatches(session.sourceIdentity, identity)) {
        wxMessageDialog mismatch(this,
            "Waveform content differs from the saved session. Restore signal layout only?\n"
            "Old markers, events, playhead, A-B measurements and UART data will be cleared.",
            "Changed waveform", wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
        if (mismatch.ShowModal() != wxID_YES) return false;
        layoutOnly = true;
    }
    WaveSessionResolution resolution;
    if (!WaveSessionResolve(session, *source, identity, layoutOnly, resolution, error)) {
        wxMessageBox(error, "Load Session", wxOK | wxICON_ERROR, this);
        return false;
    }
    // Parse, open, fingerprint and resolve into local objects before replacing the current view.
    auto restored = std::move(resolution.session);
    std::vector<WaveUartFrame> uartFrames;
    std::string uartError;
    if (!restored.uartCapturePath.empty()) {
        auto uartPath = std::filesystem::u8path(restored.uartCapturePath);
        if (uartPath.is_relative()) uartPath = sessionDirectory / uartPath;
        restored.uartCapturePath = Utf8FilePath(uartPath);
        uartFrames = WaveUartLane::DecodeFile(restored.uartCapturePath, uartError);
    }
    InstallTrace(std::move(source), identity);
    m_view->ApplySession(restored);
    m_uartFrames = std::move(uartFrames);
    m_uartCapturePath = restored.uartCapturePath;
    m_sessionBindings = std::move(restored.signalBindings);
    m_unresolvedBindings = std::move(resolution.unresolved);
    m_unresolvedButton->SetLabel(wxString::Format("Unresolved (%zu)", m_unresolvedBindings.size()));
    m_unresolvedButton->Enable(!m_unresolvedBindings.empty());
    if (m_themeButton) {
        m_themeButton->SetLabel(m_view->Theme() == WaveTheme::Dark
                                    ? "Theme: Dark" : "Theme: Light");
    }
    m_signalAliases = std::move(restored.signalAliases);
    m_signalComments = std::move(restored.signalComments);
    PopulateTree();
    RefreshEvents();
    RefreshMeasurement();
    RefreshUartLane();
    ScheduleVisiblePrefetch();
    if (!uartError.empty()) wxMessageBox("Session restored; UART lane unavailable: " + uartError,
                                       "Load Session", wxOK | wxICON_WARNING, this);
    return true;
}

eda::Json TraceViewPanel::LoadVirtualCapturePair(const eda::Json& baseline,const eda::Json& actual,const std::string& folder){
    namespace fs=std::filesystem;auto root=eda::platform::PathFromUtf8(folder);m_virtualCompare=WaveCompareSession();std::string error;eda::Json files=eda::Json::array();int index=0;
    for(const auto* capture:{&baseline,&actual}){auto paths=virtual_lab::ExportVirtualCapture(*capture,root/(index==0?"baseline":"actual"));WaveCompareTrack track;track.trackId=index==0?"virtual-baseline":"virtual-actual";track.captureId=track.trackId;track.sourcePath=paths.at("vcd");track.timeRange.valid=true;track.timeRange.begin=0;track.timeRange.end=std::stoull(capture->at("samples").back().at("tick").get<std::string>())-std::stoull(capture->at("samples").front().at("tick").get<std::string>());if(!m_virtualCompare.AddTrack(track,error))throw std::runtime_error(error);files.push_back(paths);++index;}
    auto comparison=WaveCompareSession::CompareSampledCaptures(baseline,actual);comparison["artifacts"]=files;if(!OpenTrace(files.at(1).at("vcd")))throw std::runtime_error("E_CAPTURE_VCD_OPEN");return comparison;
}
} // namespace wave
} // namespace sigflow
