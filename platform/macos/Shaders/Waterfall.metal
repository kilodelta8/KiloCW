//---------------------------------------------
// @file: platform/macos/Shaders/Waterfall.metal
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Metal shaders for the 200-1200 Hz scrolling CW spectrogram waterfall and tuning overlays.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include <metal_stdlib>
using namespace metal;

/// @brief Vertex-to-fragment payload for the full-screen waterfall quad.
struct VertexOut {
    /// @brief Clip-space position in NDC [-1, 1].
    float4 position [[position]];
    /// @brief Texture coordinates: x = frequency [0, 1], y = time scroll [0, 1].
    float2 uv;
};

/// @brief Per-frame uniforms uploaded from WaterfallRenderer (buffer 0).
struct WaterfallUniforms {
    float headRowNorm;   // newest row in ring buffer [0, 1)
    float lockNorm;      // locked frequency position [0, 1]
    float passbandHalf;  // half passband width in UV x units
    float hoverNorm;     // hovered frequency [0, 1], < 0 if none
    float minDb;         // e.g. -90.0
    float maxDb;         // e.g. -12.0
    float keyDown;       // 1.0 when decoder detects key-down, else 0.0
    float colorMap;      // 0=PhosphorThermal, 1=NightCyan, 2=MonochromeGreen, 3=AmberClassic
};

/// @brief Generates a full-screen 4-vertex triangle strip without a vertex buffer.
/// @param vid Built-in vertex index [0..3].
/// @return Clip-space corner position and top-down UVs.
vertex VertexOut waterfall_vertex(uint vid [[vertex_id]]) {
    constexpr float2 pos[4] = {
        float2(-1.0, -1.0),
        float2( 1.0, -1.0),
        float2(-1.0,  1.0),
        float2( 1.0,  1.0),
    };
    // Flip V so uv.y = 0 is the top edge (newest FFT row) and uv.y = 1 is the bottom (oldest).
    constexpr float2 uv[4] = {
        float2(0.0, 1.0),
        float2(1.0, 1.0),
        float2(0.0, 0.0),
        float2(1.0, 0.0),
    };
    VertexOut out;
    out.position = float4(pos[vid], 0.0, 1.0);
    out.uv = uv[vid];
    return out;
}

/// @brief Maps normalized power onto one of four CW waterfall palettes.
/// @param t Normalized intensity in [0.0, 1.0] after dBFS scaling and gamma.
/// @param mode Palette index as float (0=PhosphorThermal, 1=NightCyan, 2=MonochromeGreen, 3=AmberClassic).
/// @return Linear RGB color.
static float3 cw_colormap(float t, float mode) {
    t = clamp(t, 0.0, 1.0);
    int m = int(mode + 0.5);

    if (m == 1) {
        // Night Cyan
        const float3 c0 = float3(0.020, 0.032, 0.055);
        const float3 c1 = float3(0.035, 0.160, 0.280);
        const float3 c2 = float3(0.080, 0.720, 0.880);
        const float3 c3 = float3(0.820, 0.980, 1.000);
        if (t < 0.35) return mix(c0, c1, t / 0.35);
        if (t < 0.78) return mix(c1, c2, (t - 0.35) / 0.43);
        return mix(c2, c3, (t - 0.78) / 0.22);
    } else if (m == 2) {
        // Monochrome Green
        const float3 c0 = float3(0.015, 0.035, 0.020);
        const float3 c1 = float3(0.040, 0.220, 0.095);
        const float3 c2 = float3(0.140, 0.820, 0.360);
        const float3 c3 = float3(0.840, 1.000, 0.880);
        if (t < 0.35) return mix(c0, c1, t / 0.35);
        if (t < 0.78) return mix(c1, c2, (t - 0.35) / 0.43);
        return mix(c2, c3, (t - 0.78) / 0.22);
    } else if (m == 3) {
        // Amber Classic
        const float3 c0 = float3(0.035, 0.025, 0.015);
        const float3 c1 = float3(0.240, 0.125, 0.030);
        const float3 c2 = float3(0.960, 0.640, 0.100);
        const float3 c3 = float3(1.000, 0.960, 0.820);
        if (t < 0.35) return mix(c0, c1, t / 0.35);
        if (t < 0.78) return mix(c1, c2, (t - 0.35) / 0.43);
        return mix(c2, c3, (t - 0.78) / 0.22);
    }

    // Default (0): Phosphor Thermal
    const float3 c0 = float3(0.025, 0.035, 0.060);
    const float3 c1 = float3(0.045, 0.130, 0.250);
    const float3 c2 = float3(0.050, 0.560, 0.720);
    const float3 c3 = float3(1.000, 0.720, 0.120);
    const float3 c4 = float3(1.000, 0.985, 0.880);

    if (t < 0.25) return mix(c0, c1, t / 0.25);
    if (t < 0.55) return mix(c1, c2, (t - 0.25) / 0.30);
    if (t < 0.82) return mix(c2, c3, (t - 0.55) / 0.27);
    return mix(c3, c4, (t - 0.82) / 0.18);
}

