#include "shared.h"

cbuffer SlateGlobals : register(b0)
{
    float4 ViewProjectionRow0;
    float4 ViewProjectionRow1;
    float4 ViewProjectionRow2;
    float4 ViewProjectionRow3;
};

struct SlateVSInput
{
    float4 TexCoords         : ATTRIBUTE0;
    float2 MaterialTexCoords : ATTRIBUTE1;
    float2 Position          : ATTRIBUTE2;
    float4 Color             : ATTRIBUTE3;
    float4 SecondaryColor    : ATTRIBUTE4;
    uint2  PixelSize         : ATTRIBUTE5;
};

float3 SlateSRGBToLinear(float3 c)
{
    c = max(6.103515625e-5f, c);
    return select(c > 0.04045f,
        pow(c * (1.0f / 1.055f) + (0.055f / 1.055f), 2.4f),
        c * (1.0f / 12.92f));
}

// Evaluates whether this vertex belongs to a HUD element that should be hidden.
// Returns:
//   0 = keep normally
//   1 = hide (matched font glyph or small UI element in an active zone)
//   2 = debug-only: non-font element in zone with PixelSize == 0 (kept for safety)
//   3 = debug-only: non-font element in zone with large PixelSize (background/menu button/character ring, kept)
uint EvaluateNoUID(float4 clipPos, uint2 pixelSize)
{
    if ((NoUID_Flags & NOUID_FLAG_ENABLED) == 0u)
        return 0u;
    if (NoUID_VpWidth <= 1.0f || NoUID_VpHeight <= 1.0f)
        return 0u;

    float invW = (abs(clipPos.w) > 1e-6f) ? (1.0f / clipPos.w) : 1.0f;
    float2 ndc = clipPos.xy * invW;
    float2 screenPx = float2(
        (ndc.x * 0.5f + 0.5f) * NoUID_VpWidth,
        (0.5f - ndc.y * 0.5f) * NoUID_VpHeight
    );

    // Convert screen-pixel corner distances into 1080p-reference units (aspect-ratio independent: 16:10, 16:9, 21:9).
    float refFromLeft   = screenPx.x * NoUID_InvRefScale;
    float refFromRight  = (NoUID_VpWidth - screenPx.x) * NoUID_InvRefScale;
    float refFromBottom = (NoUID_VpHeight - screenPx.y) * NoUID_InvRefScale;

    bool inUidZone =
        ((NoUID_Flags & NOUID_FLAG_HIDE_UID) != 0u) &&
        (refFromLeft >= -8.0f) && (refFromLeft <= NoUID_UidWidth) &&
        (refFromBottom >= -8.0f) && (refFromBottom <= NoUID_UidHeight);

    bool inPromptZone =
        ((NoUID_Flags & NOUID_FLAG_HIDE_PROMPTS) != 0u) &&
        (refFromRight >= -8.0f) && (refFromRight <= NoUID_PromptWidth) &&
        (refFromBottom >= -8.0f) && (refFromBottom <= NoUID_PromptHeight);

    if (!inUidZone && !inPromptZone)
        return 0u;

    // Text/font pipelines only ever draw glyph quads, never menu backgrounds or portraits.
    if ((NoUID_Flags & NOUID_FLAG_IS_FONT) != 0u)
        return 1u;

    // Non-font pipelines (boxes, icons, rounded pills, custom UMG materials):
    // Require a valid, small PixelSize matching the specific zone's icon budget.
    float elemRefW = (float)pixelSize.x * NoUID_InvRefScale;
    float elemRefH = (float)pixelSize.y * NoUID_InvRefScale;

    if (elemRefW <= 0.5f || elemRefH <= 0.5f)
        return 2u;

    if (inUidZone && elemRefW <= NoUID_UidMaxElemW && elemRefH <= NoUID_UidMaxElemH)
        return 1u;

    if (inPromptZone && elemRefW <= NoUID_PromptMaxElemW && elemRefH <= NoUID_PromptMaxElemH)
        return 1u;

    return 3u;
}

void ApplyNoUIDAction(uint action, inout float4 clipPos, inout float4 color)
{
    if ((NoUID_Flags & NOUID_FLAG_DEBUG) != 0u)
    {
        if (action == 1u)
            color = float4(1.0f, 0.0f, 1.0f, 1.0f); // Magenta: hidden element
        else if (action == 2u)
            color = float4(0.0f, 1.0f, 1.0f, 1.0f); // Cyan: PixelSize==0 in zone (kept)
        else if (action == 3u)
            color = float4(1.0f, 1.0f, 0.0f, 1.0f); // Yellow: larger element in zone (kept)
        return;
    }

    if (action == 1u)
    {
        // Quiet NaN in SV_Position instructs D3D12 rasterizer to discard the triangle cleanly
        // without stretching edges across the viewport.
        float qnan = asfloat(0x7FC00000u);
        clipPos = float4(qnan, qnan, qnan, 1.0f);
    }
}
