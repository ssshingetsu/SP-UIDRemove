#pragma once

// Root constant layout injected at b13, space50 (16 DWORDs = 64 bytes).
// Shared between C++ (src/addon.cpp) and HLSL (shaders/slate_vs_*.hlsl).
// Every Slate root signature in Silver Palace uses 6..12 DWORDs out of 64,
// leaving 52+ DWORDs of headroom.

#ifdef __cplusplus
#include <cstdint>
namespace nouid {
    static constexpr uint32_t kRegisterIndex = 13;
    static constexpr uint32_t kRegisterSpace = 50;
    static constexpr uint32_t kConstantCount = 16;

    static constexpr uint32_t kFlagEnabled     = 1u << 0;
    static constexpr uint32_t kFlagHideUID     = 1u << 1;
    static constexpr uint32_t kFlagHidePrompts = 1u << 2;
    static constexpr uint32_t kFlagIsFont      = 1u << 3;
    static constexpr uint32_t kFlagDebug       = 1u << 4;

    struct PushData {
        float vp_width;          // 0: active viewport width in pixels
        float vp_height;         // 1: active viewport height in pixels
        float inv_ref_scale;     // 2: 1080.0f / vp_height (converts screen px -> 1080p ref px)
        uint32_t flags;          // 3: kFlag* bitmask

        // Zones in 1080p-reference pixels (aspect-ratio independent: 16:10, 16:9, 21:9)
        float uid_width;         // 4: bottom-left UID/ping max distance from left edge
        float uid_height;        // 5: bottom-left UID/ping max distance from bottom edge
        float prompt_width;      // 6: bottom-right prompts max distance from right edge
        float prompt_height;     // 7: bottom-right prompts max distance from bottom edge

        // Per-zone max size for non-font Slate elements (in 1080p-ref px):
        // - UID zone only needs tiny ping signal bars hidden (never the character portrait ring).
        // - Prompt zone only needs small keycap/button icons hidden (never wide menu buttons/panels).
        float uid_max_elem_w;    // 8
        float uid_max_elem_h;    // 9
        float prompt_max_elem_w; // 10
        float prompt_max_elem_h; // 11

        float pad0;              // 12
        float pad1;              // 13
        float pad2;              // 14
        float pad3;              // 15
    };
    static_assert(sizeof(PushData) == kConstantCount * sizeof(uint32_t), "PushData must be 16 DWORDs");
}
#else
cbuffer NoUIDParams : register(b13, space50)
{
    float NoUID_VpWidth;
    float NoUID_VpHeight;
    float NoUID_InvRefScale;
    uint  NoUID_Flags;

    float NoUID_UidWidth;
    float NoUID_UidHeight;
    float NoUID_PromptWidth;
    float NoUID_PromptHeight;

    float NoUID_UidMaxElemW;
    float NoUID_UidMaxElemH;
    float NoUID_PromptMaxElemW;
    float NoUID_PromptMaxElemH;

    float NoUID_Pad0;
    float NoUID_Pad1;
    float NoUID_Pad2;
    float NoUID_Pad3;
};

static const uint NOUID_FLAG_ENABLED      = 1u << 0;
static const uint NOUID_FLAG_HIDE_UID     = 1u << 1;
static const uint NOUID_FLAG_HIDE_PROMPTS = 1u << 2;
static const uint NOUID_FLAG_IS_FONT      = 1u << 3;
static const uint NOUID_FLAG_DEBUG        = 1u << 4;
#endif
