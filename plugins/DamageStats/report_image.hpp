// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "encounter.hpp"
#include <algorithm>

namespace damage_stats {
enum class SheetChart { Share, Split, Moment, Interval, Compare };
struct Readout {
    std::string label, value;
    double fraction{-1};
    bool operator==(const Readout&) const = default;
};
struct SheetRow {
    std::string title, subtitle, value, secondary, note;
    // Share: [0, first], Split: [0, first] + [first, second],
    // Moment: first, Interval: [first, second], Compare: [0, first] vs [0, second].
    SheetChart chart{SheetChart::Share};
    double first{}, second{};
    bool start_unknown{}, end_unknown{};
    std::vector<Readout> readouts;
    std::vector<std::uint8_t> portrait;
    std::string badge;
    bool companion{};
    std::vector<std::pair<std::size_t, std::string>> groups;
    std::string partyTitle, partyCounts, partyScore;
    bool partySelf{};
    bool operator==(const SheetRow&) const = default;
};
struct Sheet {
    std::string title, metric, metricLabel, context;
    std::vector<SheetRow> rows;
    unsigned section{};
    std::size_t offset{}, total{};
    bool compact{};
    bool operator==(const Sheet&) const = default;
    int Width() const { return compact ? 740 : 1120; }
    int Top() const { return 114; }
    bool UnitSheet() const { return section == 8 || section == 10; }
    int MetricTop() const { return UnitSheet() ? (compact ? 128 : 104) : compact ? 108 : 84; }
    int ReadoutColumns() const { return section == 8 && compact ? 3 : 4; }
    int ReadoutPitch() const { return (Width() - 72) / ReadoutColumns(); }
    static constexpr int groupHeight = 34;
    // Row-local origin of a gauge. A new group always starts a fresh line.
    std::pair<float,float> ReadoutPos(std::size_t i, std::size_t j) const {
        const auto columns = static_cast<std::size_t>(ReadoutColumns());
        const int step = section == 8 ? 64 : 60;
        int top = MetricTop();
        if (section == 8) {
            std::size_t first{};
            for (const auto& [start, label] : rows[i].groups) {
                if (start > j) break;
                top += int((start - first + columns - 1) / columns) * step + groupHeight;
                first = start;
            }
            j -= first;
        }
        return {50.f + int(j % columns) * ReadoutPitch(), top + int(j / columns) * step + 48.5f};
    }
    int RowHeight(std::size_t i) const {
        if (!UnitSheet()) return RowHeight();
        const auto count = rows[i].readouts.size();
        return count ? int(ReadoutPos(i,count-1).second) + 26 : MetricTop() + 8;
    }
    int RowHeight() const {
        if (UnitSheet()) {
            int largest{};
            for (std::size_t i=0; i<rows.size(); ++i) largest=std::max(largest, RowHeight(i));
            return largest;
        }
        std::size_t cells{};
        for (const auto& row : rows) cells = std::max(cells, row.readouts.size());
        return (compact ? 112 : 90) + 60 * static_cast<int>((cells+3)/4);
    }
    int PartyHeight(std::size_t i) const {
        return i<rows.size() && !rows[i].partyTitle.empty() ? (compact ? 86 : 70) : 0;
    }
    int RowTop(std::size_t i) const {
        if (!UnitSheet()) return Top() + int(i) * RowHeight();
        int top = Top();
        for (std::size_t n=0; n<i; ++n) top += PartyHeight(n) + RowHeight(n);
        return top + PartyHeight(i);
    }
    int Height() const { return RowTop(rows.size()) + 22; }
    int TrackLeft() const { return UnitSheet() ? (compact ? 135 : 506) : compact ? 74 : 448; }
    int TrackRight() const { return UnitSheet() ? (compact ? 696 : 860) : compact ? 662 : 846; }
    int TrackY() const { return UnitSheet() ? (compact ? 111 : 69) : compact ? 85 : 57; }
};
std::vector<std::uint8_t> SheetPng(const Sheet&);

struct TimelineArt {
    static constexpr int width = 960, laneHeight = 34, buffHeight = 22, pageRows = 24;
    struct Band {
        const BuffRange* data;
        int left, right;
    };
    std::array<std::vector<std::uint32_t>, 6> lanes;
    std::array<std::vector<const Timeline*>, 6> actions;
    std::vector<std::uint32_t> bands;
    std::array<std::vector<Band>, pageRows> bandRows;
    int rows{}, totalRows{};

