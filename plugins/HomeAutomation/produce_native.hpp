#pragma once

// Production planning for every processing building of the home.
// Each production page lists the semi-finished goods (boards, bricks, ingots, leather, cloth) next
// to the goods themselves, so every entry is a recipe a product can be ordered from. Planning a
// target walks its recipe down to the raw materials, subtracts what the bag and the running queues
// already hold and returns the recipes that still have to run, materials first. A product that is
// also a material of another product is therefore made on demand instead of being treated as raw.
// The game work stays in workshop_native.hpp; this header only plans.
#include "workshop_native.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace cabbird::plugins::produce {
inline int Saturate(std::int64_t value) {
    return value > std::numeric_limits<int>::max() ? std::numeric_limits<int>::max()
        : value < 0 ? 0 : static_cast<int>(value);
}
inline int SaturatingAdd(int left, int right) { return Saturate(static_cast<std::int64_t>(left) + right); }
inline int SaturatingMul(int left, int right) { return Saturate(static_cast<std::int64_t>(left) * right); }
using workshop::Material;
using workshop::Product;

// One row of the step table shown for the picked product.
struct Line {
    int depth{}, item{}, need{}, have{};
    bool craftable{};
    std::string name;
};

template<class Predicate>
inline std::map<int, const Product*> Index(const std::vector<Product>& products, Predicate&& keep) {
    std::map<int, const Product*> result;
    for (const auto& product : products)
        if (keep(product)) result.emplace(product.item, &product);
    return result;
}
inline std::map<int, const Product*> Index(const std::vector<Product>& products) {
    return Index(products, [](const Product&) { return true; });
}

// Expands a demand into the recipes that still have to run. stock is consumed while walking, so
// the same unit is never planned for two branches. The caller puts the bag counts plus the units
// already ordered into a queue into stock: what is being made does not have to be ordered again.
class Planner {
public:
    Planner(const std::map<int, const Product*>& products, std::map<int, int> stock,
            std::set<int> excluded = {})
        : products_(products), stock_(std::move(stock)), excluded_(std::move(excluded)) {}

    void Add(int item, int units) { Expand(item, units, 0, true); }

    [[nodiscard]] const std::map<int, int>& Crafts() const noexcept { return crafts_; }
    [[nodiscard]] const std::map<int, int>& Missing() const noexcept { return missing_; }

    // Materials first, so a product is made only after what it needs: depth is the longest chain
    // from the item down to raw materials, and the shortest chains run first.
    [[nodiscard]] std::vector<int> Order() const {
        std::vector<int> result;
        result.reserve(crafts_.size());
        for (const auto& [item, units] : crafts_) result.push_back(item);
        std::stable_sort(result.begin(), result.end(), [&](int a, int b) { return Depth(a) < Depth(b); });
        return result;
    }

private:
    static constexpr int kMaximumDepth = 16;
    void Expand(int item, int units, int depth, bool root) {
        if (units <= 0) return;
        if (depth > kMaximumDepth) {
            missing_[item] = SaturatingAdd(missing_[item], units);
            return;
        }
        if (const auto found = stock_.find(item); found != stock_.end() && found->second > 0) {
            const int used = std::min(found->second, units);
            found->second -= used;
            units -= used;
        }
        if (units <= 0) return;
        if (!root && excluded_.contains(item)) {
            missing_[item] = SaturatingAdd(missing_[item], units);
            return;
        }
        const auto found = products_.find(item);
        if (found == products_.end() || found->second->materials.empty()) {
            missing_[item] = SaturatingAdd(missing_[item], units);
            return;
        }
        const auto& product = *found->second;
        const int count = std::max(1, product.count);
        const int crafts = (units + count - 1) / count;
        stock_[item] = Saturate(static_cast<std::int64_t>(stock_[item]) + crafts * count - units);  // rounding leaves whole products behind
        crafts_[item] = SaturatingAdd(crafts_[item], crafts);
        for (const auto& material : product.materials) {
            if (material.per <= 0) continue;
            Expand(material.item, SaturatingMul(crafts, material.per), depth + 1, false);
        }
    }
    [[nodiscard]] int Depth(int item) const {
        if (excluded_.contains(item)) return 0;
        if (const auto found = depths_.find(item); found != depths_.end()) return found->second;
        if (!visiting_.insert(item).second) return 0;
        int depth{};
        if (const auto found = products_.find(item); found != products_.end())
            for (const auto& material : found->second->materials) {
                if (material.per <= 0) continue;
                depth = std::max(depth, 1 + Depth(material.item));
            }
        visiting_.erase(item);
        depths_[item] = depth;
        return depth;
    }

