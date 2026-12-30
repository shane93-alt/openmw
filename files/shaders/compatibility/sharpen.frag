#version 120

// Robust contrast adaptive sharpening, after AMD FidelityFX Super Resolution 1.0 (RCAS).
// Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved. Used under the MIT license.

uniform sampler2D source;
uniform vec2 targetSize;
uniform float sharpness;

vec3 fetch(vec2 off)
{
    return texture2D(source, (gl_FragCoord.xy + off) / targetSize).rgb;
}

void main()
{
    vec3 b = fetch(vec2(0.0, -1.0));
    vec3 d = fetch(vec2(-1.0, 0.0));
    vec3 e = fetch(vec2(0.0));
    vec3 f = fetch(vec2(1.0, 0.0));
    vec3 h = fetch(vec2(0.0, 1.0));

    vec3 lowest = min(min(b, d), min(f, h));
    vec3 highest = max(max(b, d), max(f, h));
    vec3 hitMin = min(lowest, e) / max(4.0 * highest, vec3(1e-4));
    vec3 hitMax = (1.0 - max(highest, e)) / min(4.0 * lowest - 4.0, vec3(-1e-4));
    vec3 lobes = max(-hitMin, hitMax);
    float lobe = max(-0.1875, min(max(lobes.r, max(lobes.g, lobes.b)), 0.0)) * sharpness;

    gl_FragColor = vec4((lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0), 1.0);
}
