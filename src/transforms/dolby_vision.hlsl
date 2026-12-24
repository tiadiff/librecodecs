// Turns the pictures of Dolby Vision profile 5 into HDR10. The steps are those of dolby_vision_cpu.cpp, which does the
// same without a GPU.

static const float kM1 = 2610.0 / 16384;
static const float kM2 = 2523.0 / 4096 * 128;
static const float kC1 = 3424.0 / 4096;
static const float kC2 = 2413.0 / 4096 * 32;
static const float kC3 = 2392.0 / 4096 * 32;
static const float3 kLuma = {0.2627, 0.6780, 0.0593};

// Values of 10 bits are at the top of 16 bits, which the GPU divides by 65535. Here, they are divided by 1024.
static const float kFromTexture = 65535.0 / 65536;
static const float kToTexture = 64.0 / 65535;

struct Piece
{
    float4 first;      // the factors of x, y and z, and the constant
    float4 firstMixed; // those of xy, xz, yz and xyz
    float4 second;     // the same for the squares, without a constant
    float4 secondMixed;
    float4 third;
    float4 thirdMixed;
};

// DolbyVisionShader::Constants
cbuffer Instructions : register(b0)
{
    Piece g_pieces[3 * 8];
    float4 g_begins[3 * 2]; // of the pieces after the first one
    float4 g_lowest;
    float4 g_highest;
    float4 g_isMixed;    // 1 for a component whose pieces depend on the others as well
    float4 g_toCones[3]; // the last number of each row is the offset of a component
    float4 g_toRgb[3];
    float2 g_lumaTexel; // the size of one, when the picture has the size 1
    float2 g_chromaTexel;
    float2 g_siting; // how far a sample of chroma is from the first pixel it belongs to
};

Texture2D<float> g_luma : register(t0);
Texture2D<float2> g_chroma : register(t1); // for ReshapeChroma() as it is in the picture, then what comes from there
SamplerState g_linear : register(s0);

// One triangle that covers everything.
float4 Corner(uint index : SV_VertexID) : SV_Position
{
    return float4(index == 1 ? 3 : -1, index == 2 ? -3 : 1, 0, 1);
}

float Reshape(uint component, float3 values)
{
    const float value = values[component];
    const float4 passed = step(g_begins[2 * component], value) + step(g_begins[2 * component + 1], value);
    const uint number = 8 * component + (uint)(dot(passed, 1) + 0.5);
    float result = g_pieces[number].first.w;
    [branch] if (g_isMixed[component] == 0)
    {
        result += (g_pieces[number].first[component] + g_pieces[number].second[component] * value) * value;
    }
    else
    {
        const Piece piece = g_pieces[number];
        const float4 mixed = float4(values.xxy * values.yzz, values.x * values.y * values.z);
        const float3 squares = values * values;
        const float4 mixedSquares = mixed * mixed;
        result += dot(piece.first.xyz, values) + dot(piece.firstMixed, mixed);
        result += dot(piece.second.xyz, squares) + dot(piece.secondMixed, mixedSquares);
        result += dot(piece.third.xyz, squares * values) + dot(piece.thirdMixed, mixedSquares * mixed);
    }
    return saturate(result);
}

float3 LightOf(float3 signal)
{
    const float3 power = pow(saturate(signal), 1 / kM2);
    return pow(max(power - kC1, 0) / (kC2 - kC3 * power), 1 / kM1);
}

float3 SignalOf(float3 light)
{
    const float3 power = pow(saturate(light), kM1);
    return pow((kC1 + kC2 * power) / (1 + kC3 * power), kM2);
}

float3 ToRgb(float3 values)
{
    const float3 centred = values - float3(g_toCones[0].w, g_toCones[1].w, g_toCones[2].w);
    const float3 cones =
        LightOf(float3(dot(g_toCones[0].xyz, centred), dot(g_toCones[1].xyz, centred), dot(g_toCones[2].xyz, centred)));
    return SignalOf(float3(dot(g_toRgb[0].xyz, cones), dot(g_toRgb[1].xyz, cones), dot(g_toRgb[2].xyz, cones)));
}

// The luma where a sample of chroma is, from the pixels around it.
float LumaBesideChroma(float2 position)
{
    const float2 first = 2 * position - 1 + g_siting;
    float sum = 0;
    [unroll] for (uint i = 0; i < 4; ++i)
    {
        sum += g_luma.SampleLevel(g_linear, (first + uint2(i & 1, i >> 1)) * g_lumaTexel, 0);
    }
    return clamp(sum / 4 * kFromTexture, g_lowest.x, g_highest.x);
}

// The first pass: new values for the colours, at the size of chroma.
float2 ReshapeChroma(float4 position : SV_Position) : SV_Target
{
    const float2 chroma = g_chroma.Load(int3(position.xy, 0)) * kFromTexture;
    const float3 values = float3(LumaBesideChroma(position.xy), clamp(chroma, g_lowest.yz, g_highest.yz));
    return float2(Reshape(1, values), Reshape(2, values));
}

// The second one: luma.
float ConvertLuma(float4 position : SV_Position) : SV_Target
{
    const float value = clamp(g_luma.Load(int3(position.xy, 0)) * kFromTexture, g_lowest.x, g_highest.x);
    const float2 chroma = g_chroma.SampleLevel(g_linear, (position.xy / 2 + 0.25 - g_siting / 2) * g_chromaTexel, 0);
    const float3 rgb = ToRgb(float3(Reshape(0, float3(value, 0, 0)), chroma));
    return round(64 + 876 * dot(kLuma, rgb)) * kToTexture;
}

// The third one: chroma.
float2 ConvertChroma(float4 position : SV_Position) : SV_Target
{
    const float luma = Reshape(0, float3(LumaBesideChroma(position.xy), 0, 0));
    const float3 rgb = ToRgb(float3(luma, g_chroma.Load(int3(position.xy, 0))));
    const float2 differences = rgb.br - dot(kLuma, rgb);
    return round(512 + 896 * differences / (2 * (1 - kLuma.br))) * kToTexture;
}