    const std::map<int, const Product*>& products_;
    std::map<int, int> stock_, crafts_, missing_;
    std::set<int> excluded_;
    mutable std::map<int, int> depths_;
    mutable std::set<int> visiting_;
};

// Optimistic count with no stock sharing between branches; used as the upper bound of the search.
// A shared material is counted once per branch, and the memo keeps a diamond from growing exponential.
inline std::int64_t EstimateInto(const std::map<int, const Product*>& products, int item,
                                 const std::map<int, int>& stock, int cap,
                                 std::map<int, std::int64_t>& memo, std::set<int>& visiting) {
    if (const auto found = memo.find(item); found != memo.end()) return found->second;
    const auto owned = stock.find(item) == stock.end() ? std::int64_t{0} : stock.at(item);
    if (!visiting.insert(item).second) return owned;
    std::int64_t result = owned;
    if (const auto product = products.find(item); product != products.end() && !product->second->materials.empty()) {
        std::int64_t crafts = cap;
        for (const auto& material : product->second->materials) {
            if (material.per <= 0) {
                crafts = 0;
                break;
            }
            crafts = std::min(crafts, EstimateInto(products, material.item, stock, cap, memo, visiting) / material.per);
        }
        result = owned + crafts * std::max(1, product->second->count);
    }
    visiting.erase(item);
    memo[item] = result;
    return result;
}
inline std::int64_t Estimate(const std::map<int, const Product*>& products, int item,
                             const std::map<int, int>& stock, int cap) {
    std::map<int, std::int64_t> memo;
    std::set<int> visiting;
    return EstimateInto(products, item, stock, cap, memo, visiting);
}

inline void Reachable(const std::map<int, const Product*>& products, int item, std::set<int>& out, int depth) {
    if (depth > 16 || !out.insert(item).second) return;
    const auto found = products.find(item);
    if (found == products.end()) return;
    for (const auto& material : found->second->materials)
        Reachable(products, material.item, out, depth + 1);
}

// Units of a product the current stock can make through every step. Each candidate is checked by
// a full plan over the product's own items only, so branches sharing a raw material stay exact.
// excludeItem keeps the target's own bag count out of "possible": that is shown as stock, not craft.
inline int MaxCraft(const std::map<int, const Product*>& products, const Product& product,
                    const std::map<int, int>& stock, int cap, int excludeItem = 0) {
    std::set<int> reachable;
    Reachable(products, product.item, reachable, 0);
    std::map<int, int> local;
    for (const auto item : reachable) {
        if (item == excludeItem) continue;
        const auto found = stock.find(item);
        if (found != stock.end()) local[item] = found->second;
    }
    const auto estimate = std::min<std::int64_t>(cap, Estimate(products, product.item, local, cap));
    int low = 0, high = static_cast<int>(std::max<std::int64_t>(0, estimate));
    while (low < high) {
        const int middle = low + (high - low + 1) / 2;
        Planner planner(products, local);
        planner.Add(product.item, middle);
        if (planner.Missing().empty()) low = middle;
        else high = middle - 1;
    }
    return low;
}

// The step table of one target: each craftable item with what it needs and each raw item with
// what the bag holds. Names come from the loaded catalogue.
inline void Breakdown(const std::map<int, const Product*>& products, const std::map<int, std::string>& names,
                      int item, int units, int depth, const std::map<int, int>& stock,
                      std::vector<Line>& lines, std::size_t limit) {
    if (units <= 0 || lines.size() >= limit) return;
    const auto found = stock.find(item);
    const auto name = names.find(item);
    Line line{depth, item, units, found == stock.end() ? 0 : found->second, false,
              name == names.end() ? std::string{} : name->second};
    const auto product = products.find(item);
    if (product == products.end() || product->second->materials.empty()) {
        lines.push_back(std::move(line));
        return;
    }
    const int crafts = (units + std::max(1, product->second->count) - 1) / std::max(1, product->second->count);
    line.craftable = true;
    lines.push_back(std::move(line));
    for (const auto& material : product->second->materials) {
        if (material.per <= 0) continue;
        Breakdown(products, names, material.item, SaturatingMul(crafts, material.per), depth + 1, stock, lines, limit);
    }
}
} // namespace cabbird::plugins::produce
