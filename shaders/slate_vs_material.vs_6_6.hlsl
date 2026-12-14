#include "slate_vs_common.hlsli"

// Matches Silver Palace Slate VS 0xE08C4928 (8 outputs, Material + PixelSize).
struct VSOutput
{
    float4 Position          : SV_Position;
    float4 Color             : COLOR0;
    float4 SecondaryColor    : COLOR1;
    float4 OriginalPosition  : ORIGINAL_POSITION0;
    float2 MaterialTexCoords : TEXCOORD0;
    float4 TexCoords         : TEXCOORD1;
    float4 PixelSizeOut      : TEXCOORD2;
    float4 ExtraUV           : TEXCOORD3;
};

VSOutput Main(SlateVSInput In)
{
    VSOutput Out;
    Out.Position = In.Position.x * ViewProjectionRow0
                 + In.Position.y * ViewProjectionRow1
                 + ViewProjectionRow3;
    Out.Color = float4(SlateSRGBToLinear(In.Color.rgb), In.Color.a);
    Out.SecondaryColor = float4(SlateSRGBToLinear(In.SecondaryColor.rgb), In.SecondaryColor.a);
    Out.OriginalPosition = float4(In.Position.xy, 0.0f, 1.0f);
    Out.MaterialTexCoords = In.MaterialTexCoords;
    Out.TexCoords = In.TexCoords;
    Out.PixelSizeOut = float4(0.0f, 0.0f, (float)In.PixelSize.x, (float)In.PixelSize.y);
    Out.ExtraUV = float4(In.MaterialTexCoords.xy, 0.0f, 0.0f);

    uint action = EvaluateNoUID(Out.Position, In.PixelSize);
    ApplyNoUIDAction(action, Out.Position, Out.Color);
    return Out;
}
