// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <cstddef>
#include <string>

namespace skd_backup {
struct Plan {
    std::string id, hash;
    std::size_t total{}, missing{};
    bool operator==(const Plan&) const = default;
};
enum class Status { None, Applied, Failed };
Plan Save(const std::string&);
Plan Preview(const std::string&);
void Schedule(const std::string&, const Plan&);
Status Apply(const std::string&) noexcept;
} // namespace skd_backup
