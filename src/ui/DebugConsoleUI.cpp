#include "vrr/ui/DebugConsoleUI.hpp"
#include "ConsolePanels.hpp"
#include "ConsoleWidgets.hpp"

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_dx12.h>
#include <imgui_impl_win32.h>

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstdint>
#include <exception>
#include <utility>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace vrr::ui {
using namespace detail;

namespace {

constexpr UINT kDescriptorCount = 64;

struct CurrentContext {
    explicit CurrentContext(ImGuiContext* context) : previous(ImGui::GetCurrentContext()) {
        ImGui::SetCurrentContext(context);
    }
    ~CurrentContext() { ImGui::SetCurrentContext(previous); }
    ImGuiContext* previous;
};

void ConsoleHeader(const ConsoleState& s) {
    ImGui::TextColored(kAccent, "VRR 实验台");
    constexpr const char* shortcuts = "F1/Tab 隐藏";
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), right - ImGui::CalcTextSize(shortcuts).x));
    ImGui::TextDisabled("%s", shortcuts);

    char fps[64];
    if (s.wave.rawReplay) std::snprintf(fps, sizeof(fps), "原样 %.0f FPS", s.wave.stats.avgFps);
    else std::snprintf(fps, sizeof(fps), "%.1f FPS (%s)", s.wave.options.targetAvgFps,
                       kFluctuationLabels[static_cast<int>(s.wave.fluctuationMode)]);
    constexpr const char* cameras[] = {"自由视角", "锁移动靶", "一次定位", "乐谱回放"};
    ImGui::PushStyleColor(ImGuiCol_Text, kSubtle);
    const auto& projection = s.boundProjection ? *s.boundProjection : s.projection;
    ImGui::TextWrapped("%s · %s · %s · FOV %.0f° · %s%s · %s", fps, kSyncShort[static_cast<int>(s.latency.sync)],
                       core::GetAspectRatioDesc(projection.aspect).shortLabel, projection.cs2FovDeg,
                       s.boundProjection ? "绑定: " : "", projection.targetFaction == core::TargetFaction::T ? "T" : "CT",
                       cameras[static_cast<int>(s.boundProjection ? UiCameraMode::ScorePlayback : s.uiCameraMode)]);
    ImGui::PopStyleColor();
    ImGui::Spacing();
}

bool ButtonRelease(UINT message) {
    return message == WM_LBUTTONUP || message == WM_RBUTTONUP ||
           message == WM_MBUTTONUP || message == WM_XBUTTONUP;
}

} // namespace

struct DebugConsoleUI::Impl {
    enum class Input { Hidden, Normal, Vote, Hud };

    ImGuiContext* imgui = nullptr;
    render::Dx12Context* dx = nullptr;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
    UINT descriptorSize = 0;
    uint64_t freeDescriptors = ~uint64_t{0};
    bool win32Ready = false;
    bool rendererReady = false;
    ImGuiStyle baseStyle;
    float scale = 1.0f;
    ConsoleTab tab = ConsoleTab::Waveform;
    bool resetScroll = false;
    Input input = Input::Hidden;
    bool drawReady = false;
    bool wantsMouse = false;
    bool wantsKeyboard = false;
    int ballotRound = -1;
    bool blindPreflight = false;
    WaveformEdits waveformEdits;
    CommandSink commands;
    std::vector<core::ExperimentPreset> blindPresets;

    ~Impl() {
        if (!imgui) return;
        if (dx && rendererReady) {
            try { dx->WaitForGpuIdle(); } catch (const std::exception&) {} // device lost during teardown
        }
        CurrentContext current(imgui);
        if (rendererReady) ImGui_ImplDX12_Shutdown();
        if (win32Ready) ImGui_ImplWin32_Shutdown();
        if (current.previous == imgui) current.previous = nullptr;
        ImGui::DestroyContext(imgui);
    }

