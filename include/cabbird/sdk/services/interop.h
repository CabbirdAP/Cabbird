/* AUTO-GENERATED from ABCFramework/sdk/templates/services/interop.h.in - DO NOT EDIT DIRECTLY */
#pragma once

#include "cabbird/sdk/base.h"

#define CABBIRD_SIGNATURE_SERVICE_V1_ID "cabbird.interop.signature"
#define CABBIRD_SIGNATURE_SERVICE_V1_VERSION 1u
#define CABBIRD_SIGNATURE_SERVICE_V2_ID CABBIRD_SIGNATURE_SERVICE_V1_ID
#define CABBIRD_SIGNATURE_SERVICE_V2_VERSION 2u
#define CABBIRD_SIGNATURE_SERVICE_V3_ID CABBIRD_SIGNATURE_SERVICE_V1_ID
#define CABBIRD_SIGNATURE_SERVICE_V3_VERSION 3u
#define CABBIRD_SIGNATURE_BATCH_MAX_PATTERNS_V3 128u
#define CABBIRD_SIGNATURE_LAYOUT_MAX_FIELDS_V2 32u
#define CABBIRD_SIGNATURE_LAYOUT_MAX_WITNESSES_V2 32u
#define CABBIRD_HOOK_SERVICE_V1_ID "cabbird.interop.hook"
#define CABBIRD_HOOK_SERVICE_V1_VERSION 1u
#define CABBIRD_PATCH_SERVICE_V1_ID "cabbird.interop.patch"
#define CABBIRD_PATCH_SERVICE_V1_VERSION 1u

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CabbirdHookKindV1 {
    CABBIRD_HOOK_V1_FUNCTION = 1,
    CABBIRD_HOOK_V1_IAT = 2,
    CABBIRD_HOOK_V1_EXPORT = 3,
    CABBIRD_HOOK_V1_VTABLE = 4
} CabbirdHookKindV1;

typedef struct CabbirdHookRequestV1 {
    uint32_t struct_size;
    uint32_t kind;
    uintptr_t target;
    void* detour;
    CabbirdStringViewV1 label;
} CabbirdHookRequestV1;

typedef struct CabbirdSignatureServiceV1 {
    uint32_t struct_size;
    uint32_t service_version;
    void* user;
    CabbirdStatusV1 (CABBIRD_CALL *resolve)(
        void* user,
        CabbirdStringViewV1 module_name,
        CabbirdStringViewV1 section_name,
        CabbirdStringViewV1 pattern,
        uintptr_t* address);
} CabbirdSignatureServiceV1;

typedef enum CabbirdSignatureMemberAccessV2 {
    CABBIRD_SIGNATURE_MEMBER_READ_V2 = 1,
    CABBIRD_SIGNATURE_MEMBER_WRITE_V2 = 2,
    CABBIRD_SIGNATURE_MEMBER_ADDRESS_V2 = 4
} CabbirdSignatureMemberAccessV2;

/* Seeds identify fields in the original instructions; they are never fallback values. */
typedef struct CabbirdSignatureFieldV2 {
    uint32_t struct_size;
    CabbirdStringViewV1 id;
    uint32_t seed_offset;
    uint32_t alignment;
} CabbirdSignatureFieldV2;

typedef struct CabbirdSignatureMemberV2 {
    uint32_t struct_size;
    uint32_t field_index;
    int32_t addend; /* instruction member offset = field offset + addend */
    uint32_t width; /* bytes read/written; address-only uses do not access the field */
    uint32_t access; /* CabbirdSignatureMemberAccessV2 flags */
} CabbirdSignatureMemberV2;

/* Witnesses begin at function entry with the object in RCX (Windows x64). */
typedef struct CabbirdSignatureWitnessV2 {
    uint32_t struct_size;
    CabbirdStringViewV1 id;
    CabbirdStringViewV1 pattern;
    const CabbirdSignatureMemberV2* members;
    uint32_t member_count;
} CabbirdSignatureWitnessV2;

typedef struct CabbirdSignatureLayoutRequestV2 {
    uint32_t struct_size;
    CabbirdStringViewV1 module_name;
    CabbirdStringViewV1 section_name;
    const CabbirdSignatureFieldV2* fields;
    uint32_t field_count;
    const CabbirdSignatureWitnessV2* witnesses;
    uint32_t witness_count;
} CabbirdSignatureLayoutRequestV2;

typedef struct CabbirdSignatureServiceV2 {
    uint32_t struct_size;
    uint32_t service_version;
    void* user;
    CabbirdStatusV1 (CABBIRD_CALL *resolve)(
        void* user, CabbirdStringViewV1 module_name, CabbirdStringViewV1 section_name,
        CabbirdStringViewV1 pattern, uintptr_t* address);
    /* Lifecycle/Worker only. Caller owns the arrays, in declaration order.
       Counts must equal request counts. For a live plugin context, once the request prefix and output
       counts/pointers are valid, failure clears both arrays. Success publishes
       a complete, validated layout: one offset for every declared field and one address per declared
       witness, where a witness the module no longer contains is published as zero and contributes no
       field evidence. An ambiguous witness fails the call with CABBIRD_STATUS_V1_CONFLICT.
       No handle or host object escapes. */
    CabbirdStatusV1 (CABBIRD_CALL *resolve_layout)(
        void* user, const CabbirdSignatureLayoutRequestV2* request,
        uintptr_t* addresses, uint32_t address_count,
        uint32_t* offsets, uint32_t offset_count);
} CabbirdSignatureServiceV2;

