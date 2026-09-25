cbuffer FxCB : register(b0)
{
    float2 Resolution;
    float Intensity;
    float Brightness;

    float Exposure;
    float Contrast;
    float Saturation;
    float HueShift;

    float Temperature;
    float Tint;
    float Shadows;
    float Midtones;

    float Highlights;
    float Whites;
    float Blacks;
    float Vignette;

    float Sharpen;
    float FilmGrain;
    float ChromaticAberration;
    float Vibrance;
    float Clarity;
    float Texture;
    float Dehaze;
    float Blur;
    float Bloom;
    float Denoise;
    float FrameSeed;
    float TemporalSmoothing;
    float HistoryValid;

    float2 InvResolution;
    float2 Padding;
};

Texture2D<float4> InTexture : register(t0);
Texture2D<float4> HistoryTexture : register(t1);
RWTexture2D<float4> OutTexture : register(u0);

float3 LoadRgb(int2 pixel, int2 maxPixel)
{
    return InTexture.Load(int3(clamp(pixel, int2(0, 0), maxPixel), 0)).rgb;
}

float Hash12(float2 value)
{
    value = frac(value * float2(123.34, 456.21));
    value += dot(value, value + 45.32);
    return frac(value.x * value.y);
}

float3 HueRotate(float3 color, float degrees)
{
    const float3 luma = float3(0.2126, 0.7152, 0.0722);
    float angle = radians(degrees);
    float s = sin(angle);
    float c = cos(angle);
    float3x3 matrix = float3x3(
        luma.x + c * (1.0 - luma.x) + s * (-luma.x),
        luma.y + c * (-luma.y) + s * (-luma.y),
        luma.z + c * (-luma.z) + s * (1.0 - luma.z),

        luma.x + c * (-luma.x) + s * 0.143,
        luma.y + c * (1.0 - luma.y) + s * 0.140,
        luma.z + c * (-luma.z) + s * (-0.283),

        luma.x + c * (-luma.x) + s * (-(1.0 - luma.x)),
        luma.y + c * (-luma.y) + s * luma.y,
        luma.z + c * (1.0 - luma.z) + s * luma.z);
    return mul(matrix, color);
}

