#pragma once

#include <nlohmann/json.hpp>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace skd_wild {

// One completed first scan starts a game-day survey. Only elapsed, observed
// time survives a restart, never a partial pair or the times of individual events.
class Survey {
public:
    using Row = std::array<int, 4>;

    using FocusRow = std::array<int, 6>;

    bool Tick(std::uint64_t nowMs, bool observing) {
        if (!observing) {
            connected_ = false;
            return false;
        }
        const auto minutes = elapsed_ / minute;
        if (!connected_ || nowMs < lastScan_ || nowMs - lastScan_ > maxGap) {
            start_ = nowMs;
            hits_ = renewed_ = carry_ = 0;
            first_.clear();
            second_.clear();
            next_.clear();
        } else {
            if (elapsed_ == day) return false;
            elapsed_ += nowMs - lastScan_;
            if (elapsed_ > day) elapsed_ = day;
            Advance(nowMs);
        }
        connected_ = true;
        lastScan_ = nowMs;
        const bool first = !started_;
        started_ = true;
        return first || minutes != elapsed_ / minute;
    }

    // Called only for newly committed, deduplicated observations. A marker
    // becoming identified and an already recorded death are not new events.
    void Record(int source, std::uint64_t nowMs, int species = 0) {
        if (!started_ || (source != 7 && source != 9)) return;
        if (source == 7) ++deaths_;
        else {
            if (before_ < 0) before_ = deaths_;
            if (deaths_) ++after_;
        }
        if (!connected_ || nowMs < lastScan_ || nowMs - lastScan_ > maxGap) return;
        // Spawn records come from a completed scan. Death callbacks between
        // scans can straddle the end of the second half. Carry them forward
        // only after the next scan confirms coverage through that boundary.
        if (nowMs - start_ >= pair) {
            if (source == 7) {
                ++carry_;
                if (species > 0) ++next_[species];
            }
            return;
        }
        if (nowMs - start_ < half) {
            if (source == 7) {
                ++hits_;
                if (species > 0) ++first_[species];
            }
        } else if (source == 9) {
            ++renewed_;
            if (species > 0) ++second_[species];
        }
    }

    // Capture confirmations may follow the terminal state notification.
    void UndoDefeat(int species) {
        if (!deaths_) return;
        --deaths_;
        if (before_ > deaths_) before_ = deaths_;
        if (!deaths_) after_ = 0;
        if (!connected_) return;
        const auto undo = [species](auto& sample, int& total) {
            auto it = sample.find(species);
            if (it == sample.end()) return;
            if (!--it->second) sample.erase(it);
            --total;
        };
        if (lastScan_ - start_ < half) undo(first_, hits_);
        else if (carry_) undo(next_, carry_);
    }

    std::optional<Row> Stats() const noexcept {
        if (!started_) return {};
        return Row{static_cast<int>(elapsed_ / minute), deaths_, before_, after_};
    }

    std::vector<Row> Pairs() const {
        std::vector<Row> rows;
        for (const auto& row : buckets_) if (row[1]) rows.push_back(row);
        return rows;
    }

    // One row per species and death band, with no timestamps, coordinates
    // or personal identifiers. A species with no majority can still appear
    // in the second half of a pair in which another species dominated.
    std::vector<FocusRow> Focus() const {
        std::vector<FocusRow> rows;
        for (std::size_t band = 2; band < focus_.size(); ++band)
            for (const auto& [id, x] : focus_[band])
                rows.push_back({id, static_cast<int>(band), x.pairs, x.following, x.same, x.seen});
        return rows;
    }

    nlohmann::json Save() const {
        if (!started_) return nullptr;
        return nlohmann::json::array({elapsed_, deaths_, before_, after_, Pairs(), Focus()});
    }

