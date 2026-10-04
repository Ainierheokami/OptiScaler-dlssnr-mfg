// Explicit SPIR-V bindings. Without them DXC puts b0, t0 and u0 all at binding 0, so on Vulkan the
// texture read and the image write went through the constant buffer's descriptor -- a write to a
// wild address that lost the device (Arknights: Endfield, strategy B). They must match
// DlssNr_Guide_Vk: 0 = Params, 1 = gSource, 2 = gTarget.
#ifdef VK_MODE
[[vk::binding(0, 0)]]
cbuffer Params : register(b0, space0)
#else
cbuffer Params : register(b0)
#endif
{
    uint gSourceWidth;
    uint gSourceHeight;
    uint gSourceBaseX;
    uint gSourceBaseY;
    uint gSourceActiveWidth;
    uint gSourceActiveHeight;
    uint gTargetWidth;
    uint gTargetHeight;
    float gMotionScaleX;
    float gMotionScaleY;
    uint gDepthInverted;
    uint gReserved;
};

#ifdef VK_MODE
[[vk::binding(1, 0)]]
#endif
Texture2D<float> gSource : register(t0);
#ifdef VK_MODE
[[vk::binding(2, 0)]]
#endif
RWTexture2D<float> gTarget : register(u0);

int2 ClampSource(int2 p)
{
    const int2 low = int2(gSourceBaseX, gSourceBaseY);
    const int2 high = low + int2(gSourceActiveWidth, gSourceActiveHeight) - 1;
    return clamp(p, low, high);
}

float LoadDepth(int2 p)
{
    return gSource.Load(int3(ClampSource(p), 0));
}

[numthreads(8, 8, 1)]
void CSMain(uint3 dispatchId : SV_DispatchThreadID)
{
    if (dispatchId.x >= gTargetWidth || dispatchId.y >= gTargetHeight ||
        gSourceActiveWidth == 0 || gSourceActiveHeight == 0)
        return;

    // Map pixel centres from the target active rectangle into the source active subrect. The source
    // allocation can be padded and the guide may start at a non-zero base; both are deliberate.
    const float2 targetPixel = float2(dispatchId.xy) + 0.5;
    const float2 sourcePosition = float2(gSourceBaseX, gSourceBaseY) +
                                  targetPixel * float2(gSourceActiveWidth, gSourceActiveHeight) /
                                      float2(gTargetWidth, gTargetHeight) - 0.5;
    const int2 p0 = int2(floor(sourcePosition));
    const int2 p1 = p0 + 1;
    const float2 f = frac(sourcePosition);

    const float4 values = float4(
        LoadDepth(p0), LoadDepth(int2(p1.x, p0.y)),
        LoadDepth(int2(p0.x, p1.y)), LoadDepth(p1));
    float4 weights = float4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y),
                            (1.0 - f.x) * f.y, f.x * f.y);

    // Preserve silhouettes instead of averaging foreground and background depth across an edge.
    // Reversed depth changes which endpoint is nearer, not the numeric value written to the target.
    const float preferred = gDepthInverted != 0
                                ? max(max(values.x, values.y), max(values.z, values.w))
                                : min(min(values.x, values.y), min(values.z, values.w));
    const float tolerance = max(1.0e-4, abs(preferred) * 0.02);
    weights *= exp(-abs(values - preferred) / tolerance);
    const float weightSum = max(dot(weights, 1.0.xxxx), 1.0e-5);
    gTarget[dispatchId.xy] = dot(values, weights) / weightSum;
}