typedef struct CabbirdSignatureServiceV3 {
    uint32_t struct_size;
    uint32_t service_version;
    void* user;
    CabbirdStatusV1 (CABBIRD_CALL *resolve)(
        void* user, CabbirdStringViewV1 module_name, CabbirdStringViewV1 section_name,
        CabbirdStringViewV1 pattern, uintptr_t* address);
    CabbirdStatusV1 (CABBIRD_CALL *resolve_layout)(
        void* user, const CabbirdSignatureLayoutRequestV2* request,
        uintptr_t* addresses, uint32_t address_count,
        uint32_t* offsets, uint32_t offset_count);
    /* Lifecycle/Worker only. Each result is independently OK, NOT_FOUND, or
       CONFLICT; addresses are zero unless the corresponding result is OK. */
    CabbirdStatusV1 (CABBIRD_CALL *resolve_batch)(
        void* user, CabbirdStringViewV1 module_name, CabbirdStringViewV1 section_name,
        const CabbirdStringViewV1* patterns, uint32_t count,
        uint32_t* status_codes, uintptr_t* addresses);
} CabbirdSignatureServiceV3;

typedef struct CabbirdHookServiceV1 {
    uint32_t struct_size;
    uint32_t service_version;
    void* user;
    CabbirdStatusV1 (CABBIRD_CALL *create)(
        void* user,
        const CabbirdHookRequestV1* request,
        uintptr_t* original,
        CabbirdGenerationHandleV1* handle);
    CabbirdStatusV1 (CABBIRD_CALL *release)(
        void* user, CabbirdGenerationHandleV1 handle);
    CabbirdStatusV1 (CABBIRD_CALL *begin_callback)(
        void* user,
        CabbirdGenerationHandleV1 hook,
        CabbirdGenerationHandleV1* callback_lease);
    CabbirdStatusV1 (CABBIRD_CALL *end_callback)(
        void* user, CabbirdGenerationHandleV1 callback_lease);
} CabbirdHookServiceV1;

