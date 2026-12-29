/* AUTO-GENERATED from ABCFramework/sdk/templates/plugin.h.in - DO NOT EDIT DIRECTLY */
#pragma once
#include "cabbird/sdk/base.h"
#include "cabbird/sdk/services/ui.h"
#include "cabbird/sdk/version.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct CabbirdHostApiV1 {
    uint32_t struct_size; uint16_t api_major; uint16_t api_minor; void* host_context;
    CabbirdAllocatorV1 allocator;
    CabbirdStatusV1 (CABBIRD_CALL *query_service)(void* host_context, CabbirdStringViewV1 service_id, uint32_t minimum_version, const void** service);
} CabbirdHostApiV1;
typedef void (CABBIRD_CALL *CabbirdPluginRenderCallbackV1)(
    void* plugin_context, const CabbirdUiServiceV1* ui);
typedef struct CabbirdPluginDescriptorV1 {
    uint32_t struct_size; uint16_t api_major; uint16_t api_minor;
    CabbirdStringViewV1 id; CabbirdStringViewV1 name; CabbirdStringViewV1 author; CabbirdStringViewV1 version;
    CabbirdStatusV1 (CABBIRD_CALL *on_load)(const CabbirdHostApiV1* host, void** plugin_context);
    CabbirdStatusV1 (CABBIRD_CALL *on_start)(void* plugin_context);
    CabbirdStatusV1 (CABBIRD_CALL *on_stop)(void* plugin_context, uint32_t deadline_milliseconds);
    void (CABBIRD_CALL *on_unload)(void* plugin_context);
    void (CABBIRD_CALL *on_update)(void* plugin_context, double delta_seconds);
    CabbirdPluginRenderCallbackV1 on_draw;
#if 0
    // Persistent game-window overlay. Runs every render frame while started,
    // including while the plugin catalog window is closed. Do not create UI
    // windows here; use draw_screen_primitives or other draw-only operations.
    CabbirdPluginRenderCallbackV1 on_overlay;
#endif
} CabbirdPluginDescriptorV1;
typedef CabbirdStatusV1 (CABBIRD_CALL *CabbirdPluginEntryV1Fn)(CabbirdPluginDescriptorV1* descriptor);
#ifdef __cplusplus
}
#endif
