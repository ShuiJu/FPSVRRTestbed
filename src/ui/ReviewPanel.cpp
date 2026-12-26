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
}

void ReviewPanel(const WorkbenchView& view, CommandSink& cmd) {
    Section("结果复盘");
    const auto points = view.decimated;
    if (points.empty()) Notice("暂无轨迹。完成追头练习或选择绑定 v2 乐谱后比较三轨。");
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
    if ((!points.empty() || view.hasDisplayResult || view.hasBlindResult) && ImGui::Button("保存报告"))
        cmd.emplace_back(app::SaveReport{});
}
} // namespace vrr::ui::detail