typedef struct CabbirdPatchServiceV1 {
    uint32_t struct_size;
    uint32_t service_version;
    void* user;
    CabbirdStatusV1 (CABBIRD_CALL *apply)(
        void* user,
        uintptr_t address,
        CabbirdByteSpanV1 replacement,
        CabbirdStringViewV1 label,
        CabbirdGenerationHandleV1* handle);
    CabbirdStatusV1 (CABBIRD_CALL *release)(
        void* user, CabbirdGenerationHandleV1 handle);
} CabbirdPatchServiceV1;

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
extern "C" {
#endif
#define CABBIRD_HOOK_SERVICE_V2_ID      CABBIRD_HOOK_SERVICE_V1_ID
#define CABBIRD_HOOK_SERVICE_V2_VERSION 2u

typedef enum CabbirdHookKindV2 {
    CABBIRD_HOOK_V2_FUNCTION      = 1, /* Inline code hook at target (FollowJmp unless NO_FOLLOW_JMP) */
    CABBIRD_HOOK_V2_IAT           = 2, /* PE IAT slot hook: target_module + import_module + symbol_name/ordinal */
    CABBIRD_HOOK_V2_EXPORT        = 3, /* DLL export: module_name + symbol_name -> GetProcAddress -> FollowJmp */
    CABBIRD_HOOK_V2_VTABLE_SLOT   = 4, /* Direct 8-byte function pointer variable / vtable entry slot at target */
    CABBIRD_HOOK_V2_OBJECT_VTABLE = 5, /* Per-object shadow VTable: target=object*, vtable_index, vtable_method_count */
    CABBIRD_HOOK_V2_SIGNATURE     = 6  /* Resolve pattern in module_name/section_name -> FollowJmp (Lifecycle/Worker only, requires interop-signature) */
} CabbirdHookKindV2;

typedef enum CabbirdHookFlagsV2 {
    CABBIRD_HOOK_FLAG_V2_NONE          = 0u,
    CABBIRD_HOOK_FLAG_V2_START_ENABLED = 1u << 0, /* Default is DISABLED (Dalamud-style, eliminates startup race) */
    CABBIRD_HOOK_FLAG_V2_NO_FOLLOW_JMP = 1u << 1  /* Do not resolve JMP/thunk chains for FUNCTION/EXPORT/SIGNATURE */
} CabbirdHookFlagsV2;

/* Higher priority runs OUTERMOST (intercepts call earlier, observes return value later).
 * Equal priority breaks ties in FIFO registration order. */
typedef enum CabbirdHookPriorityV2 {
    CABBIRD_HOOK_PRIORITY_V2_LOWEST  = -1000,
    CABBIRD_HOOK_PRIORITY_V2_LOW     = -100,
    CABBIRD_HOOK_PRIORITY_V2_NORMAL  = 0,
    CABBIRD_HOOK_PRIORITY_V2_HIGH    = 100,
    CABBIRD_HOOK_PRIORITY_V2_HIGHEST = 1000
} CabbirdHookPriorityV2;

typedef struct CabbirdHookSpecV2 {
    uint32_t struct_size;
    uint32_t kind;                 /* CabbirdHookKindV2 */
    uint32_t flags;                /* CabbirdHookFlagsV2 bitmask */
    int32_t  priority;             /* Clamped to [-1000, 1000] for plugins; host reserves outside range */
    uintptr_t target;              /* FUNCTION: code addr; VTABLE_SLOT: void** slot addr; OBJECT_VTABLE: object* */
    void* detour;                  /* Required plugin detour function pointer */
    CabbirdStringViewV1 label;     /* Required safe token identifying this hook */
    CabbirdStringViewV1 module_name;   /* EXPORT/SIGNATURE: target DLL; IAT: host module (empty = main exe) */
    CabbirdStringViewV1 secondary_name;/* IAT: imported DLL name; SIGNATURE: PE section name (e.g. ".text") */
    CabbirdStringViewV1 symbol_or_pattern; /* EXPORT/IAT: symbol name; SIGNATURE: IDA byte pattern */
    uint32_t ordinal_or_index;     /* IAT: hint/ordinal (0 if by name); OBJECT_VTABLE: vtable method index */
    uint32_t vtable_method_count;  /* OBJECT_VTABLE: total virtual methods in vtable (required > ordinal_or_index) */
} CabbirdHookSpecV2;

typedef struct CabbirdHookInfoV2 {
    uint32_t struct_size;
    uint32_t kind;                 /* Resolved CabbirdHookKindV2 */
    uint32_t flags;                /* Output flags (e.g. bit 0 = currently enabled) */
    uint32_t chain_index;          /* 0-based position in target chain at creation time */
    uintptr_t resolved_target;     /* Canonical target address after FollowJmp / symbol / IAT / signature resolution */
    uintptr_t original;            /* Immutable host next_stub callable pointer: invokes next hook in chain or raw original */
    CabbirdGenerationHandleV1 handle;
} CabbirdHookInfoV2;

typedef struct CabbirdHookStateV2 {
    uint32_t struct_size;
    uint32_t enabled;              /* 0 = disabled, 1 = enabled */
    uint32_t chain_index;          /* Current 0-based position among active hooks (UINT32_MAX if disabled) */
    uint32_t chain_length;         /* Total logical hooks currently attached to this target */
    int32_t  priority;
    uint32_t reserved;
    uint64_t in_flight;            /* Approximate live in-flight callback count */
    uintptr_t resolved_target;
} CabbirdHookStateV2;

typedef struct CabbirdHookServiceV2 {
    /* V1 binary-compatible prefix */
    uint32_t struct_size;
    uint32_t service_version;      /* CABBIRD_HOOK_SERVICE_V2_VERSION (2u) */
    void* user;
    CabbirdStatusV1 (CABBIRD_CALL *create)(
        void* user,
        const CabbirdHookRequestV1* request,
        uintptr_t* original,
        CabbirdGenerationHandleV1* handle);
    CabbirdStatusV1 (CABBIRD_CALL *release)(
        void* user, CabbirdGenerationHandleV1 handle);
    CabbirdStatusV1 (CABBIRD_CALL *begin_callback)(
        void* user,
        CabbirdGenerationHandleV1 hook,
        CabbirdGenerationHandleV1* callback_lease);
    CabbirdStatusV1 (CABBIRD_CALL *end_callback)(
        void* user, CabbirdGenerationHandleV1 callback_lease);

    /* V2 additions */
    CabbirdStatusV1 (CABBIRD_CALL *create_v2)(
        void* user,
        const CabbirdHookSpecV2* spec,
        CabbirdHookInfoV2* info);
    CabbirdStatusV1 (CABBIRD_CALL *enable)(
        void* user, CabbirdGenerationHandleV1 handle);
    CabbirdStatusV1 (CABBIRD_CALL *disable)(
        void* user, CabbirdGenerationHandleV1 handle);
    CabbirdStatusV1 (CABBIRD_CALL *state)(
        void* user, CabbirdGenerationHandleV1 handle, CabbirdHookStateV2* out_state);
    /* Read memory with pristine pre-hook bytes overlaid by the host. */
    CabbirdStatusV1 (CABBIRD_CALL *read_original_bytes)(
        void* user, uintptr_t address, CabbirdMutableByteSpanV1 destination);
} CabbirdHookServiceV2;

#ifdef __cplusplus
}
#endif