/// @brief Samples the R32Float FFT ring-buffer texture and composites grid, passband, and reticles.
/// @param in Interpolated position and UVs from `waterfall_vertex`.
/// @param wfTex 2D single-channel float texture holding dBFS rows in a vertical ring buffer.
/// @param u Per-frame uniforms (ring-buffer head, lock/hover positions, dB range, palette).
/// @return Opaque RGBA fragment color.
fragment float4 waterfall_fragment(
    VertexOut in [[stage_in]],
    texture2d<float, access::sample> wfTex [[texture(0)]],
    constant WaterfallUniforms& u [[buffer(0)]]
) {
    constexpr sampler s(address::clamp_to_edge, filter::linear);

    // Wrap vertically through the ring buffer so uv.y = 0 samples the newest row at the top.
    float v = fract(u.headRowNorm - in.uv.y + 1.0);
    float db = wfTex.sample(s, float2(in.uv.x, v)).r;

    // Normalize dBFS against [minDb, maxDb] with a 0.88 gamma boost for weak CW traces.
    float norm = clamp((db - u.minDb) / max(u.maxDb - u.minDb, 1.0), 0.0, 1.0);
    norm = pow(norm, 0.88);
    float3 color = cw_colormap(norm, u.colorMap);

    // Vertical gridlines every 200 Hz across 200-1200 Hz (5 divisions).
    float gridPos = in.uv.x * 5.0;
    float gridDist = abs(fract(gridPos + 0.5) - 0.5) / 5.0;
    if (gridDist < 0.0012) {
        color = mix(color, float3(0.35, 0.45, 0.58), 0.22);
    }

    // Passband highlight around lock frequency (shifts cyan -> amber on key-down).
    float lockDist = abs(in.uv.x - u.lockNorm);
    if (lockDist < u.passbandHalf) {
        float3 tint = mix(float3(0.13, 0.83, 0.93), float3(1.0, 0.72, 0.14), u.keyDown);
        color = mix(color, tint, 0.14);
    }
    // Passband edge markers.
    if (abs(lockDist - u.passbandHalf) < 0.0014) {
        color = mix(color, float3(0.20, 0.82, 0.92), 0.55);
    }

    // Lock reticle (amber idle, green on key-down).
    if (lockDist < 0.0022) {
        float3 reticleCol = mix(float3(1.0, 0.72, 0.12), float3(0.25, 1.0, 0.55), u.keyDown);
        color = mix(color, reticleCol, 0.95);
    }

    // Cursor hover guide.
    if (u.hoverNorm >= 0.0 && abs(in.uv.x - u.hoverNorm) < 0.0015) {
        color = mix(color, float3(0.85, 0.92, 1.0), 0.45);
    }

    return float4(color, 1.0);
}