[numthreads(8, 8, 1)]
void CSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint2 pixel = dispatchThreadId.xy;
    uint2 size = uint2(Resolution);
    if (pixel.x >= size.x || pixel.y >= size.y)
        return;

    int2 current = int2(pixel);
    int2 maxPixel = int2(size) - int2(1, 1);
    float4 original = float4(LoadRgb(current, maxPixel), InTexture.Load(int3(current, 0)).a);
    float3 color = original.rgb;

    if (ChromaticAberration > 0.0001)
    {
        float2 centered = (float2(pixel) + 0.5) * InvResolution - 0.5;
        float2 direction = centered * 8.0 * ChromaticAberration;
        int2 offset = int2(round(direction));
        float red = LoadRgb(current + offset, maxPixel).r;
        float blue = LoadRgb(current - offset, maxPixel).b;
        color = float3(red, color.g, blue);
    }

    float luminance = dot(color, float3(0.2126, 0.7152, 0.0722));
    float shadowMask = 1.0 - smoothstep(0.0, 0.55, luminance);
    float highlightMask = smoothstep(0.45, 1.0, luminance);
    float midtoneMask = saturate(1.0 - abs(luminance - 0.5) * 2.0);

    color *= exp2(Exposure);
    color += Brightness;
    color = (color - 0.5) * (1.0 + Contrast) + 0.5;

    color += Blacks * 0.25 * shadowMask;
    color += Whites * 0.25 * highlightMask;
    color += Shadows * 0.25 * shadowMask;
    color += Midtones * 0.20 * midtoneMask;
    color += Highlights * 0.25 * highlightMask;

    float adjustedLuma = dot(color, float3(0.2126, 0.7152, 0.0722));
    color = lerp(adjustedLuma.xxx, color, 1.0 + Saturation);
    color.r += Temperature * 0.15;
    color.b -= Temperature * 0.15;
    color.r += Tint * 0.08;
    color.b += Tint * 0.08;
    color.g -= Tint * 0.16;
    color = HueRotate(color, HueShift);

    if (abs(Dehaze) > 0.0001)
    {
        // A lightweight display-space dehaze approximation. It deliberately stays bounded so
        // HDR/scRGB values do not explode when a profile is edited aggressively.
        float haze = Dehaze * 0.08;
        color = (color - haze) / max(0.5, 1.0 - haze);
        float dehazeLuma = dot(color, float3(0.2126, 0.7152, 0.0722));
        color += (color - dehazeLuma.xxx) * (Dehaze * 0.06);
    }

    if (abs(Vibrance) > 0.0001)
    {
        float3 vibranceLuma = dot(color, float3(0.2126, 0.7152, 0.0722)).xxx;
        float channelRange = max(color.r, max(color.g, color.b)) - min(color.r, min(color.g, color.b));
        float vibranceStrength = 1.0 + Vibrance * (1.0 - saturate(channelRange * 2.0));
        color = lerp(vibranceLuma, color, vibranceStrength);
    }

    bool needsLocalSamples = Sharpen > 0.0001 || Clarity > 0.0001 || abs(Texture) > 0.0001 ||
                             Blur > 0.0001 || Bloom > 0.0001 || Denoise > 0.0001;
    if (needsLocalSamples)
    {
        float3 north = LoadRgb(current + int2(0, -1), maxPixel);
        float3 south = LoadRgb(current + int2(0, 1), maxPixel);
        float3 west = LoadRgb(current + int2(-1, 0), maxPixel);
        float3 east = LoadRgb(current + int2(1, 0), maxPixel);
        float3 average = (north + south + west + east) * 0.25;

        if (Sharpen > 0.0001)
            color += (color - average) * (Sharpen * 0.75);

        if (Clarity > 0.0001)
            color += (color - average) * (Clarity * 0.45);

        if (abs(Texture) > 0.0001)
        {
            float3 northWest = LoadRgb(current + int2(-1, -1), maxPixel);
            float3 northEast = LoadRgb(current + int2(1, -1), maxPixel);
            float3 southWest = LoadRgb(current + int2(-1, 1), maxPixel);
            float3 southEast = LoadRgb(current + int2(1, 1), maxPixel);
            float3 fineDetail = color - (northWest + northEast + southWest + southEast) * 0.25;
            color += fineDetail * (Texture * 0.35);
        }

        if (Blur > 0.0001)
            color = lerp(color, average, Blur * 0.5);

        if (Denoise > 0.0001)
        {
            float detail = saturate(length(color - average) * 4.0);
            float denoiseStrength = Denoise * (0.15 + (1.0 - detail) * 0.35);
            color = lerp(color, average, denoiseStrength);
        }

        if (Bloom > 0.0001)
        {
            float3 bright = max((north + south + west + east) * 0.25 - 0.75, 0.0);
            color += bright * (Bloom * 0.35);
        }
    }

    if (abs(Vignette) > 0.0001)
    {
        float2 centered = (float2(pixel) + 0.5) * InvResolution - 0.5;
        float distanceFromCenter = length(centered) * 1.41421356;
        float edge = smoothstep(0.25, 1.0, distanceFromCenter);
        color *= 1.0 - Vignette * edge;
    }

    if (FilmGrain > 0.0001)
    {
        float noise = Hash12(float2(pixel) + FrameSeed * 17.0) - 0.5;
        color += noise * FilmGrain * 0.08;
    }

    float effectStrength = saturate(Intensity);
    float3 filtered = lerp(original.rgb, color, effectStrength);

    if (HistoryValid > 0.5 && TemporalSmoothing > 0.0001)
    {
        float3 history = HistoryTexture.Load(int3(current, 0)).rgb;
        filtered = lerp(filtered, history, saturate(TemporalSmoothing));
    }

    OutTexture[pixel] = float4(filtered, original.a);
}