    bool Load(const nlohmann::json& state) {
        Survey fresh;
        if (!state.is_null()) {
            if (!state.is_array() || (state.size() != 5 && state.size() != 6) || !state[4].is_array() ||
                state[4].size() > buckets_.size()) return false;
            for (int i = 0; i < 4; ++i)
                if (!Integer(state[i], i == 2 ? -1 : 0, i == 0 ? static_cast<int>(day) : INT32_MAX)) return false;
            fresh.elapsed_ = state[0].get<std::uint64_t>();
            fresh.deaths_ = state[1].get<int>();
            fresh.before_ = state[2].get<int>();
            fresh.after_ = state[3].get<int>();
            if (fresh.before_ > fresh.deaths_ ||
                (fresh.after_ && (!fresh.deaths_ || fresh.before_ < 0)) ||
                (fresh.before_ > 0 && !fresh.after_)) return false;
            int total{}, minimum{};
            for (const auto& row : state[4]) {
                if (!row.is_array() || row.size() != 4 || !Integer(row[0], 0, 5) ||
                    !Integer(row[1], 1, 48) || !Integer(row[2], 0, 48) || !Integer(row[3], 0, INT32_MAX))
                    return false;
                auto data = row.get<Row>();
                auto& dest = fresh.buckets_[data[0]];
                if (dest[1] || data[2] > data[1] || data[3] < data[2] || (!data[2] && data[3])) return false;
                dest = data;
                total += data[1];
                minimum += data[1] * floors[data[0]];
            }
            if (total * pair > fresh.elapsed_ || minimum > fresh.deaths_) return false;
            if (state.size() == 6 && !fresh.LoadFocus(state[5])) return false;
            fresh.started_ = true;
        }
        *this = std::move(fresh);
        return true;
    }

private:
    static constexpr std::uint64_t minute = 60'000, half = 15 * minute, pair = 2 * half, day = 24 * 60 * minute;
    // The production map poll runs every two seconds. A gap longer than
    // five polls invalidates both halves instead of crediting offline time.
    static constexpr std::uint64_t maxGap = 10'000;
    static constexpr std::array floors{0, 1, 10, 50, 100, 300};
    std::array<Row, floors.size()> buckets_{};
    struct FocusData { int pairs{}, following{}, same{}, seen{}; };
    std::array<std::map<int, FocusData>, floors.size()> focus_;
    std::map<int, int> first_, second_, next_;
    int deaths_{}, before_{-1}, after_{};
    std::uint64_t elapsed_{}, lastScan_{}, start_{};
    int hits_{}, renewed_{}, carry_{};
    bool started_{}, connected_{};

    static bool Integer(const nlohmann::json& x, int low, int high) {
        if (x.is_number_unsigned()) {
            const auto value = x.get<std::uint64_t>();
            return value <= static_cast<std::uint64_t>(high) && (low <= 0 || value >= static_cast<std::uint64_t>(low));
        }
        return x.is_number_integer() && x >= low && x <= high;
    }

    // 10 and strict majority are analysis cutoffs, not game rules.
    void AddFocus(std::size_t band) {
        if (band < 2) return;
        for (const auto& [id, count] : first_) {
            if (count <= hits_ / 2) continue;
            auto& table = focus_[band];
            auto& target = table[id];
            ++target.pairs;
            for (const auto& [pet, amount] : second_) {
                target.following += amount;
                if (id == pet) target.same += amount;
                table[pet].seen += amount;
            }
            break;
        }
    }

    bool LoadFocus(const nlohmann::json& rows) {
        if (!rows.is_array()) return false;
        for (const auto& x : rows) {
            if (!x.is_array() || x.size() != 6 || !Integer(x[0], 1, INT32_MAX) ||
                !Integer(x[1], 2, 5) || !Integer(x[2], 0, 48)) return false;
            for (int i = 3; i < 6; ++i) if (!Integer(x[i], 0, INT32_MAX)) return false;
            const auto [id, band, count, following, same, seen] = x.get<FocusRow>();
            if ((!count && (following || !seen)) || same > following || same > seen ||
                !focus_[band].try_emplace(id, FocusData{count, following, same, seen}).second) return false;
        }
        for (std::size_t band = 2; band < focus_.size(); ++band) {
            std::int64_t count{}, following{}, seen{};
            for (const auto& [id, x] : focus_[band]) {
                count += x.pairs;
                following += x.following;
                seen += x.seen;
            }
            if (count > buckets_[band][1] || following != seen || following > buckets_[band][3]) return false;
            for (const auto& [id, x] : focus_[band])
                if (x.seen - x.same > following - x.following) return false;
        }
        return true;
    }

    void Advance(std::uint64_t nowMs) {
        if (nowMs - start_ < pair) return;
        std::size_t band{};
        while (band + 1 < floors.size() && hits_ >= floors[band + 1]) ++band;
        auto& row = buckets_[band];
        row[0] = static_cast<int>(band);
        ++row[1];
        if (renewed_) ++row[2];
        row[3] += renewed_;
        AddFocus(band);
        start_ += pair;
        first_.clear();
        first_.swap(next_);
        second_.clear();
        hits_ = carry_;
        carry_ = renewed_ = 0;
    }
};

} // namespace skd_wild