    const BuffRange* BuffAt(int x, int y) const {
        if (y < 0 || y >= rows * buffHeight || y % buffHeight == 0 || y % buffHeight == buffHeight - 1)
            return nullptr;
        const auto& row = bandRows[y / buffHeight];
        const auto it = std::upper_bound(row.begin(), row.end(), x,
            [](int pixel, const Band& band) { return pixel < band.left; });
        if (it == row.begin()) return nullptr;
        const auto& band = *std::prev(it);
        return x < band.right ? band.data : nullptr;
    }
};
class ReportIcons;
struct Fight;
TimelineArt PaintTimeline(const Encounter&, const Formation&, const nlohmann::json&, const ReportIcons&,
    std::span<const Timeline* const>, std::span<const BuffRange* const>, double from, double to, int page);
struct ReportLabels {
    std::string title, damage, dps, hits, time, player, share, hero, pet, skill, source, target, partial, map;
    std::string timeline, buffs;
    std::string trend, composition, peak, other, noTiming;
    std::string team, breakdown, cumulative;
    std::string actions, attributes, coverage, events, snapshot, observed;
};
struct ReportSlice {
    std::string name;
    std::uint64_t damage{}, hits{};
    std::string key;
};

struct ReportComposition {
    std::vector<ReportSlice> slices;
    std::size_t distinct{};
    std::vector<std::size_t> detailSlices;
    int LegendStep() const { return slices.size() <= 3 ? 54 : 34; }
    int LegendTop() const { return 371 - LegendStep() * static_cast<int>(slices.size()) / 2; }
};
struct ReportLayout {
    int players{},skills{},top{},teamSize{},detailSize{},detailTop{};
    int trendY{}, ringX{}, ringY{}, detailX{}, buffRows{};
    int statusHeight{};
    bool compact{}, charts{};
    explicit ReportLayout(const Encounter& e,bool exportAll=false,bool narrow=false) : compact(narrow) {
        players = static_cast<int>(std::min<std::size_t>(e.players.size(),exportAll?16:3));
        skills = static_cast<int>(std::min<std::size_t>(e.details.size(),exportAll?12:4));
        if (e.duration > 0 && (players || skills))
            buffRows = static_cast<int>(std::min<std::size_t>(e.buff_ranges.size(),exportAll ? 16 : 6));
        charts = e.damage && (!e.damage_curve.empty() || skills);
        top = charts ? 504 : 224;
        if (players) teamSize=68+(players==1?176:players*92);
        if (skills) detailSize=68+skills*64;
        if (compact) {
            // Offsets also drive hit testing and motion in the scrolled window.
            trendY=190;
            ringX=-608;
            ringY=trendY+281;
            detailX=-496;
            top=charts ? 504+ringY : 223+trendY;
        } else if (players && skills) {
            teamSize=detailSize=std::max(teamSize,detailSize);
        }
        if (!e.timeline.empty() || !e.builds.empty() || !e.buffs.empty()) statusHeight = 94;
        top += statusHeight;
        detailTop=top+(compact && players ? teamSize+18 : 0);
    }
    int Width() const {return compact ? 786 : 1280;}
    int StatusTop() const { return top - statusHeight; }
    int StatusWidth() const { return (Width() - 80 - 36) / 4; }
    int BuffTop() const {return skills ? detailTop+detailSize+18 : players ? top+teamSize+18 : top;}
    int Height() const {return BuffTop() + (buffRows ? 94 + buffRows * 44 : 0);}
    int BuffLeft() const {return compact ? 306 : 458;}
    int BuffRight() const {return Width()-145;}
};
inline int OverviewHeight(const Encounter& e) { return ReportLayout(e).Height(); }
std::vector<std::uint8_t> OverviewPng(const Encounter&, const HistoryLabel&, const ReportLabels&, const ReportIcons&, const Fight* live=nullptr, ReportComposition* composition=nullptr, bool compact=false);
Error SavePng(const Encounter&, const HistoryLabel&, const ReportLabels&, const std::filesystem::path&,
              const nlohmann::json&, const ReportIcons&, std::span<const Sheet> sections = {});
}
