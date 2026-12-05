// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include <metal_stdlib>
using namespace metal;

struct VertexOut {
    float4 position [[position]];
    float2 uv;
};

struct WaterfallUniforms {
    float headRowNorm;   // newest row in ring buffer [0, 1)
    float lockNorm;      // locked frequency position [0, 1]
    float passbandHalf;  // half passband width in UV x units
    float hoverNorm;     // hovered frequency [0, 1], < 0 if none
    float minDb;         // e.g. -92.0
    float maxDb;         // e.g. -14.0
    float keyDown;       // 1.0 when decoder detects key-down, else 0.0
    float padding;
};

vertex VertexOut waterfall_vertex(uint vid [[vertex_id]]) {
    constexpr float2 pos[4] = {
        float2(-1.0, -1.0),
        float2( 1.0, -1.0),
        float2(-1.0,  1.0),
        float2( 1.0,  1.0),
    };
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

// High-contrast shack/night CW waterfall colormap:
// deep obsidian -> midnight navy -> electric cyan -> phosphor amber -> white-hot
static float3 cw_colormap(float t) {
    t = clamp(t, 0.0, 1.0);
    const float3 c0 = float3(0.025, 0.035, 0.060);  // noise floor obsidian
    const float3 c1 = float3(0.045, 0.130, 0.250);  // low band noise
    const float3 c2 = float3(0.050, 0.560, 0.720);  // weak CW trace cyan
    const float3 c3 = float3(1.000, 0.720, 0.120);  // strong CW phosphor amber
    const float3 c4 = float3(1.000, 0.985, 0.880);  // peak core white-gold

    if (t < 0.25) {
        return mix(c0, c1, t / 0.25);
    } else if (t < 0.55) {
        return mix(c1, c2, (t - 0.25) / 0.30);
    } else if (t < 0.82) {
        return mix(c2, c3, (t - 0.55) / 0.27);
    } else {
        return mix(c3, c4, (t - 0.82) / 0.18);
    }
}

fragment float4 waterfall_fragment(
    VertexOut in [[stage_in]],
    texture2d<float, access::sample> wfTex [[texture(0)]],
    constant WaterfallUniforms& u [[buffer(0)]]
) {
    constexpr sampler s(address::clamp_to_edge, filter::linear);

    // uv.y = 0 at top (newest row), scrolls downward as time advances
    float v = fract(u.headRowNorm - in.uv.y + 1.0);
    float db = wfTex.sample(s, float2(in.uv.x, v)).r;

    float norm = clamp((db - u.minDb) / max(u.maxDb - u.minDb, 1.0), 0.0, 1.0);
    // Gentle gamma lift so weak DX CW traces remain legible in dim environments
    norm = pow(norm, 0.88);
    float3 color = cw_colormap(norm);

    // Subtle vertical frequency grid every 150 Hz across 300-1200 Hz (6 divisions)
    float gridPos = in.uv.x * 6.0;
    float gridDist = abs(fract(gridPos + 0.5) - 0.5) / 6.0;
    if (gridDist < 0.0012) {
        color = mix(color, float3(0.35, 0.45, 0.58), 0.22);
    }

    // Translucent narrow passband highlight around locked CW frequency
    float lockDist = abs(in.uv.x - u.lockNorm);
    if (lockDist < u.passbandHalf) {
        float3 tint = mix(float3(0.13, 0.83, 0.93), float3(1.0, 0.72, 0.14), u.keyDown);
        color = mix(color, tint, 0.14);
    }
    // Passband edge hairlines
    if (abs(lockDist - u.passbandHalf) < 0.0014) {
        color = mix(color, float3(0.20, 0.82, 0.92), 0.55);
    }

    // High-visibility vertical lock reticle
    if (lockDist < 0.0022) {
        float3 reticleCol = mix(float3(1.0, 0.72, 0.12), float3(0.25, 1.0, 0.55), u.keyDown);
        color = mix(color, reticleCol, 0.95);
    }

    // Optional hover guide line
    if (u.hoverNorm >= 0.0 && abs(in.uv.x - u.hoverNorm) < 0.0015) {
        color = mix(color, float3(0.85, 0.92, 1.0), 0.45);
    }

    return float4(color, 1.0);
}
