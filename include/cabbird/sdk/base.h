/* AUTO-GENERATED from ABCFramework/sdk/templates/base.h.in - DO NOT EDIT DIRECTLY */
#pragma once

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#define CABBIRD_CALL __cdecl
#if defined(__cplusplus)
#define CABBIRD_SDK_EXPORT extern "C" __declspec(dllexport)
#else
#define CABBIRD_SDK_EXPORT __declspec(dllexport)
#endif
#else
#define CABBIRD_CALL
#define CABBIRD_SDK_EXPORT
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CabbirdStringViewV1 { const char* data; size_t size; } CabbirdStringViewV1;
typedef struct CabbirdByteSpanV1 { const uint8_t* data; size_t size; } CabbirdByteSpanV1;
typedef struct CabbirdMutableByteSpanV1 { uint8_t* data; size_t size; } CabbirdMutableByteSpanV1;

typedef enum CabbirdStatusCodeV1 {
    CABBIRD_STATUS_V1_OK = 0,
    CABBIRD_STATUS_V1_INVALID_ARGUMENT = 1,
    CABBIRD_STATUS_V1_UNAVAILABLE = 2,
    CABBIRD_STATUS_V1_NOT_FOUND = 3,
    CABBIRD_STATUS_V1_BUFFER_TOO_SMALL = 4,
    CABBIRD_STATUS_V1_FAILED = 5,
    CABBIRD_STATUS_V1_TIMEOUT = 6,
    CABBIRD_STATUS_V1_PERMISSION_DENIED = 7,
    CABBIRD_STATUS_V1_CONFLICT = 8,
    CABBIRD_STATUS_V1_CANCELLED = 9
} CabbirdStatusCodeV1;

typedef struct CabbirdStatusV1 {
    uint32_t code;
    uint32_t reserved;
    CabbirdStringViewV1 message;
} CabbirdStatusV1;

typedef struct CabbirdAllocatorV1 {
    uint32_t struct_size;
    uint32_t reserved;
    void* user;
    void* (CABBIRD_CALL *allocate)(void* user, size_t size, size_t alignment);
    void* (CABBIRD_CALL *reallocate)(void* user, void* memory, size_t size, size_t alignment);
    void (CABBIRD_CALL *release)(void* user, void* memory, size_t alignment);
} CabbirdAllocatorV1;

typedef struct CabbirdGenerationHandleV1 { uint64_t id; uint64_t generation; } CabbirdGenerationHandleV1;
typedef enum CabbirdFeatureStateV1 {
    CABBIRD_FEATURE_V1_UNAVAILABLE = 0,
    CABBIRD_FEATURE_V1_AVAILABLE = 1
} CabbirdFeatureStateV1;

#ifdef __cplusplus
}
#endif