    static void Allocate(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* cpu,
                         D3D12_GPU_DESCRIPTOR_HANDLE* gpu) {
        auto& self = *static_cast<Impl*>(info->UserData);
        assert(self.freeDescriptors != 0);
        if (self.freeDescriptors == 0) {
            *cpu = {};
            *gpu = {};
            return;
        }
        const auto slot = static_cast<UINT>(std::countr_zero(self.freeDescriptors));
        self.freeDescriptors &= ~(uint64_t{1} << slot);
        *cpu = self.heap->GetCPUDescriptorHandleForHeapStart();
        *gpu = self.heap->GetGPUDescriptorHandleForHeapStart();
        cpu->ptr += static_cast<SIZE_T>(self.descriptorSize) * slot;
        gpu->ptr += static_cast<UINT64>(self.descriptorSize) * slot;
    }

    static void Free(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpu,
                     D3D12_GPU_DESCRIPTOR_HANDLE gpu) {
        auto& self = *static_cast<Impl*>(info->UserData);
        const SIZE_T start = self.heap->GetCPUDescriptorHandleForHeapStart().ptr;
        const UINT64 gpuStart = self.heap->GetGPUDescriptorHandleForHeapStart().ptr;
        assert(cpu.ptr >= start && gpu.ptr >= gpuStart);
        const SIZE_T delta = cpu.ptr - start;
        const SIZE_T slot = delta / self.descriptorSize;
        if (delta % self.descriptorSize != 0 || slot >= kDescriptorCount || gpu.ptr - gpuStart != delta) {
            assert(false && "ImGui descriptor not owned by the console heap");
            return;
        }
        const uint64_t bit = uint64_t{1} << slot;
        assert((self.freeDescriptors & bit) == 0);
        self.freeDescriptors |= bit;
    }
};

DebugConsoleUI::DebugConsoleUI() = default;
DebugConsoleUI::~DebugConsoleUI() = default;

bool DebugConsoleUI::Initialize(render::Dx12Context& ctx, HWND hwnd, std::string* outError) {
    if (outError) outError->clear();
    if (impl_) return true;
    const auto fail = [outError](const char* error) {
        if (outError) *outError = error;
        return false;
    };
    auto impl = std::make_unique<Impl>();
    impl->dx = &ctx;
    impl->blindPresets = core::CreateExperimentPresetsForDisplay(ctx.GetAdapterInfo().refreshHz);
    D3D12_DESCRIPTOR_HEAP_DESC desc{};
    desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    desc.NumDescriptors = kDescriptorCount;
    desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(ctx.GetDevice()->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&impl->heap)))) {
        return fail("ImGui DX12: failed to create shader-visible SRV heap");
    }
    impl->descriptorSize = ctx.GetDevice()->GetDescriptorHandleIncrementSize(desc.Type);

    IMGUI_CHECKVERSION();
    ImGuiContext* previous = ImGui::GetCurrentContext();
    impl->imgui = ImGui::CreateContext();
    CurrentContext current(impl->imgui);
    current.previous = previous;
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    if (!IsWindowVisible(hwnd)) io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    io.SetAppAcceptingEvents(false);
    ApplyTheme(impl->baseStyle);
    ImGui::GetStyle() = impl->baseStyle;
    if (!LoadFonts(*io.Fonts)) return fail("ImGui: failed to build font atlas");
    if (!ImGui_ImplWin32_Init(hwnd)) return fail("ImGui: Win32 backend initialization failed");
    impl->win32Ready = true;

    ImGui_ImplDX12_InitInfo init{};
    init.Device = ctx.GetDevice();
    init.CommandQueue = ctx.GetCommandQueue();
    init.NumFramesInFlight = static_cast<int>(ctx.GetBufferCount());
    init.RTVFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    init.DSVFormat = DXGI_FORMAT_UNKNOWN;
    init.UserData = impl.get();
    init.SrvDescriptorHeap = impl->heap.Get();
    init.SrvDescriptorAllocFn = &Impl::Allocate;
    init.SrvDescriptorFreeFn = &Impl::Free;
    if (!ImGui_ImplDX12_Init(&init)) return fail("ImGui: DX12 backend initialization failed");
    impl->rendererReady = true;
    impl_ = std::move(impl);
    return true;
}

