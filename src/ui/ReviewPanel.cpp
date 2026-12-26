#include "ConsolePanels.hpp"
#include "ConsoleWidgets.hpp"

namespace vrr::ui::detail {
namespace {
constexpr float PlotPoint::* tracks[] = {&PlotPoint::realYaw, &PlotPoint::perfectYaw, &PlotPoint::humanYaw};
constexpr ImU32 colors[] = {IM_COL32(100, 220, 250, 255), IM_COL32(250, 200, 125, 255), IM_COL32(220, 150, 255, 255)};

bool Turns(std::span<const PlotPoint> points, size_t i) {
    if (!i || i + 1 >= points.size()) return false;
    const auto a = points[i].perfectYaw - points[i-1].perfectYaw;
    const auto b = points[i+1].perfectYaw - points[i].perfectYaw;
    return (a < 0 && b > 0) || (a > 0 && b < 0);
}
void PracticeReview(const WorkbenchView& view) {
    using namespace core;
    if (view.practiceResults.empty()) return;
    Section(view.practiceReportMode == 2 ? "ADAD 自动被动对照" : view.practiceReportMode == 1 ? "无反馈基准" : "独立练习结果");
    Notice("未测光：t_visible = NA。RT 是采样/提交代理，几何计分单独计算。深度、固定侧与随机侧不合并。");
    auto& store = *ImGui::GetStateStorage();
    const auto key = ImGui::GetID("##result_task");
    const char* labels[] = {"Reactive ADAD","PeekRT 随机侧","PeekRT 固定侧"};
    SyncSelection(key,view.latestPracticeSession,static_cast<int>(view.latestPracticeMode));
    auto task = std::clamp(store.GetInt(key),0,2);
    if (view.practiceReportMode == 2) task = 0;
    else if (ImGui::Combo("报告任务",&task,labels,IM_ARRAYSIZE(labels))) store.SetInt(key,task);
    const auto path = task == 0 ? PathKind::ReactiveADAD : PathKind::CoverPeek;
    const auto fmt = [](std::optional<double> x, double scale = 1.) {
        char value[32];
        if (!x) return std::string("NA");
        std::snprintf(value,sizeof(value),"%.1f",*x*scale);
        return std::string(value);
    };
    const auto ms = [&](std::optional<TimeNs> ns) { return fmt(ns ? std::optional{1000*Seconds(*ns)} : std::nullopt); };
    const auto qs = [&](const auto& q) { return ms(q[0])+" / "+ms(q[1])+" / "+ms(q[2]); };
    for (const auto& r : SummarizePractice(view.practiceResults,path,task == 2)) {
        ImGui::PushID(static_cast<int>(r.depth));
        ImGui::Text("%.0f m · 有效有靶 %zu / %zu",r.depth,r.valid,r.total);
        if (path == PathKind::CoverPeek) {
            ImGui::Text("首发 %% %s · 截尾 %zu · 空靶误报 %zu / %zu",fmt(r.firstHitRate,100).c_str(),r.censored,r.falseAlarms,r.catches);
            ImGui::Text("预按：采样 %zu / 提交 %zu / 几何 %zu",r.prepressSample,r.prepressPresent,r.prepress);
            ImGui::Text("RT sample / present (ms, P50/P90/P95)");
            ImGui::Text("%s | %s",qs(r.sampleRt).c_str(),qs(r.presentRt).c_str());
            ImGui::Text("TTK (ms) %s · 排除几何预按 %s",qs(r.hitQuantile).c_str(),qs(r.hitQuantileWithoutPrepress).c_str());
            if (r.valid) {
                const auto curve = [&](const auto& c) {
                    std::string line;
                    for (auto v : c) { if (!line.empty()) line += " / "; line += fmt(v,100); }
                    return line;
                };
                ImGui::TextWrapped("250–1500 ms 累计命中 %%：%s",curve(r.cumulative).c_str());
                ImGui::TextWrapped("排除几何预按：%s",curve(r.cumulativeWithoutPrepress).c_str());
            }
        } else {
            const auto forced = r.commands ? std::optional{100.*static_cast<double>(r.forcedCommands)/static_cast<double>(r.commands)} : std::nullopt;
            ImGui::Text("On-Head %% %s · RMS deg %s · 强制回头 %% %s",fmt(r.onHeadPct).c_str(),fmt(r.rms).c_str(),fmt(forced).c_str());
        }
        ImGui::Text("恢复 (ms) %s · 250 ms %zu / %zu",qs(r.recoveryQuantile).c_str(),r.recover250,r.recoveries);
        ImGui::Text("恢复删失 %zu · 未脱靶 %zu",r.recoveryCensored,r.neverLost);
        ImGui::Separator();
        ImGui::PopID();
    }
}

bool StudyReview(const WorkbenchView& view, CommandSink& cmd) {
    if (!view.study || view.session.activity != app::Activity::Idle) return false;
    const auto& summary = *view.study;
    Section("盲测 · 已锁定");
    ImGui::Text("总计 %d 题 · 有效主效应 %d", summary.totalTrials, summary.binomial.trials);
    if (summary.missing) {
        ImGui::TextColored(kWarning, "缺失 / 无效：%d 题；不以零填补", summary.missing);
        Notice("导出保留取消、失焦、晚帧等原始原因。缺失可能影响估计。");
    }
    if (summary.practice) Notice("熟悉会话，不用于推断。");
    auto differences = summary.pairedDifferences;
    if (!differences.empty()) {
        std::sort(differences.begin(), differences.end());
        ImGui::TextUnformatted("经验累积分布 ECDF · 测试 - 对照");
        const ImVec2 size{std::max(1.0f, ImGui::GetContentRegionAvail().x), 84};
        ImGui::InvisibleButton("##study_ecdf", size);
        const auto lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(lo, hi, IM_COL32(19,24,36,255));
        const auto range = differences.back() - differences.front();
        ImVec2 prev{lo.x, hi.y - 1};
        for (std::size_t j = 0; j < differences.size(); ++j) {
            const float x = lo.x + (hi.x - lo.x) * static_cast<float>(range > 0 ? (differences[j] - differences.front()) / range : .5);
            const float y = hi.y - 1 - (hi.y - lo.y - 2) * static_cast<float>(j + 1) / static_cast<float>(differences.size());
            draw->AddLine(prev, {x, prev.y}, colors[0], 2);
            draw->AddLine({x, prev.y}, {x, y}, colors[0], 2);
            prev = {x, y};
        }
        draw->AddLine(prev, {hi.x, prev.y}, colors[0], 2);
        ImGui::Text("%.3g … %.3g · %zu 对", differences.front(), differences.back(), differences.size());
        Notice("单人会话描述；人是统计单元，不足以推断人体效应。");
    } else Notice("无有效配对度量；ECDF = NA。");
    if (ImGui::Button("导出研究 CSV / JSON")) cmd.emplace_back(app::SaveReport{app::ReportKind::Study});
    return true;
}

}

void ReviewPanel(const WorkbenchView& view, CommandSink& cmd) {
    Section("结果复盘");
    const bool studyShown = StudyReview(view, cmd);
    PracticeReview(view);
    const auto points = view.decimated;
    if (points.empty()) {
        if (view.practiceResults.empty()) Notice("暂无轨迹。完成独立练习或选择绑定 v2 乐谱后比较三轨。");
    }
    else {
        auto& store = *ImGui::GetStateStorage();
        const auto clockId = ImGui::GetID("##reviewClock");
        const auto zoomId = ImGui::GetID("##reviewZoom");
        bool picture = view.review.originalCuts && store.GetBool(clockId);
        if (view.review.originalCuts && ImGui::Checkbox("画面时间（未选：世界时间）", &picture)) {
            store.SetBool(clockId, picture);
            store.SetInt(zoomId, -1);
        }
        const auto time = [picture](const auto& p) { return picture ? p.presentationMs : p.timeMs; };
        int selectedSample = store.GetInt(zoomId, -1);
        if (selectedSample >= 0 && (static_cast<size_t>(selectedSample) >= points.size() || ImGui::Button("显示全程"))) {
            selectedSample = -1;
            store.SetInt(zoomId, -1);
        }
        const bool zoomed = selectedSample >= 0;
        const double zoom = zoomed ? time(points[static_cast<size_t>(selectedSample)]) : 0.;
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(colors[0]), "真实");
        ImGui::SameLine();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(colors[1]), "完美");
        ImGui::SameLine();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(colors[2]), "拟人");
        ImGui::SameLine();
        ImGui::TextUnformatted("（deg）");
        const double first = zoomed ? zoom - 500 : time(points.front());
        const double last = zoomed ? zoom + 500 : time(points.back());
        const double duration = std::max(1., last-first);
        const ImVec2 size{std::max(1.f, ImGui::GetContentRegionAvail().x), 96};
        ImGui::InvisibleButton("##tracks", size);
        const auto lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(lo, hi, IM_COL32(23, 30, 40, 255));
        draw->PushClipRect(lo, hi, true);
        const auto xAt = [&](double t) { return lo.x + size.x * static_cast<float>((t-first)/duration); };
        float lowest = points.front().perfectYaw, highest = lowest;
        for (const auto& p : points) if (time(p) >= first && time(p) <= last) {
            for (auto track : tracks) {
                lowest = std::min(lowest, p.*track);
                highest = std::max(highest, p.*track);
            }
        }
        for (size_t i = 1; i < points.size(); ++i) if (Turns(points, i) && time(points[i]) >= first && time(points[i]) <= last) {
            const float x = xAt(time(points[i]));
            draw->AddLine({x, lo.y}, {x, hi.y}, IM_COL32(152, 165, 186, 128));
        }
        const auto at = [&](const auto& p, auto member) {
            return ImVec2{xAt(time(p)), lo.y + size.y*(.93f - .86f*(p.*member-lowest)/std::max(1.f, highest-lowest))};
        };
        for (size_t t = 0; t < std::size(tracks); ++t) for (size_t i = 1; i < points.size(); ++i)
            if (time(points[i-1]) <= last && time(points[i]) >= first)
                draw->AddLine(at(points[i-1], tracks[t]), at(points[i], tracks[t]), colors[t], 1.4f);
        if (ImGui::IsItemHovered()) {
            const float x = std::clamp((ImGui::GetIO().MousePos.x-lo.x)/size.x, 0.0f, 1.0f);
            const auto t = first + x * duration;
            auto point = std::lower_bound(points.begin(), points.end(), t,
                [&](const auto& p, double stamp) { return time(p) < stamp; });
            if (point == points.end()) --point;
            const float cursor = xAt(time(*point));
            draw->AddLine({cursor, lo.y}, {cursor, hi.y}, IM_COL32(255, 255, 255, 185));
            if (ImGui::IsItemClicked()) {
                double closest = 8. * duration / size.x;
                size_t selected = static_cast<size_t>(point - points.begin());
                for (size_t i = 1; i < points.size(); ++i) if (Turns(points, i)) {
                    const double distance = std::abs(time(points[i]) - t);
                    if (distance < closest) { selected = i; closest = distance; }
                }
                store.SetInt(zoomId, static_cast<int>(selected));
            }
            ImGui::BeginTooltip();
            ImGui::Text("%.3f s · 角误差 %.2f deg · %s", time(*point)/1000., point->error,
                point->onHead ? "命中" : "未命中");
            if (point->intervalMs > 0) ImGui::Text("帧间隔 %.2f ms", point->intervalMs);
            else ImGui::TextUnformatted("帧间隔：无数据");
            if (point->packetAgeMs >= 0) ImGui::Text("输入包龄 %.2f ms", point->packetAgeMs);
            else ImGui::TextUnformatted("输入包龄：无数据");
            ImGui::EndTooltip();
        }
        draw->PopClipRect();
        Notice("点击时间轴查看前后 500 ms；竖线标记转向。");
        ImGui::TextWrapped("有效采样 %zu / %zu · On-Head %.1f%%", points.size(), view.review.total, view.practice.onHeadPct);
        const auto& q = view.review.quantile;
        ImGui::TextWrapped("角误差 P50 %.2f / P90 %.2f / P95 %.2f deg", q[0], q[1], q[2]);
        ImGui::TextWrapped("ECDF：0 至 %.2f deg · 置信区间：无数据", view.review.maxError);
        ImGui::PlotLines("##errorEcdf", view.review.ecdf.data(), static_cast<int>(view.review.ecdf.size()), 0,
            nullptr, 0.f, 1.f, {size.x, 48});
    }
    if (view.hasBlindResult && ImGui::Button("查看已完成盲测")) cmd.emplace_back(app::Navigate{app::Page::Blind});
    if (view.hasDisplayResult && ImGui::Button("查看显示采集")) cmd.emplace_back(app::Navigate{app::Page::Measurement});
    if ((!points.empty() || view.hasDisplayResult || (studyShown && !view.practiceResults.empty()) || (!studyShown && view.hasBlindResult)) &&
        ImGui::Button(studyShown ? "保存其他报告" : "保存报告"))
        cmd.emplace_back(app::SaveReport{studyShown ? app::ReportKind::Other : app::ReportKind::All});
}
} // namespace vrr::ui::detail
