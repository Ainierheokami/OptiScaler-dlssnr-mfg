cbuffer Params : register(b0)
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

Texture2D<float2> gSource : register(t0);
RWTexture2D<float2> gTarget : register(u0);

int2 ClampSource(int2 p)
{
    const int2 low = int2(gSourceBaseX, gSourceBaseY);
    const int2 high = low + int2(gSourceActiveWidth, gSourceActiveHeight) - 1;
    return clamp(p, low, high);
}

float2 LoadMotion(int2 p)
{
    return gSource.Load(int3(ClampSource(p), 0));
}

[numthreads(8, 8, 1)]
void CSMain(uint3 dispatchId : SV_DispatchThreadID)
{
    if (dispatchId.x >= gTargetWidth || dispatchId.y >= gTargetHeight ||
        gSourceActiveWidth == 0 || gSourceActiveHeight == 0)
        return;

    const float2 targetPixel = float2(dispatchId.xy) + 0.5;
    const float2 sourcePosition = float2(gSourceBaseX, gSourceBaseY) +
                                  targetPixel * float2(gSourceActiveWidth, gSourceActiveHeight) /
                                      float2(gTargetWidth, gTargetHeight) - 0.5;
    const int2 p0 = int2(floor(sourcePosition));
    const int2 p1 = p0 + 1;
    const float2 f = frac(sourcePosition);

    // Keep the game's vector units intact. The host supplies source/target unit conversion once via
    // DLSSNR.MVecScaleX/Y when it evaluates the model; scaling here as well would double the motion.
    const float2 top = lerp(LoadMotion(p0), LoadMotion(int2(p1.x, p0.y)), f.x);
    const float2 bottom = lerp(LoadMotion(int2(p0.x, p1.y)), LoadMotion(p1), f.x);
    gTarget[dispatchId.xy] = lerp(top, bottom, f.y);
}