LRESULT DebugConsoleUI::HandleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (!impl_) return 0;
    const bool passive = impl_->input == Impl::Input::Hidden || impl_->input == Impl::Input::Hud;
    // Hidden and HUD-only frames don't consume input events. Still release backend-owned mouse
    // capture and maintain Win32 focus / tracking bookkeeping.
    if (passive && !ButtonRelease(message) && message != WM_MOUSELEAVE && message != WM_NCMOUSELEAVE &&
        message != WM_KILLFOCUS && message != WM_SETFOCUS && message != WM_INPUTLANGCHANGE) return 0;
    CurrentContext current(impl_->imgui);
    const auto handled = ImGui_ImplWin32_WndProcHandler(hwnd, message, wParam, lParam);
    if (passive) ImGui::GetIO().ClearEventsQueue();
    return passive ? 0 : handled;
}

ConsoleActions DebugConsoleUI::Build(ConsoleState& state, bool voteOnly) {
    return Build(state, voteOnly ? ConsoleUiMode::VoteOnly : ConsoleUiMode::Normal);
}

ConsoleActions DebugConsoleUI::Build(ConsoleState& state, ConsoleUiMode mode) {
    WorkbenchView legacy;
    legacy.legacyLayout = true;
    return Build(state, mode, legacy);
}

ConsoleActions DebugConsoleUI::Build(ConsoleState& state, ConsoleUiMode mode, const WorkbenchView& view) {
    if (mode == ConsoleUiMode::VoteOnly || mode == ConsoleUiMode::BlindHudOnly) {
        return BuildBlind(view.subject, state.blind.protocol, state.blind.choice, state.blind.ratingA, state.blind.ratingB);
    }
    if (mode == ConsoleUiMode::Normal && BlindInProgress(state.blind.phase)) { SkipFrame(); return {}; }
    return BuildImpl(&state, mode, view, nullptr);
}

ConsoleActions DebugConsoleUI::BuildBlind(const app::SubjectView& subject, core::BlindProtocol protocol,
                                         int& choice, int& ratingA, int& ratingB) {
    const bool vote = subject.phase == app::PublicPhase::AwaitResponse;
    if (!vote && subject.phase != app::PublicPhase::Countdown && subject.phase != app::PublicPhase::Rest &&
        !(subject.phase == app::PublicPhase::Play && subject.crosshair)) { SkipFrame(); return {}; }
    WorkbenchView restricted;
    restricted.subject = subject;
    auto ballot = BlindInput{protocol, choice, ratingA, ratingB};
    return BuildImpl(nullptr, vote ? ConsoleUiMode::VoteOnly : ConsoleUiMode::BlindHudOnly, restricted, &ballot);
}

