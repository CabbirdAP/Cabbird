#include <cabbird/sdk/cabbird_sdk.h>

#include <cstddef>

#define CHECK_ABI_STRUCT(type, size, alignment)                                      \
    static_assert(sizeof(type) == size, #type " size changed");                       \
    static_assert(alignof(type) == alignment, #type " alignment changed");
#define CHECK_ABI_FIELD(type, member, offset, size)                                  \
    static_assert(offsetof(type, member) == offset, #type "::" #member " moved");      \
    static_assert(sizeof(type::member) == size, #type "::" #member " size changed");

#include "cabbird_sdk_abi_checks.inc"

int main() {}
