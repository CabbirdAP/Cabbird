#include <cabbird/sdk/cabbird_sdk.h>

#include <cstddef>

#define CHECK_ABI_STRUCT(type, size, alignment)                                      \
    static_assert(sizeof(type) == size, #type " size changed");                       \
    static_assert(alignof(type) == alignment, #type " alignment changed");
#define CHECK_ABI_FIELD(type, member, offset, size)                                  \
    static_assert(offsetof(type, member) == offset, #type "::" #member " moved");      \
    static_assert(sizeof(type::member) == size, #type "::" #member " size changed");

#include "cabbird_sdk_abi_checks.inc"

static_assert(offsetof(CabbirdHookServiceV2, struct_size) == offsetof(CabbirdHookServiceV1, struct_size));
static_assert(offsetof(CabbirdHookServiceV2, service_version) == offsetof(CabbirdHookServiceV1, service_version));
static_assert(offsetof(CabbirdHookServiceV2, user) == offsetof(CabbirdHookServiceV1, user));
static_assert(offsetof(CabbirdHookServiceV2, create) == offsetof(CabbirdHookServiceV1, create));
static_assert(offsetof(CabbirdHookServiceV2, release) == offsetof(CabbirdHookServiceV1, release));
static_assert(offsetof(CabbirdHookServiceV2, begin_callback) == offsetof(CabbirdHookServiceV1, begin_callback));
static_assert(offsetof(CabbirdHookServiceV2, end_callback) == offsetof(CabbirdHookServiceV1, end_callback));

static_assert(offsetof(CabbirdUnityMethodHookServiceV2, struct_size) == offsetof(CabbirdUnityMethodHookServiceV1, struct_size));
static_assert(offsetof(CabbirdUnityMethodHookServiceV2, service_version) == offsetof(CabbirdUnityMethodHookServiceV1, service_version));
static_assert(offsetof(CabbirdUnityMethodHookServiceV2, user) == offsetof(CabbirdUnityMethodHookServiceV1, user));
static_assert(offsetof(CabbirdUnityMethodHookServiceV2, create) == offsetof(CabbirdUnityMethodHookServiceV1, create));
static_assert(offsetof(CabbirdUnityMethodHookServiceV2, refresh) == offsetof(CabbirdUnityMethodHookServiceV1, refresh));
static_assert(offsetof(CabbirdUnityMethodHookServiceV2, release) == offsetof(CabbirdUnityMethodHookServiceV1, release));
static_assert(offsetof(CabbirdUnityMethodHookServiceV2, begin_callback) == offsetof(CabbirdUnityMethodHookServiceV1, begin_callback));
static_assert(offsetof(CabbirdUnityMethodHookServiceV2, end_callback) == offsetof(CabbirdUnityMethodHookServiceV1, end_callback));
static_assert(offsetof(CabbirdUnityMethodHookServiceV2, with_runtime) == offsetof(CabbirdUnityMethodHookServiceV1, with_runtime));

int main() {}