ConsoleActions DebugConsoleUI::BuildImpl(ConsoleState* normal, ConsoleUiMode mode, const WorkbenchView& view, BlindInput* ballot) {
    ConsoleActions actions;
    if (!impl_) return actions;
    const bool voteOnly = mode == ConsoleUiMode::VoteOnly;
    const bool practiceHud = mode == ConsoleUiMode::PracticeHudOnly;
    const bool hudOnly = mode == ConsoleUiMode::BlindHudOnly || practiceHud;
    auto& ui = *impl_;
    ui.drawReady = ui.wantsMouse = ui.wantsKeyboard = false;
    ui.commands.clear();
    CurrentContext current(ui.imgui);
    auto& io = ImGui::GetIO();
    const auto input = hudOnly ? Impl::Input::Hud : (voteOnly ? Impl::Input::Vote : Impl::Input::Normal);
    const bool changedMode = input != ui.input;
    if (changedMode) {
        io.ClearEventsQueue();
        io.ClearInputKeys();
        io.ClearInputMouse();
        io.SetAppAcceptingEvents(!hudOnly);
        // Outside a vote, keep application shortcuts available when no control owns input.
        io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
        ui.input = input;
    }
    ImGui_ImplDX12_NewFrame();
    // The passive HUD must not override the application's hidden cursor.
    const auto configFlags = io.ConfigFlags;
    if (hudOnly) io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    ImGui_ImplWin32_NewFrame();
    io.ConfigFlags = configFlags;
    const ImVec2 display = io.DisplaySize;
    if (display.x <= 24.0f || display.y <= 24.0f) {
        SkipFrame();
        return actions;
    }
    const float scale = std::clamp(std::min(display.y / 1000.0f, display.x / 1100.0f), 0.76f, 1.0f);
    if (scale != ui.scale) {
        ui.scale = scale;
        ImGui::GetStyle() = ui.baseStyle;
        ImGui::GetStyle().ScaleAllSizes(scale);
        io.FontGlobalScale = scale;
    }
    ImGui::NewFrame();
    if (changedMode) ImGui::SetWindowFocus(nullptr);

    if (hudOnly) {
        ui.ballotRound = -1;
        if (practiceHud) PracticeHud(view, display);
        else BlindHudOverlay(view.subject, display, scale);
    } else if (voteOnly) {
        const int round = view.subject.ordinal;
        VoteModal({ballot->protocol, round, view.subject.session, ballot->choice, ballot->ratingA, ballot->ratingB}, actions, display, changedMode || round != ui.ballotRound);
        ui.ballotRound = round;
        ui.wantsMouse = ui.wantsKeyboard = true;
    } else {
        auto& state = *normal;
        ui.ballotRound = -1;
        const float pad = 12.0f * scale;
        const bool capture = view.session.activity == app::Activity::Capture;
        const bool invalid = view.subject.phase == app::PublicPhase::Invalid;
        const bool shell = !view.legacyLayout && (capture || invalid || !TabForPage(view.session.page));
        if (const auto tab = TabForPage(view.session.page); !view.legacyLayout && tab && ui.tab != *tab) SelectTab(*tab);
        const float width = shell ? std::min(560.0f, display.x - 2 * pad) :
            std::min(520.0f * scale, display.x * (display.x < 800 ? 0.65f : 0.44f) - pad);
        ImGui::SetNextWindowPos({pad, pad}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({width, display.y - 2.0f * pad}, ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(kPanelAlpha);
        if (ImGui::Begin("##vrrConsole", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
            ImGuiWindowFlags_NoFocusOnAppearing)) {
            if (view.session.discard) ImGui::OpenPopup("丢弃草稿？");
            ImGui::SetNextWindowSize({std::min(350.0f, display.x - 24), 0}, ImGuiCond_Always);
            ImGui::SetNextWindowPos({display.x * .5f, display.y * .5f}, ImGuiCond_Always, {.5f, .5f});
            if (ImGui::BeginPopupModal("丢弃草稿？", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                Notice("有未保存的乐谱。Esc 保留草稿，返回工作台。");
                if (ImGui::Button("保留草稿")) ui.commands.emplace_back(app::KeepDraft{});
                if (ImGui::Button("确认丢弃并退出")) ui.commands.emplace_back(app::DiscardDraft{});
                if (!view.session.discard || !ui.commands.empty()) ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            if (capture) {
                Notice("正在采集显示数据。Esc 停止采集，保留先前结果。");
                if (ImGui::Button("停止采集")) ui.commands.emplace_back(app::CancelSession{});
            } else if (invalid) {
                Notice("输入焦点丢失，本次任务无效。未提交答案，未生成结论。");
                if (ImGui::Button("确认并返回工作台")) ui.commands.emplace_back(app::Navigate{app::Page::Home});
            } else if (shell) {
                if (view.session.page != app::Page::Home && ImGui::Button("返回工作台"))
                    ui.commands.emplace_back(app::Navigate{app::Page::Home});
                if (!view.session.status.empty()) {
                    const bool warning = view.session.aborted && view.session.page == app::Page::Home;
                    if (warning) ImGui::PushStyleColor(ImGuiCol_Text, kWarning);
                    ImGui::TextWrapped("%.*s", static_cast<int>(view.session.status.size()), view.session.status.data());
                    if (warning) {
                        ImGui::PopStyleColor();
                        ImGui::Spacing();
                    }
                }
                if (ImGui::BeginChild("##workbench", {0, 0}, ImGuiChildFlags_None)) {
                    switch (view.session.page) {
                    case app::Page::Practice: PracticePanel(view, ui.commands); break;
                    case app::Page::Review: ReviewPanel(view, ui.commands); break;
                    default: WorkbenchPanel(view, ui.commands); break;
                    }
                }
                ImGui::EndChild();
            } else {
            if (!view.legacyLayout && ImGui::Button("返回工作台")) ui.commands.emplace_back(app::Navigate{app::Page::Home});
            if (!view.legacyLayout && !view.session.status.empty())
                ImGui::TextWrapped("%.*s", static_cast<int>(view.session.status.size()), view.session.status.data());
            ConsoleHeader(state);

            const float available = ImGui::GetContentRegionAvail().x;
            const auto& style = ImGui::GetStyle();
            const float gap = style.ItemSpacing.x;
            const float tabWidth = ImGui::CalcTextSize("控制台").x + 2.0f * style.FramePadding.x;
            const int columns = std::clamp(static_cast<int>((available + gap) / (tabWidth + gap)), 1, 5);
            const TabInfo* active = &kTabs[0];
            for (int i = 0; i < IM_ARRAYSIZE(kTabs); ++i) {
                const TabInfo& tab = kTabs[i];
                if (i % columns != 0) ImGui::SameLine();
                if (ui.tab == tab.id) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                    ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
                }
                const bool selected = ui.tab == tab.id;
                const bool pressed = ImGui::Button(tab.label, {(available - (columns - 1) * gap) / columns, 0});
                if (selected) ImGui::PopStyleColor(2);
                if (pressed && !selected) {
                    if (view.legacyLayout) ui.tab = tab.id;
                    else ui.commands.emplace_back(app::Navigate{PageForTab(tab.id)});
                    ui.waveformEdits = {};
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", tab.title);
            }
            for (const TabInfo& tab : kTabs) if (tab.id == ui.tab) active = &tab;
            ImGui::Spacing();
            if (ui.resetScroll) {
                ImGui::SetNextWindowScroll({-1.0f, 0.0f});
                ui.resetScroll = false;
            }
            ImGui::PushStyleColor(ImGuiCol_ChildBg, {0.0f, 0.0f, 0.0f, 0.0f});
            const bool showTab = ImGui::BeginChild(active->scrollId, {0, 0}, ImGuiChildFlags_None,
                                                   ImGuiWindowFlags_AlwaysVerticalScrollbar);
            ImGui::PopStyleColor();
            if (showTab) {
                switch (ui.tab) {
                case ConsoleTab::Waveform: WaveformTab(state, actions, ui.waveformEdits, scale); break;
                case ConsoleTab::Latency: LatencyTab(state.latency, scale); break;
                case ConsoleTab::Scene: SceneTab(state.osltt, state.wave, actions, state.projection.viewportWidth, scale); break;
                case ConsoleTab::Score: ScoreTab(state.score, actions, scale); break;
                case ConsoleTab::Blind: BlindTab(state, actions, ui.blindPresets, scale, view, ui.commands, ui.blindPreflight); break;
                }
            }
            ImGui::EndChild();
            }
            ui.wantsMouse = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows |
                                                   ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        }
        ImGui::End();
        ui.wantsMouse |= io.WantCaptureMouse;
        ui.wantsKeyboard = io.WantCaptureKeyboard || io.WantTextInput || ImGui::IsAnyItemActive();
    }
    ImGui::Render();
    ui.drawReady = true;
    return actions;
}

void DebugConsoleUI::Render(render::Dx12Context& ctx) {
    if (!impl_ || !impl_->drawReady) return;
    impl_->drawReady = false;
    CurrentContext current(impl_->imgui);
    auto* cmd = ctx.GetCommandList();
    ID3D12DescriptorHeap* heaps[] = {impl_->heap.Get()};
    cmd->SetDescriptorHeaps(1, heaps);
    const auto rtv = ctx.GetCurrentBackBufferRtv();
    cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), cmd);
}

bool DebugConsoleUI::WantsMouse() const { return impl_ && impl_->wantsMouse; }
bool DebugConsoleUI::WantsKeyboard() const { return impl_ && impl_->wantsKeyboard; }
ConsoleTab DebugConsoleUI::ActiveTab() const { return impl_ ? impl_->tab : ConsoleTab::Waveform; }

void DebugConsoleUI::SelectTab(ConsoleTab tab) {
    if (impl_) {
        if (impl_->tab != tab) impl_->blindPreflight = false;
        impl_->tab = tab;
        impl_->resetScroll = true;
    }
}

app::InputContext DebugConsoleUI::InputStatus() const {
    app::InputContext context;
    if (!impl_ || impl_->input == Impl::Input::Hidden || impl_->input == Impl::Input::Hud) return context;
    CurrentContext current(impl_->imgui);
    context.editing = ImGui::GetIO().WantTextInput || ImGui::IsAnyItemActive();
    context.popup = !ImGui::GetCurrentContext()->OpenPopupStack.empty();
    context.navigation = ImGui::GetIO().NavActive;
    return context;
}

void DebugConsoleUI::DismissInput(bool popup) {
    if (!impl_) return;
    CurrentContext current(impl_->imgui);
    auto* context = ImGui::GetCurrentContext();
    if (popup && !context->OpenPopupStack.empty()) {
        ImGui::ClosePopupToLevel(context->OpenPopupStack.Size - 1, true);
    } else {
        // An Escape edge delivered only to the editor lets InputText restore its activation value.
        auto& io = ImGui::GetIO();
        io.AddKeyEvent(ImGuiKey_Escape, true);
        io.AddKeyEvent(ImGuiKey_Escape, false);
        impl_->waveformEdits = {};
    }
}

void DebugConsoleUI::ClearInput() {
    if (!impl_) return;
    CurrentContext current(impl_->imgui);
    auto& io = ImGui::GetIO();
    io.ClearEventsQueue();
    io.ClearInputKeys();
    io.ClearInputMouse();
    ImGui::ClearActiveID();
    if (!ImGui::GetCurrentContext()->OpenPopupStack.empty()) ImGui::ClosePopupToLevel(0, false);
}

std::vector<app::LabCommand> DebugConsoleUI::TakeCommands() {
    return impl_ ? std::exchange(impl_->commands, {}) : CommandSink{};
}

void DebugConsoleUI::SkipFrame() {
    if (!impl_) return;
    auto& ui = *impl_;
    ui.drawReady = ui.wantsMouse = ui.wantsKeyboard = false;
    ui.ballotRound = -1;
    if (ui.input == Impl::Input::Hidden) return;
    ui.waveformEdits = {};
    ui.input = Impl::Input::Hidden;
    CurrentContext current(ui.imgui);
    auto& io = ImGui::GetIO();
    io.SetAppAcceptingEvents(false);
    io.ClearEventsQueue();
    io.ClearInputKeys();
    io.ClearInputMouse();
}

} // namespace vrr::ui
