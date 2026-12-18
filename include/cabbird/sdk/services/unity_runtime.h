// AUTO-GENERATED from ABCFramework/sdk/templates/; edit the template instead.
#pragma once
#include "cabbird/sdk/base.h"

#define CABBIRD_UNITY_OVERLAY_SERVICE_V1_ID "cabbird.unity.overlay"
#define CABBIRD_UNITY_OVERLAY_SERVICE_V1_VERSION 1u
#ifdef __cplusplus
extern "C" {
#endif
typedef enum CabbirdUnityOverlayFrameFlagsV1 {
    CABBIRD_UNITY_OVERLAY_FRAME_V1_NONE = 0
} CabbirdUnityOverlayFrameFlagsV1;
typedef struct CabbirdUnityOverlayFrameV1 {
    uint32_t struct_size; uint32_t flags; void* user;
    uint32_t viewport_width; uint32_t viewport_height;
    int (CABBIRD_CALL *project)(
        void* user, const double world[3], float screen[2], double* depth);
    int (CABBIRD_CALL *measure_text)(
        void* user, CabbirdStringViewV1 text, float scale, float* width, float* height);
    int (CABBIRD_CALL *draw_text)(
        void* user, CabbirdStringViewV1 text, float x, float y,
        uint32_t color_rgba, float scale);
    int (CABBIRD_CALL *draw_line)(
        void* user, float start_x, float start_y, float end_x, float end_y,
        uint32_t color_rgba, float thickness);
    int (CABBIRD_CALL *draw_rect)(
        void* user, float x, float y, float width, float height,
        uint32_t color_rgba);
} CabbirdUnityOverlayFrameV1;
// The host calls every subscriber on one thread for the frame, in subscription
// order, from inside Present.  The frame and every function in it are valid only
// until the callback returns; nothing in it may be retained.
//
// This is NOT the UE Game thread, and it is NOT a Unity UGUI canvas hook.  Cabbird's
// overlay presents on the game's swapchain, so the callback runs on whatever thread
// calls Present -- which is why the render-domain rules in plugin.h apply here: no
// allocation, no blocking, no IL2CPP.
typedef void (CABBIRD_CALL *CabbirdUnityOverlayDrawCallbackV1)(
    void* user, const CabbirdUnityOverlayFrameV1* frame);
typedef struct CabbirdUnityOverlayServiceV1 {
    uint32_t struct_size; uint32_t service_version; void* user;
    CabbirdStatusV1 (CABBIRD_CALL *subscribe)(
        void* user, CabbirdUnityOverlayDrawCallbackV1 callback, void* callback_user,
        CabbirdGenerationHandleV1* handle);
    CabbirdStatusV1 (CABBIRD_CALL *unsubscribe)(
        void* user, CabbirdGenerationHandleV1 handle);
} CabbirdUnityOverlayServiceV1;
// A successful unsubscribe prevents future callback admission and normally
// drains an already-entered callback before returning. Self-unsubscribe from
// that callback only closes future admission; callback_user must remain valid
// until the current callback returns.

#ifdef __cplusplus
}
#endif
