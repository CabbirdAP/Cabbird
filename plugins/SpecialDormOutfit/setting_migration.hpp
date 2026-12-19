#pragma once
#include <string>
namespace special_dorm {
// PR #255 stored Peipei under the dynamically discovered dorm key.
// Keep any explicit choice already saved under the newer key.
template<class Looks> bool MigrateLookKeys(Looks& looks) {
    auto old = looks.find("dorm-101008-10100801");
    if (old == looks.end()) return false;
    looks.try_emplace(std::string("peipei"), old->second);
    looks.erase(old);
    return true;
}
}
